/*
 *  Copyright (C) 2003, 2004 Marco Pesenti Gritti
 *  Copyright (C) 2003, 2004 Christian Persch
 *  Copyright (C) 2018       Germán Poo-Caamaño
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include "config.h"

#include <string.h>
#include <glib/gi18n.h>
#include <gtk/gtk.h>

#include <evince-document.h>
#include "ev-page-action-widget.h"

/* As many as the results shown at once */
#define RESULTS_PAGE_STEP 10

enum
{
	WIDGET_ACTIVATE_LINK,
	WIDGET_N_SIGNALS
};

struct _EvPageActionWidget
{
	GtkBox parent;

	EvDocument *document;
	EvDocumentModel *doc_model;

	GtkWidget *entry;
	GtkWidget *label;
	gulong signal_id;
	gulong notify_document_signal_id;

	/* Search in the outline */
	GListModel *model;
	gboolean search_enabled;
	GtkWidget *results_popover;
	GtkWidget *results_view;
	GtkSingleSelection *results;
	GtkFilterListModel *results_model;
	GtkStringFilter *results_filter;
};

static guint widget_signals[WIDGET_N_SIGNALS] = {0, };

G_DEFINE_TYPE (EvPageActionWidget, ev_page_action_widget, GTK_TYPE_BOX)

static gboolean
show_page_number_in_pages_label (EvPageActionWidget *action_widget,
                                 gint                page)
{
        gchar   *page_label;
        gboolean retval;

        if (!ev_document_has_text_page_labels (action_widget->document))
                return FALSE;

        page_label = g_strdup_printf ("%d", page + 1);
        retval = g_strcmp0 (page_label, gtk_editable_get_text (GTK_EDITABLE (action_widget->entry))) != 0;
        g_free (page_label);

        return retval;
}

static void
update_pages_label (EvPageActionWidget *action_widget,
		    gint                page)
{
	char *label_text;
	gint n_pages;

	n_pages = ev_document_get_n_pages (action_widget->document);
        if (show_page_number_in_pages_label (action_widget, page))
                label_text = g_strdup_printf (_("(%d of %d)"), page + 1, n_pages);
        else
                label_text = g_strdup_printf (_("of %d"), n_pages);
	gtk_editable_set_text (GTK_EDITABLE (action_widget->label), label_text);
	g_free (label_text);
}

static void
ev_page_action_widget_set_current_page (EvPageActionWidget *action_widget,
					gint                page)
{
	if (page >= 0) {
		gchar *page_label;

		page_label = ev_document_get_page_label (action_widget->document, page);
		gtk_editable_set_text (GTK_EDITABLE (action_widget->entry), page_label);
		gtk_editable_set_position (GTK_EDITABLE (action_widget->entry), -1);
		g_free (page_label);
	} else {
		gtk_editable_set_text (GTK_EDITABLE (action_widget->entry), "");
	}

	update_pages_label (action_widget, page);
}

static void
ev_page_action_widget_update_max_width (EvPageActionWidget *action_widget)
{
        gchar *max_label;
        gint   n_pages;
        gint   max_label_len;
        gchar *max_page_label;
        gchar *max_page_numeric_label;

        n_pages = ev_document_get_n_pages (action_widget->document);

        max_page_label = ev_document_get_page_label (action_widget->document, n_pages - 1);
        max_page_numeric_label = g_strdup_printf ("%d", n_pages);
        if (ev_document_has_text_page_labels (action_widget->document) != 0) {
                max_label = g_strdup_printf (_("(%d of %d)"), n_pages, n_pages);
                /* Do not take into account the parentheses for the size computation */
                max_label_len = g_utf8_strlen (max_label, -1) - 2;
        } else {
                max_label = g_strdup_printf (_("of %d"), n_pages);
                max_label_len = g_utf8_strlen (max_label, -1);
        }
        g_free (max_page_label);

        gtk_editable_set_width_chars (GTK_EDITABLE (action_widget->label), max_label_len);
        g_free (max_label);

        max_label_len = ev_document_get_max_label_len (action_widget->document);
        gtk_editable_set_width_chars (GTK_EDITABLE (action_widget->entry),
                                   CLAMP (max_label_len, strlen (max_page_numeric_label) + 1, 12));
        g_free (max_page_numeric_label);
}

static void
page_changed_cb (EvDocumentModel    *model,
		 gint                old_page,
		 gint                new_page,
		 EvPageActionWidget *action_widget)
{
	ev_page_action_widget_set_current_page (action_widget, new_page);
}

static gboolean
page_scroll_cb (GtkEventControllerScroll	*self,
		gdouble				 dx,
		gdouble				 dy,
		gpointer			 user_data)
{
	EvPageActionWidget *action_widget = EV_PAGE_ACTION_WIDGET (user_data);
	EvDocumentModel *model = action_widget->doc_model;
	GdkEvent *event = gtk_event_controller_get_current_event (
			GTK_EVENT_CONTROLLER (self));
	GdkScrollDirection direction = gdk_scroll_event_get_direction (event);
	gint pageno = ev_document_model_get_page (model);

	if ((direction == GDK_SCROLL_DOWN) &&
	    (pageno < ev_document_get_n_pages (action_widget->document) - 1))
		pageno++;
	if ((direction == GDK_SCROLL_UP) && (pageno > 0))
		pageno--;
	ev_document_model_set_page (model, pageno);

	return TRUE;
}

static inline gboolean
is_roman (const char s)
{
	return s == 'l' || s == 'L' ||
	       s == 'x' || s == 'X' ||
	       s == 'v' || s == 'V' ||
	       s == 'i' || s == 'I';
}

/* Returns TRUE if the passed string is a number [0-9] or
 * a roman numeral i.e. only have these characters [lxvi] .
 * Returns FALSE otherwise. */
static gboolean
is_roman_numeral_or_number (const char *text)
{
	gboolean look_for_roman;
	gboolean look_for_digits;
	const char *s = text;

	look_for_digits = g_ascii_isdigit (*s);
	look_for_roman = look_for_digits ? FALSE : is_roman (*s);

	if (!look_for_digits && !look_for_roman)
		return FALSE;

	s++;
	while (*s != 0) {
		if (look_for_digits && !g_ascii_isdigit (*s))
			return FALSE;
		if (look_for_roman && !is_roman (*s))
			return FALSE;
		s++;
	}

	return TRUE;
}

static void
show_results (EvPageActionWidget *action_widget)
{
	const gchar *text = gtk_editable_get_text (GTK_EDITABLE (action_widget->entry));

	gtk_string_filter_set_search (action_widget->results_filter, text);
	gtk_single_selection_set_selected (action_widget->results, GTK_INVALID_LIST_POSITION);

	/* An empty text matches everything */
	if (*text == '\0' || g_list_model_get_n_items (G_LIST_MODEL (action_widget->results)) == 0) {
		gtk_popover_popdown (GTK_POPOVER (action_widget->results_popover));
		return;
	}

	gtk_list_view_scroll_to (GTK_LIST_VIEW (action_widget->results_view), 0,
				 GTK_LIST_SCROLL_NONE, NULL);
	gtk_popover_popup (GTK_POPOVER (action_widget->results_popover));
}

static void
entry_changed_cb (EvPageActionWidget *action_widget)
{
	if (action_widget->search_enabled)
		show_results (action_widget);
}

static void
result_activated_cb (EvPageActionWidget *action_widget,
		     guint               position)
{
	g_autoptr (EvLink) link = g_list_model_get_item (G_LIST_MODEL (action_widget->results), position);

	gtk_popover_popdown (GTK_POPOVER (action_widget->results_popover));
	g_signal_emit (action_widget, widget_signals[WIDGET_ACTIVATE_LINK], 0, link);
}

/* The focus stays in the entry, which handles the keys of the results. Up and
 * down go through the results and no selection, between the last and the first */
static gboolean
entry_key_pressed_cb (EvPageActionWidget *action_widget,
		      guint               keyval)
{
	guint n_results = g_list_model_get_n_items (G_LIST_MODEL (action_widget->results));
	guint selected = gtk_single_selection_get_selected (action_widget->results);
	guint step = 1;

	if (!gtk_widget_get_visible (action_widget->results_popover))
		return GDK_EVENT_PROPAGATE;

	if (keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down)
		step = RESULTS_PAGE_STEP;

	switch (keyval) {
	case GDK_KEY_Up:
	case GDK_KEY_KP_Up:
	case GDK_KEY_Page_Up:
		if (selected == GTK_INVALID_LIST_POSITION)
			selected = n_results - 1;
		else if (selected == 0)
			selected = GTK_INVALID_LIST_POSITION;
		else
			selected -= MIN (selected, step);
		break;
	case GDK_KEY_Down:
	case GDK_KEY_KP_Down:
	case GDK_KEY_Page_Down:
		if (selected == GTK_INVALID_LIST_POSITION)
			selected = 0;
		else if (selected == n_results - 1)
			selected = GTK_INVALID_LIST_POSITION;
		else
			selected = MIN (selected + step, n_results - 1);
		break;
	case GDK_KEY_Return:
	case GDK_KEY_KP_Enter:
	case GDK_KEY_ISO_Enter:
		if (selected == GTK_INVALID_LIST_POSITION)
			return GDK_EVENT_PROPAGATE;
		result_activated_cb (action_widget, selected);
		return GDK_EVENT_STOP;
	case GDK_KEY_Escape:
	case GDK_KEY_Left:
	case GDK_KEY_KP_Left:
	case GDK_KEY_Right:
	case GDK_KEY_KP_Right:
		gtk_popover_popdown (GTK_POPOVER (action_widget->results_popover));
		return selected != GTK_INVALID_LIST_POSITION;
	default:
		return GDK_EVENT_PROPAGATE;
	}

	if (selected == GTK_INVALID_LIST_POSITION)
		gtk_single_selection_set_selected (action_widget->results, selected);
	else
		gtk_list_view_scroll_to (GTK_LIST_VIEW (action_widget->results_view), selected,
					 GTK_LIST_SCROLL_SELECT, NULL);

	return GDK_EVENT_STOP;
}

static void
activate_cb (EvPageActionWidget *action_widget)
{
	EvDocumentModel *model;
	EvLinkDest *link_dest;
	EvLinkAction *link_action;
	EvLink *link;
	gchar *link_text;
	g_autofree gchar *label = NULL;
	gint current_page;
	gboolean has_sidebar_links;
	gboolean is_page_label;
	gint page;

	if (action_widget->document == NULL)
		return;

	model = action_widget->doc_model;
	current_page = ev_document_model_get_page (model);

	/* Do not write into the buffer of the entry */
	label = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (action_widget->entry))));
	is_page_label = ev_document_find_page_by_label (action_widget->document, label, &page);

	/* If we are not in search mode, i.e. we are entering a page number */
	if (!is_page_label && !action_widget->search_enabled) {
		/* Convert utf8 fullwidth numbers (eg. japanese) to halfwidth - fixes #1518 */
		gchar *new_text = g_strstrip (g_utf8_normalize (label, -1, G_NORMALIZE_ALL));

		g_free (label);
		label = new_text;
		gtk_editable_set_text (GTK_EDITABLE (action_widget->entry), label);
		is_page_label = ev_document_find_page_by_label (action_widget->document, label, &page);
	}

	has_sidebar_links = EV_IS_DOCUMENT_LINKS (action_widget->document) &&
		ev_document_links_has_document_links (EV_DOCUMENT_LINKS (action_widget->document));

	/* Labels such as 6-133 are not numbers, but they are pages */
	if (has_sidebar_links && !is_page_label && !is_roman_numeral_or_number (label)) {
		/* Change to search-outline mode */
		ev_page_action_widget_set_temporary_entry_width (action_widget, 15);
		ev_page_action_widget_enable_completion_search (action_widget, TRUE);
		gtk_editable_set_position (GTK_EDITABLE (action_widget->entry), -1);
		entry_changed_cb (action_widget);
		return;
	}

	link_dest = ev_link_dest_new_page_label (label);
	link_action = ev_link_action_new_dest (link_dest);
	link_text = g_strdup_printf (_("Page %s"), label);
	link = ev_link_new (link_text, link_action);

	g_signal_emit (action_widget, widget_signals[WIDGET_ACTIVATE_LINK], 0, link);

	g_object_unref (link_dest);
	g_object_unref (link_action);
	g_object_unref (link);
	g_free (link_text);

	if (current_page == ev_document_model_get_page (model))
		ev_page_action_widget_set_current_page (action_widget, current_page);
}

static gboolean
focus_out_cb (EvPageActionWidget *action_widget)
{
	ev_page_action_widget_enable_completion_search (action_widget, FALSE);
        ev_page_action_widget_set_current_page (action_widget,
                                                ev_document_model_get_page (action_widget->doc_model));
        g_object_set (action_widget->entry, "xalign", 1.0, NULL);
        ev_page_action_widget_update_max_width (action_widget);

        return GDK_EVENT_PROPAGATE;
}

static void
ev_page_action_widget_init (EvPageActionWidget *action_widget)
{
	gtk_widget_init_template (GTK_WIDGET (action_widget));
}

static void
ev_page_action_widget_set_document (EvPageActionWidget *action_widget,
                                    EvDocument         *document)
{
        if (document) {
                g_object_ref (document);
                gtk_widget_set_sensitive (GTK_WIDGET (action_widget), ev_document_get_n_pages (document) > 0);
        }

        if (action_widget->doc_model != NULL)
                g_clear_signal_handler (&action_widget->signal_id,
                                        action_widget->doc_model);

        if (action_widget->document)
                g_object_unref (action_widget->document);
        action_widget->document = document;
        if (!action_widget->document)
                return;

        action_widget->signal_id =
                g_signal_connect (action_widget->doc_model,
                                  "page-changed",
                                  G_CALLBACK (page_changed_cb),
                                  action_widget);

        ev_page_action_widget_set_current_page (action_widget,
                                                ev_document_model_get_page (action_widget->doc_model));
        ev_page_action_widget_update_max_width (action_widget);
}

static void
ev_page_action_widget_document_changed_cb (EvDocumentModel    *model,
					   GParamSpec         *pspec,
					   EvPageActionWidget *action_widget)
{
        ev_page_action_widget_set_document (action_widget, ev_document_model_get_document (model));
}

void
ev_page_action_widget_set_model (EvPageActionWidget *action_widget,
				 EvDocumentModel    *model)
{
	if (action_widget->doc_model) {
		g_object_remove_weak_pointer (G_OBJECT (action_widget->doc_model),
					      (gpointer)&action_widget->doc_model);
	}
	action_widget->doc_model = model;
	g_object_add_weak_pointer (G_OBJECT (model),
				   (gpointer)&action_widget->doc_model);

        ev_page_action_widget_set_document (action_widget, ev_document_model_get_document (model));

	action_widget->notify_document_signal_id =
		g_signal_connect (model, "notify::document",
				  G_CALLBACK (ev_page_action_widget_document_changed_cb),
				  action_widget);
}

static void
ev_page_action_widget_dispose (GObject *object)
{
	EvPageActionWidget *action_widget = EV_PAGE_ACTION_WIDGET (object);

	g_clear_pointer (&action_widget->results_popover, gtk_widget_unparent);

        G_OBJECT_CLASS (ev_page_action_widget_parent_class)->dispose (object);
}

static void
ev_page_action_widget_finalize (GObject *object)
{
	EvPageActionWidget *action_widget = EV_PAGE_ACTION_WIDGET (object);

	if (action_widget->doc_model != NULL) {
		g_clear_signal_handler (&action_widget->signal_id,
					action_widget->doc_model);
		g_clear_signal_handler (&action_widget->notify_document_signal_id,
					action_widget->doc_model);
		g_object_remove_weak_pointer (G_OBJECT (action_widget->doc_model),
					      (gpointer)&action_widget->doc_model);
		action_widget->doc_model = NULL;
	}

	g_clear_object (&action_widget->model);

        ev_page_action_widget_set_document (action_widget, NULL);

	G_OBJECT_CLASS (ev_page_action_widget_parent_class)->finalize (object);
}

static gboolean
ev_page_action_widget_grab_focus (GtkWidget *proxy)
{
	return gtk_widget_grab_focus (EV_PAGE_ACTION_WIDGET (proxy)->entry);
}

static void
ev_page_action_widget_class_init (EvPageActionWidgetClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

	object_class->dispose = ev_page_action_widget_dispose;
	object_class->finalize = ev_page_action_widget_finalize;
	widget_class->grab_focus = ev_page_action_widget_grab_focus;

	gtk_widget_class_set_template_from_resource (widget_class,
						     "/org/gnome/evince/ui/ev-page-action-widget.ui");
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, entry);
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, label);
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, results_popover);
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, results_view);
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, results);
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, results_model);
	gtk_widget_class_bind_template_child (widget_class, EvPageActionWidget, results_filter);

	gtk_widget_class_bind_template_callback (widget_class, page_scroll_cb);
	gtk_widget_class_bind_template_callback (widget_class, activate_cb);
	gtk_widget_class_bind_template_callback (widget_class, focus_out_cb);
	gtk_widget_class_bind_template_callback (widget_class, entry_changed_cb);
	gtk_widget_class_bind_template_callback (widget_class, entry_key_pressed_cb);
	gtk_widget_class_bind_template_callback (widget_class, result_activated_cb);

	widget_signals[WIDGET_ACTIVATE_LINK] =
		g_signal_new ("activate_link",
			      G_OBJECT_CLASS_TYPE (object_class),
			      G_SIGNAL_RUN_LAST | G_SIGNAL_ACTION,
			      G_STRUCT_OFFSET (EvPageActionWidgetClass, activate_link),
			      NULL, NULL,
			      g_cclosure_marshal_VOID__OBJECT,
			      G_TYPE_NONE, 1,
			      G_TYPE_OBJECT);

}

static void
fill_links (GListStore *links,
	    GListModel *model)
{
	guint i;

	for (i = 0; i < g_list_model_get_n_items (model); i++) {
		g_autoptr (EvOutlineItem) item = g_list_model_get_item (model, i);
		EvLink       *link = ev_outline_item_get_link (item);
		EvLinkAction *action = link != NULL ? ev_link_get_action (link) : NULL;
		GListModel   *children = ev_outline_item_get_children (item);

		if (action != NULL &&
		    ev_link_action_get_action_type (action) == EV_LINK_ACTION_TYPE_GOTO_DEST)
			g_list_store_append (links, link);

		if (children != NULL)
			fill_links (links, children);
	}
}

void
ev_page_action_widget_update_links_model (EvPageActionWidget *proxy, GListModel *model)
{
	if (!model || model == proxy->model)
		return;

	/* The results are of the old model */
	ev_page_action_widget_enable_completion_search (proxy, FALSE);
	gtk_filter_list_model_set_model (proxy->results_model, NULL);
	g_set_object (&proxy->model, model);
}

void
ev_page_action_widget_clear (EvPageActionWidget *proxy)
{
	gtk_editable_set_text (GTK_EDITABLE (proxy->entry), "");
}

/* Sets width of the text entry, width will be restablished
 * to default one on focus_out event. This function is used
 * when searching the Outline, so the user has more space
 * to write the search term. */
void
ev_page_action_widget_set_temporary_entry_width (EvPageActionWidget *proxy, gint width)
{
	gtk_editable_set_width_chars (GTK_EDITABLE (proxy->entry), width);
	/* xalign will also be restablished on focus_out */
	g_object_set (proxy->entry, "xalign", 0., NULL);
}

/* Enables or disables the completion search on @proxy according to @enable */
void
ev_page_action_widget_enable_completion_search (EvPageActionWidget *proxy, gboolean enable)
{
	proxy->search_enabled = enable && proxy->model != NULL;

	if (!proxy->search_enabled) {
		gtk_popover_popdown (GTK_POPOVER (proxy->results_popover));
	} else if (gtk_filter_list_model_get_model (proxy->results_model) == NULL) {
		g_autoptr (GListStore) links = g_list_store_new (EV_TYPE_LINK);

		fill_links (links, proxy->model);
		gtk_filter_list_model_set_model (proxy->results_model, G_LIST_MODEL (links));
	}
}
