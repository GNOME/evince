/* ev-find-sidebar.c
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2013 Carlos Garcia Campos  <carlosgc@gnome.org>
 * Copyright (C) 2008 Sergey Pushkin  <pushkinsv@gmail.com >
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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "ev-find-sidebar.h"
#include <string.h>

typedef struct {
        GtkWidget          *list_view;
        GtkSingleSelection *selection;
        GListStore         *results; /* EvFindResult, sorted by page */

        gulong selection_id;
        guint  process_matches_idle_id;

        gint first_match_page;

        EvJobFind *job;
        gint       job_current_page;
        gint       current_page;
        gint       insert_position;
} EvFindSidebarPrivate;

/* A row of the list */
struct _EvFindResult {
        GObject  base_instance;

        gchar   *markup;
        gchar   *page_label;
        gint     page;
        gint     index; /* In the matches of the page */
};

#define EV_TYPE_FIND_RESULT (ev_find_result_get_type ())
G_DECLARE_FINAL_TYPE (EvFindResult, ev_find_result, EV, FIND_RESULT, GObject)

G_DEFINE_TYPE (EvFindResult, ev_find_result, G_TYPE_OBJECT)

enum {
        RESULT_ACTIVATED,
        N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_TYPE_WITH_PRIVATE (EvFindSidebar, ev_find_sidebar, GTK_TYPE_BOX)

#define GET_PRIVATE(o) ev_find_sidebar_get_instance_private (o)

static void
ev_find_result_finalize (GObject *object)
{
        EvFindResult *result = EV_FIND_RESULT (object);

        g_free (result->markup);
        g_free (result->page_label);

        G_OBJECT_CLASS (ev_find_result_parent_class)->finalize (object);
}

static void
ev_find_result_class_init (EvFindResultClass *klass)
{
        G_OBJECT_CLASS (klass)->finalize = ev_find_result_finalize;
}

static void
ev_find_result_init (EvFindResult *result)
{
}

static void
ev_find_sidebar_cancel (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);

	g_clear_handle_id (&priv->process_matches_idle_id, g_source_remove);
        g_clear_object (&priv->job);
}

static void
ev_find_sidebar_dispose (GObject *object)
{
        ev_find_sidebar_cancel (EV_FIND_SIDEBAR (object));

        G_OBJECT_CLASS (ev_find_sidebar_parent_class)->dispose (object);
}

static void
ev_find_sidebar_class_init (EvFindSidebarClass *find_sidebar_class)
{
        GObjectClass *g_object_class = G_OBJECT_CLASS (find_sidebar_class);

        g_object_class->dispose = ev_find_sidebar_dispose;

        signals[RESULT_ACTIVATED] =
                g_signal_new ("result-activated",
                              G_TYPE_FROM_CLASS (g_object_class),
                              G_SIGNAL_RUN_LAST,
                              0, NULL, NULL,
                              g_cclosure_marshal_generic,
                              G_TYPE_NONE, 2,
                              G_TYPE_INT,
                              G_TYPE_INT);
}

static void
ev_find_sidebar_activate_selected (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        EvFindResult         *result = gtk_single_selection_get_selected_item (priv->selection);

        if (result != NULL)
                g_signal_emit (sidebar, signals[RESULT_ACTIVATED], 0, result->page, result->index);
}

/* A click on the selected result shows it again. The other rows are selected
 * when the button is released */
static void
list_view_pressed_cb (GtkGestureClick *self,
                      gint             n_press,
                      gdouble          x,
                      gdouble          y,
                      EvFindSidebar   *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        GtkWidget            *row = gtk_widget_pick (priv->list_view, x, y, GTK_PICK_DEFAULT);

        while (row != NULL && gtk_widget_get_parent (row) != priv->list_view)
                row = gtk_widget_get_parent (row);

        if (row != NULL && (gtk_widget_get_state_flags (row) & GTK_STATE_FLAG_SELECTED))
                ev_find_sidebar_activate_selected (sidebar);
}

static void
row_setup_cb (GtkSignalListItemFactory *factory,
              GtkListItem              *list_item,
              EvFindSidebar            *sidebar)
{
        GtkWidget                 *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget                 *text = gtk_label_new (NULL);
        GtkWidget                 *page_label = gtk_label_new (NULL);
        g_autoptr (PangoAttrList)  attrs = pango_attr_list_new ();

        gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign (GTK_LABEL (text), 0.0);
        gtk_widget_set_hexpand (text, TRUE);

        pango_attr_list_insert (attrs, pango_attr_style_new (PANGO_STYLE_ITALIC));
        gtk_label_set_attributes (GTK_LABEL (page_label), attrs);
        /* Out of the overlay scrollbar */
        gtk_widget_set_margin_end (page_label, 9);

        gtk_box_append (GTK_BOX (box), text);
        gtk_box_append (GTK_BOX (box), page_label);
        gtk_list_item_set_child (list_item, box);
}

static void
row_bind_cb (GtkSignalListItemFactory *factory,
             GtkListItem              *list_item,
             EvFindSidebar            *sidebar)
{
        EvFindResult *result = gtk_list_item_get_item (list_item);
        GtkWidget    *box = gtk_list_item_get_child (list_item);

        gtk_label_set_markup (GTK_LABEL (gtk_widget_get_first_child (box)), result->markup);
        gtk_label_set_text (GTK_LABEL (gtk_widget_get_last_child (box)), result->page_label);
}

static void
ev_find_sidebar_init (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv;
        GtkWidget            *swindow;
        GtkListItemFactory   *factory;
        GtkEventController   *controller;

        priv = GET_PRIVATE (sidebar);

        swindow = gtk_scrolled_window_new ();
        gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (swindow),
                                        GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

        /* The widgets own the models, until the sidebar is finalized */
        priv->results = g_list_store_new (EV_TYPE_FIND_RESULT);
        priv->selection = gtk_single_selection_new (G_LIST_MODEL (priv->results));
        gtk_single_selection_set_autoselect (priv->selection, FALSE);
        priv->selection_id = g_signal_connect_swapped (priv->selection, "notify::selected-item",
                                                       G_CALLBACK (ev_find_sidebar_activate_selected),
                                                       sidebar);

        factory = gtk_signal_list_item_factory_new ();
        g_signal_connect (factory, "setup", G_CALLBACK (row_setup_cb), sidebar);
        g_signal_connect (factory, "bind", G_CALLBACK (row_bind_cb), sidebar);

        priv->list_view = gtk_list_view_new (GTK_SELECTION_MODEL (priv->selection), factory);
        gtk_widget_set_hexpand (priv->list_view, TRUE);
        gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (swindow), priv->list_view);

        gtk_box_prepend (GTK_BOX (sidebar), swindow);

        controller = GTK_EVENT_CONTROLLER (gtk_gesture_click_new ());
        g_signal_connect (controller, "pressed",
                          G_CALLBACK (list_view_pressed_cb),
                          sidebar);
        gtk_widget_add_controller (priv->list_view, controller);
}

GtkWidget *
ev_find_sidebar_new (void)
{
        return g_object_new (EV_TYPE_FIND_SIDEBAR,
                             "orientation", GTK_ORIENTATION_VERTICAL,
                             NULL);
}

static void
ev_find_sidebar_select_without_activating (EvFindSidebar *sidebar,
                                           guint          position)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);

        g_signal_handler_block (priv->selection, priv->selection_id);
        /* The keyboard continues from this row, but the list does not take
         * the focus from the search entry */
        gtk_list_view_scroll_to (GTK_LIST_VIEW (priv->list_view), position,
                                 GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT, NULL);
        g_signal_handler_unblock (priv->selection, priv->selection_id);
}

static void
ev_find_sidebar_highlight_first_match_of_page (EvFindSidebar *sidebar,
                                               gint           page)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        EvFindResult         *result;
        guint                 position;

        /* There are no rows yet for the pages to process, nor for those without
         * text */
        for (position = 0;
             (result = g_list_model_get_item (G_LIST_MODEL (priv->results), position)) != NULL;
             position++) {
                gboolean found = result->page >= page;

                g_object_unref (result);
                if (found) {
                        ev_find_sidebar_select_without_activating (sidebar, position);
                        return;
                }
        }
}

static gchar *
sanitized_substring (const gchar  *text,
                     gint          start,
                     gint          end)
{
        const gchar *p;
        const gchar *start_ptr;
        const gchar *end_ptr;
        guint        len = 0;
        gchar       *retval;

        if (end - start <= 0)
                return NULL;

        start_ptr = g_utf8_offset_to_pointer (text, start);
        end_ptr = g_utf8_offset_to_pointer (start_ptr, end - start);

        retval = g_malloc (end_ptr - start_ptr + 1);
        p = start_ptr;

        while (p != end_ptr) {
                const gchar *next;

                next = g_utf8_next_char (p);

                if (next != end_ptr) {
                        GUnicodeBreakType break_type;

                        break_type = g_unichar_break_type (g_utf8_get_char (p));
                        if (break_type == G_UNICODE_BREAK_HYPHEN && *next == '\n') {
                                p = g_utf8_next_char (next);
                                continue;
                        }
                }

                if (*p != '\n') {
                        strncpy (retval + len, p, next - p);
                        len += next - p;
                } else {
                        *(retval + len) = ' ';
                        len++;
                }

                p = next;
        }

        if (len == 0) {
                g_free (retval);

                return NULL;
        }

        retval[len] = 0;

        return retval;
}

static gchar *
get_surrounding_text_markup (const gchar  *text,
                             const gchar  *find_text,
                             gboolean      case_sensitive,
                             PangoLogAttr *log_attrs,
                             gint          log_attrs_length,
                             gint          offset,
                             gboolean      has_nextline,
                             gboolean      hyphen_was_ignored)
{
        gint   iter;
        gchar *prec = NULL;
        gchar *succ = NULL;
        gchar *match = NULL;
        gchar *markup;
        gint   max_chars;

        iter = MAX (0, offset - 1);
        while (!log_attrs[iter].is_word_start && iter > 0)
                iter--;

        prec = sanitized_substring (text, iter, offset);

        iter = offset;
        offset += g_utf8_strlen (find_text, -1);
        if (has_nextline) {
                offset += 1; /* for newline */
                if (hyphen_was_ignored)
                        offset += 1; /* for hyphen */
        }
        /* The text layout may not match the text */
        offset = MIN (offset, log_attrs_length);

        if (has_nextline || g_utf8_offset_to_pointer (text, offset-1)[0] == '\n') {
                match = sanitized_substring (text, iter, offset);
        } else if (!case_sensitive)
                match = g_utf8_substring (text, iter, offset);

        iter = MIN (log_attrs_length, offset + 1);
        max_chars = MIN (log_attrs_length - 1, iter + 100);
        while (TRUE) {
                gint word = iter;

                while (!log_attrs[word].is_word_end && word < max_chars)
                        word++;

                if (word > max_chars)
                        break;

                iter = word + 1;
        }

        succ = sanitized_substring (text, offset, iter);

        markup = g_markup_printf_escaped ("%s<span weight=\"bold\">%s</span>%s",
                                          prec ? prec : "", match ? match : find_text, succ ? succ : "");
        g_free (prec);
        g_free (succ);
        g_free (match);

        return markup;
}

static gchar *
get_page_text (EvDocument   *document,
               EvPage       *page,
               EvRectangle **areas,
               guint        *n_areas)
{
        gchar   *text;
        gboolean success;

        ev_document_doc_mutex_lock ();
        text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page);
        success = ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page, areas, n_areas);
        ev_document_doc_mutex_unlock ();

        if (!success) {
                g_free (text);
                return NULL;
        }

        return text;
}

static gint
get_match_offset (EvRectangle *areas,
                  guint        n_areas,
                  EvFindRectangle *match,
                  gint         offset)
{
        gdouble x, y;
        gint i;

        x = match->x1;
        y = (match->y1 + match->y2) / 2;

        i = offset;

        do {
                EvRectangle *area = areas + i;
                gdouble area_y = (area->y1 + area->y2) / 2;
                gdouble area_x = (area->x1 + area->x2) / 2;

                if (x >= area->x1 && x < area->x2 &&
                    y >= area->y1 && y <= area->y2 &&
                    area_x >= match->x1 && area_x <= match->x2 &&
                    area_y >= match->y1 && area_y <= match->y2) {
                        return i;
                }

                i = (i + 1) % n_areas;
        } while (i != offset);

        return -1;
}

static void
process_matches_idle (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        gint                  current_page;
        EvDocument           *document;

        priv->process_matches_idle_id = 0;

        if (!ev_job_find_has_results (priv->job)) {
                if (ev_job_is_finished (EV_JOB (priv->job)))
                        g_clear_object (&priv->job);
		return;
        }

        document = EV_JOB (priv->job)->document;

        do {
                GList        *matches, *l;
                EvPage       *page;
                gint          index;
                gchar        *page_label;
                gchar        *page_text;
                EvRectangle  *areas = NULL;
                guint         n_areas;
                PangoLogAttr *text_log_attrs;
                gulong        text_log_attrs_length;
                gint          offset;

                current_page = priv->current_page;
                priv->current_page = (priv->current_page + 1) % priv->job->n_pages;

                matches = priv->job->pages[current_page];
                if (!matches)
                        continue;

                page = ev_document_get_page (document, current_page);
                page_text = get_page_text (document, page, &areas, &n_areas);
                g_object_unref (page);
                if (!page_text)
                        continue;

                page_label = ev_document_get_page_label (document, current_page);
                text_log_attrs_length = g_utf8_strlen (page_text, -1);
                text_log_attrs = g_new0 (PangoLogAttr, text_log_attrs_length + 1);
                pango_get_log_attrs (page_text, -1, -1, NULL, text_log_attrs, text_log_attrs_length + 1);

                if (priv->first_match_page == -1)
                        priv->first_match_page = current_page;

                offset = 0;

                for (l = matches, index = 0; l; l = g_list_next (l), index++) {
                        EvFindRectangle *match = (EvFindRectangle *)l->data;
                        gchar       *markup;
                        gint         new_offset;
                        g_autoptr (EvFindResult) result = NULL;

                        if (l->prev && ((EvFindRectangle *)l->prev->data)->next_line)
                                continue; /* Skip as this is second part of a multi-line match */

                        new_offset = get_match_offset (areas, n_areas, match, offset);
                        if (new_offset == -1 || (gulong) new_offset >= text_log_attrs_length) {
                                /* It may happen that a text match has no corresponding text area available,
                                 * (due to limitations/bugs of Poppler's TextPage->getSelectionWords() used by
                                 * poppler-glib poppler_page_get_text_layout_for_area() function) so in that
                                 * case we just show matched text because we cannot retrieve surrounding text.
                                 * Issue #1943 and related #1545 */
                                markup = g_markup_printf_escaped ("<b>%s</b>", priv->job->text);
                        } else {
                                offset = new_offset;
                                markup = get_surrounding_text_markup (page_text,
                                                                      priv->job->text,
								      priv->job->options & EV_FIND_CASE_SENSITIVE,
                                                                      text_log_attrs,
                                                                      text_log_attrs_length,
                                                                      offset,
                                                                      match->next_line,
                                                                      match->after_hyphen);
                        }

                        result = g_object_new (EV_TYPE_FIND_RESULT, NULL);
                        result->markup = markup;
                        result->page_label = g_strdup (page_label);
                        result->page = current_page;
                        result->index = index;

                        if (current_page >= priv->job->start_page)
                                g_list_store_append (priv->results, result);
                        else
                                g_list_store_insert (priv->results, priv->insert_position++, result);
                }

                g_free (page_label);
                g_free (page_text);
                g_free (text_log_attrs);
                g_free (areas);
        } while (current_page != priv->job_current_page);

        if (ev_job_is_finished (EV_JOB (priv->job)) && priv->current_page == priv->job->start_page)
                ev_find_sidebar_highlight_first_match_of_page (sidebar, priv->first_match_page);
}

static void
find_job_updated_cb (EvJobFind     *job,
                     gint           page,
                     EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);

        priv->job_current_page = page;
}

static void
find_job_cancelled_cb (EvJob         *job,
                       EvFindSidebar *sidebar)
{
        ev_find_sidebar_cancel (sidebar);
}

void
ev_find_sidebar_start (EvFindSidebar *sidebar,
                       EvJobFind     *job)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);

        if (priv->job == job)
                return;

        ev_find_sidebar_clear (sidebar);
        priv->job = g_object_ref (job);
        g_signal_connect_object (job, "updated",
                                 G_CALLBACK (find_job_updated_cb),
                                 sidebar, 0);
        g_signal_connect_object (job, "cancelled",
                                 G_CALLBACK (find_job_cancelled_cb),
                                 sidebar, 0);
        priv->job_current_page = -1;
        priv->first_match_page = -1;
        priv->current_page = job->start_page;
        priv->insert_position = 0;
}

void
ev_find_sidebar_restart (EvFindSidebar *sidebar,
                         gint           page)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        gint                  first_match_page = -1;
        gint                  i;

        if (!priv->job)
                return;

        for (i = 0; i < priv->job->n_pages; i++) {
                int index;

                index = page + i;

                if (index >= priv->job->n_pages)
                        index -= priv->job->n_pages;

                if (priv->job->pages[index]) {
                        first_match_page = index;
                        break;
                }
        }

        if (first_match_page != -1)
                ev_find_sidebar_highlight_first_match_of_page (sidebar, first_match_page);
}

void
ev_find_sidebar_update (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);

        if (!priv->job)
                return;

        if (priv->process_matches_idle_id == 0)
                priv->process_matches_idle_id = g_idle_add_once ((GSourceOnceFunc)process_matches_idle, sidebar);
}

void
ev_find_sidebar_clear (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);

        ev_find_sidebar_cancel (sidebar);
        g_list_store_remove_all (priv->results);
}

void
ev_find_sidebar_previous (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        guint                 position = gtk_single_selection_get_selected (priv->selection);

        if (position == GTK_INVALID_LIST_POSITION)
                return;

        if (position == 0)
                position = g_list_model_get_n_items (G_LIST_MODEL (priv->results));
        ev_find_sidebar_select_without_activating (sidebar, position - 1);
}

void
ev_find_sidebar_next (EvFindSidebar *sidebar)
{
        EvFindSidebarPrivate *priv = GET_PRIVATE (sidebar);
        guint                 position = gtk_single_selection_get_selected (priv->selection);

        if (position == GTK_INVALID_LIST_POSITION)
                return;

        position = (position + 1) % g_list_model_get_n_items (G_LIST_MODEL (priv->results));
        ev_find_sidebar_select_without_activating (sidebar, position);
}
