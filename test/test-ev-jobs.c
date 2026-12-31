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

#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include <evince-view.h>

#include "ev-test-utils.h"

#define RED   0xff0000
#define BLUE  0x0000ff

#define N_THREAD_JOBS 20000

/* Jobs normally run in a thread and emit "finished" from an idle
 * callback; in the main loop mode they emit it synchronously, which
 * keeps these tests deterministic.  */

static void
count_cb (EvJob *job,
	  gint  *count)
{
	(*count)++;
}

static gint
run_job (EvJob *job)
{
	gint finished = 0;
	gint runs = 0;

	ev_job_set_run_mode (job, EV_JOB_RUN_MAIN_LOOP);
	g_assert_cmpint (ev_job_get_run_mode (job), ==, EV_JOB_RUN_MAIN_LOOP);
	g_signal_connect (job, "finished", G_CALLBACK (count_cb), &finished);

	while (ev_job_run (job))
		g_assert_cmpint (++runs, <, 100);

	g_signal_handlers_disconnect_by_func (job, count_cb, &finished);

	return finished;
}

static void
run_job_and_succeed (EvJob *job)
{
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_true (ev_job_is_finished (job));
	g_assert_false (ev_job_is_failed (job));
	g_assert_no_error (job->error);
}

static EvDocument *
load_document (const gchar *filename)
{
	return ev_test_load_document_or_fail (filename);
}

static void
test_job_state (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	EvJob *job = ev_job_render_texture_new (document, 0, 0, 1.0, -1, -1);
	gint finished = 0;
	gint cancelled = 0;

	g_signal_connect (job, "finished", G_CALLBACK (count_cb), &finished);
	g_signal_connect (job, "cancelled", G_CALLBACK (count_cb), &cancelled);
	ev_job_set_run_mode (job, EV_JOB_RUN_MAIN_LOOP);

	g_assert_false (ev_job_is_finished (job));
	g_assert_false (ev_job_is_failed (job));

	ev_job_failed (job, G_IO_ERROR, G_IO_ERROR_FAILED, "Failed %d", 42);
	g_assert_true (ev_job_is_finished (job));
	g_assert_true (ev_job_is_failed (job));
	g_assert_error (job->error, G_IO_ERROR, G_IO_ERROR_FAILED);
	g_assert_cmpstr (job->error->message, ==, "Failed 42");
	g_assert_cmpint (finished, ==, 1);

	/* A finished job ignores later results */
	ev_job_succeeded (job);
	ev_job_failed (job, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Again");
	g_assert_true (ev_job_is_failed (job));
	g_assert_cmpint (finished, ==, 1);
	g_assert_error (job->error, G_IO_ERROR, G_IO_ERROR_FAILED);

	/* Cancelling a finished job does not emit "cancelled" */
	ev_job_cancel (job);
	g_assert_cmpint (cancelled, ==, 0);
	g_assert_true (g_cancellable_is_cancelled (job->cancellable));
	g_object_unref (job);

	job = ev_job_render_texture_new (document, 0, 0, 1.0, -1, -1);
	g_signal_connect (job, "cancelled", G_CALLBACK (count_cb), &cancelled);
	g_signal_connect (job, "finished", G_CALLBACK (count_cb), &finished);
	ev_job_cancel (job);
	ev_job_cancel (job);
	g_assert_cmpint (cancelled, ==, 1);

	/* A cancelled job does not finish */
	ev_job_set_run_mode (job, EV_JOB_RUN_MAIN_LOOP);
	ev_job_run (job);
	g_assert_cmpint (finished, ==, 1);
	g_assert_false (ev_job_is_finished (job));
	g_object_unref (job);

	g_object_unref (document);
}

/* A job that does nothing */
typedef struct {
	EvJob parent;
} TestThreadJob;

typedef struct {
	EvJobClass parent_class;
} TestThreadJobClass;

static GType test_thread_job_get_type (void);
G_DEFINE_TYPE (TestThreadJob, test_thread_job, EV_TYPE_JOB)

static gboolean
test_thread_job_run (EvJob *job)
{
	ev_job_succeeded (job);

	return FALSE;
}

static void
test_thread_job_init (TestThreadJob *job)
{
}

static void
test_thread_job_class_init (TestThreadJobClass *klass)
{
	EV_JOB_CLASS (klass)->run = test_thread_job_run;
}

static gpointer
run_jobs_thread (GAsyncQueue *queue)
{
	EvJob *job;

	while (EV_IS_JOB (job = g_async_queue_pop (queue))) {
		ev_job_run (job);
		g_object_unref (job);
	}
	g_object_unref (job);

	return NULL;
}

/* Runs jobs in another thread, and cancels each one when it finishes, or
 * after it emits "finished" */
static void
cancel_thread_jobs (gboolean  wait_for_signal,
		    gint     *finished,
		    gint     *cancelled)
{
	GAsyncQueue *queue = g_async_queue_new ();
	GThread     *thread = g_thread_new ("jobs", (GThreadFunc) run_jobs_thread, queue);
	GPtrArray   *jobs = g_ptr_array_new_with_free_func (g_object_unref);

	*finished = *cancelled = 0;

	for (gint i = 0; i < N_THREAD_JOBS; i++) {
		EvJob *job = g_object_new (test_thread_job_get_type (), NULL);

		g_signal_connect (job, "finished", G_CALLBACK (count_cb), finished);
		g_signal_connect (job, "cancelled", G_CALLBACK (count_cb), cancelled);
		g_ptr_array_add (jobs, job);
		g_async_queue_push (queue, g_object_ref (job));

		if (wait_for_signal) {
			while (*finished <= i)
				g_main_context_iteration (NULL, FALSE);
		} else {
			while (!ev_job_is_finished (job))
				g_thread_yield ();
			ev_job_cancel (job);
		}
	}

	/* Anything but a job ends the thread */
	g_async_queue_push (queue, g_object_new (G_TYPE_OBJECT, NULL));
	g_thread_join (thread);

	for (guint i = 0; i < jobs->len; i++)
		ev_job_cancel (g_ptr_array_index (jobs, i));
	while (g_main_context_iteration (NULL, FALSE))
		;

	g_ptr_array_unref (jobs);
	g_async_queue_unref (queue);
}

/* A job emits either "finished" or "cancelled", also when the main loop
 * runs while the thread is still finishing it */
static void
test_job_cancel_finished (void)
{
	gint finished, cancelled;

	cancel_thread_jobs (TRUE, &finished, &cancelled);
	g_assert_cmpint (finished, ==, N_THREAD_JOBS);
	g_assert_cmpint (cancelled, ==, 0);
}

static void
test_job_cancel_finishing (void)
{
	gint finished, cancelled;

	cancel_thread_jobs (FALSE, &finished, &cancelled);
	g_assert_cmpint (finished, ==, 0);
	g_assert_cmpint (cancelled, ==, N_THREAD_JOBS);
}

/* GdkTexture downloads in the layout of CAIRO_FORMAT_ARGB32 */
static cairo_surface_t *
texture_to_surface (GdkTexture *texture)
{
	cairo_surface_t *surface;

	surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
					      gdk_texture_get_width (texture),
					      gdk_texture_get_height (texture));
	gdk_texture_download (texture,
			      cairo_image_surface_get_data (surface),
			      cairo_image_surface_get_stride (surface));
	cairo_surface_mark_dirty (surface);

	return surface;
}

static void
test_job_render (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	EvJobRenderTexture *job;
	EvRectangle points = { 21, 145, 75, 145 };
	GdkRGBA text = { 1, 1, 1, 1 };
	GdkRGBA base = { 0, 0, 1, 1 };
	cairo_surface_t *surface;

	job = EV_JOB_RENDER_TEXTURE (ev_job_render_texture_new (document, 0, 0, 1.0, -1, -1));
	run_job_and_succeed (EV_JOB (job));
	g_assert_nonnull (job->texture);
	g_assert_cmpint (gdk_texture_get_width (job->texture), ==, 200);
	g_assert_cmpint (gdk_texture_get_height (job->texture), ==, 300);
	surface = texture_to_surface (job->texture);
	ev_test_assert_pixel (surface, 50, 50, RED);
	cairo_surface_destroy (surface);
	g_assert_null (job->selection);
	g_object_unref (job);

	/* With a target size and the selection */
	job = EV_JOB_RENDER_TEXTURE (ev_job_render_texture_new (document, 0, 90, 1.0, 150, 100));
	ev_job_render_texture_set_selection_info (job, &points, EV_SELECTION_STYLE_GLYPH, &text, &base);
	g_assert_true (job->include_selection);
	run_job_and_succeed (EV_JOB (job));
	g_assert_cmpint (gdk_texture_get_width (job->texture), ==, 150);
	g_assert_cmpint (gdk_texture_get_height (job->texture), ==, 100);
	g_assert_nonnull (job->selection);
	g_assert_nonnull (job->selection_region);
	g_assert_false (cairo_region_is_empty (job->selection_region));
	g_object_unref (job);

	g_object_unref (document);
}

static void
test_job_page_data (void)
{
	EvDocument *document = load_document ("test-more.pdf");
	EvJobPageData *job;

	job = EV_JOB_PAGE_DATA (ev_job_page_data_new (document, 0, EV_PAGE_DATA_INCLUDE_ALL));
	run_job_and_succeed (EV_JOB (job));

	g_assert_nonnull (job->text);
	g_assert_nonnull (strstr (job->text, "Fonts and forms"));
	g_assert_cmpuint (job->text_layout_length, ==, g_utf8_strlen (job->text, -1));
	g_assert_nonnull (job->text_layout);
	g_assert_nonnull (job->text_mapping);
	g_assert_nonnull (job->text_attrs);
	g_assert_cmpuint (job->text_log_attrs_length, ==, g_utf8_strlen (job->text, -1));
	g_assert_true (job->text_log_attrs[0].is_word_start);
	g_assert_cmpuint (ev_mapping_list_length (job->link_mapping), ==, 9);
	g_assert_cmpuint (ev_mapping_list_length (job->form_field_mapping), ==, 6);
	g_assert_cmpuint (ev_mapping_list_length (job->image_mapping), ==, 1);
	g_assert_null (job->annot_mapping);
	g_object_unref (job);

	/* Only what is asked for */
	job = EV_JOB_PAGE_DATA (ev_job_page_data_new (document, 1, EV_PAGE_DATA_INCLUDE_TEXT));
	run_job_and_succeed (EV_JOB (job));
	g_assert_nonnull (strstr (job->text, "Second page"));
	g_assert_null (job->text_layout);
	g_assert_null (job->link_mapping);
	g_assert_null (job->text_log_attrs);
	g_object_unref (job);

	g_object_unref (document);
}

/* The results that nobody took are freed with the job, as when the job
 * is cancelled before the page cache gets them */
static void
test_job_page_data_free (void)
{
	EvDocument *document = load_document ("test-more.pdf");
	EvJob *job;
	gpointer link;

	job = ev_job_page_data_new (document, 0, EV_PAGE_DATA_INCLUDE_ALL);
	run_job_and_succeed (job);

	link = ev_mapping_list_nth (EV_JOB_PAGE_DATA (job)->link_mapping, 0)->data;
	g_object_add_weak_pointer (link, &link);

	g_object_unref (job);
	g_assert_null (link);

	g_object_unref (document);
}

static void
test_job_thumbnail (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	EvJobThumbnailTexture *job;
	GdkTexture *texture;

	job = EV_JOB_THUMBNAIL_TEXTURE (ev_job_thumbnail_texture_new (document, 0, 0, 0.5));
	run_job_and_succeed (EV_JOB (job));
	texture = ev_job_thumbnail_texture_get_texture (job);
	g_assert_nonnull (texture);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, 100);
	g_assert_cmpint (gdk_texture_get_height (texture), ==, 150);
	g_object_unref (job);

	job = EV_JOB_THUMBNAIL_TEXTURE (ev_job_thumbnail_texture_new_with_target_size (document, 0, 90, 60, 40));
	run_job_and_succeed (EV_JOB (job));
	texture = ev_job_thumbnail_texture_get_texture (job);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, 60);
	g_assert_cmpint (gdk_texture_get_height (texture), ==, 40);
	g_object_unref (job);

	g_object_unref (document);
}

static void
test_job_links (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	EvJob *job = ev_job_links_new (document);
	GListModel *model;
	EvOutlineItem *item;

	run_job_and_succeed (job);
	model = ev_job_links_get_model (EV_JOB_LINKS (job));
	g_assert_nonnull (model);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 2);

	/* The page labels are filled in */
	item = g_list_model_get_item (model, 1);
	g_assert_cmpstr (ev_outline_item_get_page_label (item), ==, "Body");
	g_object_unref (item);

	g_object_unref (job);
	g_object_unref (document);
}

static void
test_job_attachments_annots (void)
{
	EvDocument *document = load_document ("test-features.pdf");
	EvJob *job;
	GList *annots;

	job = ev_job_attachments_new (document);
	run_job_and_succeed (job);
	g_assert_cmpuint (g_list_length (EV_JOB_ATTACHMENTS (job)->attachments), ==, 1);
	g_assert_cmpstr (ev_attachment_get_name (EV_JOB_ATTACHMENTS (job)->attachments->data), ==,
			 "hello.txt");
	g_object_unref (job);

	job = ev_job_annots_new (document);
	if (!ev_test_document_is_sandboxed (document))
		g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
				       "Unimplemented annotation: POPPLER_ANNOT_SQUARE*");
	run_job_and_succeed (job);
	g_test_assert_expected_messages ();
	annots = EV_JOB_ANNOTS (job)->annots;
	g_assert_cmpuint (g_list_length (annots), ==, 1);
	g_assert_cmpuint (ev_mapping_list_length (annots->data), ==, 1);
	g_object_unref (job);

	g_object_unref (document);
}

static void
test_job_fonts (void)
{
	EvDocument *document = load_document ("test-more.pdf");
	EvJob *job = ev_job_fonts_new (document);
	GListModel *fonts;

	run_job_and_succeed (job);

	/* The job scans all the pages */
	fonts = ev_document_fonts_get_fonts (EV_DOCUMENT_FONTS (document));
	g_assert_nonnull (fonts);
	g_assert_cmpuint (g_list_model_get_n_items (fonts), >, 0);

	g_object_unref (fonts);
	g_object_unref (job);
	g_object_unref (document);
}

static void
find_updated_cb (EvJobFind *job,
		 gint       page,
		 GString   *pages)
{
	g_string_append_printf (pages, "%d;", page);
}

static void
test_job_find (void)
{
	EvDocument *document = load_document ("4-page.pdf");
	EvJobFind *job;
	GString *pages = g_string_new (NULL);
	gint i;

	/* Starting from the third page, the search wraps around */
	job = EV_JOB_FIND (ev_job_find_new (document, 2, 4, "3", EV_FIND_DEFAULT));
	g_assert_cmpint (ev_job_find_get_options (job), ==, EV_FIND_DEFAULT);
	g_signal_connect (job, "updated", G_CALLBACK (find_updated_cb), pages);
	run_job_and_succeed (EV_JOB (job));
	g_assert_cmpstr (pages->str, ==, "2;3;0;1;");
	g_assert_true (ev_job_find_has_results (job));
	for (i = 0; i < 4; i++)
		g_assert_cmpint (ev_job_find_get_n_main_results (job, i), ==, i == 2 ? 1 : 0);
	g_assert_nonnull (ev_job_find_get_results (job)[2]);
	g_assert_cmpfloat (ev_job_find_get_progress (job), ==, 1.0);
	g_object_unref (job);

	/* Case sensitivity */
	g_object_unref (document);
	document = load_document ("shapes.pdf");
	job = EV_JOB_FIND (ev_job_find_new (document, 0, 2, "EVINCE", EV_FIND_CASE_SENSITIVE));
	g_assert_cmpint (ev_job_find_get_options (job), ==, EV_FIND_CASE_SENSITIVE);
	run_job_and_succeed (EV_JOB (job));
	g_assert_false (ev_job_find_has_results (job));
	g_object_unref (job);

	job = EV_JOB_FIND (ev_job_find_new (document, 0, 2, "EVINCE", EV_FIND_DEFAULT));
	run_job_and_succeed (EV_JOB (job));
	g_assert_true (ev_job_find_has_results (job));
	g_assert_cmpint (ev_job_find_get_n_main_results (job, 0), ==, 1);
	g_assert_cmpint (ev_job_find_get_n_main_results (job, 1), ==, 1);
	g_object_unref (job);

	g_string_free (pages, TRUE);
	g_object_unref (document);
}

static void
test_job_find_progress (void)
{
	EvDocument *document = load_document ("4-page.pdf");
	EvJobFind *job = EV_JOB_FIND (ev_job_find_new (document, 0, 4, "1", EV_FIND_DEFAULT));
	gdouble before, after_one;

	ev_job_set_run_mode (EV_JOB (job), EV_JOB_RUN_MAIN_LOOP);
	before = ev_job_find_get_progress (job);
	g_assert_true (ev_job_run (EV_JOB (job)));
	after_one = ev_job_find_get_progress (job);

	g_assert_cmpfloat (before, ==, 0.0);
	g_assert_cmpfloat (after_one, ==, 0.25);

	g_object_unref (job);
	g_object_unref (document);
}

static void
test_job_load (void)
{
	g_autofree gchar *uri = ev_test_get_uri ("shapes.pdf");
	g_autofree gchar *missing = ev_test_get_uri ("does-not-exist.pdf");
	EvJob *job;

	job = ev_job_load_new (uri);
	run_job_and_succeed (job);
	g_assert_true (EV_IS_DOCUMENT (job->document));
	g_assert_cmpint (ev_document_get_n_pages (job->document), ==, 2);
	g_object_unref (job);

	job = ev_job_load_new (NULL);
	ev_job_load_set_uri (EV_JOB_LOAD (job), missing);
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_true (ev_job_is_failed (job));
	g_assert_nonnull (job->error);
	g_assert_null (job->document);
	g_object_unref (job);
}

static void
test_job_load_password (void)
{
	g_autofree gchar *uri = ev_test_get_uri ("test-password.pdf");
	EvJob *job = ev_job_load_new (uri);

	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_true (ev_job_is_failed (job));
	g_assert_error (job->error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_assert_true (EV_IS_DOCUMENT (job->document));

	ev_job_load_set_password (EV_JOB_LOAD (job), "wrong");
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_error (job->error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);

	/* Retrying with the right password reuses the document */
	ev_job_load_set_password (EV_JOB_LOAD (job), "evince");
	run_job_and_succeed (job);
	g_assert_cmpint (ev_document_get_n_pages (job->document), ==, 2);

	g_object_unref (job);
}

static void
test_job_load_gfile_stream_fd (void)
{
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	g_autoptr(GFile) file = g_file_new_for_path (path);
	g_autoptr(GFileInputStream) stream = NULL;
	g_autoptr(GError) error = NULL;
	EvJob *job;
	int fd;

	job = ev_job_load_gfile_new (file, EV_DOCUMENT_LOAD_FLAG_NONE);
	run_job_and_succeed (job);
	g_assert_cmpint (ev_document_get_n_pages (job->document), ==, 2);
	g_object_unref (job);

	stream = g_file_read (file, NULL, &error);
	g_assert_no_error (error);
	job = ev_job_load_stream_new (G_INPUT_STREAM (stream), EV_DOCUMENT_LOAD_FLAG_NONE);
	ev_job_load_stream_set_mime_type (EV_JOB_LOAD_STREAM (job), "application/pdf");
	if (ev_test_loads_in_sandbox ("shapes.pdf")) {
		/* The sandbox does not load streams */
		g_assert_cmpint (run_job (job), ==, 1);
		g_assert_error (job->error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
	} else {
		run_job_and_succeed (job);
		g_assert_cmpint (ev_document_get_n_pages (job->document), ==, 2);
	}
	g_object_unref (job);

	/* The job duplicates the descriptor, so the caller keeps its own */
	fd = g_open (path, O_RDONLY, 0);
	job = ev_job_load_fd_new (fd, "application/pdf", EV_DOCUMENT_LOAD_FLAG_NONE, &error);
	g_assert_no_error (error);
	run_job_and_succeed (job);
	g_assert_cmpint (ev_document_get_n_pages (job->document), ==, 2);
	g_object_unref (job);
	g_assert_cmpint (fcntl (fd, F_GETFD), !=, -1);
	close (fd);

	fd = g_open (path, O_RDONLY, 0);
	job = ev_job_load_fd_new_take (fd, "application/pdf", EV_DOCUMENT_LOAD_FLAG_NONE);
	run_job_and_succeed (job);
	g_object_unref (job);

	/* A job without a descriptor fails */
	job = g_object_new (EV_TYPE_JOB_LOAD_FD, NULL);
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_error (job->error, G_FILE_ERROR, G_FILE_ERROR_BADF);
	g_object_unref (job);
}

static void
test_job_load_gfile_password (void)
{
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "test-password.pdf", NULL);
	g_autoptr(GFile) file = g_file_new_for_path (path);
	EvJob *job = ev_job_load_gfile_new (file, EV_DOCUMENT_LOAD_FLAG_NONE);

	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_error (job->error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);

	ev_job_load_gfile_set_password (EV_JOB_LOAD_GFILE (job), "evince");
	run_job_and_succeed (job);
	g_assert_cmpint (ev_document_get_n_pages (job->document), ==, 2);

	g_object_unref (job);
}

static gchar *
tmp_uri (const gchar *template)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *filename = NULL;
	gint fd;

	fd = g_file_open_tmp (template, &filename, &error);
	g_assert_no_error (error);
	close (fd);

	return g_filename_to_uri (filename, NULL, NULL);
}

static void
delete_uri (const gchar *uri)
{
	g_autoptr(GFile) file = g_file_new_for_uri (uri);

	g_file_delete (file, NULL, NULL);
}

static void
test_job_save (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	g_autofree gchar *uri = tmp_uri ("test-ev-save-XXXXXX.pdf");
	g_autoptr(GError) error = NULL;
	EvDocument *saved;
	EvJob *job;

	job = ev_job_save_new (document, uri, ev_document_get_uri (document));
	run_job_and_succeed (job);
	g_object_unref (job);

	saved = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (saved), ==, 2);
	g_object_unref (saved);
	delete_uri (uri);

	/* Saving into a missing directory fails */
	job = ev_job_save_new (document, "file:///nonexistent-evince-test-dir/a.pdf",
			       ev_document_get_uri (document));
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_true (ev_job_is_failed (job));
	g_object_unref (job);

	g_object_unref (document);
}

static EvAnnotation *
add_note (EvDocument *document)
{
	EvAnnotation *annot;
	EvPage       *page;
	EvRectangle   area = { 20, 100, 44, 124 };

	ev_document_doc_mutex_lock ();
	page = ev_document_get_page (document, 0);
	annot = ev_annotation_text_new (page);
	g_object_unref (page);
	ev_annotation_set_area (annot, &area);
	/* The document takes the reference */
	ev_document_annotations_add_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot, NULL);
	ev_document_doc_mutex_unlock ();

	return annot;
}

static void
fill_text_field (EvDocument *document)
{
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList   *fields;
	EvPage          *page;
	GList           *l;

	ev_document_doc_mutex_lock ();
	page = ev_document_get_page (document, 0);
	fields = ev_document_forms_get_form_fields (forms, page);
	g_object_unref (page);
	for (l = ev_mapping_list_get_list (fields); l != NULL; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;

		if (EV_IS_FORM_FIELD_TEXT (field)) {
			ev_document_forms_form_field_text_set_text (forms, field, "Changed");
			break;
		}
	}
	g_assert_nonnull (l);
	ev_mapping_list_unref (fields);
	ev_document_doc_mutex_unlock ();
}

static void
save_and_fail (EvDocument *document)
{
	EvJob *job;

	job = ev_job_save_new (document, "file:///nonexistent-evince-test-dir/a.pdf",
			       ev_document_get_uri (document));
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_true (ev_job_is_failed (job));
	g_object_unref (job);
}

/* The document is written to a temporary file first. When it could not be
 * copied to its destination, the window closed without asking */
static void
test_job_save_failed_modified (void)
{
	EvDocument            *document = load_document ("test-features.pdf");
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (document);
	EvDocumentForms       *forms = EV_DOCUMENT_FORMS (document);
	EvAnnotation          *annot;

	/* Without changes, there is nothing to save after the failure either */
	save_and_fail (document);
	g_assert_false (ev_document_get_modified (document));
	g_assert_false (ev_document_annotations_document_is_modified (annots));
	g_assert_false (ev_document_forms_document_is_modified (forms));

	add_note (document);
	save_and_fail (document);
	g_assert_true (ev_document_get_modified (document));
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	g_assert_false (ev_document_forms_document_is_modified (forms));

	/* Undoing a later change does not discard the ones not saved */
	annot = add_note (document);
	ev_document_doc_mutex_lock ();
	ev_document_annotations_remove_annotation (annots, annot);
	ev_document_doc_mutex_unlock ();
	g_assert_true (ev_document_get_modified (document));
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	g_object_unref (document);

	document = load_document ("test-features.pdf");
	fill_text_field (document);
	save_and_fail (document);
	g_assert_true (ev_document_get_modified (document));
	g_assert_true (ev_document_forms_document_is_modified (EV_DOCUMENT_FORMS (document)));
	g_object_unref (document);
}

static gchar *
compressed_copy (const gchar       *filename,
		 EvCompressionType  type,
		 const gchar       *suffix)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = ev_test_get_uri (filename);
	g_autofree gchar *compressed = NULL;
	g_autofree gchar *template = NULL;
	gchar *uri;

	compressed = ev_file_compress (source, type, &error);
	g_assert_no_error (error);

	/* The MIME type comes from the extension */
	template = g_strdup_printf ("test-ev-save-XXXXXX.pdf%s", suffix);
	uri = tmp_uri (template);
	g_assert_true (ev_xfer_uri_simple (compressed, uri, &error));
	g_assert_no_error (error);
	ev_tmp_uri_unlink (compressed);

	return uri;
}

static void
test_job_save_compressed (gconstpointer data)
{
	EvCompressionType type = GPOINTER_TO_INT (data);
	const gchar *programs[] = { NULL, "bzip2", "gzip", "xz" };
	const gchar *suffixes[] = { NULL, ".bz2", ".gz", ".xz" };
	g_autofree gchar *program = g_find_program_in_path (programs[type]);
	g_autofree gchar *source = NULL;
	g_autofree gchar *target = NULL;
	g_autofree gchar *mime_type = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument *document, *copy;
	gboolean sandboxed;
	EvJob *job;

	if (program == NULL) {
		g_test_skip_printf ("%s is not installed", programs[type]);
		return;
	}

	source = compressed_copy ("shapes.pdf", type, suffixes[type]);
	document = ev_document_factory_get_document (source, &error);
	g_assert_no_error (error);
	/* The sandboxed proxy saves a copy of the original bytes instead */
	sandboxed = ev_test_document_is_sandboxed (document);
	if (!sandboxed)
		g_assert_nonnull (g_object_get_data (G_OBJECT (document), "uri-uncompressed"));

	target = tmp_uri (type == EV_COMPRESSION_GZIP ? "test-ev-save-XXXXXX.pdf.gz" :
			  type == EV_COMPRESSION_BZIP2 ? "test-ev-save-XXXXXX.pdf.bz2" :
			  "test-ev-save-XXXXXX.pdf.xz");
	job = ev_job_save_new (document, target, source);
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_false (ev_job_is_failed (job));

	/* The copy is compressed again */
	mime_type = ev_file_get_mime_type (target, FALSE, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (mime_type, !=, "application/pdf");

	if (sandboxed) {
		g_autoptr(GFile) source_file = g_file_new_for_uri (source);
		g_autoptr(GFile) target_file = g_file_new_for_uri (target);
		g_autofree gchar *expected = NULL;
		g_autofree gchar *saved = NULL;
		gsize expected_len, saved_len;

		g_assert_true (g_file_load_contents (source_file, NULL, &expected, &expected_len,
						     NULL, &error));
		g_assert_true (g_file_load_contents (target_file, NULL, &saved, &saved_len,
						     NULL, &error));
		g_assert_cmpmem (saved, saved_len, expected, expected_len);
	}

	copy = ev_document_factory_get_document (target, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (copy), ==, ev_document_get_n_pages (document));
	g_object_unref (copy);

	g_object_unref (job);
	g_object_unref (document);
	delete_uri (source);
	delete_uri (target);
}

static void
test_job_layers (void)
{
	EvDocument *document = load_document ("test-more.pdf");
	EvJob *job = ev_job_layers_new (document);

	run_job_and_succeed (job);
	g_assert_cmpint (g_list_model_get_n_items (ev_job_layers_get_model (EV_JOB_LAYERS (job))), ==, 2);

	g_object_unref (job);
	g_object_unref (document);
}

static void
test_job_export (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	g_autofree gchar *uri = tmp_uri ("test-ev-export-XXXXXX.ps");
	g_autofree gchar *filename = g_filename_from_uri (uri, NULL, NULL);
	EvFileExporterContext fc = { EV_FILE_FORMAT_PS, filename, 0, 1, 200, 300, FALSE, 1 };
	g_autoptr(GError) error = NULL;
	EvJob *job;
	gint i;

	if (!EV_TEST_HAVE_PS) {
		g_test_skip ("PostScript backend not built");
		g_object_unref (document);
		return;
	}

	ev_file_exporter_begin (EV_FILE_EXPORTER (document), &fc);
	job = ev_job_export_new (document);
	for (i = 0; i < 2; i++) {
		ev_file_exporter_begin_page (EV_FILE_EXPORTER (document));
		ev_job_export_set_page (EV_JOB_EXPORT (job), i);
		run_job_and_succeed (job);
		ev_file_exporter_end_page (EV_FILE_EXPORTER (document));
	}
	g_object_unref (job);
	ev_file_exporter_end (EV_FILE_EXPORTER (document));

	g_object_unref (document);

	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);
	delete_uri (uri);
}

static void
test_job_print (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	cairo_surface_t *surface;
	cairo_t *cr;
	EvJob *job;

	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("Documents in the sandbox are printed with the exporter");
		g_object_unref (document);
		return;
	}

	surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 200, 300);
	cr = cairo_create (surface);
	cairo_set_source_rgb (cr, 1, 1, 1);
	cairo_paint (cr);

	job = ev_job_print_new (document);
	ev_job_print_set_page (EV_JOB_PRINT (job), 0);
	ev_job_print_set_cairo (EV_JOB_PRINT (job), cr);
	cairo_destroy (cr);
	run_job_and_succeed (job);
	g_object_unref (job);

	ev_test_assert_pixel (surface, 150, 250, BLUE);
	cairo_surface_destroy (surface);
	g_object_unref (document);
}

static void
quit_cb (EvJob     *job,
	 GMainLoop *loop)
{
	g_main_loop_quit (loop);
}

static gboolean
timeout_cb (gpointer data)
{
	g_assert_not_reached ();

	return G_SOURCE_REMOVE;
}

static void
test_job_scheduler (void)
{
	EvDocument *document = load_document ("shapes.pdf");
	GMainLoop *loop = g_main_loop_new (NULL, FALSE);
	EvJob *jobs[3];
	gint finished = 0;
	guint timeout;
	gint i;

	/* Thread jobs report from the main loop */
	for (i = 0; i < 3; i++) {
		jobs[i] = ev_job_render_texture_new (document, i % 2, 0, 0.5, -1, -1);
		g_assert_cmpint (ev_job_get_run_mode (jobs[i]), ==, EV_JOB_RUN_THREAD);
		g_signal_connect (jobs[i], "finished", G_CALLBACK (count_cb), &finished);
	}
	g_signal_connect (jobs[2], "finished", G_CALLBACK (quit_cb), loop);

	ev_job_scheduler_push_job (jobs[0], EV_JOB_PRIORITY_LOW);
	ev_job_scheduler_push_job (jobs[1], EV_JOB_PRIORITY_HIGH);
	ev_job_scheduler_update_job (jobs[1], EV_JOB_PRIORITY_URGENT);
	ev_job_scheduler_push_job (jobs[2], EV_JOB_PRIORITY_NONE);

	timeout = g_timeout_add_seconds (30, timeout_cb, NULL);
	while (finished < 3) {
		g_main_loop_run (loop);
		if (finished < 3)
			g_main_context_iteration (NULL, TRUE);
	}
	g_source_remove (timeout);
	ev_job_scheduler_wait ();

	for (i = 0; i < 3; i++) {
		g_assert_true (ev_job_is_finished (jobs[i]));
		g_assert_nonnull (EV_JOB_RENDER_TEXTURE (jobs[i])->texture);
		g_object_unref (jobs[i]);
	}
	g_assert_null (ev_job_scheduler_get_running_thread_job ());

	g_main_loop_unref (loop);
	g_object_unref (document);
}

static void
test_job_scheduler_main_loop (void)
{
	EvDocument *document = load_document ("4-page.pdf");
	GMainLoop *loop = g_main_loop_new (NULL, FALSE);
	EvJob *job;
	guint timeout;

	/* Find jobs run in idle callbacks of the main loop */
	job = ev_job_find_new (document, 0, 4, "2", FALSE);
	g_assert_cmpint (ev_job_get_run_mode (job), ==, EV_JOB_RUN_MAIN_LOOP);
	g_signal_connect (job, "finished", G_CALLBACK (quit_cb), loop);
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_NONE);

	timeout = g_timeout_add_seconds (30, timeout_cb, NULL);
	g_main_loop_run (loop);
	g_source_remove (timeout);

	g_assert_true (ev_job_find_has_results (EV_JOB_FIND (job)));
	g_assert_cmpint (ev_job_find_get_n_main_results (EV_JOB_FIND (job), 1), ==, 1);

	g_object_unref (job);
	g_main_loop_unref (loop);
	g_object_unref (document);
}

/* A document with one page that it cannot render: it returns no surface,
 * or one with an error */

typedef struct {
	EvDocument       parent_instance;
	cairo_surface_t *surface;
} TestSurfaceDocument;
typedef EvDocumentClass TestSurfaceDocumentClass;

GType test_surface_document_get_type (void);
G_DEFINE_TYPE (TestSurfaceDocument, test_surface_document, EV_TYPE_DOCUMENT)

static cairo_surface_t *
test_surface_document_render (EvDocument      *document,
			      EvRenderContext *rc)
{
	return g_steal_pointer (&((TestSurfaceDocument *) document)->surface);
}

static void
test_surface_document_class_init (TestSurfaceDocumentClass *klass)
{
	klass->render = test_surface_document_render;
}

static void
test_surface_document_init (TestSurfaceDocument *document)
{
}

static void
surface_destroyed_cb (gboolean *destroyed)
{
	*destroyed = TRUE;
}

static cairo_surface_t *
create_surface_with_error (gboolean *destroyed)
{
	static const cairo_user_data_key_t key;
	cairo_surface_t *surface;

	*destroyed = FALSE;
	surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 10, 10);
	cairo_surface_set_user_data (surface, &key, destroyed,
				     (cairo_destroy_func_t) surface_destroyed_cb);
	/* A finished surface cannot be modified */
	cairo_surface_finish (surface);
	cairo_surface_mark_dirty (surface);
	g_assert_cmpint (cairo_surface_status (surface), ==, CAIRO_STATUS_SURFACE_FINISHED);

	return surface;
}

static void
run_job_and_fail (EvJob *job)
{
	g_assert_cmpint (run_job (job), ==, 1);
	g_assert_true (ev_job_is_failed (job));
	g_assert_error (job->error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
}

static void
test_job_surface_errors (void)
{
	TestSurfaceDocument *test_document = g_object_new (test_surface_document_get_type (), NULL);
	EvDocument *document = EV_DOCUMENT (test_document);
	gint i;

	/* First without a surface, then with an error */
	for (i = 0; i < 2; i++) {
		EvJobRenderTexture *render;
		EvJobThumbnailTexture *thumbnail;
		EvJobThumbnailCairo *thumbnail_cairo;
		gboolean destroyed = TRUE;

		if (i == 1)
			test_document->surface = create_surface_with_error (&destroyed);
		render = EV_JOB_RENDER_TEXTURE (ev_job_render_texture_new (document, 0, 0, 1.0, 10, 10));
		run_job_and_fail (EV_JOB (render));
		g_assert_null (render->texture);
		g_assert_true (destroyed);
		g_object_unref (render);

		if (i == 1)
			test_document->surface = create_surface_with_error (&destroyed);
		thumbnail = EV_JOB_THUMBNAIL_TEXTURE (ev_job_thumbnail_texture_new_with_target_size (document, 0, 0, 10, 10));
		run_job_and_fail (EV_JOB (thumbnail));
		g_assert_null (ev_job_thumbnail_texture_get_texture (thumbnail));
		g_assert_true (destroyed);
		g_object_unref (thumbnail);

		if (i == 1)
			test_document->surface = create_surface_with_error (&destroyed);
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		thumbnail_cairo = EV_JOB_THUMBNAIL_CAIRO (ev_job_thumbnail_cairo_new_with_target_size (document, 0, 0, 10, 10));
G_GNUC_END_IGNORE_DEPRECATIONS
		run_job_and_fail (EV_JOB (thumbnail_cairo));
		g_assert_null (thumbnail_cairo->thumbnail_surface);
		g_assert_true (destroyed);
		g_object_unref (thumbnail_cairo);
	}

	g_object_unref (document);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libview/jobs/surface-errors", test_job_surface_errors);
	g_test_add_func ("/libview/jobs/state", test_job_state);
	g_test_add_func ("/libview/jobs/cancel-finished", test_job_cancel_finished);
	g_test_add_func ("/libview/jobs/cancel-finishing", test_job_cancel_finishing);
#if EV_TEST_HAVE_PDF
	g_test_add_func ("/libview/jobs/render", test_job_render);
	g_test_add_func ("/libview/jobs/page-data", test_job_page_data);
	g_test_add_func ("/libview/jobs/page-data-free", test_job_page_data_free);
	g_test_add_func ("/libview/jobs/thumbnail", test_job_thumbnail);
	g_test_add_func ("/libview/jobs/links", test_job_links);
	g_test_add_func ("/libview/jobs/attachments-annots", test_job_attachments_annots);
	g_test_add_func ("/libview/jobs/fonts", test_job_fonts);
	g_test_add_func ("/libview/jobs/find", test_job_find);
	g_test_add_func ("/libview/jobs/find-progress", test_job_find_progress);
	g_test_add_func ("/libview/jobs/load", test_job_load);
	g_test_add_func ("/libview/jobs/load-password", test_job_load_password);
	g_test_add_func ("/libview/jobs/load-gfile-stream-fd", test_job_load_gfile_stream_fd);
	g_test_add_func ("/libview/jobs/load-gfile-password", test_job_load_gfile_password);
	g_test_add_func ("/libview/jobs/save", test_job_save);
	g_test_add_func ("/libview/jobs/save-failed-modified", test_job_save_failed_modified);
	g_test_add_data_func ("/libview/jobs/save-compressed/bzip2",
			      GINT_TO_POINTER (EV_COMPRESSION_BZIP2), test_job_save_compressed);
	g_test_add_func ("/libview/jobs/layers", test_job_layers);
	g_test_add_func ("/libview/jobs/export", test_job_export);
	g_test_add_func ("/libview/jobs/print", test_job_print);
	g_test_add_func ("/libview/jobs/scheduler", test_job_scheduler);
	g_test_add_func ("/libview/jobs/scheduler-main-loop", test_job_scheduler_main_loop);
#endif

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
