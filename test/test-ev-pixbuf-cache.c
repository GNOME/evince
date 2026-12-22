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

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
