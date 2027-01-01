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

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

#include "ev-bookmarks.h"
#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-metadata.h"
#include "ev-sidebar-bookmarks.h"
#include "ev-test-utils.h"

typedef struct {
	EvDocumentModel *model;
	EvMetadata      *metadata;
	EvBookmarks     *bookmarks;
	GtkWidget       *window;
	GtkWidget       *stack;
	GtkWidget       *sidebar;
	GtkWidget       *list_view;
	GtkWidget       *popup;
	GtkWidget       *other;
	GtkWidget       *del_button;
	GListModel      *rows;
	GString         *activated;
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

static GtkWidget *
find_button (GtkWidget   *widget,
	     const gchar *icon_name)
{
	GtkWidget *child, *found = NULL;

	if (GTK_IS_BUTTON (widget) &&
	    g_strcmp0 (gtk_button_get_icon_name (GTK_BUTTON (widget)), icon_name) == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_button (child, icon_name);

	return found;
}

/* The titles, with "*" for the selected one */
static void
assert_rows (Fixture     *f,
	     const gchar *expected)
{
	g_autoptr (GString) rows = g_string_new (NULL);
	guint i;

	for (i = 0; i < g_list_model_get_n_items (f->rows); i++) {
		g_autoptr (GObject) item = g_list_model_get_item (f->rows, i);
		g_autofree gchar *title = NULL;

		g_object_get (item, "title", &title, NULL);
		g_string_append (rows, title);
		if (gtk_selection_model_is_selected (GTK_SELECTION_MODEL (f->rows), i))
			g_string_append_c (rows, '*');
		g_string_append_c (rows, ';');
	}
	g_assert_cmpstr (rows->str, ==, expected);
}

static void
assert_page (Fixture *f,
	     gint     page)
{
	g_assert_cmpint (ev_document_model_get_page (f->model), ==, page);
}

/* The row with a label that shows @title */
static GtkWidget *
find_row (Fixture     *f,
	  const gchar *title)
{
	GtkWidget *row;

	for (row = gtk_widget_get_first_child (f->list_view);
	     row != NULL;
	     row = gtk_widget_get_next_sibling (row)) {
		GtkWidget *label = find_widget (row, GTK_TYPE_LABEL);

		if (label != NULL && gtk_widget_get_mapped (row) &&
		    gtk_widget_get_height (row) > 0 &&
		    g_strcmp0 (gtk_label_get_text (GTK_LABEL (label)), title) == 0)
			return row;
	}

	return NULL;
}

static GtkWidget *
get_row (Fixture     *f,
	 const gchar *title)
{
	ev_test_wait_until (find_row (f, title) != NULL);
	g_assert_nonnull (find_row (f, title));

	return find_row (f, title);
}

static void
wait_for_focus (Fixture   *f,
		GtkWidget *widget)
{
	ev_test_wait_until (gtk_window_get_focus (GTK_WINDOW (f->window)) == widget);
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (f->window)) == widget);
}

static gboolean
is_renaming (GtkWidget *row)
{
	return gtk_widget_get_child_visible (find_widget (row, GTK_TYPE_TEXT));
}

static void
bookmark_activated_cb (EvSidebarBookmarks *sidebar,
		       gint                old_page,
		       gint                page,
		       Fixture            *f)
{
	g_string_append_printf (f->activated, "%d>%d;", old_page, page);
}

static void
add_bookmark (Fixture     *f,
	      guint        page,
	      const gchar *title)
{
	EvBookmark bookmark = { page, g_strdup (title) };

	ev_bookmarks_add (f->bookmarks, &bookmark);
}

static void
delete_bookmark (Fixture *f,
		 guint    page)
{
	EvBookmark bookmark = { page, NULL };

	ev_bookmarks_delete (f->bookmarks, &bookmark);
}

/* As saved in the metadata */
static void
assert_title (Fixture     *f,
	      guint        page,
	      const gchar *expected)
{
	GList *items = ev_bookmarks_get_bookmarks (f->bookmarks);
	GList *l = items;

	while (l != NULL && ((EvBookmark *) l->data)->page != page)
		l = l->next;
	g_assert_nonnull (l);
	g_assert_cmpstr (((EvBookmark *) l->data)->title, ==, expected);
	g_list_free (items);
}

static gboolean
fixture_init (Fixture *f)
{
	g_autoptr (EvDocument) document = NULL;
	g_autoptr (GFile) file = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}

	document = ev_test_load_document_or_fail ("4-page.pdf");
	f->model = ev_document_model_new ();
	ev_document_model_set_document (f->model, document);
	/* The metadata of a temporary file is not saved */
	file = g_file_new_build_filename (g_get_tmp_dir (), "4-page.pdf", NULL);
	f->metadata = ev_metadata_new (file);
	f->bookmarks = ev_bookmarks_new (f->metadata);
	/* Not in the order of the pages */
	add_bookmark (f, 1, "Page 2");
	add_bookmark (f, 0, "Page 1");

	f->sidebar = g_object_new (EV_TYPE_SIDEBAR_BOOKMARKS, "document-model", f->model, NULL);
	ev_sidebar_bookmarks_set_bookmarks (EV_SIDEBAR_BOOKMARKS (f->sidebar), f->bookmarks);
	f->activated = g_string_new (NULL);
	g_signal_connect (f->sidebar, "bookmark-activated", G_CALLBACK (bookmark_activated_cb), f);
	f->list_view = find_widget (f->sidebar, GTK_TYPE_LIST_VIEW);
	f->popup = find_widget (f->sidebar, GTK_TYPE_POPOVER_MENU);
	f->del_button = find_button (f->sidebar, "list-remove-symbolic");
	f->rows = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (f->list_view)));

	f->other = gtk_button_new ();
	f->stack = gtk_stack_new ();
	gtk_stack_add_child (GTK_STACK (f->stack), f->sidebar);
	gtk_stack_add_child (GTK_STACK (f->stack), f->other);
	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 300, 400);
	gtk_window_set_child (GTK_WINDOW (f->window), f->stack);
	ev_document_model_set_page (f->model, 3);
	gtk_window_present (GTK_WINDOW (f->window));
	get_row (f, "Page 2");

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_string_free (f->activated, TRUE);
	g_object_unref (f->bookmarks);
	g_object_unref (f->metadata);
	g_object_unref (f->model);
}

static void
select_row (Fixture *f,
	    guint    position)
{
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f->rows), position, TRUE);
}

static void
test_select (void)
{
	Fixture f;

	if (!fixture_init (&f))
		return;

	assert_rows (&f, "Page 1;Page 2;");
	g_assert_false (gtk_widget_get_sensitive (f.del_button));

	select_row (&f, 1);
	assert_page (&f, 1);
	g_assert_cmpstr (f.activated->str, ==, "3>1;");
	assert_rows (&f, "Page 1;Page 2*;");
	g_assert_true (gtk_widget_get_sensitive (f.del_button));

	/* The changes in other rows keep the selection, and the page */
	add_bookmark (&f, 2, "Page 3");
	delete_bookmark (&f, 0);
	assert_rows (&f, "Page 2*;Page 3;");
	add_bookmark (&f, 0, "Page 1");
	assert_rows (&f, "Page 1;Page 2*;Page 3;");

	/* Another page is not in the bookmark */
	ev_document_model_set_page (f.model, 3);
	assert_rows (&f, "Page 1;Page 2;Page 3;");
	g_assert_false (gtk_widget_get_sensitive (f.del_button));

	select_row (&f, 2);
	g_signal_emit_by_name (f.del_button, "clicked");
	assert_rows (&f, "Page 1;Page 2;");
	g_assert_false (gtk_widget_get_sensitive (f.del_button));
	assert_page (&f, 2);
	g_assert_cmpstr (f.activated->str, ==, "3>1;3>2;");

	delete_bookmark (&f, 0);
	delete_bookmark (&f, 1);
	assert_rows (&f, "");
	assert_page (&f, 2);

	fixture_clear (&f);
}

static void
rename_row (Fixture     *f,
	    GtkWidget   *row,
	    const gchar *text)
{
	GtkWidget *entry = find_widget (row, GTK_TYPE_TEXT);

	g_assert_true (gtk_widget_grab_focus (row));
	gtk_widget_activate_action (row, "list.activate-item", "u",
				    gtk_single_selection_get_selected (GTK_SINGLE_SELECTION (f->rows)));
	g_assert_true (is_renaming (row));
	wait_for_focus (f, entry);
	/* GTK does not notice that an entry loses the focus until it knows the
	 * input methods of the Wayland compositor, and uses it once freed */
	gdk_display_sync (gtk_widget_get_display (entry));
	gtk_editable_set_text (GTK_EDITABLE (entry), text);
	g_signal_emit_by_name (entry, "activate");
	g_assert_false (is_renaming (row));
	wait_for_focus (f, row);
}

/* Issue #1411: the view went to the page of the first bookmark when the
 * list got the focus back, after renaming another one */
static void
test_rename (void)
{
	Fixture f;
	GtkWidget *row, *entry;

	if (!fixture_init (&f))
		return;

	gtk_widget_grab_focus (f.list_view);
	assert_page (&f, 3);

	select_row (&f, 1);
	assert_page (&f, 1);
	row = get_row (&f, "Page 2");
	rename_row (&f, row, "Renamed");
	assert_rows (&f, "Page 1;Renamed*;");
	assert_title (&f, 1, "Renamed");
	/* Nothing to change */
	rename_row (&f, row, "Renamed");
	rename_row (&f, row, "");
	assert_title (&f, 1, "Renamed");
	g_assert_true (find_row (&f, "Renamed") == row);
	assert_page (&f, 1);

	/* The title is saved as markup */
	rename_row (&f, row, "<b>R&D</b>");
	assert_rows (&f, "Page 1;<b>R&D</b>*;");
	assert_title (&f, 1, "&lt;b&gt;R&amp;D&lt;/b&gt;");
	g_assert_true (find_row (&f, "<b>R&D</b>") == row);

	/* The entry has the current title, and losing the focus cancels it */
	entry = find_widget (row, GTK_TYPE_TEXT);
	gtk_widget_activate_action (row, "list.activate-item", "u", 1);
	g_assert_true (is_renaming (row));
	g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (entry)), ==, "<b>R&D</b>");
	gtk_editable_set_text (GTK_EDITABLE (entry), "Cancelled");
	gtk_widget_grab_focus (f.del_button);
	g_assert_false (is_renaming (row));
	assert_title (&f, 1, "&lt;b&gt;R&amp;D&lt;/b&gt;");

	gtk_stack_set_visible_child (GTK_STACK (f.stack), f.other);
	gtk_widget_grab_focus (f.other);
	wait_for_focus (&f, f.other);
	ev_document_model_set_page (f.model, 3);
	gtk_stack_set_visible_child (GTK_STACK (f.stack), f.sidebar);
	gtk_widget_grab_focus (f.list_view);
	assert_page (&f, 3);

	/* Renaming a row that is not selected does not change the page */
	gtk_widget_activate_action (row, "list.activate-item", "u", 1);
	g_assert_true (is_renaming (row));
	assert_page (&f, 3);

	/* The bookmark is removed while it is renamed */
	delete_bookmark (&f, 1);
	assert_rows (&f, "Page 1;");
	gtk_widget_grab_focus (f.list_view);
	assert_page (&f, 3);
	g_assert_cmpstr (f.activated->str, ==, "3>1;");

	fixture_clear (&f);
}

/* The default titles have the label of the page, which is not escaped */
static void
test_titles (void)
{
	Fixture f;

	if (!fixture_init (&f))
		return;

	add_bookmark (&f, 2, "Page A&B");
	add_bookmark (&f, 3, "R&amp;D");
	assert_rows (&f, "Page 1;Page 2;Page A&B;R&D;");
	get_row (&f, "Page A&B");
	get_row (&f, "R&D");

	fixture_clear (&f);
}

static void
test_change_bookmarks (void)
{
	Fixture f;
	EvBookmarks *bookmarks;

	if (!fixture_init (&f))
		return;

	select_row (&f, 1);
	bookmarks = ev_bookmarks_new (f.metadata);
	g_object_unref (f.bookmarks);
	f.bookmarks = bookmarks;
	add_bookmark (&f, 1, "Other");
	ev_sidebar_bookmarks_set_bookmarks (EV_SIDEBAR_BOOKMARKS (f.sidebar), bookmarks);
	assert_page (&f, 1);
	g_assert_cmpuint (g_list_model_get_n_items (f.rows), ==, 2);
	g_assert_null (gtk_single_selection_get_selected_item (GTK_SINGLE_SELECTION (f.rows)));
	g_assert_false (gtk_widget_get_sensitive (f.del_button));

	fixture_clear (&f);
}

#ifdef EV_TEST_HAVE_XTEST
/* GTK 4 cannot create input events: send real ones through the XTEST
 * extension of the X server */
static gboolean
xtest_available (void)
{
	GdkDisplay *display = gdk_display_get_default ();
	int event_base, error_base, major, minor;

	return GDK_IS_X11_DISPLAY (display) &&
		XTestQueryExtension (gdk_x11_display_get_xdisplay (display),
				     &event_base, &error_base, &major, &minor);
}

/* In the middle of @widget */
static void
xtest_click (GtkWidget *widget,
	     guint      button)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));
	GtkNative *native = gtk_widget_get_native (widget);
	graphene_point_t point;
	gdouble sx, sy;

	g_assert_true (gtk_widget_compute_point (widget, GTK_WIDGET (native),
						 &GRAPHENE_POINT_INIT (gtk_widget_get_width (widget) / 2,
								       gtk_widget_get_height (widget) / 2),
						 &point));
	gtk_native_get_surface_transform (native, &sx, &sy);
	XWarpPointer (xdisplay, None,
		      gdk_x11_surface_get_xid (gtk_native_get_surface (native)),
		      0, 0, 0, 0, point.x + sx, point.y + sy);
	XTestFakeButtonEvent (xdisplay, button, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, button, False, CurrentTime);
	XSync (xdisplay, False);
}

static void
xtest_key (KeySym key)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gdk_display_get_default ());

	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), False, CurrentTime);
	XSync (xdisplay, False);
}

static GtkWidget *
find_menu_item (GtkWidget   *widget,
		const gchar *text)
{
	GtkWidget *child, *found = NULL;

	if (GTK_IS_LABEL (widget) &&
	    g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_menu_item (child, text);

	return found;
}

static void
click_menu_item (Fixture     *f,
		 GtkWidget   *row,
		 const gchar *text)
{
	GtkWidget *item = find_menu_item (f->popup, text);

	g_assert_nonnull (item);
	xtest_click (row, GDK_BUTTON_SECONDARY);
	ev_test_wait_until (gtk_widget_get_mapped (item) && gtk_widget_get_height (item) > 0);
	g_assert_true (gtk_widget_get_mapped (item));
	xtest_click (item, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (!gtk_widget_get_visible (f->popup));
	g_assert_false (gtk_widget_get_visible (f->popup));
}
#endif

/* With the mouse and the keyboard */
static void
test_input (void)
{
#ifdef EV_TEST_HAVE_XTEST
	Fixture f;
	GtkWidget *row, *entry;

	if (!fixture_init (&f))
		return;

	if (!xtest_available ()) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		fixture_clear (&f);
		return;
	}

	/* The first click goes to the bookmark, the second one renames it */
	row = get_row (&f, "Page 2");
	entry = find_widget (row, GTK_TYPE_TEXT);
	xtest_click (row, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (ev_document_model_get_page (f.model) == 1);
	assert_rows (&f, "Page 1;Page 2*;");
	g_assert_false (is_renaming (row));
	xtest_click (row, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (is_renaming (row));
	g_assert_true (is_renaming (row));
	/* A click in the entry does not stop it */
	ev_test_wait_until (gtk_widget_get_height (entry) > 0);
	xtest_click (row, GDK_BUTTON_PRIMARY);
	xtest_key (XK_End);
	xtest_key (XK_x);
	ev_test_wait_until (g_str_equal (gtk_editable_get_text (GTK_EDITABLE (entry)), "Page 2x"));
	g_assert_true (is_renaming (row));
	xtest_key (XK_Return);
	ev_test_wait_until (!is_renaming (row));
	assert_rows (&f, "Page 1;Page 2x*;");
	wait_for_focus (&f, row);

	/* The arrows go to the other bookmarks, and Enter renames them */
	xtest_key (XK_Up);
	ev_test_wait_until (ev_document_model_get_page (f.model) == 0);
	assert_rows (&f, "Page 1*;Page 2x;");
	xtest_key (XK_Return);
	row = get_row (&f, "Page 1");
	ev_test_wait_until (is_renaming (row));
	xtest_key (XK_y);
	xtest_key (XK_Return);
	ev_test_wait_until (!is_renaming (row));
	assert_rows (&f, "y*;Page 2x;");

	/* The context menu selects the row, but does not go to its page */
	row = get_row (&f, "Page 2x");
	click_menu_item (&f, row, "Rename Bookmark");
	ev_test_wait_until (is_renaming (row));
	wait_for_focus (&f, entry);
	xtest_key (XK_z);
	xtest_key (XK_Return);
	ev_test_wait_until (!is_renaming (row));
	assert_rows (&f, "y;z*;");
	assert_page (&f, 0);

	click_menu_item (&f, row, "Open Bookmark");
	ev_test_wait_until (ev_document_model_get_page (f.model) == 1);
	assert_page (&f, 1);

	click_menu_item (&f, get_row (&f, "y"), "Delete Bookmark");
	ev_test_wait_until (g_list_model_get_n_items (f.rows) == 1);
	assert_rows (&f, "z;");
	assert_page (&f, 1);

	fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

int
main (int   argc,
      char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/sidebar-bookmarks/select", test_select);
	g_test_add_func ("/shell/sidebar-bookmarks/rename", test_rename);
	g_test_add_func ("/shell/sidebar-bookmarks/titles", test_titles);
	g_test_add_func ("/shell/sidebar-bookmarks/change-bookmarks", test_change_bookmarks);
	g_test_add_func ("/shell/sidebar-bookmarks/input", test_input);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
