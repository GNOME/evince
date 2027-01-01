/* ev-sidebar-bookmarks.c
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2010 Carlos Garcia Campos  <carlosgc@gnome.org>
 * Copyright (C) 2020 Germán Poo-Caamaño  <gpoo@gnome.org>
 *
 * Evince is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Evince is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include "config.h"

#include <glib/gi18n.h>

#include "ev-sidebar-bookmarks.h"

#include "ev-document.h"
#include "ev-document-misc.h"
#include "ev-sidebar-page.h"
#include "ev-utils.h"

enum {
	PROP_0,
	PROP_WIDGET,
	PROP_DOCUMENT_MODEL
};

enum {
        ACTIVATED,
        N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0 };

struct _EvSidebarBookmarksPrivate {
        EvDocumentModel *model;
        EvBookmarks     *bookmarks;

        GtkWidget          *list_view;
        GtkSingleSelection *selection;
        GListStore         *store; /* EvSidebarBookmark, sorted by page */

        /* The selection is being changed, but not to go to the bookmark */
        gboolean         updating;

        GtkWidget       *del_button;
        GtkWidget       *add_button;

        /* Popup menu */
        GtkWidget       *popup;
};

/* A row of the list */
struct _EvSidebarBookmark {
        GObject  base_instance;

        guint    page;
        gchar   *title;
};

enum {
	PROP_BOOKMARK_0,
	PROP_BOOKMARK_TITLE
};

#define EV_TYPE_SIDEBAR_BOOKMARK (ev_sidebar_bookmark_get_type ())
G_DECLARE_FINAL_TYPE (EvSidebarBookmark, ev_sidebar_bookmark, EV, SIDEBAR_BOOKMARK, GObject)

G_DEFINE_TYPE (EvSidebarBookmark, ev_sidebar_bookmark, G_TYPE_OBJECT)

#define GET_PRIVATE(o) ev_sidebar_bookmarks_get_instance_private (o);

static void ev_sidebar_bookmarks_page_iface_init (EvSidebarPageInterface *iface);
static void ev_sidebar_bookmarks_page_changed (EvSidebarBookmarks *sidebar_bookmarks,
                                               gint                old_page,
                                               gint                new_page);
static void ev_sidebar_bookmarks_set_model (EvSidebarPage   *sidebar_page,
					    EvDocumentModel *model);

G_DEFINE_TYPE_EXTENDED (EvSidebarBookmarks,
                        ev_sidebar_bookmarks,
                        GTK_TYPE_BOX,
                        0,
                        G_ADD_PRIVATE (EvSidebarBookmarks)
                        G_IMPLEMENT_INTERFACE (EV_TYPE_SIDEBAR_PAGE,
                                               ev_sidebar_bookmarks_page_iface_init))

static void
ev_sidebar_bookmark_finalize (GObject *object)
{
        g_free (EV_SIDEBAR_BOOKMARK (object)->title);

        G_OBJECT_CLASS (ev_sidebar_bookmark_parent_class)->finalize (object);
}

static void
ev_sidebar_bookmark_get_property (GObject    *object,
                                  guint       prop_id,
                                  GValue     *value,
                                  GParamSpec *pspec)
{
        switch (prop_id) {
        case PROP_BOOKMARK_TITLE:
                g_value_set_string (value, EV_SIDEBAR_BOOKMARK (object)->title);
                break;
        default:
                G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
                break;
        }
}

static void
ev_sidebar_bookmark_class_init (EvSidebarBookmarkClass *klass)
{
        GObjectClass *g_object_class = G_OBJECT_CLASS (klass);

        g_object_class->finalize = ev_sidebar_bookmark_finalize;
        g_object_class->get_property = ev_sidebar_bookmark_get_property;

        g_object_class_install_property (g_object_class,
                                         PROP_BOOKMARK_TITLE,
                                         g_param_spec_string ("title", NULL, NULL,
                                                              NULL,
                                                              G_PARAM_READABLE |
                                                              G_PARAM_STATIC_STRINGS));
}

static void
ev_sidebar_bookmark_init (EvSidebarBookmark *bookmark)
{
}

/* The titles are saved as markup, except the default ones, which may have
 * a page label that is not valid as markup */
static void
ev_sidebar_bookmark_set_markup (EvSidebarBookmark *bookmark,
                                const gchar       *markup)
{
        gchar *title;

        if (!pango_parse_markup (markup, -1, 0, NULL, &title, NULL, NULL))
                title = g_strdup (markup);

        if (g_strcmp0 (title, bookmark->title) == 0) {
                g_free (title);
                return;
        }

        g_free (bookmark->title);
        bookmark->title = title;
        g_object_notify (G_OBJECT (bookmark), "title");
}

static gint
ev_sidebar_bookmarks_get_selected_page (EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        EvSidebarBookmark         *bookmark;

        bookmark = gtk_single_selection_get_selected_item (priv->selection);

        return bookmark != NULL ? (gint) bookmark->page : -1;
}

static void
ev_sidebar_bookmarks_open_selected (EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        gint                       page = ev_sidebar_bookmarks_get_selected_page (sidebar_bookmarks);
        gint                       old_page = ev_document_model_get_page (priv->model);

        if (page < 0)
                return;

        g_signal_emit (sidebar_bookmarks, signals[ACTIVATED], 0, old_page, page);
        ev_document_model_set_page (priv->model, page);
}

static void
ev_sidebar_bookmarks_select_without_opening (EvSidebarBookmarks *sidebar_bookmarks,
                                             guint               position)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

        priv->updating = TRUE;
        gtk_single_selection_set_selected (priv->selection, position);
        priv->updating = FALSE;
}

static void
ev_sidebar_bookmarks_delete_selected (EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        gint                       page = ev_sidebar_bookmarks_get_selected_page (sidebar_bookmarks);
        EvBookmark                 bm;

        if (page < 0)
                return;

        bm.page = page;
        bm.title = NULL;
        ev_bookmarks_delete (priv->bookmarks, &bm);
}

/* The child of each row is a stack, with a label and the entry to rename the
 * bookmark */
static GtkListItem *
get_list_item (GtkWidget *stack)
{
        return g_object_get_data (G_OBJECT (stack), "list-item");
}

static GtkWidget *
get_selected_stack (EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        GtkWidget                 *row;

        for (row = gtk_widget_get_first_child (priv->list_view);
             row != NULL;
             row = gtk_widget_get_next_sibling (row)) {
                GtkWidget *stack = gtk_widget_get_first_child (row);

                if (stack != NULL && gtk_list_item_get_selected (get_list_item (stack)))
                        return stack;
        }

        return NULL;
}

static void
start_renaming (GtkWidget *stack)
{
        EvSidebarBookmark *bookmark = gtk_list_item_get_item (get_list_item (stack));
        GtkWidget         *entry = gtk_stack_get_child_by_name (GTK_STACK (stack), "entry");

        gtk_editable_set_text (GTK_EDITABLE (entry), bookmark->title);
        gtk_stack_set_visible_child (GTK_STACK (stack), entry);
        /* It selects the text */
        gtk_widget_grab_focus (entry);
}

static void
stop_renaming (GtkWidget *stack)
{
        gtk_stack_set_visible_child_name (GTK_STACK (stack), "title");
}

static void
ev_bookmarks_popup_cmd_open_bookmark (GSimpleAction *action,
				      GVariant      *parameter,
                                      gpointer       sidebar_bookmarks)
{
        ev_sidebar_bookmarks_open_selected (sidebar_bookmarks);
}

static void
ev_bookmarks_popup_cmd_rename_bookmark (GSimpleAction *action,
					GVariant      *parameter,
                                        gpointer       sidebar_bookmarks)
{
        GtkWidget *stack = get_selected_stack (sidebar_bookmarks);

        if (stack != NULL)
                start_renaming (stack);
}

static void
ev_bookmarks_popup_cmd_delete_bookmark (GSimpleAction *action,
					GVariant      *parameter,
                                        gpointer       sidebar_bookmarks)
{
        ev_sidebar_bookmarks_delete_selected (sidebar_bookmarks);
}

static GActionGroup *
create_action_group (EvSidebarBookmarks *sidebar_bookmarks) {
	const GActionEntry popup_entries[] = {
		{ "open-bookmark", ev_bookmarks_popup_cmd_open_bookmark },
		{ "rename-bookmark", ev_bookmarks_popup_cmd_rename_bookmark },
		{ "delete-bookmark", ev_bookmarks_popup_cmd_delete_bookmark }
	};
	GSimpleActionGroup *group;

	group = g_simple_action_group_new ();
	g_action_map_add_action_entries (G_ACTION_MAP (group),
					 popup_entries,
					 G_N_ELEMENTS (popup_entries),
					 sidebar_bookmarks);

	return G_ACTION_GROUP (group);
}

static gint
compare_bookmarks (EvBookmark *a,
                   EvBookmark *b)
{
        if (a->page < b->page)
                return -1;
        if (a->page > b->page)
                return 1;
        return 0;
}

/* Changes only the rows that are different, to keep the selection and the
 * focus */
static void
ev_sidebar_bookmarks_update (EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        GListModel                *rows = G_LIST_MODEL (priv->store);
        GList                     *items, *l;
        guint                      position = 0;

        items = ev_bookmarks_get_bookmarks (priv->bookmarks);
        items = g_list_sort (items, (GCompareFunc)compare_bookmarks);
        for (l = items; l; l = g_list_next (l)) {
                EvBookmark                   *bm = (EvBookmark *)l->data;
                g_autoptr (EvSidebarBookmark) bookmark = NULL;

                while ((bookmark = g_list_model_get_item (rows, position)) != NULL &&
                       bookmark->page < bm->page) {
                        g_list_store_remove (priv->store, position);
                        g_clear_object (&bookmark);
                }

                if (bookmark != NULL && bookmark->page == bm->page) {
                        ev_sidebar_bookmark_set_markup (bookmark, bm->title);
                } else {
                        g_autoptr (EvSidebarBookmark) new_bookmark = NULL;

                        new_bookmark = g_object_new (EV_TYPE_SIDEBAR_BOOKMARK, NULL);
                        new_bookmark->page = bm->page;
                        ev_sidebar_bookmark_set_markup (new_bookmark, bm->title);
                        g_list_store_insert (priv->store, position, new_bookmark);
                }
                position++;
        }
        g_list_free (items);

        g_list_store_splice (priv->store, position,
                             g_list_model_get_n_items (rows) - position,
                             NULL, 0);
}

static void
ev_sidebar_bookmarks_changed (EvBookmarks        *bookmarks,
                              EvSidebarBookmarks *sidebar_bookmarks)
{
        ev_sidebar_bookmarks_update (sidebar_bookmarks);
}

static void
ev_sidebar_bookmarks_selection_changed (GtkSingleSelection *selection,
                                        GParamSpec         *pspec,
                                        EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

        gtk_widget_set_sensitive (priv->del_button,
                                  gtk_single_selection_get_selected_item (selection) != NULL);
        if (!priv->updating)
                ev_sidebar_bookmarks_open_selected (sidebar_bookmarks);
}

static void ev_sidebar_bookmarks_page_changed (EvSidebarBookmarks *sidebar_bookmarks,
                                               gint                old_page,
                                               gint                new_page)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

        if (ev_sidebar_bookmarks_get_selected_page (sidebar_bookmarks) != new_page)
                gtk_single_selection_set_selected (priv->selection,
                                                   GTK_INVALID_LIST_POSITION);
}

static void
ev_sidebar_bookmarks_del_clicked (GtkWidget          *button,
                                  EvSidebarBookmarks *sidebar_bookmarks)
{
        ev_sidebar_bookmarks_delete_selected (sidebar_bookmarks);
}

static void
entry_activate_cb (GtkText            *entry,
                   EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        GtkWidget                 *stack = gtk_widget_get_parent (GTK_WIDGET (entry));
        EvSidebarBookmark         *bookmark = gtk_list_item_get_item (get_list_item (stack));
        const gchar               *text = gtk_editable_get_text (GTK_EDITABLE (entry));

        if (text[0] != '\0') {
                EvBookmark bm;

                bm.page = bookmark->page;
                bm.title = g_markup_escape_text (text, -1);
                ev_bookmarks_update (priv->bookmarks, &bm);
        }

        /* The row gets the focus, to continue with the keyboard */
        gtk_widget_grab_focus (gtk_widget_get_parent (stack));
        stop_renaming (stack);
}

/* As for Escape, which moves the focus to the document */
static void
entry_focus_leave_cb (GtkEventController *controller,
                      GtkWidget          *stack)
{
        stop_renaming (stack);
}

/* A click on the selected bookmark renames it */
static void
title_pressed_cb (GtkGestureClick *gesture,
                  gint             n_press,
                  gdouble          x,
                  gdouble          y,
                  GtkWidget       *stack)
{
        if (!gtk_list_item_get_selected (get_list_item (stack)) ||
            !gtk_widget_is_focus (gtk_widget_get_parent (stack)))
                return;

        /* Otherwise, the row takes the focus from the entry */
        gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        start_renaming (stack);
}

/* Enter */
static void
row_activated_cb (GtkListView        *list_view,
                  guint               position,
                  EvSidebarBookmarks *sidebar_bookmarks)
{
        GtkWidget *stack;

        /* The row with the focus may not be the selected one */
        ev_sidebar_bookmarks_select_without_opening (sidebar_bookmarks, position);
        stack = get_selected_stack (sidebar_bookmarks);
        if (stack != NULL)
                start_renaming (stack);
}

static gboolean
row_query_tooltip_cb (GtkWidget          *stack,
                      gint                x,
                      gint                y,
                      gboolean            keyboard_tip,
                      GtkTooltip         *tooltip,
                      EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
        EvSidebarBookmark         *bookmark = gtk_list_item_get_item (get_list_item (stack));
        EvDocument                *document = ev_document_model_get_document (priv->model);
        gchar                     *page_label;
        gchar                     *text;

        /* Bookmarks are kept in the metadata, so the file may now be shorter */
        if (document == NULL || bookmark->page >= ev_document_get_n_pages (document))
                return FALSE;

        page_label = ev_document_get_page_label (document, bookmark->page);
        text = g_strdup_printf (_("Page %s"), page_label);
        gtk_tooltip_set_text (tooltip, text);
        g_free (text);
        g_free (page_label);

        return TRUE;
}

static void
row_setup_cb (GtkSignalListItemFactory *factory,
              GtkListItem              *list_item,
              EvSidebarBookmarks       *sidebar_bookmarks)
{
        GtkWidget          *stack = gtk_stack_new ();
        GtkWidget          *title = gtk_label_new (NULL);
        GtkWidget          *entry = gtk_text_new ();
        GtkGesture         *gesture = gtk_gesture_click_new ();
        GtkEventController *focus = gtk_event_controller_focus_new ();
        GtkExpression      *expression;

        gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign (GTK_LABEL (title), 0.0);
        expression = gtk_property_expression_new (GTK_TYPE_LIST_ITEM, NULL, "item");
        expression = gtk_property_expression_new (EV_TYPE_SIDEBAR_BOOKMARK, expression, "title");
        gtk_expression_bind (expression, title, "label", list_item);
        g_signal_connect (gesture, "pressed", G_CALLBACK (title_pressed_cb), stack);
        gtk_widget_add_controller (title, GTK_EVENT_CONTROLLER (gesture));

        g_signal_connect (entry, "activate", G_CALLBACK (entry_activate_cb), sidebar_bookmarks);
        g_signal_connect (focus, "leave", G_CALLBACK (entry_focus_leave_cb), stack);
        gtk_widget_add_controller (entry, focus);

        gtk_stack_add_named (GTK_STACK (stack), title, "title");
        gtk_stack_add_named (GTK_STACK (stack), entry, "entry");
        gtk_widget_set_has_tooltip (stack, TRUE);
        g_signal_connect (stack, "query-tooltip",
                          G_CALLBACK (row_query_tooltip_cb), sidebar_bookmarks);

        g_object_set_data (G_OBJECT (stack), "list-item", list_item);
        gtk_list_item_set_child (list_item, stack);
}

static void
row_unbind_cb (GtkSignalListItemFactory *factory,
               GtkListItem              *list_item,
               EvSidebarBookmarks       *sidebar_bookmarks)
{
        stop_renaming (gtk_list_item_get_child (list_item));
}

static void
ev_sidebar_bookmarks_button_press_cb (GtkGestureClick    *self,
				      gint		  n_press,
				      gdouble		  x,
				      gdouble		  y,
				      EvSidebarBookmarks *sidebar_bookmarks)
{
	EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);
	GtkWidget *row = gtk_widget_pick (priv->list_view, x, y, GTK_PICK_DEFAULT);
	GtkWidget *stack;

	while (row != NULL && gtk_widget_get_parent (row) != priv->list_view)
		row = gtk_widget_get_parent (row);
	if (row == NULL)
		return;

	stack = gtk_widget_get_first_child (row);
	ev_sidebar_bookmarks_select_without_opening (sidebar_bookmarks,
						     gtk_list_item_get_position (get_list_item (stack)));

	gtk_popover_set_pointing_to (GTK_POPOVER (priv->popup), &(const GdkRectangle){ x, y, 1, 1 });
        gtk_popover_popup (GTK_POPOVER (priv->popup));
}

static void
ev_sidebar_bookmarks_dispose (GObject *object)
{
        EvSidebarBookmarks *sidebar_bookmarks = EV_SIDEBAR_BOOKMARKS (object);
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

	g_clear_object (&priv->model);
	g_clear_object (&priv->bookmarks);

        G_OBJECT_CLASS (ev_sidebar_bookmarks_parent_class)->dispose (object);
}

static void
ev_sidebar_bookmarks_init (EvSidebarBookmarks *sidebar_bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

	g_type_ensure (EV_TYPE_SIDEBAR_BOOKMARK);
	gtk_widget_init_template (GTK_WIDGET (sidebar_bookmarks));

	gtk_widget_insert_action_group (priv->popup,
					"bookmarks",
					create_action_group (sidebar_bookmarks));
}

static void
ev_sidebar_bookmarks_get_property (GObject    *object,
                                   guint       prop_id,
                                   GValue     *value,
                                   GParamSpec *pspec)
{
        EvSidebarBookmarks *sidebar_bookmarks = EV_SIDEBAR_BOOKMARKS (object);
	EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

        switch (prop_id) {
        case PROP_WIDGET:
                g_value_set_object (value, priv->list_view);
                break;
        default:
                G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
                break;
        }
}

static void
ev_sidebar_bookmarks_set_property (GObject      *object,
				   guint         prop_id,
				   const GValue *value,
				   GParamSpec   *pspec)
{
	EvSidebarBookmarks *sidebar_bookmarks = EV_SIDEBAR_BOOKMARKS (object);

	switch (prop_id)
	{
	case PROP_DOCUMENT_MODEL:
		ev_sidebar_bookmarks_set_model (EV_SIDEBAR_PAGE (sidebar_bookmarks),
			EV_DOCUMENT_MODEL (g_value_get_object (value)));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
ev_sidebar_bookmarks_class_init (EvSidebarBookmarksClass *klass)
{
        GObjectClass   *g_object_class = G_OBJECT_CLASS (klass);
        GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

        g_object_class->get_property = ev_sidebar_bookmarks_get_property;
        g_object_class->set_property = ev_sidebar_bookmarks_set_property;
        g_object_class->dispose = ev_sidebar_bookmarks_dispose;

	gtk_widget_class_set_template_from_resource (widget_class,
			"/org/gnome/evince/ui/sidebar-bookmarks.ui");
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarBookmarks, list_view);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarBookmarks, selection);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarBookmarks, store);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarBookmarks, del_button);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarBookmarks, add_button);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarBookmarks, popup);

	gtk_widget_class_bind_template_callback (widget_class, ev_sidebar_bookmarks_del_clicked);
	gtk_widget_class_bind_template_callback (widget_class, ev_sidebar_bookmarks_selection_changed);
	gtk_widget_class_bind_template_callback (widget_class, ev_sidebar_bookmarks_button_press_cb);
	gtk_widget_class_bind_template_callback (widget_class, row_activated_cb);
	gtk_widget_class_bind_template_callback (widget_class, row_setup_cb);
	gtk_widget_class_bind_template_callback (widget_class, row_unbind_cb);

        g_object_class_override_property (g_object_class, PROP_WIDGET, "main-widget");
	g_object_class_override_property (g_object_class, PROP_DOCUMENT_MODEL, "document-model");

	/* Signals */
        signals[ACTIVATED] =
                g_signal_new ("bookmark-activated",
                              EV_TYPE_SIDEBAR_BOOKMARKS,
                              G_SIGNAL_RUN_LAST,
                              G_STRUCT_OFFSET (EvSidebarBookmarksClass, activated),
                              NULL, NULL,
                              NULL,
                              G_TYPE_NONE, 2,
                              G_TYPE_INT, G_TYPE_INT);
}

GtkWidget *
ev_sidebar_bookmarks_new (void)
{
        return GTK_WIDGET (g_object_new (EV_TYPE_SIDEBAR_BOOKMARKS, NULL));
}

void
ev_sidebar_bookmarks_set_bookmarks (EvSidebarBookmarks *sidebar_bookmarks,
                                    EvBookmarks        *bookmarks)
{
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

        g_return_if_fail (EV_IS_BOOKMARKS (bookmarks));

        if (priv->bookmarks == bookmarks)
                return;

        if (priv->bookmarks)
                g_object_unref (priv->bookmarks);
        priv->bookmarks = g_object_ref (bookmarks);
        g_signal_connect (priv->bookmarks, "changed",
                          G_CALLBACK (ev_sidebar_bookmarks_changed),
                          sidebar_bookmarks);

        gtk_widget_set_sensitive (priv->add_button, TRUE);
        g_list_store_remove_all (priv->store);
        ev_sidebar_bookmarks_update (sidebar_bookmarks);
}

/* EvSidebarPageIface */
static void
ev_sidebar_bookmarks_set_model (EvSidebarPage   *sidebar_page,
                                EvDocumentModel *model)
{
        EvSidebarBookmarks *sidebar_bookmarks = EV_SIDEBAR_BOOKMARKS (sidebar_page);
        EvSidebarBookmarksPrivate *priv = GET_PRIVATE (sidebar_bookmarks);

        if (priv->model == model)
                return;

        if (priv->model)
                g_object_unref (priv->model);
        priv->model = g_object_ref (model);
        g_signal_connect_swapped (model, "page-changed",
                                  G_CALLBACK (ev_sidebar_bookmarks_page_changed),
                                  sidebar_page);
}

static gboolean
ev_sidebar_bookmarks_support_document (EvSidebarPage *sidebar_page,
                                       EvDocument    *document)
{
        return TRUE;
}

static void
ev_sidebar_bookmarks_page_iface_init (EvSidebarPageInterface *iface)
{
        iface->support_document = ev_sidebar_bookmarks_support_document;
        iface->set_model = ev_sidebar_bookmarks_set_model;
}
