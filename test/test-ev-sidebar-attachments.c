/*
 * Copyright (C) 2027 Germán Poo-Caamaño <gpoo@gnome.org>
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

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-sidebar-attachments.h"
#include "ev-sidebar-page.h"
#include "ev-test-utils.h"

/* A document with the attachments in @files, one per line: the name and, after
 * a "|", the description */
typedef struct {
	EvDocument parent;

	const gchar *files;
} TestDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestDocumentClass;

static void test_document_attachments_init (EvDocumentAttachmentsInterface *iface);
static GType test_document_get_type (void);

G_DEFINE_TYPE_WITH_CODE (TestDocument, test_document, EV_TYPE_DOCUMENT,
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_ATTACHMENTS,
						test_document_attachments_init))

static void
test_document_init (TestDocument *self)
{
}

static void
test_document_class_init (TestDocumentClass *klass)
{
}

static gboolean
test_document_has_attachments (EvDocumentAttachments *document)
{
	return ((TestDocument *) document)->files != NULL;
}

/* The data is the name */
static GList *
test_document_get_attachments (EvDocumentAttachments *document)
{
	g_auto (GStrv) files = g_strsplit (((TestDocument *) document)->files, "\n", -1);
	GList *attachments = NULL;
	guint i;

	for (i = 0; files[i] != NULL; i++) {
		g_auto (GStrv) fields = g_strsplit (files[i], "|", 2);

		attachments = g_list_append (attachments,
					     ev_attachment_new (fields[0], fields[1], NULL, NULL,
								strlen (fields[0]),
								g_strdup (fields[0])));
	}

	return attachments;
}

static void
test_document_attachments_init (EvDocumentAttachmentsInterface *iface)
{
	iface->has_attachments = test_document_has_attachments;
	iface->get_attachments = test_document_get_attachments;
}

typedef struct {
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkWidget       *grid;
	GtkWidget       *target;
	GListModel      *items;
	gchar           *popup;
	gchar           *dropped;
} Fixture;

static gchar *test_tmp_dir = NULL;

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

/* The names, with "*" for the selected ones */
static gchar *
get_items (Fixture *f)
{
	GString *items = g_string_new (NULL);
	guint i;

	for (i = 0; i < g_list_model_get_n_items (f->items); i++) {
		g_autoptr (EvAttachment) attachment = g_list_model_get_item (f->items, i);

		g_string_append (items, ev_attachment_get_name (attachment));
		if (gtk_selection_model_is_selected (GTK_SELECTION_MODEL (f->items), i))
			g_string_append_c (items, '*');
		g_string_append_c (items, ';');
	}

	return g_string_free (items, FALSE);
}

static gboolean
has_items (Fixture     *f,
	   const gchar *expected)
{
	g_autofree gchar *items = get_items (f);

	return g_str_equal (items, expected);
}

static void
wait_for_items (Fixture     *f,
		const gchar *expected)
{
	g_autofree gchar *items = NULL;

	ev_test_wait_until (has_items (f, expected));
	items = get_items (f);
	g_assert_cmpstr (items, ==, expected);
}

/* The cell with a label that shows @name */
static GtkWidget *
find_cell (Fixture     *f,
	   const gchar *name)
{
	GtkWidget *cell;

	for (cell = gtk_widget_get_first_child (f->grid);
	     cell != NULL;
	     cell = gtk_widget_get_next_sibling (cell)) {
		GtkWidget *label = find_widget (cell, GTK_TYPE_LABEL);

		if (label != NULL && gtk_widget_get_mapped (cell) &&
		    gtk_widget_get_height (cell) > 0 &&
		    g_strcmp0 (gtk_label_get_text (GTK_LABEL (label)), name) == 0)
			return cell;
	}

	return NULL;
}

static GtkWidget *
get_cell (Fixture     *f,
	  const gchar *name)
{
	ev_test_wait_until (find_cell (f, name) != NULL);
	g_assert_nonnull (find_cell (f, name));

	return find_cell (f, name);
}

/* The path of a file called @name that the sidebar saved in the temporary
 * directory */
static gchar *
find_file (const gchar *directory,
	   const gchar *name)
{
	g_autoptr (GDir) dir = g_dir_open (directory, 0, NULL);
	const gchar *entry;

	while (dir != NULL && (entry = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *path = g_build_filename (directory, entry, NULL);
		gchar *found;

		if (g_str_equal (entry, name))
			return g_steal_pointer (&path);
		if (g_file_test (path, G_FILE_TEST_IS_DIR) &&
		    (found = find_file (path, name)) != NULL)
			return found;
	}

	return NULL;
}

static gboolean
is_opened (const gchar *name)
{
	g_autofree gchar *path = find_file (test_tmp_dir, name);

	return path != NULL;
}

static void
remove_files (const gchar *directory)
{
	g_autoptr (GDir) dir = g_dir_open (directory, 0, NULL);
	const gchar *entry;

	while (dir != NULL && (entry = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *path = g_build_filename (directory, entry, NULL);

		remove_files (path);
	}
	g_remove (directory);
}

static void
popup_cb (EvSidebarAttachments *sidebar,
	  gdouble               x,
	  gdouble               y,
	  GList                *attachments,
	  Fixture              *f)
{
	GString *names = g_string_new (NULL);
	GList *l;

	for (l = attachments; l != NULL; l = l->next)
		g_string_append_printf (names, "%s;", ev_attachment_get_name (l->data));
	g_list_free_full (attachments, g_object_unref);
	g_free (f->popup);
	f->popup = g_string_free (names, FALSE);
}

static gboolean
drop_cb (GtkDropTarget *target,
	 const GValue  *value,
	 gdouble        x,
	 gdouble        y,
	 Fixture       *f)
{
	g_file_get_contents (g_file_peek_path (g_value_get_object (value)),
			     &f->dropped, NULL, NULL);

	return TRUE;
}

static void
set_document (Fixture     *f,
	      const gchar *files)
{
	g_autoptr (EvDocument) document = g_object_new (test_document_get_type (), NULL);

	((TestDocument *) document)->files = files;
	ev_document_model_set_document (f->model, document);
}

static gboolean
fixture_init (Fixture     *f,
	      const gchar *files)
{
	GtkWidget *box;
	GtkDropTarget *target;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}

	memset (f, 0, sizeof (*f));
	f->model = ev_document_model_new ();
	f->sidebar = g_object_new (EV_TYPE_SIDEBAR_ATTACHMENTS, "document-model", f->model, NULL);
	g_signal_connect (f->sidebar, "popup", G_CALLBACK (popup_cb), f);
	f->grid = find_widget (f->sidebar, GTK_TYPE_GRID_VIEW);
	f->items = G_LIST_MODEL (gtk_grid_view_get_model (GTK_GRID_VIEW (f->grid)));
	gtk_widget_set_vexpand (f->sidebar, TRUE);

	f->target = gtk_label_new ("Drop here");
	target = gtk_drop_target_new (G_TYPE_FILE, GDK_ACTION_COPY);
	g_signal_connect (target, "drop", G_CALLBACK (drop_cb), f);
	gtk_widget_add_controller (f->target, GTK_EVENT_CONTROLLER (target));

	box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append (GTK_BOX (box), f->sidebar);
	gtk_box_append (GTK_BOX (box), f->target);
	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 300, 400);
	gtk_window_set_child (GTK_WINDOW (f->window), box);
	set_document (f, files);
	gtk_window_present (GTK_WINDOW (f->window));

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_object_unref (f->model);
	g_free (f->popup);
	g_free (f->dropped);
}

static void
assert_tooltip (Fixture     *f,
		const gchar *name,
		const gchar *expected)
{
	GtkWidget *child = gtk_widget_get_first_child (get_cell (f, name));

	g_assert_cmpstr (gtk_widget_get_tooltip_text (child), ==, expected);
}

static void
test_items (void)
{
	Fixture f;
	GtkWidget *image;
	g_autoptr (GIcon) icon = NULL;

	if (!fixture_init (&f, "a.txt|First <&>\nR&D <b>.pdf\nc.txt|"))
		return;

	wait_for_items (&f, "a.txt;R&D <b>.pdf;c.txt;");
	assert_tooltip (&f, "a.txt", "First <&>");
	assert_tooltip (&f, "R&D <b>.pdf", NULL);
	assert_tooltip (&f, "c.txt", NULL);
	image = find_widget (get_cell (&f, "R&D <b>.pdf"), GTK_TYPE_IMAGE);
	icon = g_content_type_get_symbolic_icon ("application/pdf");
	g_assert_true (g_icon_equal (gtk_image_get_gicon (GTK_IMAGE (image)), icon));

	/* The attachments of the previous document go away, also when they were
	 * still loading */
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.items), 0, TRUE);
	set_document (&f, "b.txt");
	set_document (&f, "d.txt\ne.txt");
	wait_for_items (&f, "d.txt;e.txt;");
	get_cell (&f, "d.txt");
	g_assert_null (find_cell (&f, "a.txt"));

	fixture_clear (&f);
}

/* A long name does not make the sidebar wider, and is shown whole */
static void
test_long_name (void)
{
	Fixture f;
	const gchar *name = "a-very-long-name-without-any-space-that-does-not-fit-in-the-sidebar.txt";
	GtkWidget *label;

	if (!fixture_init (&f, name))
		return;

	label = find_widget (get_cell (&f, name), GTK_TYPE_LABEL);
	g_assert_cmpint (gtk_widget_get_width (f.window), ==, 300);
	g_assert_cmpint (gtk_widget_get_width (label), <=, 300);
	g_assert_cmpint (pango_layout_get_line_count (gtk_label_get_layout (GTK_LABEL (label))), >, 1);
	g_assert_false (pango_layout_is_ellipsized (gtk_label_get_layout (GTK_LABEL (label))));

	fixture_clear (&f);
}

static void
test_open (void)
{
	Fixture f;

	if (!fixture_init (&f, "a.txt\nopen.txt"))
		return;

	gtk_widget_activate_action (get_cell (&f, "open.txt"), "list.activate-item", "u", 1);
	g_assert_true (is_opened ("open.txt"));
	wait_for_items (&f, "a.txt;open.txt*;");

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

static void
xtest_move (GtkWidget *widget,
	    gint       x,
	    gint       y)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));
	GtkNative *native = gtk_widget_get_native (widget);
	graphene_point_t point;
	gdouble sx, sy;

	g_assert_true (gtk_widget_compute_point (widget, GTK_WIDGET (native),
						 &GRAPHENE_POINT_INIT (x, y), &point));
	gtk_native_get_surface_transform (native, &sx, &sy);
	XWarpPointer (xdisplay, None,
		      gdk_x11_surface_get_xid (gtk_native_get_surface (native)),
		      0, 0, 0, 0, point.x + sx, point.y + sy);
	XSync (xdisplay, False);
}

static void
xtest_button (guint    button,
	      gboolean press)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gdk_display_get_default ());

	XTestFakeButtonEvent (xdisplay, button, press, CurrentTime);
	XSync (xdisplay, False);
}

/* In the middle of @widget */
static void
xtest_click (GtkWidget *widget,
	     guint      button)
{
	xtest_move (widget, gtk_widget_get_width (widget) / 2, gtk_widget_get_height (widget) / 2);
	xtest_button (button, TRUE);
	xtest_button (button, FALSE);
}

static void
xtest_key (KeySym key)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gdk_display_get_default ());

	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), False, CurrentTime);
	XSync (xdisplay, False);
}

static void
wait_for_popup (Fixture     *f,
		const gchar *expected)
{
	ev_test_wait_until (f->popup != NULL);
	g_assert_cmpstr (f->popup, ==, expected);
	g_clear_pointer (&f->popup, g_free);
}

/* Leaves the button pressed. GTK reads the position of the pointer between the
 * events */
static void
xtest_drag (GtkWidget *from,
	    gint       from_x,
	    gint       from_y,
	    GtkWidget *to)
{
	gint i;

	xtest_move (from, from_x, from_y);
	xtest_button (GDK_BUTTON_PRIMARY, TRUE);
	for (i = 1; i <= 10; i++) {
		graphene_point_t point;
		gint64 end = g_get_monotonic_time () + 20000;

		g_assert_true (gtk_widget_compute_point (to, from,
							 &GRAPHENE_POINT_INIT (gtk_widget_get_width (to) / 2,
									       gtk_widget_get_height (to) / 2),
							 &point));
		xtest_move (from,
			    from_x + (point.x - from_x) * i / 10,
			    from_y + (point.y - from_y) * i / 10);
		while (g_get_monotonic_time () < end)
			g_main_context_iteration (NULL, FALSE);
	}
}
#endif

/* With the mouse and the keyboard */
static void
test_input (void)
{
#ifdef EV_TEST_HAVE_XTEST
	Fixture f;
	Display *xdisplay;
	KeyCode control;

	if (!fixture_init (&f, "a.txt\nb.txt\nc.txt"))
		return;

	if (!xtest_available ()) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		fixture_clear (&f);
		return;
	}
	xdisplay = gdk_x11_display_get_xdisplay (gdk_display_get_default ());
	control = XKeysymToKeycode (xdisplay, XK_Control_L);

	/* The context menu is for the attachment under the pointer, or for the
	 * selected ones if it is one of them */
	xtest_click (get_cell (&f, "b.txt"), GDK_BUTTON_SECONDARY);
	wait_for_popup (&f, "b.txt;");
	wait_for_items (&f, "a.txt;b.txt*;c.txt;");
	xtest_click (get_cell (&f, "a.txt"), GDK_BUTTON_PRIMARY);
	wait_for_items (&f, "a.txt*;b.txt;c.txt;");
	XTestFakeKeyEvent (xdisplay, control, True, CurrentTime);
	xtest_click (get_cell (&f, "c.txt"), GDK_BUTTON_PRIMARY);
	XTestFakeKeyEvent (xdisplay, control, False, CurrentTime);
	wait_for_items (&f, "a.txt*;b.txt;c.txt*;");
	xtest_click (get_cell (&f, "a.txt"), GDK_BUTTON_SECONDARY);
	wait_for_popup (&f, "a.txt;c.txt;");
	wait_for_items (&f, "a.txt*;b.txt;c.txt*;");
	xtest_click (get_cell (&f, "b.txt"), GDK_BUTTON_SECONDARY);
	wait_for_popup (&f, "b.txt;");
	wait_for_items (&f, "a.txt;b.txt*;c.txt;");

	/* There is no menu without an attachment */
	xtest_click (f.grid, GDK_BUTTON_SECONDARY);
	xtest_key (XK_Home);
	wait_for_items (&f, "a.txt*;b.txt;c.txt;");
	g_assert_null (f.popup);

	/* Enter and a double click open the attachment */
	g_assert_false (is_opened ("a.txt"));
	xtest_key (XK_Return);
	ev_test_wait_until (is_opened ("a.txt"));
	g_assert_true (is_opened ("a.txt"));
	g_assert_false (is_opened ("b.txt"));
	xtest_click (get_cell (&f, "b.txt"), GDK_BUTTON_PRIMARY);
	xtest_button (GDK_BUTTON_PRIMARY, TRUE);
	xtest_button (GDK_BUTTON_PRIMARY, FALSE);
	ev_test_wait_until (is_opened ("b.txt"));
	g_assert_true (is_opened ("b.txt"));
	wait_for_items (&f, "a.txt;b.txt*;c.txt;");

	fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

/* An attachment can be dragged out of the sidebar, as a file. From an empty
 * place, a drag selects attachments */
static void
test_drag (void)
{
#ifdef EV_TEST_HAVE_XTEST
	Fixture f;
	GtkWidget *cell;
	gint width, height;

	if (!fixture_init (&f, "a.txt\nb.txt\nc.txt"))
		return;

	if (!xtest_available ()) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		fixture_clear (&f);
		return;
	}

	cell = get_cell (&f, "b.txt");
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.items), 0, TRUE);
	xtest_drag (cell, gtk_widget_get_width (cell) / 2, gtk_widget_get_height (cell) / 2, f.target);
	xtest_button (GDK_BUTTON_PRIMARY, FALSE);
	ev_test_wait_until (f.dropped != NULL);
	g_assert_cmpstr (f.dropped, ==, "b.txt");
	wait_for_items (&f, "a.txt*;b.txt;c.txt;");

	g_clear_pointer (&f.dropped, g_free);
	width = gtk_widget_get_width (f.grid);
	height = gtk_widget_get_height (f.grid);
	xtest_drag (f.grid, width - 2, height - 2, cell);
	xtest_button (GDK_BUTTON_PRIMARY, FALSE);
	wait_for_items (&f, "a.txt;b.txt*;c.txt*;");

	/* The secondary button, over the rubberband, only stops it */
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.items), 0, TRUE);
	xtest_drag (f.grid, width - 2, height - 2, cell);
	xtest_button (GDK_BUTTON_SECONDARY, TRUE);
	xtest_button (GDK_BUTTON_SECONDARY, FALSE);
	xtest_button (GDK_BUTTON_PRIMARY, FALSE);
	xtest_key (XK_End);
	wait_for_items (&f, "a.txt;b.txt;c.txt*;");
	g_assert_null (f.dropped);
	g_assert_null (f.popup);

	fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

int
main (int   argc,
      char *argv[])
{
	g_autofree gchar *config = NULL;
	g_autofree gchar *data = NULL;
	g_autofree gchar *data_dirs = NULL;
	const gchar *old_dirs;
	int result;

	g_test_init (&argc, &argv, NULL);

	/* A private temporary directory, and a test viewer as the default
	 * application for text/plain, before GLib caches any of them */
	test_tmp_dir = g_test_build_filename (G_TEST_BUILT, "sidebar-attachments-XXXXXX", NULL);
	g_assert_nonnull (g_mkdtemp (test_tmp_dir));
	g_setenv ("TMPDIR", test_tmp_dir, TRUE);
	config = g_test_build_filename (G_TEST_DIST, "data", "attachment", "config", NULL);
	data = g_test_build_filename (G_TEST_DIST, "data", "attachment", "data", NULL);
	old_dirs = g_getenv ("XDG_DATA_DIRS");
	data_dirs = g_strdup_printf ("%s:%s", data,
				     old_dirs != NULL ? old_dirs : "/usr/local/share:/usr/share");
	g_setenv ("XDG_CONFIG_HOME", config, TRUE);
	g_setenv ("XDG_DATA_DIRS", data_dirs, TRUE);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/sidebar-attachments/items", test_items);
	g_test_add_func ("/shell/sidebar-attachments/long-name", test_long_name);
	g_test_add_func ("/shell/sidebar-attachments/open", test_open);
	g_test_add_func ("/shell/sidebar-attachments/input", test_input);
	g_test_add_func ("/shell/sidebar-attachments/drag", test_drag);

	result = g_test_run ();

	ev_shutdown ();
	remove_files (test_tmp_dir);
	g_free (test_tmp_dir);

	return result;
}
