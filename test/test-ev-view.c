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


#include <errno.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>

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

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
