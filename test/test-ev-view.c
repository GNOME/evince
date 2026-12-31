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

#include <config.h>

#include <errno.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>

#include <string.h>
#if GTKUNIXPRINT_ENABLED
#include <gtk/gtkunixprint.h>
#endif
#include <evince-view.h>

#include "ev-test-utils.h"

typedef struct {
	GString *notify;
	gint     page_changed;
	gint     old_page;
	gint     new_page;
} Log;

static void
notify_cb (GObject    *object,
	   GParamSpec *pspec,
	   Log        *log)
{
	g_string_append_printf (log->notify, "%s;", pspec->name);
}

static void
page_changed_cb (EvDocumentModel *model,
		 gint             old_page,
		 gint             new_page,
		 Log             *log)
{
	log->page_changed++;
	log->old_page = old_page;
	log->new_page = new_page;
}

static void
log_connect (Log             *log,
	     EvDocumentModel *model)
{
	log->notify = g_string_new (NULL);
	log->page_changed = 0;
	g_signal_connect (model, "notify", G_CALLBACK (notify_cb), log);
	g_signal_connect (model, "page-changed", G_CALLBACK (page_changed_cb), log);
}

static void
log_free (Log *log)
{
	g_string_free (log->notify, TRUE);
}

static void
assert_notified (Log         *log,
		 const gchar *expected)
{
	g_assert_cmpstr (log->notify->str, ==, expected);
	g_string_truncate (log->notify, 0);
}

static EvDocument *
load_shapes_or_skip (void)
{
#if EV_TEST_HAVE_PDF
	return ev_test_load_document_or_fail ("shapes.pdf");
#else
	g_test_skip ("PDF backend not built");
	return NULL;
#endif
}

static void
test_model_defaults (void)
{
	EvDocumentModel *model = ev_document_model_new ();

	g_assert_null (ev_document_model_get_document (model));
	g_assert_cmpint (ev_document_model_get_page (model), ==, -1);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 1.0);
	g_assert_cmpfloat (ev_document_model_get_min_scale (model), ==, 0.25);
	g_assert_cmpfloat (ev_document_model_get_max_scale (model), ==, 5.0);
	g_assert_cmpint (ev_document_model_get_sizing_mode (model), ==, EV_SIZING_FIT_WIDTH);
	g_assert_cmpint (ev_document_model_get_page_layout (model), ==, EV_PAGE_LAYOUT_SINGLE);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 0);
	g_assert_true (ev_document_model_get_continuous (model));
	g_assert_false (ev_document_model_get_dual_page_odd_pages_left (model));
	g_assert_false (ev_document_model_get_inverted_colors (model));
	g_assert_false (ev_document_model_get_rtl (model));
	g_assert_false (ev_document_model_get_fullscreen (model));

	g_object_unref (model);
}

static void
test_model_document (void)
{
	EvDocument *document = load_shapes_or_skip ();
	EvDocumentModel *model;
	Log log;

	if (!document)
		return;

	model = ev_document_model_new ();
	log_connect (&log, model);

	ev_document_model_set_document (model, document);
	g_assert_true (ev_document_model_get_document (model) == document);
	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);
	g_assert_cmpint (log.page_changed, ==, 1);
	g_assert_cmpint (log.old_page, ==, -1);
	g_assert_cmpint (log.new_page, ==, 0);
	assert_notified (&log, "page;document;");

	ev_document_model_set_document (model, document);
	assert_notified (&log, "");

	log_free (&log);
	g_object_unref (model);
	g_object_unref (document);
}

static void
test_model_page (void)
{
	EvDocument *document = load_shapes_or_skip ();
	EvDocumentModel *model;
	Log log;

	if (!document)
		return;

	model = ev_document_model_new_with_document (document);
	log_connect (&log, model);

	ev_document_model_set_page (model, 1);
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_cmpint (log.page_changed, ==, 1);
	g_assert_cmpint (log.old_page, ==, 0);
	g_assert_cmpint (log.new_page, ==, 1);
	assert_notified (&log, "page;");

	ev_document_model_set_page (model, 1);
	ev_document_model_set_page (model, 2);
	ev_document_model_set_page (model, -1);
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_cmpint (log.page_changed, ==, 1);
	assert_notified (&log, "");

	ev_document_model_set_page_by_label (model, "Cover");
	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);
	ev_document_model_set_page_by_label (model, "2");
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	ev_document_model_set_page_by_label (model, "Missing");
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_cmpint (log.page_changed, ==, 3);

	log_free (&log);
	g_object_unref (model);
	g_object_unref (document);
}

static void
test_model_scale (void)
{
	EvDocumentModel *model = ev_document_model_new ();
	Log log;

	log_connect (&log, model);

	ev_document_model_set_scale (model, 2.0);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 2.0);
	assert_notified (&log, "scale;");

	ev_document_model_set_scale (model, 2.0);
	assert_notified (&log, "");

	ev_document_model_set_scale (model, 10.0);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 5.0);
	assert_notified (&log, "scale;");

	ev_document_model_set_max_scale (model, 3.0);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 3.0);
	assert_notified (&log, "scale;max-scale;");

	/* The minimum scale only applies in free sizing mode */
	ev_document_model_set_scale (model, 0.1);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 0.1);
	assert_notified (&log, "scale;");

	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	g_assert_cmpint (ev_document_model_get_sizing_mode (model), ==, EV_SIZING_FREE);
	assert_notified (&log, "sizing-mode;");

	ev_document_model_set_scale (model, 0.1);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 0.25);
	assert_notified (&log, "scale;");

	ev_document_model_set_min_scale (model, 0.5);
	g_assert_cmpfloat (ev_document_model_get_scale (model), ==, 0.5);
	assert_notified (&log, "scale;min-scale;");

	log_free (&log);
	g_object_unref (model);
}

static void
test_model_rotation (void)
{
	EvDocumentModel *model = ev_document_model_new ();
	Log log;

	log_connect (&log, model);

	ev_document_model_set_rotation (model, 90);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 90);
	assert_notified (&log, "rotation;");

	ev_document_model_set_rotation (model, 450);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 90);
	assert_notified (&log, "");

	ev_document_model_set_rotation (model, -90);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 270);
	assert_notified (&log, "rotation;");

	ev_document_model_set_rotation (model, 360);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 0);
	assert_notified (&log, "rotation;");

	log_free (&log);
	g_object_unref (model);
}

static void
test_model_rotation_normalized (void)
{
	EvDocumentModel *model = ev_document_model_new ();

	ev_document_model_set_rotation (model, 720);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 0);

	ev_document_model_set_rotation (model, -450);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 270);

	ev_document_model_set_rotation (model, 810);
	g_assert_cmpint (ev_document_model_get_rotation (model), ==, 90);

	g_object_unref (model);
}

static void
test_model_layout (void)
{
	EvDocumentModel *model = ev_document_model_new ();
	Log log;

	log_connect (&log, model);

	/* The deprecated dual-page API must keep following the page layout */
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	ev_document_model_set_page_layout (model, EV_PAGE_LAYOUT_DUAL);
	g_assert_cmpint (ev_document_model_get_page_layout (model), ==, EV_PAGE_LAYOUT_DUAL);
	g_assert_true (ev_document_model_get_dual_page (model));
	assert_notified (&log, "page-layout;dual-page;");

	ev_document_model_set_page_layout (model, EV_PAGE_LAYOUT_AUTOMATIC);
	g_assert_false (ev_document_model_get_dual_page (model));
	assert_notified (&log, "page-layout;dual-page;");

	ev_document_model_set_dual_page (model, TRUE);
	g_assert_cmpint (ev_document_model_get_page_layout (model), ==, EV_PAGE_LAYOUT_DUAL);
	assert_notified (&log, "page-layout;dual-page;");

	ev_document_model_set_dual_page (model, FALSE);
	g_assert_cmpint (ev_document_model_get_page_layout (model), ==, EV_PAGE_LAYOUT_SINGLE);
	assert_notified (&log, "page-layout;dual-page;");
	G_GNUC_END_IGNORE_DEPRECATIONS

	log_free (&log);
	g_object_unref (model);
}

static void
test_model_flags (void)
{
	EvDocumentModel *model = ev_document_model_new ();
	Log log;

	log_connect (&log, model);

	ev_document_model_set_continuous (model, FALSE);
	ev_document_model_set_continuous (model, FALSE);
	g_assert_false (ev_document_model_get_continuous (model));
	assert_notified (&log, "continuous;");

	ev_document_model_set_dual_page_odd_pages_left (model, TRUE);
	g_assert_true (ev_document_model_get_dual_page_odd_pages_left (model));
	assert_notified (&log, "dual-odd-left;");

	ev_document_model_set_inverted_colors (model, TRUE);
	ev_document_model_set_inverted_colors (model, TRUE);
	g_assert_true (ev_document_model_get_inverted_colors (model));
	assert_notified (&log, "inverted-colors;");

	ev_document_model_set_rtl (model, TRUE);
	g_assert_true (ev_document_model_get_rtl (model));
	assert_notified (&log, "rtl;");

	ev_document_model_set_fullscreen (model, TRUE);
	g_assert_true (ev_document_model_get_fullscreen (model));
	assert_notified (&log, "fullscreen;");

	/* Any non-zero value is TRUE */
	ev_document_model_set_continuous (model, 2);
	ev_document_model_set_continuous (model, TRUE);
	g_assert_cmpint (ev_document_model_get_continuous (model), ==, TRUE);
	assert_notified (&log, "continuous;");

	g_object_set (model, "rtl", FALSE, NULL);
	g_assert_false (ev_document_model_get_rtl (model));
	assert_notified (&log, "rtl;");

	log_free (&log);
	g_object_unref (model);
}

static void
test_view_navigation (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *view;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (!document)
		return;

	model = ev_document_model_new_with_document (document);
	view = g_object_ref_sink (ev_view_new ());
	ev_view_set_model (EV_VIEW (view), model);

	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);
	g_assert_false (ev_view_previous_page (EV_VIEW (view)));

	g_assert_true (ev_view_next_page (EV_VIEW (view)));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_false (ev_view_next_page (EV_VIEW (view)));

	g_assert_true (ev_view_previous_page (EV_VIEW (view)));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);

	g_assert_false (ev_view_get_has_selection (EV_VIEW (view)));

	gtk_widget_destroy (view);
	g_object_unref (view);

	/* The view's jobs must not run while the process exits */
	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE));
	g_object_unref (model);
	g_object_unref (document);
}

static gboolean
fd_is_open (int fd)
{
	return fcntl (fd, F_GETFD) != -1 || errno != EBADF;
}

static void
test_job_load_fd_replace_fd (void)
{
	g_autoptr(GError) error = NULL;
	EvJob *job;
	int first, second, third;

	first = open ("/dev/null", O_RDONLY | O_CLOEXEC);
	second = open ("/dev/null", O_RDONLY | O_CLOEXEC);
	third = open ("/dev/null", O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (first, !=, -1);
	g_assert_cmpint (second, !=, -1);
	g_assert_cmpint (third, !=, -1);

	job = ev_job_load_fd_new_take (first, "application/pdf", EV_DOCUMENT_LOAD_FLAG_NONE);

	ev_job_load_fd_take_fd (EV_JOB_LOAD_FD (job), second);
	g_assert_false (fd_is_open (first));
	g_assert_true (fd_is_open (second));

	ev_job_load_fd_take_fd (EV_JOB_LOAD_FD (job), second);
	g_assert_true (fd_is_open (second));

	g_assert_true (ev_job_load_fd_set_fd (EV_JOB_LOAD_FD (job), third, &error));
	g_assert_no_error (error);
	g_assert_false (fd_is_open (second));
	g_assert_true (fd_is_open (third));

	g_object_unref (job);
	close (third);
}

/* With the fontconfig mutex busy, the fonts job must give up both locks */
static void
test_job_fonts_fc_busy (void)
{
	EvDocument *document = load_shapes_or_skip ();
	EvJob *job;

	if (document == NULL)
		return;

	job = ev_job_fonts_new (document);

	ev_document_fc_mutex_lock ();
	g_assert_true (ev_job_run (job));
	ev_document_fc_mutex_unlock ();

	g_assert_true (ev_document_doc_mutex_trylock ());
	ev_document_doc_mutex_unlock ();

	g_object_unref (job);
	g_object_unref (document);
}

/* A document with an outline that has a link without destination, or no outline */
#define TEST_TYPE_LINKS_DOCUMENT (test_links_document_get_type ())

typedef struct {
	EvDocument parent;
} TestLinksDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestLinksDocumentClass;

GType test_links_document_get_type (void);

static void test_links_document_links_init (EvDocumentLinksInterface *iface);

G_DEFINE_TYPE_WITH_CODE (TestLinksDocument, test_links_document, EV_TYPE_DOCUMENT,
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_LINKS,
						test_links_document_links_init))

static gboolean test_links_has_outline = FALSE;
static EvLink *test_links_link = NULL;

static void
test_links_document_init (TestLinksDocument *self)
{
}

static void
test_links_document_class_init (TestLinksDocumentClass *klass)
{
}

static gboolean
test_links_has_document_links (EvDocumentLinks *links)
{
	return test_links_has_outline;
}

static GtkTreeModel *
test_links_get_links_model (EvDocumentLinks *links)
{
	GtkTreeStore *store;
	GtkTreeIter iter;
	EvLink *link;

	if (!test_links_has_outline)
		return NULL;

	store = gtk_tree_store_new (EV_DOCUMENT_LINKS_COLUMN_NUM_COLUMNS,
				    G_TYPE_STRING,
				    G_TYPE_OBJECT,
				    G_TYPE_BOOLEAN,
				    G_TYPE_STRING);
	link = ev_link_new ("Without action", NULL);
	g_object_add_weak_pointer (G_OBJECT (link), (gpointer *) &test_links_link);
	test_links_link = link;

	gtk_tree_store_append (store, &iter, NULL);
	gtk_tree_store_set (store, &iter,
			    EV_DOCUMENT_LINKS_COLUMN_MARKUP, "Without action",
			    EV_DOCUMENT_LINKS_COLUMN_LINK, link,
			    -1);
	g_object_unref (link);

	return GTK_TREE_MODEL (store);
}

static void
test_links_document_links_init (EvDocumentLinksInterface *iface)
{
	iface->has_document_links = test_links_has_document_links;
	iface->get_links_model = test_links_get_links_model;
}

static void
run_links_job (gboolean has_outline)
{
	EvDocument *document = g_object_new (TEST_TYPE_LINKS_DOCUMENT, NULL);
	EvJob *job;

	test_links_has_outline = has_outline;
	job = ev_job_links_new (document);

	g_assert_false (ev_job_run (job));
	while (g_main_context_iteration (NULL, FALSE));
	g_assert_true (ev_job_is_finished (job));
	g_assert_false (ev_job_is_failed (job));
	g_assert_true ((ev_job_links_get_model (EV_JOB_LINKS (job)) != NULL) == has_outline);

	g_object_unref (job);
	g_object_unref (document);
}

static void
test_job_links_no_model (void)
{
	run_links_job (FALSE);
}

static void
test_job_links_unlabelled_link (void)
{
	run_links_job (TRUE);
	g_assert_null (test_links_link);
}

/* A document whose save() always fails */
typedef struct {
	EvDocument parent;
} TestFailDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestFailDocumentClass;

GType test_fail_document_get_type (void);

G_DEFINE_TYPE (TestFailDocument, test_fail_document, EV_TYPE_DOCUMENT)

static gboolean
test_fail_document_save (EvDocument  *document,
			 const char  *uri,
			 GError     **error)
{
	g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot save");

	return FALSE;
}

static void
test_fail_document_init (TestFailDocument *self)
{
}

static void
test_fail_document_class_init (TestFailDocumentClass *klass)
{
	EV_DOCUMENT_CLASS (klass)->save = test_fail_document_save;
}

static guint
count_saved_copies (void)
{
	g_autofree gchar *probe = NULL;
	g_autofree gchar *dirname = NULL;
	const gchar *name;
	GDir *dir;
	guint n = 0;
	int fd;

	/* The temp directory of the library is not exported, find it */
	fd = ev_mkstemp ("probe.XXXXXX", &probe, NULL);
	g_assert_cmpint (fd, !=, -1);
	close (fd);
	g_unlink (probe);

	dirname = g_path_get_dirname (probe);
	dir = g_dir_open (dirname, 0, NULL);
	g_assert_nonnull (dir);
	while ((name = g_dir_read_name (dir)) != NULL) {
		if (g_str_has_prefix (name, "saveacopy."))
			n++;
	}
	g_dir_close (dir);

	return n;
}

static void
test_job_save_failure (void)
{
	g_autofree gchar *dest = g_build_filename (g_get_tmp_dir (), "test-ev-view-saved", NULL);
	g_autofree gchar *dest_uri = g_filename_to_uri (dest, NULL, NULL);
	EvDocument *document = g_object_new (test_fail_document_get_type (), NULL);
	EvJob *job;

	g_assert_cmpuint (count_saved_copies (), ==, 0);

	job = ev_job_save_new (document, dest_uri, "file:///nonexistent/doc.pdf");
	g_assert_false (ev_job_run (job));
	while (g_main_context_iteration (NULL, FALSE));
	g_assert_true (ev_job_is_failed (job));
	g_assert_cmpuint (count_saved_copies (), ==, 0);

	g_object_unref (job);
	g_object_unref (document);
}

/* Saving a copy of a document opened from a compressed file compresses it again */
static void
test_job_save_compressed (const gchar *suffix,
			  EvCompressionType type,
			  const guchar *magic,
			  gsize magic_len)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *src_uri = ev_test_get_uri ("shapes.pdf");
	g_autofree gchar *dir = NULL;
	g_autofree gchar *name = g_strconcat ("shapes.pdf", suffix, NULL);
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *dest = NULL;
	g_autofree gchar *dest_uri = NULL;
	g_autofree gchar *contents = NULL;
	g_autofree gchar *comp_uri = NULL;
	g_autofree gchar *comp_path = NULL;
	g_autofree gchar *comp_data = NULL;
	gsize comp_len, len;
	EvDocument *document;
	EvJob *job;

	comp_uri = ev_file_compress (src_uri, type, &error);
	if (comp_uri == NULL) {
		g_test_skip ("Cannot compress");
		return;
	}
	comp_path = g_filename_from_uri (comp_uri, NULL, NULL);
	g_assert_true (g_file_get_contents (comp_path, &comp_data, &comp_len, &error));
	g_assert_no_error (error);
	ev_tmp_uri_unlink (comp_uri);

	dir = g_dir_make_tmp ("test-ev-view-XXXXXX", &error);
	g_assert_no_error (error);
	path = g_build_filename (dir, name, NULL);
	dest = g_build_filename (dir, "copy", NULL);
	g_assert_true (g_file_set_contents (path, comp_data, comp_len, &error));
	g_assert_no_error (error);

	uri = g_filename_to_uri (path, NULL, NULL);
	dest_uri = g_filename_to_uri (dest, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_nonnull (document);

	job = ev_job_save_new (document, dest_uri, uri);
	g_assert_false (ev_job_run (job));
	while (g_main_context_iteration (NULL, FALSE));
	g_assert_true (ev_job_is_finished (job));
	g_assert_false (ev_job_is_failed (job));

	g_assert_true (g_file_get_contents (dest, &contents, &len, &error));
	g_assert_no_error (error);
	g_assert_cmpuint (len, >, magic_len);
	g_assert_cmpint (memcmp (contents, magic, magic_len), ==, 0);

	g_object_unref (job);
	g_object_unref (document);
	g_unlink (path);
	g_unlink (dest);
	g_rmdir (dir);
}

static void
test_job_save_xz (void)
{
	test_job_save_compressed (".xz", EV_COMPRESSION_LZMA,
				  (const guchar *) "\xfd" "7zXZ\0", 6);
}

static void
test_job_save_gz (void)
{
	test_job_save_compressed (".gz", EV_COMPRESSION_GZIP,
				  (const guchar *) "\x1f\x8b", 2);
}

static void
test_job_save_upper_case_extension (void)
{
	test_job_save_compressed (".GZ", EV_COMPRESSION_GZIP,
				  (const guchar *) "\x1f\x8b", 2);
}

/* Jobs that record the order in which the scheduler runs them */
typedef struct {
	EvJob        parent;
	const gchar *name;
	gboolean     block;
} TestOrderJob;

typedef struct {
	EvJobClass parent_class;
} TestOrderJobClass;

GType test_order_job_get_type (void);

G_DEFINE_TYPE (TestOrderJob, test_order_job, EV_TYPE_JOB)

static GMutex order_lock;
static GCond order_cond;
static gboolean order_blocked = FALSE;
static gboolean order_released = FALSE;
static GString *order = NULL;

static gboolean
test_order_job_run (EvJob *job)
{
	TestOrderJob *self = (TestOrderJob *) job;

	g_mutex_lock (&order_lock);
	if (self->block) {
		order_blocked = TRUE;
		g_cond_broadcast (&order_cond);
		while (!order_released)
			g_cond_wait (&order_cond, &order_lock);
	} else {
		g_string_append (order, self->name);
	}
	g_mutex_unlock (&order_lock);

	ev_job_succeeded (job);

	return FALSE;
}

static void
test_order_job_init (TestOrderJob *self)
{
	EV_JOB (self)->run_mode = EV_JOB_RUN_THREAD;
}

static void
test_order_job_class_init (TestOrderJobClass *klass)
{
	EV_JOB_CLASS (klass)->run = test_order_job_run;
}

static EvJob *
test_order_job_new (const gchar *name,
		    gboolean     block)
{
	TestOrderJob *job = g_object_new (test_order_job_get_type (), NULL);

	job->name = name;
	job->block = block;

	return EV_JOB (job);
}

/* Changing the priority of a queued job back to the original one moves it */
static void
test_scheduler_update_job (void)
{
	EvJob *blocker = test_order_job_new ("blocker", TRUE);
	EvJob *first = test_order_job_new ("1", FALSE);
	EvJob *second = test_order_job_new ("2", FALSE);

	order = g_string_new (NULL);
	order_blocked = FALSE;
	order_released = FALSE;

	ev_job_scheduler_push_job (blocker, EV_JOB_PRIORITY_URGENT);
	g_mutex_lock (&order_lock);
	while (!order_blocked)
		g_cond_wait (&order_cond, &order_lock);
	g_mutex_unlock (&order_lock);

	ev_job_scheduler_push_job (first, EV_JOB_PRIORITY_NONE);
	ev_job_scheduler_push_job (second, EV_JOB_PRIORITY_NONE);
	ev_job_scheduler_update_job (second, EV_JOB_PRIORITY_HIGH);
	ev_job_scheduler_update_job (second, EV_JOB_PRIORITY_NONE);

	g_mutex_lock (&order_lock);
	order_released = TRUE;
	g_cond_broadcast (&order_cond);
	g_mutex_unlock (&order_lock);

	ev_job_scheduler_wait ();
	g_assert_cmpstr (order->str, ==, "12");

	while (g_main_context_iteration (NULL, FALSE));
	g_string_free (order, TRUE);
	g_object_unref (blocker);
	g_object_unref (first);
	g_object_unref (second);
}

/* A job whose last reference takes a while to be released */
typedef struct {
	EvJob parent;
} TestSlowJob;

typedef struct {
	EvJobClass parent_class;
} TestSlowJobClass;

GType test_slow_job_get_type (void);

G_DEFINE_TYPE (TestSlowJob, test_slow_job, EV_TYPE_JOB)

static gint slow_job_finalized = 0;

static gboolean
test_slow_job_run (EvJob *job)
{
	/* No "finished" signal, so the scheduler keeps the last reference */
	return FALSE;
}

static void
test_slow_job_finalize (GObject *object)
{
	g_usleep (G_USEC_PER_SEC / 5);
	g_atomic_int_set (&slow_job_finalized, 1);

	G_OBJECT_CLASS (test_slow_job_parent_class)->finalize (object);
}

static void
test_slow_job_init (TestSlowJob *self)
{
	EV_JOB (self)->run_mode = EV_JOB_RUN_THREAD;
}

static void
test_slow_job_class_init (TestSlowJobClass *klass)
{
	G_OBJECT_CLASS (klass)->finalize = test_slow_job_finalize;
	EV_JOB_CLASS (klass)->run = test_slow_job_run;
}

/* ev_job_scheduler_wait() returns once the scheduler released the jobs */
static void
test_scheduler_wait_releases_jobs (void)
{
	EvJob *job = g_object_new (test_slow_job_get_type (), NULL);

	g_atomic_int_set (&slow_job_finalized, 0);
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_NONE);
	g_object_unref (job);

	ev_job_scheduler_wait ();
	g_assert_true (g_atomic_int_get (&slow_job_finalized));
}

/* A thread job cancelled while queued is released before
 * ev_job_scheduler_wait() returns, without a main loop */
static void
test_scheduler_wait_cancelled_job (void)
{
	EvJob *blocker = test_order_job_new ("blocker", TRUE);
	EvJob *job = g_object_new (test_slow_job_get_type (), NULL);

	order = g_string_new (NULL);
	order_blocked = FALSE;
	order_released = FALSE;
	g_atomic_int_set (&slow_job_finalized, 0);

	ev_job_scheduler_push_job (blocker, EV_JOB_PRIORITY_URGENT);
	g_mutex_lock (&order_lock);
	while (!order_blocked)
		g_cond_wait (&order_cond, &order_lock);
	g_mutex_unlock (&order_lock);

	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_NONE);
	ev_job_cancel (job);
	g_object_unref (job);

	g_mutex_lock (&order_lock);
	order_released = TRUE;
	g_cond_broadcast (&order_cond);
	g_mutex_unlock (&order_lock);

	ev_job_scheduler_wait ();
	g_assert_true (g_atomic_int_get (&slow_job_finalized));

	while (g_main_context_iteration (NULL, FALSE));
	g_string_free (order, TRUE);
	g_object_unref (blocker);
}

typedef struct {
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
} ViewFixture;

static void
process_events (void)
{
	gint i;

	/* Give the render threads a chance to finish */
	for (i = 0; i < 20; i++) {
		while (gtk_events_pending ())
			gtk_main_iteration ();
		ev_job_scheduler_wait ();
	}
	while (gtk_events_pending ())
		gtk_main_iteration ();
}

static gboolean
view_fixture_init (ViewFixture *fixture,
		   const gchar *filename)
{
	GtkWidget *scrolled;

	memset (fixture, 0, sizeof (ViewFixture));

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return FALSE;
	}

#if EV_TEST_HAVE_PDF
	fixture->document = ev_test_load_document_or_fail (filename);
#else
	g_test_skip ("PDF backend not built");
	return FALSE;
#endif

	fixture->model = ev_document_model_new_with_document (fixture->document);
	fixture->view = ev_view_new ();
	ev_view_set_model (EV_VIEW (fixture->view), fixture->model);

	scrolled = gtk_scrolled_window_new (NULL, NULL);
	gtk_container_add (GTK_CONTAINER (scrolled), fixture->view);
	fixture->window = gtk_offscreen_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (fixture->window), 400, 600);
	gtk_container_add (GTK_CONTAINER (fixture->window), scrolled);
	gtk_widget_show_all (fixture->window);
	process_events ();

	return TRUE;
}

static void
view_fixture_clear (ViewFixture *fixture)
{
	g_clear_pointer (&fixture->window, gtk_widget_destroy);
	process_events ();
	g_clear_object (&fixture->model);
	g_clear_object (&fixture->document);
}

static void
test_view_zoom (void)
{
	ViewFixture f;
	EvView *view;
	gdouble scale;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;
	view = EV_VIEW (f.view);

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 1.0);
	process_events ();
	g_assert_true (ev_view_can_zoom_in (view));
	g_assert_true (ev_view_can_zoom_out (view));

	ev_view_zoom_in (view);
	scale = ev_document_model_get_scale (f.model);
	g_assert_cmpfloat (scale, >, 1.0);
	ev_view_zoom_out (view);
	g_assert_cmpfloat_with_epsilon (ev_document_model_get_scale (f.model), 1.0, 0.01);

	ev_document_model_set_scale (f.model, ev_document_model_get_min_scale (f.model));
	process_events ();
	g_assert_false (ev_view_can_zoom_out (view));
	g_assert_true (ev_view_can_zoom_in (view));

	ev_document_model_set_scale (f.model, ev_document_model_get_max_scale (f.model));
	process_events ();
	g_assert_true (ev_view_can_zoom_out (view));
	ev_view_zoom_in (view);
	g_assert_cmpfloat (ev_document_model_get_scale (f.model), ==,
			   ev_document_model_get_max_scale (f.model));
	g_assert_false (ev_view_can_zoom_in (view));

	view_fixture_clear (&f);
}

static void
test_view_sizing (void)
{
	ViewFixture f;
	GdkRectangle area;
	GtkBorder border;
	GtkAllocation allocation;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	gtk_widget_get_allocation (f.view, &allocation);
	g_assert_cmpint (allocation.width, >, 0);

	/* Fitting the width uses the whole width of the view */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FIT_WIDTH);
	process_events ();
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &area, &border));
	g_assert_cmpint (area.width, <=, allocation.width);
	g_assert_cmpint (area.width, >, allocation.width / 2);
	g_assert_cmpfloat (ev_document_model_get_scale (f.model), >, 1.0);

	/* Fitting the page makes it fit in both directions */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FIT_PAGE);
	process_events ();
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &area, &border));
	gtk_widget_get_allocation (f.view, &allocation);
	g_assert_cmpint (area.height, <=, allocation.height);
	g_assert_cmpint (area.width, <=, allocation.width);

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 0.5);
	process_events ();
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 1, &area, &border));
	g_assert_cmpint (area.width - border.left - border.right, ==, 100);
	g_assert_cmpint (area.height - border.top - border.bottom, ==, 150);

	view_fixture_clear (&f);
}

/* Connected with g_signal_connect_swapped(), so it ignores the
 * signal arguments */
static void
count_cb (gint *count)
{
	(*count)++;
}

static void
test_view_selection (void)
{
	ViewFixture f;
	g_autofree gchar *text = NULL;
	gint changed = 0;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	g_signal_connect_swapped (f.view, "selection-changed",
				  G_CALLBACK (count_cb), &changed);
	g_assert_false (ev_view_get_has_selection (EV_VIEW (f.view)));

	ev_view_select_all (EV_VIEW (f.view));
	g_assert_true (ev_view_get_has_selection (EV_VIEW (f.view)));
	g_assert_cmpint (changed, >=, 1);

	text = ev_view_get_selected_text (EV_VIEW (f.view));
	g_assert_nonnull (text);
	g_assert_nonnull (strstr (text, "Evince page one"));
	g_assert_nonnull (strstr (text, "Evince page two"));

	view_fixture_clear (&f);
}

static void
test_view_links (void)
{
	ViewFixture f;
	EvLinkDest *dest;
	EvLinkAction *action;
	EvLink *link;
	gint handled = 0;
	gint external = 0;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	g_signal_connect_swapped (f.view, "handle-link", G_CALLBACK (count_cb), &handled);
	g_signal_connect_swapped (f.view, "external-link", G_CALLBACK (count_cb), &external);

	dest = ev_link_dest_new_page (1);
	action = ev_link_action_new_dest (dest);
	link = ev_link_new ("Page two", action);
	ev_view_handle_link (EV_VIEW (f.view), link);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 1);
	g_assert_cmpint (handled, ==, 1);
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);

	ev_document_model_set_page (f.model, 0);
	dest = ev_link_dest_new_named ("second");
	action = ev_link_action_new_dest (dest);
	link = ev_link_new (NULL, action);
	ev_view_handle_link (EV_VIEW (f.view), link);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 1);
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);

	ev_document_model_set_page (f.model, 0);
	dest = ev_link_dest_new_page_label ("Body");
	action = ev_link_action_new_dest (dest);
	link = ev_link_new (NULL, action);
	ev_view_handle_link (EV_VIEW (f.view), link);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 1);
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);

	/* Other actions are left to the application */
	action = ev_link_action_new_external_uri ("https://www.gnome.org/");
	link = ev_link_new (NULL, action);
	ev_view_handle_link (EV_VIEW (f.view), link);
	g_assert_cmpint (external, ==, 1);
	g_object_unref (link);
	g_object_unref (action);

	/* Links without an action are ignored */
	link = ev_link_new ("Nothing", NULL);
	ev_view_handle_link (EV_VIEW (f.view), link);
	g_assert_cmpint (external, ==, 1);
	g_assert_cmpint (handled, ==, 3);
	g_object_unref (link);

	view_fixture_clear (&f);
}

static void
test_view_layers_link (void)
{
	ViewFixture f;
	EvMappingList *links;
	EvLink *link;
	EvPage *page;
	gint changed = 0;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	g_signal_connect_swapped (f.view, "layers-changed", G_CALLBACK (count_cb), &changed);

	page = ev_document_get_page (f.document, 0);
	links = ev_document_links_get_links (EV_DOCUMENT_LINKS (f.document), page);
	g_object_unref (page);

	/* The SetOCGState link toggles the hidden layer, see test-ev-pdf.c */
	link = ev_mapping_list_get_data (links, 90, 225);
	ev_view_handle_link (EV_VIEW (f.view), link);
	g_assert_cmpint (changed, ==, 1);
	g_assert_true (ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (f.document),
							    ev_link_action_get_toggle_list (ev_link_get_action (link))->data));

	ev_mapping_list_unref (links);
	view_fixture_clear (&f);
}

static void
test_view_find (void)
{
	ViewFixture f;
	EvJob *job;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	/* Without continuous scrolling, results change the current page */
	ev_document_model_set_continuous (f.model, FALSE);
	job = ev_job_find_new (f.document, 0, 2, "Evince", FALSE);
	ev_view_find_started (EV_VIEW (f.view), EV_JOB_FIND (job));
	ev_view_find_set_highlight_search (EV_VIEW (f.view), TRUE);
	while (ev_job_run (job))
		;
	process_events ();
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	ev_view_find_next (EV_VIEW (f.view));
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 1);
	ev_view_find_previous (EV_VIEW (f.view));
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	ev_view_find_set_result (EV_VIEW (f.view), 1, 0);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 1);

	ev_view_find_cancel (EV_VIEW (f.view));
	g_object_unref (job);

	view_fixture_clear (&f);
}

static void
test_view_caret (void)
{
	ViewFixture f;
	gint moved = 0;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	g_assert_true (ev_view_supports_caret_navigation (EV_VIEW (f.view)));
	g_assert_false (ev_view_is_caret_navigation_enabled (EV_VIEW (f.view)));
	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	g_assert_true (ev_view_is_caret_navigation_enabled (EV_VIEW (f.view)));

	g_signal_connect_swapped (f.view, "cursor-moved", G_CALLBACK (count_cb), &moved);
	ev_view_set_caret_cursor_position (EV_VIEW (f.view), 1, 3);
	ev_view_set_caret_cursor_position (EV_VIEW (f.view), 1, 3);
	g_assert_cmpint (moved, ==, 1);

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), FALSE);
	g_assert_false (ev_view_is_caret_navigation_enabled (EV_VIEW (f.view)));

	view_fixture_clear (&f);
}

static gboolean
page_is_in_view (ViewFixture *f,
		 gint         page)
{
	GtkAdjustment *vadjustment;
	GdkRectangle   area;
	GtkBorder      border;
	gdouble        value;

	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f->view));
	value = gtk_adjustment_get_value (vadjustment);
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f->view), page, &area, &border));

	return area.y < value + gtk_adjustment_get_page_size (vadjustment) &&
		area.y + area.height > value;
}

/* Issue #1675: a screen reader moves the caret while it reads, but the
 * view stayed where it was */
static void
test_view_caret_accessible_scrolls (void)
{
	ViewFixture f;
	AtkObject  *page;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	process_events ();
	g_assert_true (page_is_in_view (&f, 0));
	g_assert_false (page_is_in_view (&f, 2));

	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (f.view), 2);
	g_assert_true (atk_text_set_caret_offset (ATK_TEXT (page), 25));
	process_events ();
	g_assert_cmpint (atk_text_get_caret_offset (ATK_TEXT (page)), ==, 25);
	g_assert_true (page_is_in_view (&f, 2));
	g_object_unref (page);

	/* Also when the view shows one page at a time */
	ev_document_model_set_continuous (f.model, FALSE);
	ev_document_model_set_page (f.model, 0);
	process_events ();
	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (f.view), 1);
	g_assert_true (atk_text_set_caret_offset (ATK_TEXT (page), 25));
	process_events ();
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 1);
	g_object_unref (page);

	view_fixture_clear (&f);
}

/* Issue #1679: the caret stayed where it was after a search found a word
 * on another page */
static void
test_view_caret_find (void)
{
	ViewFixture f;
	EvJob      *job;
	AtkObject  *page;
	gint        moved = 0;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	process_events ();
	g_signal_connect_swapped (f.view, "cursor-moved", G_CALLBACK (count_cb), &moved);

	job = ev_job_find_new (f.document, 0, 3, "needle", FALSE);
	ev_view_find_search_changed (EV_VIEW (f.view));
	ev_view_find_started (EV_VIEW (f.view), EV_JOB_FIND (job));
	while (ev_job_run (job))
		;
	process_events ();
	ev_view_find_next (EV_VIEW (f.view));
	process_events ();

	/* "Page two, line one\nThe needle" */
	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (f.view), 1);
	g_assert_cmpint (atk_text_get_caret_offset (ATK_TEXT (page)), ==, 23);
	g_object_unref (page);

	/* Which the shell saves, and the accessible tells screen readers */
	g_assert_cmpint (moved, ==, 1);

	ev_view_find_cancel (EV_VIEW (f.view));
	g_object_unref (job);
	view_fixture_clear (&f);
}

static gint
caret_page (ViewFixture *f)
{
	AtkObject *view_accessible = gtk_widget_get_accessible (f->view);
	gint       page;
	gint       found = -1;

	for (page = 0; page < atk_object_get_n_accessible_children (view_accessible); page++) {
		AtkObject *accessible = atk_object_ref_accessible_child (view_accessible, page);

		if (atk_text_get_caret_offset (ATK_TEXT (accessible)) >= 0) {
			g_assert_cmpint (found, ==, -1);
			found = page;
		}
		g_object_unref (accessible);
	}

	return found;
}

/* Issue #453: after going to another page, the caret stayed on the page it
 * was, and moving it brought the view back there */
static void
test_view_caret_goto_page (void)
{
	ViewFixture   f;
	EvLinkDest   *dest;
	EvLinkAction *action;
	EvLink       *link;
	AtkObject    *page;
	gint          moved = 0;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	ev_view_set_caret_cursor_position (EV_VIEW (f.view), 0, 5);
	process_events ();
	g_assert_cmpint (caret_page (&f), ==, 0);
	g_signal_connect_swapped (f.view, "cursor-moved", G_CALLBACK (count_cb), &moved);

	/* As the thumbnails do */
	ev_document_model_set_page (f.model, 2);
	process_events ();
	g_assert_cmpint (caret_page (&f), ==, 2);
	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (f.view), 2);
	g_assert_cmpint (atk_text_get_caret_offset (ATK_TEXT (page)), ==, 0);
	g_object_unref (page);
	g_assert_cmpint (moved, ==, 1);

	/* As "Go to page" does */
	dest = ev_link_dest_new_page_label ("2");
	action = ev_link_action_new_dest (dest);
	link = ev_link_new (NULL, action);
	ev_view_handle_link (EV_VIEW (f.view), link);
	process_events ();
	g_assert_cmpint (caret_page (&f), ==, 1);
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);

	/* And a link to a position on a page */
	dest = ev_link_dest_new_xyz (0, 10, 280, 1, TRUE, TRUE, FALSE);
	action = ev_link_action_new_dest (dest);
	link = ev_link_new (NULL, action);
	ev_view_handle_link (EV_VIEW (f.view), link);
	process_events ();
	g_assert_cmpint (caret_page (&f), ==, 0);
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);

	view_fixture_clear (&f);
}

static void
page_scroll (ViewFixture  *f,
	     GtkScrollType scroll)
{
	g_signal_emit_by_name (f->view, "scroll", scroll, GTK_ORIENTATION_VERTICAL);
	process_events ();
}

/* Issue #365: Page Up and Page Down scrolled, but left the caret where it
 * was, out of the view */
static void
test_view_caret_page_keys (void)
{
	ViewFixture f;
	gint        page;
	gint        moved = 0;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	ev_view_set_caret_cursor_position (EV_VIEW (f.view), 0, 0);
	process_events ();
	g_signal_connect_swapped (f.view, "cursor-moved", G_CALLBACK (count_cb), &moved);

	page = caret_page (&f);
	while (page < 2) {
		page_scroll (&f, GTK_SCROLL_PAGE_FORWARD);
		g_assert_cmpint (moved, >, 0);
		g_assert_cmpint (caret_page (&f), >=, page);
		page = caret_page (&f);
		g_assert_true (page_is_in_view (&f, page));
		moved = 0;
	}

	while (page > 0) {
		page_scroll (&f, GTK_SCROLL_PAGE_BACKWARD);
		g_assert_cmpint (moved, >, 0);
		g_assert_cmpint (caret_page (&f), <=, page);
		page = caret_page (&f);
		g_assert_true (page_is_in_view (&f, page));
		moved = 0;
	}

	view_fixture_clear (&f);
}

static void
test_view_misc (void)
{
	ViewFixture f;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	ev_view_set_loading (EV_VIEW (f.view), TRUE);
	g_assert_true (ev_view_is_loading (EV_VIEW (f.view)));
	ev_view_set_loading (EV_VIEW (f.view), FALSE);
	G_GNUC_END_IGNORE_DEPRECATIONS
	g_assert_false (ev_view_is_loading (EV_VIEW (f.view)));

	g_assert_true (ev_view_get_allow_links_change_zoom (EV_VIEW (f.view)));
	ev_view_set_allow_links_change_zoom (EV_VIEW (f.view), FALSE);
	g_assert_false (ev_view_get_allow_links_change_zoom (EV_VIEW (f.view)));

	ev_view_set_enable_spellchecking (EV_VIEW (f.view), TRUE);
	g_assert_true (ev_view_get_enable_spellchecking (EV_VIEW (f.view)));

	/* ev_view_set_page_cache_size() and rotations are not tested: they
	 * query the monitor of the window, which GDK cannot do for
	 * offscreen ones */

	/* Layout changes keep the view usable */
	ev_document_model_set_page_layout (f.model, EV_PAGE_LAYOUT_DUAL);
	ev_document_model_set_continuous (f.model, FALSE);
	ev_document_model_set_inverted_colors (f.model, TRUE);
	process_events ();
	ev_view_reload (EV_VIEW (f.view));
	process_events ();
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	ev_view_hide_cursor (EV_VIEW (f.view));
	ev_view_show_cursor (EV_VIEW (f.view));

	view_fixture_clear (&f);
}

/* Issue #1730: a click outside the pages cancels adding an annotation, and
 * the toolbar needs "annot-cancel-add" to release its button.
 */
static void
test_view_add_annotation_outside_page (void)
{
	ViewFixture f;
	GdkEvent *event;
	GdkSeat *seat;
	GdkRectangle area;
	GtkBorder border;
	gint cancelled = 0;
	gboolean handled = FALSE;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 0.5);
	process_events ();
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &area, &border));
	g_assert_cmpint (area.x, >, 2);

	g_signal_connect_swapped (f.view, "annot-cancel-add",
				  G_CALLBACK (count_cb), &cancelled);
	ev_view_begin_add_annotation (EV_VIEW (f.view), EV_ANNOTATION_TYPE_TEXT);

	seat = gdk_display_get_default_seat (gtk_widget_get_display (f.view));
	event = gdk_event_new (GDK_BUTTON_PRESS);
	event->button.window = g_object_ref (gtk_widget_get_window (f.view));
	event->button.time = GDK_CURRENT_TIME;
	event->button.button = 1;
	event->button.x = 1;
	event->button.y = 1;
	gdk_event_set_device (event, gdk_seat_get_pointer (seat));
	g_signal_emit_by_name (f.view, "button-press-event", event, &handled);
	gdk_event_free (event);

	g_assert_true (handled);
	g_assert_cmpint (cancelled, ==, 1);

	view_fixture_clear (&f);
}

/* Rotation restored from the metadata before the document is set: the
 * view has no pixbuf cache yet, so it must not clear the selection */
static void
test_view_rotation_before_document (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *view;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	model = ev_document_model_new ();
	view = g_object_ref_sink (ev_view_new ());
	ev_view_set_model (EV_VIEW (view), model);

	ev_document_model_set_rotation (model, 90);

	document = load_shapes_or_skip ();
	if (document != NULL) {
		ev_document_model_set_document (model, document);
		g_assert_cmpint (ev_document_model_get_rotation (model), ==, 90);
		g_object_unref (document);
	}

	gtk_widget_destroy (view);
	g_object_unref (view);
	g_object_unref (model);
}

static void
test_print_operation (void)
{
	EvDocument *document;
	EvPrintOperation *op;
	GtkPrintSettings *settings;
	GtkPageSetup *setup;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (!document)
		return;

	g_assert_true (ev_print_operation_exists_for_document (document));
	op = ev_print_operation_new (document);
	g_assert_nonnull (op);

	ev_print_operation_set_job_name (op, "Evince test");
	g_assert_cmpstr (ev_print_operation_get_job_name (op), ==, "Evince test");

	settings = gtk_print_settings_new ();
	gtk_print_settings_set_n_copies (settings, 2);
	ev_print_operation_set_print_settings (op, settings);
	g_assert_cmpint (gtk_print_settings_get_n_copies (ev_print_operation_get_print_settings (op)),
			 ==, 2);
	g_object_unref (settings);

	setup = gtk_page_setup_new ();
	gtk_page_setup_set_orientation (setup, GTK_PAGE_ORIENTATION_LANDSCAPE);
	ev_print_operation_set_default_page_setup (op, setup);
	g_assert_cmpint (gtk_page_setup_get_orientation (ev_print_operation_get_default_page_setup (op)),
			 ==, GTK_PAGE_ORIENTATION_LANDSCAPE);
	g_object_unref (setup);

	ev_print_operation_set_current_page (op, 1);
	ev_print_operation_set_embed_page_setup (op, TRUE);
	g_assert_true (ev_print_operation_get_embed_page_setup (op));
	g_assert_cmpfloat (ev_print_operation_get_progress (op), ==, 0);

	g_object_unref (op);
	g_object_unref (document);
}

static gboolean
timeout_cb (gpointer user_data)
{
	gboolean *timed_out = user_data;

	*timed_out = TRUE;

	return G_SOURCE_REMOVE;
}

#if GTKUNIXPRINT_ENABLED
typedef struct {
	GtkWidget *print_dialog;
	GtkWidget *message_dialog;
} PrintDialogs;

static void
find_print_dialogs_cb (gpointer data,
		       gpointer user_data)
{
	PrintDialogs *dialogs = user_data;

	if (GTK_IS_PRINT_UNIX_DIALOG (data))
		dialogs->print_dialog = data;
	else if (GTK_IS_MESSAGE_DIALOG (data))
		dialogs->message_dialog = data;
}

static void
find_print_dialogs (PrintDialogs *dialogs)
{
	GList *toplevels;

	toplevels = gtk_window_list_toplevels ();
	g_list_foreach (toplevels, find_print_dialogs_cb, dialogs);
	g_list_free (toplevels);
}

/* Opens the print dialog of @op, to print to @output_uri. Returns FALSE, and
 * skips the test, when GTK cannot print to a file */
static gboolean
open_print_dialog (EvPrintOperation *op,
		   GtkPrintSettings *settings,
		   const gchar      *output_uri,
		   PrintDialogs     *dialogs)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	/* Keep the tests away from the real printers */
	g_object_set (gtk_settings_get_default (), "gtk-print-backends", "file", NULL);
	gtk_print_settings_set_printer (settings, "Print to File");
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, output_uri);
	ev_print_operation_set_print_settings (op, settings);
	ev_print_operation_run (op, NULL);

	find_print_dialogs (dialogs);
	g_assert_nonnull (dialogs->print_dialog);

	/* The printers are listed asynchronously */
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out &&
	       gtk_print_unix_dialog_get_selected_printer (GTK_PRINT_UNIX_DIALOG (dialogs->print_dialog)) == NULL)
		g_main_context_iteration (NULL, TRUE);
	if (timed_out) {
		g_test_skip ("No \"Print to File\" printer");
		return FALSE;
	}
	g_source_remove (timeout_id);

	return TRUE;
}

static void
count_status_cb (EvPrintOperation *op,
		 gint             *n_status)
{
	(*n_status)++;
}

/* A page range past the last page was accepted, and the export loop then
 * asked for pages past the end of the document: it crashed or never ended,
 * depending on the backend */
static void
test_print_export_range_past_end (gconstpointer data)
{
	const gchar      *filename = data;
	EvDocument       *document;
	EvPrintOperation *op;
	GtkPrintSettings *settings;
	GtkPageRange      range;
	PrintDialogs      dialogs = { NULL, NULL };
	gboolean          timed_out = FALSE;
	gint              n_status = 0;
	guint             timeout_id;
	gchar            *output, *uri;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document (filename, NULL);
	if (document == NULL) {
		g_test_skip ("Backend not available");
		return;
	}

	g_setenv ("EV_PRINT", "export", TRUE);
	op = ev_print_operation_new (document);
	g_unsetenv ("EV_PRINT");
	g_assert_nonnull (op);

	output = g_build_filename (g_get_tmp_dir (), "test-ev-view-print-XXXXXX", NULL);
	g_close (g_mkstemp (output), NULL);
	g_unlink (output);
	uri = g_filename_to_uri (output, NULL, NULL);

	range.start = ev_document_get_n_pages (document) + 2;
	range.end = range.start;
	settings = gtk_print_settings_new ();
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "ps");
	gtk_print_settings_set_print_pages (settings, GTK_PRINT_PAGES_RANGES);
	gtk_print_settings_set_page_ranges (settings, &range, 1);

	g_signal_connect (op, "status-changed", G_CALLBACK (count_status_cb), &n_status);
	if (!open_print_dialog (op, settings, uri, &dialogs))
		goto out;

	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);

	/* The selection is rejected with a message, and nothing is exported */
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && dialogs.message_dialog == NULL && n_status < 50) {
		g_main_context_iteration (NULL, TRUE);
		find_print_dialogs (&dialogs);
	}
	if (!timed_out)
		g_source_remove (timeout_id);
	g_assert_cmpint (n_status, ==, 0);
	g_assert_nonnull (dialogs.message_dialog);
	gtk_widget_destroy (dialogs.message_dialog);

out:
	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_CANCEL);
	g_object_unref (settings);
	g_object_unref (op);
	g_object_unref (document);
	g_unlink (output);
	g_free (output);
	g_free (uri);
}

static void
print_done_cb (EvPrintOperation       *op,
	       GtkPrintOperationResult result,
	       gint                   *done)
{
	*done = result;
}

/* A DVI document cannot be printed without dvipdfm: it must be reported,
 * instead of printing an empty file */
static void
test_print_export_failed (void)
{
	g_autofree gchar *path = g_strdup (g_getenv ("PATH"));
	g_autofree gchar *dir = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *uri = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument       *document;
	EvPrintOperation *op;
	GtkPrintSettings *settings;
	PrintDialogs      dialogs = { NULL, NULL };
	gboolean          timed_out = FALSE;
	gint              done = -1;
	guint             timeout_id;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document ("shapes.dvi", NULL);
	if (document == NULL) {
		g_test_skip ("Backend not available");
		return;
	}

	dir = g_dir_make_tmp ("test-ev-view-print-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "output.pdf", NULL);
	uri = g_filename_to_uri (output, NULL, NULL);

	op = ev_print_operation_new (document);
	g_signal_connect (op, "done", G_CALLBACK (print_done_cb), &done);
	settings = gtk_print_settings_new ();
	if (!open_print_dialog (op, settings, uri, &dialogs)) {
		gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_CANCEL);
		goto out;
	}

	g_setenv ("PATH", dir, TRUE);
	g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "Error: *dvipdfm*");
	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && done == -1)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);
	g_setenv ("PATH", path, TRUE);
	g_test_assert_expected_messages ();

	g_assert_cmpint (done, ==, GTK_PRINT_OPERATION_RESULT_ERROR);
	ev_print_operation_get_error (op, &error);
	g_assert_error (error, GTK_PRINT_ERROR, GTK_PRINT_ERROR_GENERAL);
	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

out:
	g_object_unref (settings);
	g_object_unref (op);
	g_object_unref (document);
	g_rmdir (dir);
}
#endif /* GTKUNIXPRINT_ENABLED */

static GtkWidget *
create_view_window (EvDocumentModel *model,
		    GtkWidget      **view)
{
	GtkWidget *window;
	GtkWidget *scrolled_window;

	window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size (GTK_WINDOW (window), 600, 800);
	scrolled_window = gtk_scrolled_window_new (NULL, NULL);
	*view = ev_view_new ();
	ev_view_set_model (EV_VIEW (*view), model);
	gtk_container_add (GTK_CONTAINER (scrolled_window), *view);
	gtk_container_add (GTK_CONTAINER (window), scrolled_window);
	gtk_widget_show_all (window);

	return window;
}

/* The accessible of the page has children once the page data is loaded */
static gboolean
wait_for_page_accessible (GtkWidget *view)
{
	AtkObject *page;
	gboolean   timed_out = FALSE;
	guint      timeout_id;

	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), 0);
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out) {
		if (atk_object_get_n_accessible_children (page) > 0) {
			g_source_remove (timeout_id);
			break;
		}
		g_main_context_iteration (NULL, TRUE);
	}
	g_object_unref (page);

	return !timed_out;
}

/* The form fields of the page are loaded in a thread, so keep trying */
static gboolean
focus_next_form_field (GtkWidget *view)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out) {
		if (gtk_widget_child_focus (view, GTK_DIR_TAB_FORWARD)) {
			g_source_remove (timeout_id);
			return TRUE;
		}
		g_main_context_iteration (NULL, TRUE);
	}

	return FALSE;
}

/* Issues #2124, #2128 and #1948: after the document changed (e.g. on
 * reload), the view and its accessible kept pointers to the focused element
 * of the previous document.
 */
static void
test_view_focus_document_changed (void)
{
	EvDocument *document;
	EvDocument *other;
	EvDocumentModel *model;
	GtkWidget *window;
	GtkWidget *view;
	GLogLevelFlags fatal_mask;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-features.pdf");
	other = ev_test_load_document_or_fail ("test-features.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	/* The square annotation of test-features.pdf is not implemented */
	fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	model = ev_document_model_new_with_document (document);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));
	g_assert_true (focus_next_form_field (view));

	ev_document_model_set_document (model, other);

	/* Activating uses the focused element of the view, and moving the
	 * focus the one of the accessible */
	g_signal_emit_by_name (view, "activate");
	g_assert_true (focus_next_form_field (view));

	gtk_widget_destroy (window);
	g_object_unref (model);
	g_object_unref (other);
	g_object_unref (document);

	g_log_set_always_fatal (fatal_mask);
}

static void
find_entry_cb (GtkWidget *widget,
	       gpointer   data)
{
	GtkWidget **entry = data;

	if (GTK_IS_ENTRY (widget))
		*entry = widget;
}

/* Focus the text field of test-features.pdf through its accessible, which
 * adds a GtkEntry to the view */
static GtkWidget *
focus_text_form_field (GtkWidget *view)
{
	AtkObject *page;
	GtkWidget *entry = NULL;
	gint       i;

	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), 0);
	for (i = 0; i < atk_object_get_n_accessible_children (page); i++) {
		AtkObject *child = atk_object_ref_accessible_child (page, i);

		if (atk_object_get_role (child) == ATK_ROLE_ENTRY)
			atk_component_grab_focus (ATK_COMPONENT (child));
		g_object_unref (child);
	}
	g_object_unref (page);

	gtk_container_foreach (GTK_CONTAINER (view), find_entry_cb, &entry);

	return entry;
}

static GtkWidget *
create_form_field_view (EvDocument       *document,
			EvDocumentModel **model)
{
	GtkWidget *view;

	*model = ev_document_model_new_with_document (document);
	create_view_window (*model, &view);
	g_assert_true (wait_for_page_accessible (view));

	return view;
}

/* A "changed" signal that does not change the text leaked it */
static void
test_view_form_field_text_unchanged (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *view;
	GtkWidget       *entry;
	GLogLevelFlags   fatal_mask;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-features.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	/* The square annotation of test-features.pdf is not implemented */
	fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	view = create_form_field_view (document, &model);
	entry = focus_text_form_field (view);
	g_assert_nonnull (entry);

	gtk_entry_set_text (GTK_ENTRY (entry), "Other");
	g_signal_emit_by_name (entry, "changed");
	g_signal_emit_by_name (entry, "changed");

	gtk_widget_destroy (gtk_widget_get_toplevel (view));
	g_object_unref (model);
	g_object_unref (document);

	g_log_set_always_fatal (fatal_mask);
}

/* An edit that only changed the case of the text was not saved */
static void
test_view_form_field_text_case (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	EvFormField     *field;
	GtkWidget       *view;
	GtkWidget       *entry;
	GLogLevelFlags   fatal_mask;
	gchar           *text;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-features.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	view = create_form_field_view (document, &model);
	entry = focus_text_form_field (view);
	g_assert_nonnull (entry);
	field = g_object_ref (g_object_get_data (G_OBJECT (entry), "form-field"));

	gtk_entry_set_text (GTK_ENTRY (entry), "evince");
	gtk_entry_set_text (GTK_ENTRY (entry), "EVINCE");

	/* Destroying the entry saves the field */
	gtk_widget_destroy (entry);

	text = ev_document_forms_form_field_text_get_text (EV_DOCUMENT_FORMS (document),
							   field);
	g_assert_cmpstr (text, ==, "EVINCE");
	g_free (text);

	gtk_widget_destroy (gtk_widget_get_toplevel (view));
	g_object_unref (field);
	g_object_unref (model);
	g_object_unref (document);

	g_log_set_always_fatal (fatal_mask);
}

static gint
compare_x (gconstpointer a,
	   gconstpointer b)
{
	gint ax, bx, y, width, height;

	atk_component_get_extents (ATK_COMPONENT (*(AtkObject **)a), &ax, &y,
				   &width, &height, ATK_XY_WINDOW);
	atk_component_get_extents (ATK_COMPONENT (*(AtkObject **)b), &bx, &y,
				   &width, &height, ATK_XY_WINDOW);

	return ax - bx;
}

/* The radio buttons of the first page of test-a11y.pdf, left to right */
static GPtrArray *
ref_radio_accessibles (GtkWidget *view)
{
	GPtrArray *radios = g_ptr_array_new_with_free_func (g_object_unref);
	AtkObject *page;
	gint       i;

	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), 0);
	for (i = 0; i < atk_object_get_n_accessible_children (page); i++) {
		AtkObject *child = atk_object_ref_accessible_child (page, i);

		if (atk_object_get_role (child) == ATK_ROLE_RADIO_BUTTON)
			g_ptr_array_add (radios, child);
		else
			g_object_unref (child);
	}
	g_object_unref (page);
	g_ptr_array_sort (radios, compare_x);

	return radios;
}

/* Like pressing Space on the button */
static void
activate_radio (GtkWidget *view,
		GPtrArray *radios,
		guint      index)
{
	atk_component_grab_focus (ATK_COMPONENT (g_ptr_array_index (radios, index)));
	g_signal_emit_by_name (view, "activate");
	process_events ();
}

static void
assert_radio_checked (GPtrArray *radios,
		      guint      checked)
{
	guint i;

	for (i = 0; i < radios->len; i++) {
		AtkStateSet *states = atk_object_ref_state_set (g_ptr_array_index (radios, i));

		g_assert_cmpint (atk_state_set_contains_state (states, ATK_STATE_CHECKED), ==,
				 i == checked);
		g_object_unref (states);
	}
}

static GPtrArray *
create_radio_view (EvDocument       **document,
		   EvDocumentModel  **model,
		   GtkWidget        **view)
{
	GPtrArray *radios;

	*document = ev_test_load_document_or_fail ("test-a11y.pdf");
	*model = ev_document_model_new_with_document (*document);
	create_view_window (*model, view);
	g_assert_true (wait_for_page_accessible (*view));
	radios = ref_radio_accessibles (*view);
	g_assert_cmpuint (radios->len, ==, 3);

	return radios;
}

/* Issue #1509: choosing a radio button again, after another one of its
 * group, printed criticals: its accessible state did not change, and the
 * accessible lost the states it compares with */
static void
test_view_form_field_radio_again (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *view;
	GPtrArray       *radios;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}
#if !EV_TEST_HAVE_PDF
	g_test_skip ("PDF backend not built");
	return;
#else
	radios = create_radio_view (&document, &model, &view);

	activate_radio (view, radios, 1);
	activate_radio (view, radios, 0);
	activate_radio (view, radios, 1);
	activate_radio (view, radios, 2);
	activate_radio (view, radios, 1);

	g_ptr_array_unref (radios);
	gtk_widget_destroy (gtk_widget_get_toplevel (view));
	g_object_unref (model);
	g_object_unref (document);
#endif
}

/* Choosing a radio button left the others of its group checked */
static void
test_view_form_field_radio_checked (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *view;
	GPtrArray       *radios;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}
#if !EV_TEST_HAVE_PDF
	g_test_skip ("PDF backend not built");
	return;
#else
	radios = create_radio_view (&document, &model, &view);
	assert_radio_checked (radios, 0);

	activate_radio (view, radios, 1);
	assert_radio_checked (radios, 1);
	activate_radio (view, radios, 2);
	assert_radio_checked (radios, 2);
	activate_radio (view, radios, 0);
	assert_radio_checked (radios, 0);
	activate_radio (view, radios, 0);
	assert_radio_checked (radios, 0);

	g_ptr_array_unref (radios);
	gtk_widget_destroy (gtk_widget_get_toplevel (view));
	g_object_unref (model);
	g_object_unref (document);
#endif
}

static void
query_accessible (AtkObject *accessible)
{
	AtkStateSet *states;
	gint         x, y, width, height;
	gint         i;

	AtkRelationSet *relations;

	states = atk_object_ref_state_set (accessible);
	g_clear_object (&states);
	atk_object_get_name (accessible);
	atk_object_get_index_in_parent (accessible);
	atk_object_get_n_accessible_children (accessible);
	relations = atk_object_ref_relation_set (accessible);
	g_clear_object (&relations);

	if (ATK_IS_COMPONENT (accessible))
		atk_component_get_extents (ATK_COMPONENT (accessible), &x, &y,
					   &width, &height, ATK_XY_WINDOW);
	if (ATK_IS_TEXT (accessible)) {
		g_free (atk_text_get_text (ATK_TEXT (accessible), 0, -1));
		atk_text_get_caret_offset (ATK_TEXT (accessible));
		atk_text_get_character_count (ATK_TEXT (accessible));
		atk_text_get_n_selections (ATK_TEXT (accessible));
		atk_text_get_offset_at_point (ATK_TEXT (accessible), 10, 10, ATK_XY_WINDOW);
	}
	if (ATK_IS_ACTION (accessible)) {
		for (i = 0; i < atk_action_get_n_actions (ATK_ACTION (accessible)); i++)
			atk_action_get_name (ATK_ACTION (accessible), i);
	}
}

/* atk_hyperlink_impl_get_hyperlink() returns a reference, which the
 * caller releases */
static void
test_view_accessible_link_hyperlink (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	AtkObject       *page;
	gint             i, n_links = 0;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}
#if !EV_TEST_HAVE_PDF
	g_test_skip ("PDF backend not built");
	return;
#else
	document = ev_test_load_document_or_fail ("test-more.pdf");
	model = ev_document_model_new_with_document (document);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));

	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), 0);
	for (i = 0; i < atk_object_get_n_accessible_children (page); i++) {
		AtkObject    *child = atk_object_ref_accessible_child (page, i);
		AtkHyperlink *link;

		if (ATK_IS_HYPERLINK_IMPL (child)) {
			link = atk_hyperlink_impl_get_hyperlink (ATK_HYPERLINK_IMPL (child));
			g_assert_true (atk_hyperlink_get_object (link, 0) == child);
			g_object_unref (link);
			n_links++;
		}
		g_object_unref (child);
	}
	g_assert_cmpint (n_links, >, 0);
	g_object_unref (page);

	gtk_widget_destroy (window);
	process_events ();
	g_object_unref (model);
	g_object_unref (document);
#endif
}

/* A screen reader can still ask the accessibles of a view about it after the
 * view is destroyed */
static void
test_view_accessible_dead_view (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	GPtrArray       *accessibles;
	AtkObject       *view_accessible;
	gint             i, j;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}
#if !EV_TEST_HAVE_PDF
	g_test_skip ("PDF backend not built");
	return;
#else
	document = ev_test_load_document_or_fail ("test-more.pdf");
	model = ev_document_model_new_with_document (document);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));

	accessibles = g_ptr_array_new_with_free_func (g_object_unref);
	view_accessible = g_object_ref (gtk_widget_get_accessible (view));
	g_ptr_array_add (accessibles, view_accessible);
	for (i = 0; i < atk_object_get_n_accessible_children (view_accessible); i++) {
		AtkObject *page = atk_object_ref_accessible_child (view_accessible, i);

		g_ptr_array_add (accessibles, page);
		for (j = 0; j < atk_object_get_n_accessible_children (page); j++)
			g_ptr_array_add (accessibles, atk_object_ref_accessible_child (page, j));
	}
	g_assert_cmpuint (accessibles->len, >, 3);

	gtk_widget_destroy (window);
	process_events ();

	for (i = 0; i < accessibles->len; i++)
		query_accessible (g_ptr_array_index (accessibles, i));

	g_ptr_array_unref (accessibles);
	g_object_unref (model);
	g_object_unref (document);
#endif
}

static void
motion_at (GtkWidget *view,
	   gdouble    x,
	   gdouble    y)
{
	GdkEvent *event;
	GdkSeat  *seat;

	seat = gdk_display_get_default_seat (gtk_widget_get_display (view));
	event = gdk_event_new (GDK_MOTION_NOTIFY);
	event->motion.window = g_object_ref (gtk_widget_get_window (view));
	event->motion.time = GDK_CURRENT_TIME;
	event->motion.x = x;
	event->motion.y = y;
	gdk_event_set_device (event, gdk_seat_get_pointer (seat));
	gtk_main_do_event (event);
	gdk_event_free (event);
}

/* Issue #2124: the link preview read the page offsets of page -1 for links
 * whose destination has no valid page.
 */
static void
test_view_link_preview_invalid_dest (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *window;
	GtkWidget *view;
	GdkRectangle page_area;
	GtkBorder border;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-bad-links.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));

	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	/* Named destination that does not exist */
	motion_at (view, page_area.x + border.left + 50, page_area.y + border.top + 150);
	/* Explicit destination to an object that is not a page */
	motion_at (view, page_area.x + border.left + 150, page_area.y + border.top + 150);

	gtk_widget_destroy (window);
	g_object_unref (model);
	g_object_unref (document);
}

static void
run_main_loop_for (guint ms)
{
	gboolean timed_out = FALSE;

	g_timeout_add (ms, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
}

/* The link preview is shown after a delay, which was not removed when the
 * view was destroyed */
static void
test_view_link_preview_destroyed (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	EvMappingList   *links;
	EvMapping       *mapping = NULL;
	EvPage          *page;
	GtkWidget       *window;
	GtkWidget       *view;
	GdkRectangle     page_area;
	GtkBorder        border;
	GList           *l;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-links.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	page = ev_document_get_page (document, 0);
	links = ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page);
	g_object_unref (page);
	for (l = ev_mapping_list_get_list (links); l != NULL; l = l->next) {
		EvLinkAction *action = ev_link_get_action (EV_LINK (((EvMapping *) l->data)->data));

		if (action != NULL &&
		    ev_link_action_get_action_type (action) == EV_LINK_ACTION_TYPE_GOTO_DEST) {
			mapping = l->data;
			break;
		}
	}
	g_assert_nonnull (mapping);

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	motion_at (view,
		   page_area.x + border.left + (mapping->area.x1 + mapping->area.x2) / 2,
		   page_area.y + border.top + (mapping->area.y1 + mapping->area.y2) / 2);

	gtk_widget_destroy (window);
	run_main_loop_for (500);

	g_object_unref (model);
	ev_mapping_list_unref (links);
	g_object_unref (document);
}

/* A document of two pages, with a link on the first page to the second
 * one, which cannot be rendered */
typedef struct {
	EvDocument parent;
} TestNoRenderDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestNoRenderDocumentClass;

GType test_no_render_document_get_type (void);

static void test_no_render_document_links_init (EvDocumentLinksInterface *iface);

G_DEFINE_TYPE_WITH_CODE (TestNoRenderDocument, test_no_render_document, EV_TYPE_DOCUMENT,
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_LINKS,
						test_no_render_document_links_init))

#define NO_RENDER_PAGE_WIDTH  200
#define NO_RENDER_PAGE_HEIGHT 300

static gboolean
test_no_render_load_stream (EvDocument          *document,
			    GInputStream        *stream,
			    EvDocumentLoadFlags  flags,
			    GCancellable        *cancellable,
			    GError             **error)
{
	return TRUE;
}

static gint
test_no_render_get_n_pages (EvDocument *document)
{
	return 2;
}

static void
test_no_render_get_page_size (EvDocument *document,
			      EvPage     *page,
			      double     *width,
			      double     *height)
{
	*width = NO_RENDER_PAGE_WIDTH;
	*height = NO_RENDER_PAGE_HEIGHT;
}

static cairo_surface_t *
test_no_render_render (EvDocument      *document,
		       EvRenderContext *rc)
{
	cairo_surface_t *surface;
	cairo_t *cr;
	gint width, height;

	if (rc->page->index != 0)
		return NULL;

	ev_render_context_compute_transformed_size (rc,
						    NO_RENDER_PAGE_WIDTH,
						    NO_RENDER_PAGE_HEIGHT,
						    &width, &height);
	surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
	cr = cairo_create (surface);
	cairo_set_source_rgb (cr, 1., 1., 1.);
	cairo_paint (cr);
	cairo_destroy (cr);

	return surface;
}

static void
test_no_render_document_init (TestNoRenderDocument *self)
{
}

static void
test_no_render_document_class_init (TestNoRenderDocumentClass *klass)
{
	EvDocumentClass *document_class = EV_DOCUMENT_CLASS (klass);

	document_class->load_stream = test_no_render_load_stream;
	document_class->get_n_pages = test_no_render_get_n_pages;
	document_class->get_page_size = test_no_render_get_page_size;
	document_class->render = test_no_render_render;
}

static EvMappingList *
test_no_render_get_links (EvDocumentLinks *links,
			  EvPage          *page)
{
	EvLinkDest *dest;
	EvLinkAction *action;
	EvMapping *mapping;

	if (page->index != 0)
		return ev_mapping_list_new (page->index, NULL, g_object_unref);

	dest = ev_link_dest_new_page (1);
	action = ev_link_action_new_dest (dest);
	mapping = g_new (EvMapping, 1);
	mapping->area.x1 = 10;
	mapping->area.y1 = 10;
	mapping->area.x2 = 100;
	mapping->area.y2 = 50;
	mapping->data = ev_link_new ("To page 2", action);
	g_object_unref (action);
	g_object_unref (dest);

	return ev_mapping_list_new (0, g_list_prepend (NULL, mapping), g_object_unref);
}

static void
test_no_render_document_links_init (EvDocumentLinksInterface *iface)
{
	iface->get_links = test_no_render_get_links;
}

/* When the thumbnail of the link preview failed, the popover was removed
 * but not the delay to show it, which then showed a NULL popover */
static void
test_view_link_preview_failed_thumbnail (void)
{
	g_autoptr(GInputStream) stream = NULL;
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	GdkRectangle     page_area;
	GtkBorder        border;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = g_object_new (test_no_render_document_get_type (), NULL);
	stream = g_memory_input_stream_new ();
	g_assert_true (ev_document_load_stream (document, stream,
						EV_DOCUMENT_LOAD_FLAG_NONE,
						NULL, NULL));

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	motion_at (view, page_area.x + border.left + 50, page_area.y + border.top + 30);
	run_main_loop_for (1000);

	gtk_widget_destroy (window);
	run_main_loop_for (100);

	g_object_unref (model);
	g_object_unref (document);
}

/* Resizing after a zoom takes several frames, slower under ASan: wait
 * until the adjustment does not change for a while */
static void
wait_for_adjustment_settled (GtkAdjustment *adjustment)
{
	gint i;

	process_events ();
	for (i = 0; i < 50; i++) {
		gdouble value = gtk_adjustment_get_value (adjustment);
		gdouble upper = gtk_adjustment_get_upper (adjustment);
		gdouble page_size = gtk_adjustment_get_page_size (adjustment);

		run_main_loop_for (100);
		if (value == gtk_adjustment_get_value (adjustment) &&
		    upper == gtk_adjustment_get_upper (adjustment) &&
		    page_size == gtk_adjustment_get_page_size (adjustment))
			return;
	}
}

static gboolean
move_to_line_end (GtkWidget *view,
		  gint       count)
{
	gboolean handled = FALSE;

	g_signal_emit_by_name (view, "move-cursor",
			       GTK_MOVEMENT_DISPLAY_LINE_ENDS, count, FALSE,
			       &handled);
	wait_for_adjustment_settled (gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view)));

	return handled;
}

/* Issue #1745: with the caret off, Home and End went to the start and the
 * end of the document in continuous mode, instead of the current page
 */
static void
test_view_home_end (void)
{
	ViewFixture f;
	GtkAdjustment *vadjustment;
	GdkRectangle area;
	GtkBorder border;
	gdouble page_size;
	gdouble value;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	/* Zoomed in, the page is taller than the view */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 3.0);
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	wait_for_adjustment_settled (vadjustment);
	page_size = gtk_adjustment_get_page_size (vadjustment);
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &area, &border));
	g_assert_cmpfloat (area.height, >, page_size);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	g_assert_true (move_to_line_end (f.view, 1));
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==,
			   area.y + area.height - page_size);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	g_assert_true (move_to_line_end (f.view, -1));
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, area.y);

	view_fixture_clear (&f);

	/* Zoomed out, two pages fit in the view. Aligning the bottom of
	 * page 2 with the bottom of the view would show page 1 fully too,
	 * which would become the current page: End must not move back a
	 * page at each press */
	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 0.3);
	ev_document_model_set_page (f.model, 2);
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	wait_for_adjustment_settled (vadjustment);
	page_size = gtk_adjustment_get_page_size (vadjustment);
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 2, &area, &border));
	g_assert_cmpfloat (2 * area.height, <, page_size);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 2);

	g_assert_true (move_to_line_end (f.view, 1));
	g_assert_true (move_to_line_end (f.view, 1));
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 2);
	value = gtk_adjustment_get_value (vadjustment);
	g_assert_cmpfloat (value, <=, area.y);
	g_assert_cmpfloat (value + page_size, >=, area.y + area.height);

	g_assert_true (move_to_line_end (f.view, -1));
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 2);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, value);

	view_fixture_clear (&f);
}

/* In the default dual layout the first page is alone and the pages 1-2
 * are side by side, but the fit zoom took the size of page 0 for page 1
 */
static void
test_view_dual_page_fit (void)
{
	ViewFixture f;
	GtkAllocation allocation;
	GdkRectangle area;
	GtkBorder border;
	gdouble scale;
	gboolean timed_out = FALSE;
	guint timeout_id;

	if (!view_fixture_init (&f, "test-dual-sizes.pdf"))
		return;

	/* Fitting the width of the wide page in continuous mode */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FIT_WIDTH);
	process_events ();
	scale = ev_document_model_get_scale (f.model);

	ev_document_model_set_continuous (f.model, FALSE);
	ev_document_model_set_page_layout (f.model, EV_PAGE_LAYOUT_DUAL);
	ev_document_model_set_page (f.model, 1);

	/* The view is resized in a later frame */
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && ev_document_model_get_scale (f.model) == scale)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);
	process_events ();

	gtk_widget_get_allocation (f.view, &allocation);
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 1, &area, &border));
	/* The two narrow pages fill the width, less the borders and the
	 * spacing; sized as the wide page they took a third of it */
	g_assert_cmpint (2 * area.width, >, allocation.width / 2);
	g_assert_cmpint (2 * area.width, <=, allocation.width);

	view_fixture_clear (&f);
}

static gint
count_shown_annotation_windows (GtkWidget *window)
{
	GList *toplevels;
	GList *l;
	gint   count = 0;

	toplevels = gtk_window_list_toplevels ();
	for (l = toplevels; l != NULL; l = l->next) {
		if (gtk_window_get_transient_for (l->data) == GTK_WINDOW (window) &&
		    gtk_widget_get_visible (l->data))
			count++;
	}
	g_list_free (toplevels);

	return count;
}

/* Rendering the page and drawing it again take several frames, so wait
 * until the popups shown are the expected ones, or until the timeout */
static gint
wait_for_shown_annotation_windows (GtkWidget *window,
				   gint       expected,
				   guint      timeout_ms)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;
	gint     count;

	timeout_id = g_timeout_add (timeout_ms, timeout_cb, &timed_out);
	while (!timed_out) {
		count = count_shown_annotation_windows (window);
		if (count == expected) {
			g_source_remove (timeout_id);
			return count;
		}
		g_main_context_iteration (NULL, TRUE);
	}

	return count_shown_annotation_windows (window);
}

static void
add_open_note (EvDocument  *document,
	       gint         page_index,
	       EvRectangle *area)
{
	EvAnnotation *annot;
	EvPage *page;
	EvRectangle popup = { 44, 200, 144, 280 };

	page = ev_document_get_page (document, page_index);
	annot = ev_annotation_text_new (page);
	g_object_unref (page);
	ev_annotation_set_area (annot, area);
	ev_annotation_set_contents (annot, "A note at the bottom of the page");
	g_object_set (annot,
		      "has-popup", TRUE,
		      "rectangle", &popup,
		      "popup-is-open", TRUE,
		      NULL);
	ev_document_annotations_add_annotation (EV_DOCUMENT_ANNOTATIONS (document),
						annot, NULL);
}

static EvDocument *
load_shapes_with_open_note_or_skip (EvRectangle *area)
{
	EvDocument *document;

	document = load_shapes_or_skip ();
	if (document != NULL)
		add_open_note (document, 0, area);

	return document;
}

/* Issue #1731: the popup of an open note was shown while its icon was not
 * visible, because its page was.
 */
static void
test_view_annotation_popup_visible (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvRectangle area = { 20, 260, 44, 284 };
	GtkWidget *window;
	GtkWidget *scrolled_window;
	GtkWidget *view;
	GtkAdjustment *vadjustment;
	GdkRectangle page_area;
	GtkBorder border;
	gdouble scale;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_with_open_note_or_skip (&area);
	if (document == NULL)
		return;

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);

	window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size (GTK_WINDOW (window), 400, 200);
	scrolled_window = gtk_scrolled_window_new (NULL, NULL);
	view = ev_view_new ();
	ev_view_set_model (EV_VIEW (view), model);
	gtk_container_add (GTK_CONTAINER (scrolled_window), view);
	gtk_container_add (GTK_CONTAINER (window), scrolled_window);
	gtk_widget_show_all (window);
	process_events ();

	/* The top of the page is visible, the note is not. Waiting for a
	 * popup that must not appear can only end with the timeout. */
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));
	scale = ev_document_model_get_scale (model);
	g_assert_cmpint (gtk_widget_get_allocated_height (view), <, area.y1 * scale);
	g_assert_cmpint (wait_for_shown_annotation_windows (window, 1, 2000), ==, 0);

	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view));
	gtk_adjustment_set_value (vadjustment, page_area.y + border.top + area.y1 * scale - 50);
	g_assert_cmpint (wait_for_shown_annotation_windows (window, 1, 10000), ==, 1);

	gtk_adjustment_set_value (vadjustment, 0);
	g_assert_cmpint (wait_for_shown_annotation_windows (window, 0, 10000), ==, 0);

	gtk_widget_destroy (window);
	process_events ();
	g_object_unref (model);
	g_object_unref (document);
}

/* The jobs must finish before changing the document, otherwise their
 * results leak. */
static gint
wait_for_open_note (GtkWidget *window)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && count_shown_annotation_windows (window) == 0)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);

	process_events ();

	return count_shown_annotation_windows (window);
}

/* The windows of the notes stayed after the document changed (e.g. on
 * reload), along with those of the new document.
 */
static void
test_view_annotation_popup_document_changed (void)
{
	EvDocument *document;
	EvDocument *other;
	EvDocument *without_notes;
	EvDocumentModel *model;
	EvRectangle area = { 20, 20, 44, 44 };
	GtkWidget *window;
	GtkWidget *view;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_with_open_note_or_skip (&area);
	if (document == NULL)
		return;
	other = load_shapes_with_open_note_or_skip (&area);
	without_notes = load_shapes_or_skip ();

	model = ev_document_model_new_with_document (document);
	window = create_view_window (model, &view);
	g_assert_cmpint (wait_for_open_note (window), ==, 1);

	ev_document_model_set_document (model, without_notes);
	g_assert_cmpint (count_shown_annotation_windows (window), ==, 0);

	ev_document_model_set_document (model, other);
	g_assert_cmpint (wait_for_open_note (window), ==, 1);

	/* The annotations of a document are the same the second time, but
	 * their windows are gone */
	ev_document_model_set_document (model, document);
	g_assert_cmpint (count_shown_annotation_windows (window), ==, 0);
	g_assert_cmpint (wait_for_open_note (window), ==, 1);

	gtk_widget_destroy (window);
	process_events ();
	g_object_unref (model);
	g_object_unref (without_notes);
	g_object_unref (other);
	g_object_unref (document);
}

static GtkWidget *
find_annotation_window (GtkWidget   *window,
			const gchar *title)
{
	GtkWidget *found = NULL;
	GList *toplevels;
	GList *l;

	toplevels = gtk_window_list_toplevels ();
	for (l = toplevels; l != NULL && found == NULL; l = l->next) {
		if (gtk_window_get_transient_for (l->data) == GTK_WINDOW (window) &&
		    g_strcmp0 (gtk_window_get_title (l->data), title) == 0)
			found = l->data;
	}
	g_list_free (toplevels);

	return found;
}

/* The names of the annotations come from the document, which may repeat
 * them. Removing a note destroyed the window of another one with the same
 * name, and the view crashed when it drew the page again.
 */
static void
test_view_annotation_popup_same_name (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvMappingList *annots;
	EvPage *page;
	EvRectangle area = { 20, 20, 44, 44 };
	EvRectangle other_area = { 120, 20, 144, 44 };
	EvAnnotation *first;
	EvAnnotation *second;
	GtkWidget *window;
	GtkWidget *view;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_with_open_note_or_skip (&area);
	if (document == NULL)
		return;
	add_open_note (document, 0, &other_area);

	page = ev_document_get_page (document, 0);
	annots = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	g_object_unref (page);
	g_assert_cmpuint (ev_mapping_list_length (annots), ==, 2);
	first = ev_mapping_list_nth (annots, 0)->data;
	second = ev_mapping_list_nth (annots, 1)->data;
	ev_annotation_set_name (first, "same");
	ev_annotation_set_name (second, "same");
	ev_annotation_markup_set_label (EV_ANNOTATION_MARKUP (first), "First");
	ev_annotation_markup_set_label (EV_ANNOTATION_MARKUP (second), "Second");

	model = ev_document_model_new_with_document (document);
	window = create_view_window (model, &view);
	g_assert_cmpint (wait_for_shown_annotation_windows (window, 2, 10000), ==, 2);
	process_events ();

	ev_view_remove_annotation (EV_VIEW (view), second);
	g_assert_nonnull (find_annotation_window (window, "First"));
	g_assert_null (find_annotation_window (window, "Second"));

	/* The page is drawn again without the note */
	process_events ();
	g_assert_cmpint (count_shown_annotation_windows (window), ==, 1);

	gtk_widget_destroy (window);
	process_events ();
	ev_mapping_list_unref (annots);
	g_object_unref (model);
	g_object_unref (document);
}

/* The previewer's style must apply to its view: like the main window, the
 * view has the background of the window around the pages, not the theme's
 * background for views */
static void
test_previewer_css (void)
{
	GtkCssProvider *provider;
	GtkStyleContext *context;
	GtkWidget *view;
	GdkRGBA *color;
	GdkRGBA window_color;
	gchar *path;
	GError *error = NULL;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	path = g_test_build_filename (G_TEST_DIST, "..", "previewer",
				      "evince-previewer.css", NULL);
	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_path (provider, path, &error);
	g_assert_no_error (error);

	view = g_object_ref_sink (ev_view_new ());
	context = gtk_widget_get_style_context (view);
	gtk_style_context_add_provider (context, GTK_STYLE_PROVIDER (provider),
					GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_assert_true (gtk_style_context_lookup_color (context, "theme_bg_color",
						       &window_color));
	gtk_style_context_get (context, gtk_style_context_get_state (context),
			       GTK_STYLE_PROPERTY_BACKGROUND_COLOR, &color,
			       NULL);
	g_assert_true (gdk_rgba_equal (color, &window_color));

	gdk_rgba_free (color);
	g_object_unref (view);
	g_object_unref (provider);
	g_free (path);
}

/* The text of a page is loaded in a thread, so keep trying */
static AtkObject *
ref_page_text (GtkWidget *view,
	       gint       page)
{
	AtkObject *accessible;
	gboolean   timed_out = FALSE;
	guint      timeout_id;

	accessible = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), page);
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out) {
		if (atk_text_get_character_count (ATK_TEXT (accessible)) > 0) {
			g_source_remove (timeout_id);
			return accessible;
		}
		g_main_context_iteration (NULL, TRUE);
	}
	g_object_unref (accessible);

	return NULL;
}

typedef struct {
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	AtkObject       *pages[2];
	gint             changed[2];
} SelectionFixture;

static void
selection_changed_cb (AtkObject *page,
		      gint      *changed)
{
	(*changed)++;
}

static gboolean
selection_fixture_init (SelectionFixture *f,
			const gchar      *filename,
			gint              n_pages)
{
	gint i;

	memset (f, 0, sizeof (SelectionFixture));

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return FALSE;
	}

#if EV_TEST_HAVE_PDF
	f->document = ev_test_load_document_or_fail (filename);
#else
	g_test_skip ("PDF backend not built");
	return FALSE;
#endif

	/* Small enough to show every page, so that their text is loaded */
	f->model = ev_document_model_new_with_document (f->document);
	ev_document_model_set_sizing_mode (f->model, EV_SIZING_FREE);
	ev_document_model_set_scale (f->model, 0.25);
	f->window = create_view_window (f->model, &f->view);

	for (i = 0; i < n_pages; i++) {
		f->pages[i] = ref_page_text (f->view, i);
		g_assert_nonnull (f->pages[i]);
		g_signal_connect (f->pages[i], "text-selection-changed",
				  G_CALLBACK (selection_changed_cb), &f->changed[i]);
	}

	return TRUE;
}

static void
selection_fixture_clear (SelectionFixture *f)
{
	gint i;

	for (i = 0; i < G_N_ELEMENTS (f->pages); i++) {
		if (f->pages[i] == NULL)
			continue;
		g_signal_handlers_disconnect_by_func (f->pages[i], selection_changed_cb,
						      &f->changed[i]);
		g_object_unref (f->pages[i]);
	}
	gtk_widget_destroy (f->window);
	g_object_unref (f->model);
	g_object_unref (f->document);
}

static gchar *
get_page_selection (AtkObject *page)
{
	gint start, end;

	return atk_text_get_selection (ATK_TEXT (page), 0, &start, &end);
}

/* The selection belongs to the pages of the previous document */
static void
test_view_selection_document_changed (void)
{
	SelectionFixture f;
	EvDocument *other;
	g_autofree gchar *text = NULL;

	if (!selection_fixture_init (&f, "test-page-labels.pdf", 0))
		return;

	ev_view_select_all (EV_VIEW (f.view));
	g_assert_true (ev_view_get_has_selection (EV_VIEW (f.view)));

	other = ev_test_load_document_or_fail ("shapes.pdf");
	ev_document_model_set_document (f.model, other);
	process_events ();

	g_assert_false (ev_view_get_has_selection (EV_VIEW (f.view)));
	text = ev_view_get_selected_text (EV_VIEW (f.view));
	g_assert_cmpstr (text, ==, "");

	selection_fixture_clear (&f);
	g_object_unref (other);
}

/* AtkText selections set by assistive technologies, from Atril */
static void
test_view_accessible_set_selection (void)
{
	SelectionFixture f;
	g_autofree gchar *selected = NULL;
	g_autofree gchar *all = NULL;
	g_autofree gchar *text = NULL;
	gint n_chars;

	if (!selection_fixture_init (&f, "shapes.pdf", 1))
		return;

	/* mate-desktop/atril#719: set_selection was not implemented */
	g_assert_true (atk_text_set_selection (ATK_TEXT (f.pages[0]), 0, 0, 6));
	selected = get_page_selection (f.pages[0]);
	g_assert_cmpstr (selected, ==, "Evince");

	/* mate-desktop/atril#718: the range may end after the last character */
	n_chars = atk_text_get_character_count (ATK_TEXT (f.pages[0]));
	text = atk_text_get_text (ATK_TEXT (f.pages[0]), 0, n_chars);
	g_assert_true (atk_text_set_selection (ATK_TEXT (f.pages[0]), 0, 0, n_chars));
	all = get_page_selection (f.pages[0]);
	g_assert_cmpstr (all, ==, text);

	selection_fixture_clear (&f);
}

/* mate-desktop/atril#720: a selection anchored at the top of its first
 * character took the end of the line above */
static void
test_view_accessible_selection_line (void)
{
	SelectionFixture f;
	g_autofree gchar *text = NULL;
	g_autofree gchar *selected = NULL;
	const gchar *banana;
	gint n_chars, start;

	if (!selection_fixture_init (&f, "test-lines.pdf", 1))
		return;

	n_chars = atk_text_get_character_count (ATK_TEXT (f.pages[0]));
	text = atk_text_get_text (ATK_TEXT (f.pages[0]), 0, n_chars);
	banana = strstr (text, "Banana");
	g_assert_nonnull (banana);
	start = g_utf8_pointer_to_offset (text, banana);

	g_assert_true (atk_text_set_selection (ATK_TEXT (f.pages[0]), 0, start, start + 6));
	selected = get_page_selection (f.pages[0]);
	g_assert_cmpstr (selected, ==, "Banana");

	selection_fixture_clear (&f);
}

/* mate-desktop/atril#721, #722 and #723: selections on several pages */
static void
test_view_accessible_selection_pages (void)
{
	SelectionFixture f;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;

	if (!selection_fixture_init (&f, "shapes.pdf", 2))
		return;

	g_assert_true (atk_text_add_selection (ATK_TEXT (f.pages[0]), 0, 6));
	g_assert_cmpint (f.changed[0], ==, 1);
	g_assert_cmpint (f.changed[1], ==, 0);

	/* Adding one on the second page keeps the first, and only the second
	 * page changed */
	g_assert_true (atk_text_add_selection (ATK_TEXT (f.pages[1]), 0, 6));
	g_assert_cmpint (atk_text_get_n_selections (ATK_TEXT (f.pages[0])), ==, 1);
	g_assert_cmpint (atk_text_get_n_selections (ATK_TEXT (f.pages[1])), ==, 1);
	first = get_page_selection (f.pages[0]);
	second = get_page_selection (f.pages[1]);
	g_assert_cmpstr (first, ==, "Evince");
	g_assert_cmpstr (second, ==, "Evince");
	g_assert_cmpint (f.changed[0], ==, 1);
	g_assert_cmpint (f.changed[1], ==, 1);

	/* Removing the second keeps the first */
	g_assert_true (atk_text_remove_selection (ATK_TEXT (f.pages[1]), 0));
	g_assert_cmpint (atk_text_get_n_selections (ATK_TEXT (f.pages[0])), ==, 1);
	g_assert_cmpint (atk_text_get_n_selections (ATK_TEXT (f.pages[1])), ==, 0);
	g_assert_cmpint (f.changed[0], ==, 1);
	g_assert_cmpint (f.changed[1], ==, 2);
	g_assert_false (atk_text_remove_selection (ATK_TEXT (f.pages[1]), 0));

	selection_fixture_clear (&f);
}

/* An empty or reversed range has no characters to anchor the selection */
static void
test_view_accessible_selection_empty (void)
{
	SelectionFixture f;

	if (!selection_fixture_init (&f, "shapes.pdf", 1))
		return;

	g_assert_false (atk_text_set_selection (ATK_TEXT (f.pages[0]), 0, 0, 0));
	g_assert_false (atk_text_add_selection (ATK_TEXT (f.pages[0]), 4, 2));
	g_assert_false (ev_view_get_has_selection (EV_VIEW (f.view)));

	selection_fixture_clear (&f);
}

/* The selection of a document with more pages than the next one */
static void
test_view_accessible_selection_document_changed (void)
{
	SelectionFixture f;
	EvDocument *other;
	AtkObject *page;
	g_autofree gchar *selected = NULL;

	if (!selection_fixture_init (&f, "test-page-labels.pdf", 0))
		return;

	page = ref_page_text (f.view, 4);
	g_assert_nonnull (page);
	g_assert_true (atk_text_add_selection (ATK_TEXT (page), 0, 2));
	g_object_unref (page);

	other = ev_test_load_document_or_fail ("shapes.pdf");
	ev_document_model_set_document (f.model, other);

	page = ref_page_text (f.view, 0);
	g_assert_nonnull (page);
	g_assert_true (atk_text_add_selection (ATK_TEXT (page), 0, 6));
	selected = ev_view_get_selected_text (EV_VIEW (f.view));
	g_assert_cmpstr (selected, ==, "Evince");

	g_object_unref (page);
	selection_fixture_clear (&f);
	g_object_unref (other);
}

/* Wait until the text of a page accessible is loaded */
static gboolean
wait_for_page_text (AtkObject *page)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out) {
		if (atk_text_get_character_count (ATK_TEXT (page)) > 0) {
			g_source_remove (timeout_id);
			break;
		}
		g_main_context_iteration (NULL, TRUE);
	}

	return !timed_out;
}

/* !211: the extents of a page accessible were the page area of the view
 * scaled and moved a second time, and the offset at a point ignored the
 * scroll position */
static void
test_view_accessible_coordinates (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	GtkAdjustment   *hadjustment, *vadjustment;
	AtkObject       *page;
	GdkRectangle     page_area;
	GtkBorder        border;
	gint             x_widget, y_widget;
	gint             x, y, width, height;
	gint             offset;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-more.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 3.0);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_accessible (view));
	hadjustment = gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (view));
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view));
	wait_for_adjustment_settled (vadjustment);

	gtk_widget_translate_coordinates (view, gtk_widget_get_toplevel (view),
					  0, 0, &x_widget, &y_widget);

	/* Scrolled a bit, page 0 is still partly visible */
	gtk_adjustment_set_value (vadjustment, 100);
	gtk_adjustment_set_value (hadjustment, 50);
	process_events ();
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));
	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), 0);
	atk_component_get_extents (ATK_COMPONENT (page), &x, &y, &width, &height,
				   ATK_XY_WINDOW);
	g_assert_cmpint (width, ==, page_area.width);
	g_assert_cmpint (height, ==, page_area.height);
	g_assert_cmpint (x, ==, page_area.x - (gint) gtk_adjustment_get_value (hadjustment) + x_widget);
	g_assert_cmpint (y, ==, page_area.y - (gint) gtk_adjustment_get_value (vadjustment) + y_widget);
	g_object_unref (page);

	/* Scrolled to the second page, the text below a character is that
	 * character; not the first one, which the point clamped to the top
	 * left of the page would also find */
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 1, &page_area, &border));
	gtk_adjustment_set_value (vadjustment, page_area.y);
	gtk_adjustment_set_value (hadjustment, 0);
	process_events ();
	page = atk_object_ref_accessible_child (gtk_widget_get_accessible (view), 1);
	g_assert_true (wait_for_page_text (page));
	offset = atk_text_get_character_count (ATK_TEXT (page)) - 2;
	atk_text_get_character_extents (ATK_TEXT (page), offset, &x, &y, &width, &height,
					ATK_XY_WINDOW);
	g_assert_cmpint (width, >, 0);
	g_assert_cmpint (atk_text_get_offset_at_point (ATK_TEXT (page),
						       x + width / 2, y + height / 2,
						       ATK_XY_WINDOW), ==, offset);
	g_object_unref (page);

	gtk_widget_destroy (window);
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

	g_test_add_func ("/libview/document-model/defaults", test_model_defaults);
	g_test_add_func ("/libview/document-model/document", test_model_document);
	g_test_add_func ("/libview/document-model/page", test_model_page);
	g_test_add_func ("/libview/document-model/scale", test_model_scale);
	g_test_add_func ("/libview/document-model/rotation", test_model_rotation);
	g_test_add_func ("/libview/document-model/rotation-normalized",
			 test_model_rotation_normalized);
	g_test_add_func ("/libview/document-model/layout", test_model_layout);
	g_test_add_func ("/libview/document-model/flags", test_model_flags);
	g_test_add_func ("/libview/job/load-fd-replace-fd", test_job_load_fd_replace_fd);
	g_test_add_func ("/libview/job/fonts-fc-busy", test_job_fonts_fc_busy);
	g_test_add_func ("/libview/job/links-no-model", test_job_links_no_model);
	g_test_add_func ("/libview/job/links-unlabelled-link", test_job_links_unlabelled_link);
	g_test_add_func ("/libview/job/save-failure", test_job_save_failure);
	g_test_add_func ("/libview/job/save-xz", test_job_save_xz);
	g_test_add_func ("/libview/job/save-gz", test_job_save_gz);
	g_test_add_func ("/libview/job/save-upper-case-extension",
			 test_job_save_upper_case_extension);
	g_test_add_func ("/libview/scheduler/update-job", test_scheduler_update_job);
	g_test_add_func ("/libview/scheduler/wait-releases-jobs",
			 test_scheduler_wait_releases_jobs);
	g_test_add_func ("/libview/scheduler/wait-cancelled-job",
			 test_scheduler_wait_cancelled_job);
	g_test_add_func ("/libview/view/navigation", test_view_navigation);
	g_test_add_func ("/libview/view/zoom", test_view_zoom);
	g_test_add_func ("/libview/view/sizing", test_view_sizing);
	g_test_add_func ("/libview/view/selection", test_view_selection);
	g_test_add_func ("/libview/view/links", test_view_links);
	g_test_add_func ("/libview/view/layers-link", test_view_layers_link);
	g_test_add_func ("/libview/view/find", test_view_find);
	g_test_add_func ("/libview/view/caret", test_view_caret);
	g_test_add_func ("/libview/view/caret-accessible-scrolls",
			 test_view_caret_accessible_scrolls);
	g_test_add_func ("/libview/view/caret-find", test_view_caret_find);
	g_test_add_func ("/libview/view/caret-goto-page", test_view_caret_goto_page);
	g_test_add_func ("/libview/view/caret-page-keys", test_view_caret_page_keys);
	g_test_add_func ("/libview/view/misc", test_view_misc);
	g_test_add_func ("/libview/view/dual-page-fit", test_view_dual_page_fit);
	g_test_add_func ("/libview/view/home-end", test_view_home_end);
	g_test_add_func ("/libview/view/add-annotation-outside-page",
			 test_view_add_annotation_outside_page);
	g_test_add_func ("/libview/view/rotation-before-document",
			 test_view_rotation_before_document);
	g_test_add_func ("/libview/print-operation/properties", test_print_operation);
#if GTKUNIXPRINT_ENABLED
	g_test_add_func ("/libview/print-operation/export-failed", test_print_export_failed);
	g_test_add_data_func ("/libview/print-operation/export-range-past-end/ps",
			      "shapes.ps", test_print_export_range_past_end);
	g_test_add_data_func ("/libview/print-operation/export-range-past-end/tiff",
			      "shapes.tiff", test_print_export_range_past_end);
	g_test_add_data_func ("/libview/print-operation/export-range-past-end/djvu",
			      "shapes.djvu", test_print_export_range_past_end);
	g_test_add_data_func ("/libview/print-operation/export-range-past-end/dvi",
			      "shapes.dvi", test_print_export_range_past_end);
	g_test_add_data_func ("/libview/print-operation/export-range-past-end/pdf",
			      "shapes.pdf", test_print_export_range_past_end);
#endif
	g_test_add_func ("/libview/view/focus-document-changed",
			 test_view_focus_document_changed);
	g_test_add_func ("/libview/view/form-field-text-unchanged",
			 test_view_form_field_text_unchanged);
	g_test_add_func ("/libview/view/form-field-text-case",
			 test_view_form_field_text_case);
	g_test_add_func ("/libview/view/form-field-radio-again",
			 test_view_form_field_radio_again);
	g_test_add_func ("/libview/view/form-field-radio-checked",
			 test_view_form_field_radio_checked);
	g_test_add_func ("/libview/view/accessible-link-hyperlink",
			 test_view_accessible_link_hyperlink);
	g_test_add_func ("/libview/view/accessible-dead-view",
			 test_view_accessible_dead_view);
	g_test_add_func ("/libview/view/link-preview-invalid-dest",
			 test_view_link_preview_invalid_dest);
	g_test_add_func ("/libview/view/link-preview-destroyed",
			 test_view_link_preview_destroyed);
	g_test_add_func ("/libview/view/accessible-coordinates",
			 test_view_accessible_coordinates);
	g_test_add_func ("/libview/view/link-preview-failed-thumbnail",
			 test_view_link_preview_failed_thumbnail);
	g_test_add_func ("/libview/view/annotation-popup-visible",
			 test_view_annotation_popup_visible);
	g_test_add_func ("/libview/view/annotation-popup-document-changed",
			 test_view_annotation_popup_document_changed);
	g_test_add_func ("/libview/view/annotation-popup-same-name",
			 test_view_annotation_popup_same_name);
	g_test_add_func ("/libview/view/previewer-css", test_previewer_css);
	g_test_add_func ("/libview/view/selection-document-changed",
			 test_view_selection_document_changed);
	g_test_add_func ("/libview/view/accessible-set-selection",
			 test_view_accessible_set_selection);
	g_test_add_func ("/libview/view/accessible-selection-line",
			 test_view_accessible_selection_line);
	g_test_add_func ("/libview/view/accessible-selection-pages",
			 test_view_accessible_selection_pages);
	g_test_add_func ("/libview/view/accessible-selection-empty",
			 test_view_accessible_selection_empty);
	g_test_add_func ("/libview/view/accessible-selection-document-changed",
			 test_view_accessible_selection_document_changed);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
