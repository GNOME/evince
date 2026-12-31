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

#include <gtk/gtk.h>
#ifdef GDK_WINDOWING_X11
#include <gdk/x11/gdkx.h>
#endif

#include "ev-test-utils.h"
#include "ev-job-scheduler.h"
#include "ev-pixbuf-cache.h"
#include "ev-view.h"

#define CACHE_SIZE (100 * 1024 * 1024)
#define TIMEOUT_SECONDS 5

static gboolean
wait_for_texture (EvPixbufCache *cache,
		  gint           page)
{
	gint64 end = g_get_monotonic_time () + TIMEOUT_SECONDS * G_USEC_PER_SEC;

	while (g_get_monotonic_time () < end) {
		while (g_main_context_iteration (NULL, FALSE));

		if (ev_pixbuf_cache_get_texture (cache, page) != NULL)
			return TRUE;

		g_usleep (1000);
	}

	return FALSE;
}

/* The first page is preloaded when the second one is visible */
static void
test_preload_first_page (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvPixbufCache *cache;
	GtkWidget *view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);

	model = ev_document_model_new_with_document (document);
	view = GTK_WIDGET (ev_view_new ());
	g_object_ref_sink (view);
	cache = ev_pixbuf_cache_new (view, model, CACHE_SIZE);

	ev_pixbuf_cache_set_page_range (cache, 1, 1, NULL);
	g_assert_true (wait_for_texture (cache, 1));
	g_assert_true (wait_for_texture (cache, 0));

	g_object_unref (cache);
	g_object_unref (view);
	g_object_unref (model);
	g_object_unref (document);
}

/* The size of a page of shapes.pdf at scale 1, in bytes */
#define SHAPES_PAGE_SIZE (300 * 200 * 4)

static void
job_finished_cb (EvJob    *job,
		 gboolean *finished)
{
	*finished = TRUE;
}

/* Waits until the jobs queued so far finish: jobs run one at a time, and
 * preloading a page has a low priority */
static void
wait_for_queued_jobs (EvDocument *document)
{
	EvJob   *job = ev_job_render_texture_new (document, 0, 0, 1., 10, 10);
	gboolean finished = FALSE;

	g_signal_connect (job, "finished", G_CALLBACK (job_finished_cb), &finished);
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_LOW);
	while (!finished)
		g_main_context_iteration (NULL, TRUE);
	g_object_unref (job);
}

/* On HiDPI the pages are rendered at the scale of the window, and
 * preloading counted them at the logical size: a cache for two pages at
 * the logical size preloaded the first page when the second one was
 * visible, although it holds less than one at device pixels */
static void
test_preload_device_scale (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvPixbufCache *cache;
	GtkWidget *window, *view;
	gdouble scale;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	model = ev_document_model_new_with_document (document);
	view = GTK_WIDGET (ev_view_new ());
	window = gtk_window_new ();
	gtk_window_set_child (GTK_WINDOW (window), view);
	gtk_window_present (GTK_WINDOW (window));
	while (g_main_context_iteration (NULL, FALSE));

	scale = gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (window)));
	if (scale <= 1.) {
		g_test_skip ("The surface is not scaled");
		gtk_window_destroy (GTK_WINDOW (window));
		g_object_unref (model);
		g_object_unref (document);
		return;
	}

	ev_document_model_set_scale (model, 1.);
	cache = ev_pixbuf_cache_new (view, model, 2 * SHAPES_PAGE_SIZE);

	ev_pixbuf_cache_set_page_range (cache, 1, 1, NULL);
	g_assert_true (wait_for_texture (cache, 1));
	wait_for_queued_jobs (document);
	g_assert_null (ev_pixbuf_cache_get_texture (cache, 0));

	g_object_unref (cache);
	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (model);
	g_object_unref (document);
}

/* The PDF backend caches the text layout on the page: a new page for each
 * update of a selection made it slow in complex pages (#2198) */
static EvPage *(*real_get_page) (EvDocument *document, gint index);
static guint n_pages_got;
static guint n_pages_alive;

static void
page_gone (gpointer data,
	   GObject *page)
{
	n_pages_alive--;
}

static EvPage *
counting_get_page (EvDocument *document,
		   gint        index)
{
	EvPage *page = real_get_page (document, index);

	n_pages_got++;
	n_pages_alive++;
	g_object_weak_ref (G_OBJECT (page), page_gone, NULL);

	return page;
}

static void
select_to (EvPixbufCache *cache,
	   gint           page,
	   gdouble        x2)
{
	EvViewSelection selection = {
		page, { 0., 0., x2, 200. }, NULL, EV_SELECTION_STYLE_GLYPH
	};
	GList list = { &selection, NULL, NULL };

	ev_pixbuf_cache_set_selection_list (cache, &list);
	ev_pixbuf_cache_get_selection_region (cache, page, 1.);
	g_assert_nonnull (ev_pixbuf_cache_get_selection_texture (cache, page, 1.));
}

static void
test_selection_page (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvDocumentClass *klass;
	EvPixbufCache *cache;
	GtkWidget *view;
	EvViewSelection selection = {
		1, { 0., 0., 140., 200. }, NULL, EV_SELECTION_STYLE_GLYPH
	};
	GList list = { &selection, NULL, NULL };
	gint i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return;
	}

	document = ev_test_load_document_or_fail ("4-page.pdf");
	model = ev_document_model_new_with_document (document);
	ev_document_model_set_scale (model, 1.);
	view = GTK_WIDGET (ev_view_new ());
	g_object_ref_sink (view);
	cache = ev_pixbuf_cache_new (view, model, CACHE_SIZE);
	ev_pixbuf_cache_set_page_range (cache, 1, 1, NULL);
	g_assert_true (wait_for_texture (cache, 1));
	wait_for_queued_jobs (document);

	klass = EV_DOCUMENT_GET_CLASS (document);
	real_get_page = klass->get_page;
	klass->get_page = counting_get_page;

	for (i = 0; i < 10; i++)
		select_to (cache, 1, 50. + 10 * i);
	g_assert_cmpuint (n_pages_got, ==, 1);
	g_assert_cmpuint (n_pages_alive, ==, 1);

	/* Kept when the page moves in the cache */
	ev_pixbuf_cache_set_page_range (cache, 2, 2, &list);
	wait_for_queued_jobs (document);
	n_pages_got = 0;
	select_to (cache, 1, 70.);
	g_assert_cmpuint (n_pages_got, ==, 0);

	/* Released with the selection */
	ev_pixbuf_cache_set_selection_list (cache, NULL);
	g_assert_cmpuint (n_pages_alive, ==, 0);

	/* Released when the page is reloaded */
	select_to (cache, 2, 70.);
	g_assert_cmpuint (n_pages_alive, ==, 1);
	ev_pixbuf_cache_reload_page (cache, NULL, 2, 0, 1.);
	wait_for_queued_jobs (document);
	g_assert_cmpuint (n_pages_alive, ==, 0);

	/* And with the cache */
	select_to (cache, 2, 80.);
	g_object_unref (cache);
	g_assert_cmpuint (n_pages_alive, ==, 0);

	klass->get_page = real_get_page;
	g_object_unref (view);
	g_object_unref (model);
	g_object_unref (document);
}

typedef struct {
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	EvPixbufCache   *cache;
} SelectionFixture;

/* The page of the documents where the tests select, and the selection */
#define SELECTION_PAGE 1
static EvViewSelection page_selection = {
	SELECTION_PAGE, { 0., 0., 140., 200. }, NULL, EV_SELECTION_STYLE_GLYPH
};
static GList page_selection_list = { &page_selection, NULL, NULL };

static gboolean
set_device_scale (gint scale)
{
#ifdef GDK_WINDOWING_X11
	GdkDisplay *display = gdk_display_get_default ();

	if (GDK_IS_X11_DISPLAY (display)) {
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		gdk_x11_display_set_surface_scale (display, scale);
G_GNUC_END_IGNORE_DEPRECATIONS
		return TRUE;
	}
#endif
	return FALSE;
}

/* The cache of a view in a window, with nothing rendered yet */
static gboolean
selection_fixture_init (SelectionFixture *f,
			const gchar      *filename,
			gint              device_scale)
{
	GtkWidget *view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return FALSE;
	}

	if (!set_device_scale (device_scale) && device_scale != 1) {
		g_test_skip ("Cannot change the device scale");
		return FALSE;
	}

	view = GTK_WIDGET (ev_view_new ());
	f->document = ev_test_load_document_or_fail (filename);
	f->model = ev_document_model_new_with_document (f->document);
	ev_document_model_set_scale (f->model, 1.);
	f->window = gtk_window_new ();
	gtk_window_set_child (GTK_WINDOW (f->window), view);
	gtk_window_present (GTK_WINDOW (f->window));
	while (g_main_context_iteration (NULL, FALSE));
	f->cache = ev_pixbuf_cache_new (view, f->model, CACHE_SIZE);

	return TRUE;
}

static void
selection_fixture_clear (SelectionFixture *f)
{
	g_object_unref (f->cache);
	gtk_window_destroy (GTK_WINDOW (f->window));
	/* Until GDK knows that the window is gone, changing the device scale
	 * resizes it, which is an error */
	gdk_display_sync (gdk_display_get_default ());
	while (g_main_context_iteration (NULL, FALSE));
	g_object_unref (f->model);
	g_object_unref (f->document);
}

/* Renders the page, and its selection if there is any */
static void
render_page (SelectionFixture *f,
	     GList            *selection_list)
{
	ev_pixbuf_cache_set_page_range (f->cache, SELECTION_PAGE, SELECTION_PAGE,
					selection_list);
	wait_for_queued_jobs (f->document);
}

static GdkTexture *
get_selection_texture (SelectionFixture *f)
{
	return ev_pixbuf_cache_get_selection_texture (f->cache, SELECTION_PAGE, 1.);
}

/* On HiDPI a selection that did not change was rendered on every draw */
static void
test_selection_device_scale (void)
{
	SelectionFixture f;
	EvDocumentClass *klass;
	GdkTexture *texture;
	gint width;

	if (!selection_fixture_init (&f, "4-page.pdf", 2))
		return;

	render_page (&f, &page_selection_list);

	/* Rendered with the page, and not again to draw it */
	klass = EV_DOCUMENT_GET_CLASS (f.document);
	real_get_page = klass->get_page;
	klass->get_page = counting_get_page;
	n_pages_got = 0;
	texture = get_selection_texture (&f);
	klass->get_page = real_get_page;
	g_assert_cmpuint (n_pages_got, ==, 0);
	g_assert_nonnull (texture);
	g_object_ref (texture);
	g_assert_true (get_selection_texture (&f) == texture);

	/* Rendered on its own */
	select_to (f.cache, SELECTION_PAGE, 70.);
	g_assert_true (get_selection_texture (&f) != texture);
	g_set_object (&texture, get_selection_texture (&f));
	g_assert_true (get_selection_texture (&f) == texture);
	width = gdk_texture_get_width (texture);
	g_object_unref (texture);

	/* Rendered again when the device scale changes */
	set_device_scale (1);
	render_page (&f, &page_selection_list);
	texture = get_selection_texture (&f);
	g_assert_nonnull (texture);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, width / 2);

	selection_fixture_clear (&f);
}

/* The selection disappeared when its page was reloaded, e.g. after changing
 * a form field */
static void
test_selection_reload (gconstpointer data)
{
	SelectionFixture f;
	GdkTexture *texture;

	if (!selection_fixture_init (&f, "4-page.pdf", GPOINTER_TO_INT (data)))
		return;

	render_page (&f, &page_selection_list);
	texture = get_selection_texture (&f);
	g_assert_nonnull (texture);
	g_object_ref (texture);

	ev_pixbuf_cache_reload_page (f.cache, NULL, SELECTION_PAGE, 0, 1.);
	wait_for_queued_jobs (f.document);
	g_assert_nonnull (get_selection_texture (&f));
	/* The content under the selection may be another */
	g_assert_true (get_selection_texture (&f) != texture);

	g_object_unref (texture);
	selection_fixture_clear (&f);
}

/* A selection made while its page was being rendered disappeared */
static void
test_selection_made_while_rendering (void)
{
	SelectionFixture f;

	if (!selection_fixture_init (&f, "4-page.pdf", 1))
		return;

	ev_pixbuf_cache_set_page_range (f.cache, SELECTION_PAGE, SELECTION_PAGE, NULL);
	ev_pixbuf_cache_set_selection_list (f.cache, &page_selection_list);
	wait_for_queued_jobs (f.document);
	g_assert_nonnull (get_selection_texture (&f));

	selection_fixture_clear (&f);
}

/* A selection cleared while its page was being rendered came back */
static void
test_selection_cleared_while_rendering (void)
{
	SelectionFixture f;

	if (!selection_fixture_init (&f, "4-page.pdf", 1))
		return;

	ev_pixbuf_cache_set_page_range (f.cache, SELECTION_PAGE, SELECTION_PAGE,
					&page_selection_list);
	ev_pixbuf_cache_set_selection_list (f.cache, NULL);
	wait_for_queued_jobs (f.document);
	g_assert_null (get_selection_texture (&f));

	selection_fixture_clear (&f);
}

/* The DjVu backend does not render selections, only tells their region:
 * selecting raised criticals */
static void
test_selection_not_rendered (void)
{
	SelectionFixture f;

	if (!EV_TEST_HAVE_DJVU) {
		g_test_skip ("The DjVu backend is not built");
		return;
	}

	if (!selection_fixture_init (&f, "shapes.djvu", 1))
		return;

	render_page (&f, NULL);
	ev_pixbuf_cache_set_selection_list (f.cache, &page_selection_list);
	g_assert_null (get_selection_texture (&f));
	g_assert_nonnull (ev_pixbuf_cache_get_selection_region (f.cache, SELECTION_PAGE, 1.));

	/* Selected when the page is rendered */
	ev_pixbuf_cache_reload_page (f.cache, NULL, SELECTION_PAGE, 0, 1.);
	wait_for_queued_jobs (f.document);
	g_assert_null (get_selection_texture (&f));
	g_assert_nonnull (ev_pixbuf_cache_get_selection_region (f.cache, SELECTION_PAGE, 1.));

	selection_fixture_clear (&f);
}

int
main (int argc,
      char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libview/pixbuf-cache/preload-first-page", test_preload_first_page);
	g_test_add_func ("/libview/pixbuf-cache/preload-device-scale", test_preload_device_scale);
	g_test_add_func ("/libview/pixbuf-cache/selection-page", test_selection_page);
	g_test_add_func ("/libview/pixbuf-cache/selection-device-scale", test_selection_device_scale);
	g_test_add_data_func ("/libview/pixbuf-cache/selection-reload/1", GINT_TO_POINTER (1), test_selection_reload);
	g_test_add_data_func ("/libview/pixbuf-cache/selection-reload/2", GINT_TO_POINTER (2), test_selection_reload);
	g_test_add_func ("/libview/pixbuf-cache/selection-made-while-rendering", test_selection_made_while_rendering);
	g_test_add_func ("/libview/pixbuf-cache/selection-cleared-while-rendering", test_selection_cleared_while_rendering);
	g_test_add_func ("/libview/pixbuf-cache/selection-not-rendered", test_selection_not_rendered);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
