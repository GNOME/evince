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
#include "config.h"

#include <gtk/gtk.h>

#include "ev-application.h"
#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-link.h"
#include "ev-metadata.h"
#include "ev-outline-item.h"
#include "ev-sidebar.h"
#include "ev-sidebar-links.h"
#include "ev-test-utils.h"
#include "ev-window.h"

typedef struct {
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkWidget       *list_view;
	GListModel      *rows;
	gchar           *activated;
} Fixture;

static GtkWidget *
find_widget (GtkWidget *widget,
	     GType      type)
{
	GtkWidget *child, *found = NULL;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_widget (child, type);

	return found;
}

static GtkTreeListRow *
get_row (Fixture *f,
	 guint    position)
{
	GtkTreeListRow *row = g_list_model_get_item (f->rows, position);

	g_assert_nonnull (row);
	/* The list has another reference */
	g_object_unref (row);

	return row;
}

/* The titles, with "+" for a collapsed row and "-" for an expanded one, and
 * "*" for the selected one */
static gchar *
describe_rows (Fixture *f)
{
	GString *rows = g_string_new (NULL);
	guint i;

	for (i = 0; i < g_list_model_get_n_items (f->rows); i++) {
		GtkTreeListRow *row = get_row (f, i);
		g_autoptr (EvOutlineItem) item = gtk_tree_list_row_get_item (row);

		if (gtk_tree_list_row_is_expandable (row))
			g_string_append_c (rows, gtk_tree_list_row_get_expanded (row) ? '-' : '+');
		g_string_append (rows, ev_outline_item_get_title (item));
		if (gtk_selection_model_is_selected (GTK_SELECTION_MODEL (f->rows), i))
			g_string_append_c (rows, '*');
		g_string_append_c (rows, ';');
	}

	return g_string_free (rows, FALSE);
}

static void
assert_rows (Fixture     *f,
	     const gchar *expected)
{
	g_autofree gchar *rows = describe_rows (f);

	g_assert_cmpstr (rows, ==, expected);
}

static void
run_pending (void)
{
	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE))
		;
}

static void
load (Fixture     *f,
      const gchar *filename)
{
	EvDocument *document = ev_test_load_document_or_fail (filename);

	ev_document_model_set_document (f->model, document);
	g_object_unref (document);
	run_pending ();
}

static void
link_activated_cb (EvSidebarLinks *sidebar,
		   EvLink         *link,
		   Fixture        *f)
{
	g_free (f->activated);
	f->activated = g_strdup (ev_link_get_title (link));
}

static void
fixture_find_list (Fixture *f)
{
	f->list_view = find_widget (f->sidebar, GTK_TYPE_LIST_VIEW);
	f->rows = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (f->list_view)));
}

static GtkWidget *
get_expander (Fixture *f,
	      guint    position)
{
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (f->list_view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *expander = gtk_widget_get_first_child (child);

		if (GTK_IS_TREE_EXPANDER (expander) &&
		    gtk_tree_expander_get_list_row (GTK_TREE_EXPANDER (expander)) == get_row (f, position))
			return expander;
	}

	return NULL;
}

static void
wait_for_layout (Fixture *f,
		 guint    position)
{
	ev_test_wait_until (get_expander (f, position) != NULL &&
			    gtk_widget_get_height (get_expander (f, position)) > 0);
	g_assert_nonnull (get_expander (f, position));
	g_assert_cmpint (gtk_widget_get_height (get_expander (f, position)), >, 0);
}

static gboolean
fixture_init (Fixture *f,
	      gint     height)
{
	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return FALSE;
	}

	f->activated = NULL;
	f->model = ev_document_model_new ();
	f->sidebar = g_object_new (EV_TYPE_SIDEBAR_LINKS, "document-model", f->model, NULL);
	g_signal_connect (f->sidebar, "link-activated", G_CALLBACK (link_activated_cb), f);
	fixture_find_list (f);

	/* The list only has rows in a window */
	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 300, height);
	gtk_window_set_child (GTK_WINDOW (f->window), f->sidebar);
	gtk_window_present (GTK_WINDOW (f->window));
	ev_test_wait_until (gtk_widget_get_mapped (f->list_view));

	load (f, "test-outline-expand.pdf");
	wait_for_layout (f, 0);

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_clear_object (&f->model);
	g_free (f->activated);
	/* No job must run while the process exits */
	run_pending ();
}

static void
test_rows (void)
{
	Fixture f;
	GtkWidget *expander, *title;

	if (!fixture_init (&f, 400))
		return;

	/* As the document asks, with the entry of the current page */
	assert_rows (&f, "-One <&>*;One A;+One B;+Two;Three;");
	g_assert_null (f.activated);

	/* The titles are shown as text */
	expander = get_expander (&f, 0);
	g_assert_nonnull (expander);
	title = gtk_widget_get_first_child (gtk_tree_expander_get_child (GTK_TREE_EXPANDER (expander)));
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (title)), ==, "One <&>");
	g_assert_cmpstr (gtk_widget_get_tooltip_text (expander), ==, "One <&>");
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (gtk_widget_get_next_sibling (title))), ==, "1");

	fixture_clear (&f);
}

static void
test_activate (void)
{
	Fixture f;

	if (!fixture_init (&f, 400))
		return;

	/* A click, or the arrow keys, select a row and go to its page */
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.rows), 1, TRUE);
	g_assert_cmpstr (f.activated, ==, "One A");
	assert_rows (&f, "-One <&>;One A*;+One B;+Two;Three;");
	g_clear_pointer (&f.activated, g_free);

	/* Double click and Enter expand and collapse it. The row that the
	 * document wants open is open when it is shown for the first time only */
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 3);
	assert_rows (&f, "-One <&>;One A*;+One B;-Two;+Two A;Three;");
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 3);
	assert_rows (&f, "-One <&>;One A*;+One B;+Two;Three;");
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 4);
	assert_rows (&f, "-One <&>;One A*;+One B;+Two;Three;");

	/* The page does not change when the selected row disappears */
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 0);
	assert_rows (&f, "+One <&>;+Two;Three;");
	g_assert_null (f.activated);

	/* The keyboard can expand a row */
	g_assert_true (gtk_widget_grab_focus (get_expander (&f, 1)));
	g_assert_true (gtk_widget_is_focus (get_expander (&f, 1)));

	fixture_clear (&f);
}

static void
test_current_page (void)
{
	Fixture f;

	if (!fixture_init (&f, 400))
		return;

	/* All the rows fit, so the expanded ones stay */
	ev_document_model_set_page (f.model, 3);
	assert_rows (&f, "-One <&>;One A;-One B;One B 1*;+Two;Three;");
	ev_document_model_set_page (f.model, 6);
	assert_rows (&f, "-One <&>;One A;-One B;One B 1;-Two;-Two A;Two A 1*;Three;");
	g_assert_null (f.activated);

	/* In a hidden sidebar, when it is shown again */
	gtk_widget_set_visible (f.sidebar, FALSE);
	ev_document_model_set_page (f.model, 7);
	assert_rows (&f, "-One <&>;One A;-One B;One B 1;-Two;-Two A;Two A 1*;Three;");
	gtk_widget_set_visible (f.sidebar, TRUE);
	ev_test_wait_until (gtk_selection_model_is_selected (GTK_SELECTION_MODEL (f.rows), 7));
	assert_rows (&f, "-One <&>;One A;-One B;One B 1;-Two;-Two A;Two A 1;Three*;");
	g_assert_null (f.activated);

	fixture_clear (&f);
}

/* The rows expanded to show a page are collapsed when the next one is out
 * of the visible part of the list */
static void
test_current_page_collapse (void)
{
	Fixture f;

	if (!fixture_init (&f, 40))
		return;

	ev_document_model_set_page (f.model, 3);
	assert_rows (&f, "-One <&>;One A;-One B;One B 1*;+Two;Three;");
	wait_for_layout (&f, 3);
	ev_document_model_set_page (f.model, 7);
	assert_rows (&f, "-One <&>;One A;+One B;+Two;Three*;");

	fixture_clear (&f);
}

static GtkEventController *
find_click_gesture (GtkWidget *widget)
{
	g_autoptr (GListModel) controllers = gtk_widget_observe_controllers (widget);
	guint i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		g_autoptr (GtkEventController) controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_GESTURE_CLICK (controller) &&
		    gtk_gesture_single_get_button (GTK_GESTURE_SINGLE (controller)) == GDK_BUTTON_SECONDARY)
			return controller;
	}

	return NULL;
}

/* Opens the context menu on a row and checks its actions: collapse all,
 * expand all, expand under this element, and print */
static void
assert_menu (Fixture     *f,
	     guint        position,
	     const gchar *expected)
{
	static const gchar *names[] = {
		"links.collapse-all", "links.expand-all", "links.expand-element", "links.print-section"
	};
	GtkWidget *popup = find_widget (f->sidebar, GTK_TYPE_POPOVER_MENU);
	GtkWidget *expander;
	graphene_rect_t bounds;
	gchar enabled[] = "----";
	guint i;

	wait_for_layout (f, position);
	expander = get_expander (f, position);
	g_assert_true (gtk_widget_compute_bounds (gtk_widget_get_parent (expander), f->list_view, &bounds));
	/* In the padding of the row */
	g_signal_emit_by_name (find_click_gesture (f->list_view), "pressed", 1,
			       (gdouble) bounds.origin.x + 1, (gdouble) bounds.origin.y + 1);
	g_assert_true (gtk_widget_get_visible (popup));

	for (i = 0; i < G_N_ELEMENTS (names); i++) {
		GtkWidget *item = gtk_button_new ();

		gtk_widget_set_parent (item, popup);
		gtk_actionable_set_action_name (GTK_ACTIONABLE (item), names[i]);
		if (gtk_widget_is_sensitive (item))
			enabled[i] = 'x';
		gtk_widget_unparent (item);
	}
	g_assert_cmpstr (enabled, ==, expected);
	gtk_popover_popdown (GTK_POPOVER (popup));
}

static void
test_menu (void)
{
	Fixture f;

	if (!fixture_init (&f, 400))
		return;

	/* The last two actions are for the selected row */
	assert_menu (&f, 0, "xxxx");
	assert_menu (&f, 1, "xx--");
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.rows), 1, TRUE);
	assert_menu (&f, 1, "xx-x");
	gtk_tree_list_row_set_expanded (get_row (&f, 0), FALSE);
	assert_menu (&f, 0, "-x--");

	/* An outline without levels. The next one had the actions disabled too */
	load (&f, "test-labels-outline.pdf");
	assert_rows (&f, "Chapter*;");
	assert_menu (&f, 0, "---x");
	load (&f, "test-outline-expand.pdf");
	assert_rows (&f, "-One <&>*;One A;+One B;+Two;Three;");
	assert_menu (&f, 0, "xxxx");

	fixture_clear (&f);
}

static void
test_change_document (void)
{
	Fixture f;
	EvDocument *document;

	if (!fixture_init (&f, 400))
		return;

	document = ev_test_load_document_or_fail ("test-outline-nested.pdf");
	ev_document_model_set_document (f.model, document);
	g_object_unref (document);
	assert_rows (&f, "");
	/* The outline is not ready */
	ev_document_model_set_page (f.model, 1);
	assert_rows (&f, "");
	run_pending ();
	assert_rows (&f, "+Chapter 1;Chapter 2*;");

	fixture_clear (&f);
}

/* The paths of the rows, in any order */
static void
assert_paths (EvMetadata  *metadata,
	      const gchar *key,
	      const gchar *expected)
{
	g_auto (GStrv) paths = g_strsplit (expected, "|", -1);
	gchar *value = NULL;
	guint i;

	g_assert_true (ev_metadata_get_string (metadata, key, &value));
	g_assert_cmpuint (strlen (value), ==, strlen (expected));
	for (i = 0; paths[i] != NULL; i++) {
		g_autofree gchar *token = g_strdup_printf ("|%s|", paths[i]);

		if (*paths[i] != '\0' && strstr (value, token) == NULL)
			g_error ("%s has %s, not %s", key, value, expected);
	}
}

/* The metadata needs gvfs, which the tests do not use. This replaces the
 * function of GIO for the window, so that it keeps the metadata in memory */
GFileAttributeInfoList *
g_file_query_writable_namespaces (GFile         *file,
				  GCancellable  *cancellable,
				  GError       **error)
{
	GFileAttributeInfoList *list = g_file_attribute_info_list_new ();

	g_file_attribute_info_list_add (list, "metadata",
					G_FILE_ATTRIBUTE_TYPE_STRING,
					G_FILE_ATTRIBUTE_INFO_NONE);

	return list;
}

/* The rows that the user expands and collapses are kept in the metadata */
static void
test_metadata (void)
{
	Fixture f = { NULL, };
	EvMetadata *metadata;
	GtkWidget *popup;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *copy_uri = NULL;
	g_autoptr (GFile) source = NULL;
	g_autoptr (GFile) copy = NULL;
	g_autoptr (GFileIOStream) stream = NULL;
	GError *error = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return;
	}

	/* The metadata of a temporary file is not saved */
	uri = ev_test_get_uri ("test-outline-expand.pdf");
	source = g_file_new_for_uri (uri);
	copy = g_file_new_tmp ("evince-test-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	g_file_copy (source, copy, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &error);
	g_assert_no_error (error);
	copy_uri = g_file_get_uri (copy);

	f.window = GTK_WIDGET (ev_window_new ());
	ev_window_open_uri (EV_WINDOW (f.window), copy_uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (f.window));
	f.sidebar = find_widget (f.window, EV_TYPE_SIDEBAR_LINKS);
	fixture_find_list (&f);
	popup = find_widget (f.sidebar, GTK_TYPE_POPOVER_MENU);
	ev_sidebar_set_page (EV_SIDEBAR (find_widget (f.window, EV_TYPE_SIDEBAR)), f.sidebar);
	ev_test_wait_until (gtk_widget_get_mapped (f.list_view) &&
			    g_list_model_get_n_items (f.rows) == 5 &&
			    get_expander (&f, 4) != NULL);
	assert_rows (&f, "-One <&>*;One A;+One B;+Two;Three;");
	metadata = ev_window_get_metadata (EV_WINDOW (f.window));
	g_assert_nonnull (metadata);

	/* "Two" is closed in the document, and "One" is open */
	gtk_tree_list_row_set_expanded (get_row (&f, 3), TRUE);
	assert_paths (metadata, "index-expand", "|1|");
	gtk_tree_list_row_set_expanded (get_row (&f, 2), TRUE);
	assert_paths (metadata, "index-expand", "|0:1|1|");
	assert_paths (metadata, "index-collapse", "");
	gtk_tree_list_row_set_expanded (get_row (&f, 0), FALSE);
	assert_paths (metadata, "index-expand", "|1|");
	assert_paths (metadata, "index-collapse", "|0|");
	gtk_tree_list_row_set_expanded (get_row (&f, 0), TRUE);
	assert_paths (metadata, "index-expand", "|1|");
	assert_paths (metadata, "index-collapse", "");

	gtk_widget_activate_action (popup, "links.collapse-all", NULL);
	assert_rows (&f, "+One <&>*;+Two;Three;");
	assert_paths (metadata, "index-expand", "");
	assert_paths (metadata, "index-collapse", "|0|1:0|");

	gtk_widget_activate_action (popup, "links.expand-all", NULL);
	assert_rows (&f, "-One <&>*;One A;-One B;One B 1;-Two;-Two A;Two A 1;Three;");
	assert_paths (metadata, "index-expand", "|0:1|1|");
	assert_paths (metadata, "index-collapse", "");

	gtk_widget_activate_action (popup, "links.collapse-all", NULL);
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.rows), 0, TRUE);
	gtk_widget_activate_action (popup, "links.expand-element", NULL);
	assert_rows (&f, "-One <&>*;One A;-One B;One B 1;+Two;Three;");
	assert_paths (metadata, "index-expand", "|0:1|");
	assert_paths (metadata, "index-collapse", "|1:0|");

	/* The rows are restored, also with a parent that is not saved */
	ev_metadata_set_string (metadata, "index-expand", "|0:1|7:3|");
	ev_metadata_set_string (metadata, "index-collapse", "|1:0|");
	gtk_widget_activate_action (f.window, "win.reload", NULL);
	ev_test_wait_until (g_list_model_get_n_items (f.rows) == 0);
	ev_test_wait_until (g_list_model_get_n_items (f.rows) == 6);
	assert_rows (&f, "-One <&>*;One A;-One B;One B 1;+Two;Three;");
	gtk_tree_list_row_set_expanded (get_row (&f, 4), TRUE);
	assert_rows (&f, "-One <&>*;One A;-One B;One B 1;-Two;+Two A;Three;");

	gtk_window_destroy (GTK_WINDOW (f.window));
	run_pending ();
	g_file_delete (copy, NULL, &error);
	g_assert_no_error (error);
}

int
main (int   argc,
      char *argv[])
{
	EvApplication *application = NULL;
	GError *error = NULL;
	int result;

	g_test_init (&argc, &argv, NULL);

	/* Do not save the metadata of the documents */
	g_setenv ("GIO_USE_VFS", "local", TRUE);

	if (!ev_init ())
		g_error ("No document backends found");

	/* The windows belong to the application, which needs a display */
	if (ev_test_init_gtk ()) {
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	g_test_add_func ("/shell/sidebar-links/rows", test_rows);
	g_test_add_func ("/shell/sidebar-links/activate", test_activate);
	g_test_add_func ("/shell/sidebar-links/current-page", test_current_page);
	g_test_add_func ("/shell/sidebar-links/current-page-collapse", test_current_page_collapse);
	g_test_add_func ("/shell/sidebar-links/context-menu", test_menu);
	g_test_add_func ("/shell/sidebar-links/change-document", test_change_document);
	g_test_add_func ("/shell/sidebar-links/metadata", test_metadata);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
