/*
 * Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include <evince-view.h>

#include "ev-page-action-widget.h"
#include "ev-test-utils.h"

static void
activate_link_cb (EvPageActionWidget *action_widget,
		  EvLink             *link,
		  gchar             **label)
{
	EvLinkAction *action = ev_link_get_action (link);
	EvLinkDest *dest = ev_link_action_get_dest (action);

	g_free (*label);
	*label = g_strdup (ev_link_dest_get_page_label (dest));
}

static GtkWidget *
find_entry (GtkWidget *widget)
{
	GtkWidget *child;

	if (GTK_IS_ENTRY (widget))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *entry = find_entry (child);

		if (entry != NULL)
			return entry;
	}

	return NULL;
}

static GtkWidget *
get_entry (GtkWidget *action_widget)
{
	GtkWidget *entry = find_entry (action_widget);

	g_assert_nonnull (entry);

	return entry;
}

static gchar *
activate_with_text (GtkWidget   *action_widget,
		    const gchar *text)
{
	GtkWidget *entry = get_entry (action_widget);
	gchar *label = NULL;
	gulong id;

	id = g_signal_connect (action_widget, "activate-link",
			       G_CALLBACK (activate_link_cb), &label);
	gtk_editable_set_text (GTK_EDITABLE (entry), text);
	g_signal_emit_by_name (entry, "activate");
	g_signal_handler_disconnect (action_widget, id);

	return label;
}

/* Issue #2123: in a document with an outline, labels such as 6-133 went
 * to the outline search instead of the page
 */
static void
test_page_label_with_outline (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *action_widget;
	gchar *label;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif
	g_assert_true (ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document)));

	model = ev_document_model_new_with_document (document);
	action_widget = g_object_ref_sink (g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL));
	ev_page_action_widget_set_model (EV_PAGE_ACTION_WIDGET (action_widget), model);

	label = activate_with_text (action_widget, "6-133");
	g_assert_cmpstr (label, ==, "6-133");
	g_free (label);

	/* Spaces around the label, e.g. when pasted */
	label = activate_with_text (action_widget, " 6-132 ");
	g_assert_cmpstr (label, ==, "6-132");
	g_free (label);

	/* The accents may be composed or decomposed in the document */
	label = activate_with_text (action_widget, "Año <1>");
	g_assert_cmpstr (label, ==, "Año <1>");
	g_free (label);

	label = activate_with_text (action_widget, "Año <2>");
	g_assert_cmpstr (label, ==, "An\u0303o <2>");
	g_free (label);

	label = activate_with_text (action_widget, "An\u0303o <2>");
	g_assert_cmpstr (label, ==, "An\u0303o <2>");
	g_free (label);

	/* Issue #1518: fullwidth numbers, and a fullwidth space */
	label = activate_with_text (action_widget, "２\u3000");
	g_assert_cmpstr (label, ==, "2");
	g_free (label);

	/* A page number is still a page */
	label = activate_with_text (action_widget, "2");
	g_assert_cmpstr (label, ==, "2");
	g_free (label);

	/* Other text searches the outline */
	label = activate_with_text (action_widget, "Chapter");
	g_assert_null (label);

	g_object_unref (action_widget);
	g_object_unref (model);
	g_object_unref (document);
}

static GtkEventController *
find_focus_controller (GtkWidget *entry)
{
	GListModel *controllers = gtk_widget_observe_controllers (entry);
	GtkEventController *focus = NULL;
	guint i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		GtkEventController *controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_EVENT_CONTROLLER_FOCUS (controller))
			focus = controller;
		g_object_unref (controller);
	}
	g_object_unref (controllers);

	g_assert_nonnull (focus);

	return focus;
}

/* Each focus out adds an idle: destroying the widget must remove them all */
static void
test_focus_out_then_destroy (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *action_widget;
	GtkEventController *focus;
	gint i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif
	model = ev_document_model_new_with_document (document);
	action_widget = g_object_ref_sink (g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL));
	ev_page_action_widget_set_model (EV_PAGE_ACTION_WIDGET (action_widget), model);

	focus = find_focus_controller (get_entry (action_widget));
	for (i = 0; i < 2; i++)
		g_signal_emit_by_name (focus, "leave");

	g_object_run_dispose (G_OBJECT (action_widget));
	g_object_unref (action_widget);

	while (g_main_context_iteration (NULL, FALSE));

	g_object_unref (model);
	g_object_unref (document);
}

static GtkWidget *
find_popover (GtkWidget *entry)
{
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (entry);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (GTK_IS_POPOVER (child))
			return child;
	}

	return NULL;
}

static void
link_title_cb (EvPageActionWidget *action_widget,
	       EvLink             *link,
	       gchar             **title)
{
	g_free (*title);
	*title = g_strdup (ev_link_get_title (link));
}

/* Choose the first result of the search */
static void
assert_search_works (EvPageActionWidget *action_widget)
{
	GtkWidget *entry = get_entry (GTK_WIDGET (action_widget));
	GtkEntryCompletion *completion = gtk_entry_get_completion (GTK_ENTRY (entry));
	GtkTreeModel *results;
	GtkTreeIter iter;
	gchar *title = NULL;
	gboolean handled = FALSE;
	gulong id;

	g_assert_nonnull (completion);
	g_assert_nonnull (find_popover (entry));

	id = g_signal_connect (action_widget, "activate-link",
			       G_CALLBACK (link_title_cb), &title);
	gtk_entry_completion_complete (completion);
	results = gtk_entry_completion_get_model (completion);
	g_assert_true (gtk_tree_model_get_iter_first (results, &iter));
	g_signal_emit_by_name (completion, "match-selected", results, &iter, &handled);
	g_signal_handler_disconnect (action_widget, id);

	g_assert_true (handled);
	g_assert_cmpstr (title, ==, "Chapter");
	g_free (title);
}

/* The search is disabled when the outline is loaded, and each time that the
 * entry loses the focus. Enabling it again crashed */
static void
test_search_outline_again (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvPageActionWidget *action_widget;
	GtkTreeModel *links_model;
	GtkWidget *window;
	GtkEntry *entry;
	gchar *label;
	gint i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif
	model = ev_document_model_new_with_document (document);
	action_widget = g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL);
	ev_page_action_widget_set_model (action_widget, model);
	window = gtk_window_new ();
	gtk_window_set_child (GTK_WINDOW (window), GTK_WIDGET (action_widget));
	gtk_window_present (GTK_WINDOW (window));
	ev_test_wait_until (gtk_widget_get_mapped (window));

	/* The outline may be gone before the next search */
	links_model = ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document));
	ev_page_action_widget_update_links_model (action_widget, links_model);
	g_object_unref (links_model);
	ev_page_action_widget_enable_completion_search (action_widget, FALSE);

	entry = GTK_ENTRY (get_entry (GTK_WIDGET (action_widget)));
	g_assert_null (gtk_entry_get_completion (entry));

	for (i = 0; i < 2; i++) {
		GtkEntryCompletion *completion;

		/* From the menu of the outline */
		ev_page_action_widget_enable_completion_search (action_widget, TRUE);
		gtk_editable_set_text (GTK_EDITABLE (entry), "Chapter");
		assert_search_works (action_widget);

		/* It does not start again if it is enabled */
		completion = gtk_entry_get_completion (entry);
		ev_page_action_widget_enable_completion_search (action_widget, TRUE);
		g_assert_true (gtk_entry_get_completion (entry) == completion);
		assert_search_works (action_widget);

		ev_page_action_widget_enable_completion_search (action_widget, FALSE);
		g_assert_null (gtk_entry_get_completion (entry));

		/* With a word in the entry */
		label = activate_with_text (GTK_WIDGET (action_widget), "Chapter");
		g_assert_null (label);
		assert_search_works (action_widget);

		ev_page_action_widget_enable_completion_search (action_widget, FALSE);
	}

	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (model);
	g_object_unref (document);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libmisc/page-action-widget/page-label-with-outline",
			 test_page_label_with_outline);
	g_test_add_func ("/libmisc/page-action-widget/focus-out-then-destroy",
			 test_focus_out_then_destroy);
	g_test_add_func ("/libmisc/page-action-widget/search-outline-again",
			 test_search_outline_again);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
