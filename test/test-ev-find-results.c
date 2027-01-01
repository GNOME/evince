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

#include <gtk/gtk.h>
#include <string.h>

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

#include "ev-find-sidebar.h"
#include "ev-init.h"
#include "ev-jobs.h"
#include "ev-test-utils.h"

#define FIND_TEXT "cat"
#define AREA_SIZE 10

/* The third result of the fourth page is the second part of the first one,
 * which continues in the next line. The fifth page has no text layout */
static const gchar *page_texts[] = {
	"a cat and a cat",
	"a dog",
	"cat <&>",
	"c\nat and cat",
	"cat"
};
#define NO_LAYOUT_PAGE 4

#define ROW_1A "a cat and a cat|1"
#define ROW_1B "a cat|1"
#define ROW_3  "cat <&>|3"
#define ROW_4A "c at and cat|4"
#define ROW_4B "and cat|4"

typedef struct {
	EvDocument parent;
} TestDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestDocumentClass;

static GType test_document_get_type (void);
static void test_document_text_init (EvDocumentTextInterface *iface);
static void test_document_find_init (EvDocumentFindInterface *iface);

G_DEFINE_TYPE_WITH_CODE (TestDocument, test_document, EV_TYPE_DOCUMENT,
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_TEXT,
						test_document_text_init)
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_FIND,
						test_document_find_init))

static gboolean
test_document_load_stream (EvDocument          *document,
			   GInputStream        *stream,
			   EvDocumentLoadFlags  flags,
			   GCancellable        *cancellable,
			   GError             **error)
{
	return TRUE;
}

static gint
test_document_get_n_pages (EvDocument *document)
{
	return G_N_ELEMENTS (page_texts);
}

static void
test_document_get_page_size (EvDocument *document,
			     EvPage     *page,
			     double     *width,
			     double     *height)
{
	*width = 200;
	*height = 300;
}

static void
test_document_init (TestDocument *self)
{
}

static void
test_document_class_init (TestDocumentClass *klass)
{
	EvDocumentClass *document_class = EV_DOCUMENT_CLASS (klass);

	document_class->load_stream = test_document_load_stream;
	document_class->get_n_pages = test_document_get_n_pages;
	document_class->get_page_size = test_document_get_page_size;
}

static gchar *
test_document_get_text (EvDocumentText *document,
			EvPage         *page)
{
	return g_strdup (page_texts[page->index]);
}

/* All the characters in one row */
static gboolean
test_document_get_text_layout (EvDocumentText  *document,
			       EvPage          *page,
			       EvRectangle    **areas,
			       guint           *n_areas)
{
	guint i;

	if (page->index == NO_LAYOUT_PAGE)
		return FALSE;

	*n_areas = strlen (page_texts[page->index]);
	*areas = g_new (EvRectangle, *n_areas);
	for (i = 0; i < *n_areas; i++) {
		(*areas)[i].x1 = i * AREA_SIZE;
		(*areas)[i].x2 = (i + 1) * AREA_SIZE;
		(*areas)[i].y1 = 0;
		(*areas)[i].y2 = AREA_SIZE;
	}

	return TRUE;
}

static void
test_document_text_init (EvDocumentTextInterface *iface)
{
	iface->get_text = test_document_get_text;
	iface->get_text_layout = test_document_get_text_layout;
}

static GList *
append_match (GList    *matches,
	      guint     start,
	      guint     end,
	      gboolean  next_line)
{
	EvFindRectangle *match = ev_find_rectangle_new ();

	match->x1 = start * AREA_SIZE;
	match->x2 = end * AREA_SIZE;
	match->y1 = 0;
	match->y2 = AREA_SIZE;
	match->next_line = next_line;

	return g_list_append (matches, match);
}

static GList *
test_document_find_text (EvDocumentFind *document,
			 EvPage         *page,
			 const gchar    *text,
			 EvFindOptions   options)
{
	const gchar *page_text = page_texts[page->index];
	GList *matches = NULL;
	guint i;

	for (i = 0; page_text[i] != '\0'; i++) {
		if (g_str_has_prefix (page_text + i, "cat")) {
			matches = append_match (matches, i, i + 3, FALSE);
		} else if (g_str_has_prefix (page_text + i, "c\nat")) {
			matches = append_match (matches, i, i + 1, TRUE);
			matches = append_match (matches, i + 2, i + 4, FALSE);
		}
	}

	return matches;
}

static void
test_document_find_init (EvDocumentFindInterface *iface)
{
	iface->find_text = test_document_find_text;
}

typedef struct {
	EvDocument *document;
	EvJob      *job;
	GtkWidget  *window;
	GtkWidget  *entry;
	GtkWidget  *sidebar;
	GtkWidget  *list_view;
	GListModel *rows;
	GString    *activated;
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

static void
result_activated_cb (EvFindSidebar *sidebar,
		     gint           page,
		     gint           result,
		     Fixture       *f)
{
	g_string_append_printf (f->activated, "%d.%d;", page, result);
}

/* The results activated since the last call */
static void
assert_activated (Fixture     *f,
		  const gchar *expected)
{
	g_assert_cmpstr (f->activated->str, ==, expected);
	g_string_truncate (f->activated, 0);
}

static guint
get_selected (Fixture *f)
{
	return gtk_single_selection_get_selected (GTK_SINGLE_SELECTION (f->rows));
}

static guint
get_n_rows (Fixture *f)
{
	return g_list_model_get_n_items (f->rows);
}

/* The text and the page label of a row, as "text|label" */
static gboolean
row_is (GtkWidget   *row,
	const gchar *expected)
{
	GtkWidget *text = find_widget (row, GTK_TYPE_LABEL);
	g_autofree gchar *str = NULL;

	if (text == NULL || !gtk_widget_get_mapped (row) || gtk_widget_get_height (row) == 0)
		return FALSE;

	str = g_strdup_printf ("%s|%s", gtk_label_get_text (GTK_LABEL (text)),
			       gtk_label_get_text (GTK_LABEL (gtk_widget_get_next_sibling (text))));

	return g_str_equal (str, expected);
}

static GtkWidget *
find_row (Fixture     *f,
	  const gchar *expected)
{
	GtkWidget *row = gtk_widget_get_first_child (f->list_view);

	while (row != NULL && !row_is (row, expected))
		row = gtk_widget_get_next_sibling (row);

	return row;
}

static GtkWidget *
get_row (Fixture     *f,
	 const gchar *expected)
{
	ev_test_wait_until (find_row (f, expected) != NULL);
	g_assert_nonnull (find_row (f, expected));

	return find_row (f, expected);
}

/* The rows, from the top */
static void
assert_rows (Fixture      *f,
	     const gchar **expected)
{
	guint n_rows = g_strv_length ((gchar **) expected);
	gfloat bottom = 0;
	guint i;

	g_assert_cmpuint (get_n_rows (f), ==, n_rows);
	for (i = 0; i < n_rows; i++) {
		GtkWidget *row = get_row (f, expected[i]);
		graphene_point_t point;

		g_assert_true (gtk_widget_compute_point (row, f->list_view,
							 &GRAPHENE_POINT_INIT (0, 0), &point));
		g_assert_cmpfloat (point.y, >=, bottom);
		bottom = point.y + gtk_widget_get_height (row);
	}
}

static void
start_search (Fixture *f,
	      gint     start_page)
{
	g_clear_object (&f->job);
	f->job = ev_job_find_new (f->document, start_page, G_N_ELEMENTS (page_texts),
				  FIND_TEXT, EV_FIND_DEFAULT);
	ev_find_sidebar_start (EV_FIND_SIDEBAR (f->sidebar), EV_JOB_FIND (f->job));
}

/* Searches in the next @n_pages, and adds their results */
static void
search_pages (Fixture *f,
	      guint    n_pages)
{
	while (n_pages-- > 0)
		ev_job_run (f->job);
	ev_find_sidebar_update (EV_FIND_SIDEBAR (f->sidebar));
	while (g_main_context_iteration (NULL, FALSE));
}

static gboolean
fixture_init (Fixture *f)
{
	g_autoptr (GInputStream) stream = g_memory_input_stream_new ();
	GtkWidget *box;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}

	memset (f, 0, sizeof (*f));
	f->document = g_object_new (test_document_get_type (), NULL);
	g_assert_true (ev_document_load_stream (f->document, stream,
						EV_DOCUMENT_LOAD_FLAG_NONE, NULL, NULL));
	f->activated = g_string_new (NULL);
	f->sidebar = ev_find_sidebar_new ();
	g_signal_connect (f->sidebar, "result-activated", G_CALLBACK (result_activated_cb), f);
	gtk_widget_set_vexpand (gtk_widget_get_first_child (f->sidebar), TRUE);
	f->list_view = find_widget (f->sidebar, GTK_TYPE_LIST_VIEW);
	f->rows = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (f->list_view)));

	f->entry = gtk_entry_new ();
	box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append (GTK_BOX (box), f->entry);
	gtk_box_append (GTK_BOX (box), f->sidebar);
	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 300, 400);
	gtk_window_set_child (GTK_WINDOW (f->window), box);
	gtk_window_present (GTK_WINDOW (f->window));

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_string_free (f->activated, TRUE);
	g_clear_object (&f->job);
	g_object_unref (f->document);
}

static void
test_results (void)
{
	Fixture f;
	EvFindSidebar *sidebar;

	if (!fixture_init (&f))
		return;
	sidebar = EV_FIND_SIDEBAR (f.sidebar);

	/* The results are in the order of the pages, and the first one is the one
	 * of the page where the search started */
	start_search (&f, 2);
	search_pages (&f, G_N_ELEMENTS (page_texts));
	g_assert_true (ev_job_is_finished (f.job));
	assert_rows (&f, (const gchar *[]) { ROW_1A, ROW_1B, ROW_3, ROW_4A, ROW_4B, NULL });
	g_assert_cmpuint (get_selected (&f), ==, 2);

	/* The view goes to the next result by itself */
	ev_find_sidebar_next (sidebar);
	ev_find_sidebar_next (sidebar);
	g_assert_cmpuint (get_selected (&f), ==, 4);
	ev_find_sidebar_next (sidebar);
	g_assert_cmpuint (get_selected (&f), ==, 0);
	ev_find_sidebar_previous (sidebar);
	g_assert_cmpuint (get_selected (&f), ==, 4);
	ev_find_sidebar_previous (sidebar);
	g_assert_cmpuint (get_selected (&f), ==, 3);

	/* There are no results in the second page */
	ev_find_sidebar_restart (sidebar, 1);
	g_assert_cmpuint (get_selected (&f), ==, 2);
	assert_activated (&f, "");

	/* The number of a result counts the second part of the previous one, which
	 * has no row */
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.rows), 4, TRUE);
	assert_activated (&f, "3.2;");
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.rows), 1, TRUE);
	assert_activated (&f, "0.1;");

	ev_find_sidebar_clear (sidebar);
	g_assert_cmpuint (get_n_rows (&f), ==, 0);
	ev_find_sidebar_next (sidebar);
	ev_find_sidebar_previous (sidebar);
	ev_find_sidebar_restart (sidebar, 0);
	g_assert_cmpuint (get_selected (&f), ==, GTK_INVALID_LIST_POSITION);
	assert_activated (&f, "");

	fixture_clear (&f);
}

/* The results can be used while the search continues */
static void
test_partial_results (void)
{
	Fixture f;
	EvFindSidebar *sidebar;

	if (!fixture_init (&f))
		return;
	sidebar = EV_FIND_SIDEBAR (f.sidebar);

	start_search (&f, 2);
	search_pages (&f, 1);
	assert_rows (&f, (const gchar *[]) { ROW_3, NULL });
	g_assert_cmpuint (get_selected (&f), ==, GTK_INVALID_LIST_POSITION);
	ev_find_sidebar_next (sidebar);
	g_assert_cmpuint (get_selected (&f), ==, GTK_INVALID_LIST_POSITION);

	search_pages (&f, 1);
	gtk_selection_model_select_item (GTK_SELECTION_MODEL (f.rows), 2, TRUE);
	assert_activated (&f, "3.2;");

	/* The results of the first page go before the selected one, which is the
	 * same. The next ones are relative to it */
	search_pages (&f, 2);
	assert_rows (&f, (const gchar *[]) { ROW_1A, ROW_1B, ROW_3, ROW_4A, ROW_4B, NULL });
	g_assert_cmpuint (get_selected (&f), ==, 4);
	ev_find_sidebar_previous (sidebar);
	g_assert_cmpuint (get_selected (&f), ==, 3);

	search_pages (&f, 1);
	g_assert_true (ev_job_is_finished (f.job));
	g_assert_cmpuint (get_selected (&f), ==, 2);
	assert_activated (&f, "");

	/* A new search removes the results of the previous one */
	start_search (&f, 0);
	g_assert_cmpuint (get_n_rows (&f), ==, 0);
	search_pages (&f, 1);
	assert_rows (&f, (const gchar *[]) { ROW_1A, ROW_1B, NULL });
	assert_activated (&f, "");

	fixture_clear (&f);
}

/* The list does not take the focus of the search entry, but the keyboard
 * continues from the current result */
static void
test_focus (void)
{
	Fixture f;
	GtkWidget *row;

	if (!fixture_init (&f))
		return;

	gtk_widget_grab_focus (f.entry);
	start_search (&f, 0);
	search_pages (&f, G_N_ELEMENTS (page_texts));
	get_row (&f, ROW_4B);
	ev_find_sidebar_next (EV_FIND_SIDEBAR (f.sidebar));
	ev_find_sidebar_next (EV_FIND_SIDEBAR (f.sidebar));
	g_assert_true (gtk_widget_is_ancestor (gtk_window_get_focus (GTK_WINDOW (f.window)), f.entry));

	gtk_widget_grab_focus (f.list_view);
	row = get_row (&f, ROW_3);
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (f.window)) == row);
	g_assert_cmpuint (get_selected (&f), ==, 2);

	/* Now the focus is in the list, and follows the current result */
	ev_find_sidebar_next (EV_FIND_SIDEBAR (f.sidebar));
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (f.window)) == get_row (&f, ROW_4A));
	assert_activated (&f, "");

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
xtest_click (GtkWidget *widget)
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
	XTestFakeButtonEvent (xdisplay, GDK_BUTTON_PRIMARY, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, GDK_BUTTON_PRIMARY, False, CurrentTime);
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

#endif

/* With the mouse and the keyboard */
static void
test_input (void)
{
#ifdef EV_TEST_HAVE_XTEST
	Fixture f;

	if (!fixture_init (&f))
		return;

	if (!xtest_available ()) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		fixture_clear (&f);
		return;
	}

	start_search (&f, 0);
	search_pages (&f, G_N_ELEMENTS (page_texts));

	xtest_click (get_row (&f, ROW_4A));
	ev_test_wait_until (f.activated->len > 0);
	g_assert_cmpuint (get_selected (&f), ==, 3);
	assert_activated (&f, "3.0;");

	xtest_key (XK_Up);
	ev_test_wait_until (f.activated->len > 0);
	g_assert_cmpuint (get_selected (&f), ==, 2);
	assert_activated (&f, "2.0;");

	/* A click on the current result goes to it again, as the document may be
	 * in another place */
	xtest_click (get_row (&f, ROW_3));
	ev_test_wait_until (f.activated->len > 0);
	assert_activated (&f, "2.0;");

	/* Not out of the rows */
	xtest_click (f.list_view);
	xtest_key (XK_End);
	ev_test_wait_until (f.activated->len > 0);
	assert_activated (&f, "3.2;");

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

	g_test_add_func ("/shell/find-results/results", test_results);
	g_test_add_func ("/shell/find-results/partial-results", test_partial_results);
	g_test_add_func ("/shell/find-results/focus", test_focus);
	g_test_add_func ("/shell/find-results/input", test_input);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
