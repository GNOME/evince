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
#include <math.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>

#include <string.h>
#if GTKUNIXPRINT_ENABLED
#include <gtk/gtkunixprint.h>
#endif
#include <adwaita.h>
#include <evince-view.h>
/* Installed, but not included by evince-view.h */
#define EVINCE_COMPILATION
#include <libview/ev-view-presentation.h>

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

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

	ev_document_model_set_page_layout (model, EV_PAGE_LAYOUT_DUAL);
	g_assert_cmpint (ev_document_model_get_page_layout (model), ==, EV_PAGE_LAYOUT_DUAL);
	assert_notified (&log, "page-layout;");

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

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (!document)
		return;

	model = ev_document_model_new_with_document (document);
	view = GTK_WIDGET (g_object_ref_sink (ev_view_new ()));
	ev_view_set_model (EV_VIEW (view), model);

	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);
	g_assert_false (ev_view_previous_page (EV_VIEW (view)));

	g_assert_true (ev_view_next_page (EV_VIEW (view)));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_false (ev_view_next_page (EV_VIEW (view)));

	g_assert_true (ev_view_previous_page (EV_VIEW (view)));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);

	g_assert_false (ev_view_has_selection (EV_VIEW (view)));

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

static GListModel *
test_links_get_links_model (EvDocumentLinks *links)
{
	GListStore *store;
	EvOutlineItem *item;
	EvLink *link;

	if (!test_links_has_outline)
		return NULL;

	store = g_list_store_new (EV_TYPE_OUTLINE_ITEM);
	link = ev_link_new ("Without action", NULL);
	g_object_add_weak_pointer (G_OBJECT (link), (gpointer *) &test_links_link);
	test_links_link = link;

	item = ev_outline_item_new ("Without action", link, FALSE, NULL);
	g_list_store_append (store, item);
	g_object_unref (item);
	g_object_unref (link);

	return G_LIST_MODEL (store);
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

static gboolean
timeout_cb (gpointer user_data)
{
	gboolean *timed_out = user_data;

	*timed_out = TRUE;

	return G_SOURCE_REMOVE;
}

static void
process_events (void)
{
	gint i;

	/* Give the render threads a chance to finish */
	for (i = 0; i < 20; i++) {
		while (g_main_context_pending (NULL))
			g_main_context_iteration (NULL, FALSE);
		ev_job_scheduler_wait ();
	}
	while (g_main_context_pending (NULL))
		g_main_context_iteration (NULL, FALSE);
}

/* On X11, the windows open under the pointer, left there by the tests that
 * move it. GTK then sends events that the test does not expect, e.g. a motion
 * that hides the link preview: move the pointer away from the windows */
static void
move_pointer_away (void)
{
#ifdef EV_TEST_HAVE_XTEST
	GdkDisplay *display = gdk_display_get_default ();

	if (GDK_IS_X11_DISPLAY (display)) {
		Display *xdisplay = gdk_x11_display_get_xdisplay (display);
		int      screen = DefaultScreen (xdisplay);

		XWarpPointer (xdisplay, None, DefaultRootWindow (xdisplay), 0, 0, 0, 0,
			      DisplayWidth (xdisplay, screen) - 1,
			      DisplayHeight (xdisplay, screen) - 1);
		XSync (xdisplay, False);
	}
#endif
}

static gboolean
view_fixture_init (ViewFixture *fixture,
		   const gchar *filename)
{
	GtkWidget *scrolled;

	memset (fixture, 0, sizeof (ViewFixture));

	if (!ev_test_init_gtk ()) {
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
	fixture->view = GTK_WIDGET (ev_view_new ());
	ev_view_set_model (EV_VIEW (fixture->view), fixture->model);

	scrolled = gtk_scrolled_window_new ();
	gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled), fixture->view);
	fixture->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (fixture->window), 400, 600);
	gtk_window_set_child (GTK_WINDOW (fixture->window), scrolled);
	move_pointer_away ();
	gtk_window_present (GTK_WINDOW (fixture->window));
	process_events ();

	return TRUE;
}

static void
view_fixture_clear (ViewFixture *fixture)
{
	if (fixture->window != NULL) {
		gtk_window_destroy (GTK_WINDOW (fixture->window));
		fixture->window = NULL;
	}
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
	if (ev_view_can_zoom_in (view))
		g_test_incomplete ("Zooming in stays allowed at the maximum scale until !753 lands");

	view_fixture_clear (&f);
}

/* A model that already has a document gives the view its scale limits
 * when it is set, and the view must know it can zoom even if the scale
 * never changes afterwards */
static void
test_view_can_zoom_after_set_model (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (!document)
		return;

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	view = GTK_WIDGET (g_object_ref_sink (ev_view_new ()));
	ev_view_set_model (EV_VIEW (view), model);

	g_assert_true (ev_view_can_zoom_in (EV_VIEW (view)));
	g_assert_true (ev_view_can_zoom_out (EV_VIEW (view)));

	g_object_unref (view);
	process_events ();
	g_object_unref (model);
	g_object_unref (document);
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
	g_assert_false (ev_view_has_selection (EV_VIEW (f.view)));

	ev_view_select_all (EV_VIEW (f.view));
	g_assert_true (ev_view_has_selection (EV_VIEW (f.view)));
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

/* main has no accessibles, nor a getter of the caret: follow it with
 * "cursor-moved" */
typedef struct {
	gint page;
	gint offset;
	gint moved;
} Caret;

static void
caret_moved_cb (EvView *view,
		gint    page,
		gint    offset,
		Caret  *caret)
{
	caret->page = page;
	caret->offset = offset;
	caret->moved++;
}

static void
caret_connect (Caret     *caret,
	       GtkWidget *view)
{
	caret->page = -1;
	caret->offset = -1;
	caret->moved = 0;
	g_signal_connect (view, "cursor-moved", G_CALLBACK (caret_moved_cb), caret);
}

/* Where the caret is, if it is not at the end of the document: moving it
 * forth and back tells */
static void
caret_probe (Caret     *caret,
	     GtkWidget *view)
{
	gboolean handled;
	gint     moved = caret->moved;

	g_signal_emit_by_name (view, "move-cursor",
			       GTK_MOVEMENT_VISUAL_POSITIONS, 1, FALSE, &handled);
	g_signal_emit_by_name (view, "move-cursor",
			       GTK_MOVEMENT_VISUAL_POSITIONS, -1, FALSE, &handled);
	g_assert_cmpint (caret->moved, ==, moved + 2);
	caret->moved = moved;
	process_events ();
}

/* Issue #1679: the caret stayed where it was after a search found a word
 * on another page */
static void
test_view_caret_find (void)
{
	ViewFixture f;
	EvJob      *job;
	Caret       caret;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	process_events ();
	caret_connect (&caret, f.view);

	job = ev_job_find_new (f.document, 0, 3, "needle", FALSE);
	ev_view_find_search_changed (EV_VIEW (f.view));
	ev_view_find_started (EV_VIEW (f.view), EV_JOB_FIND (job));
	while (ev_job_run (job))
		;
	process_events ();
	ev_view_find_next (EV_VIEW (f.view));
	process_events ();

	/* Which the shell saves */
	g_assert_cmpint (caret.moved, ==, 1);

	/* "Page two, line one\nThe needle" */
	caret_probe (&caret, f.view);
	g_assert_cmpint (caret.page, ==, 1);
	g_assert_cmpint (caret.offset, ==, 23);

	ev_view_find_cancel (EV_VIEW (f.view));
	g_object_unref (job);
	view_fixture_clear (&f);
}

static void
handle_link_to_dest (GtkWidget  *view,
		     EvLinkDest *dest)
{
	EvLinkAction *action = ev_link_action_new_dest (dest);
	EvLink       *link = ev_link_new (NULL, action);

	ev_view_handle_link (EV_VIEW (view), link);
	process_events ();
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);
}

/* Issue #453: after going to another page, the caret stayed on the page it
 * was, and moving it brought the view back there */
static void
test_view_caret_goto_page (void)
{
	ViewFixture f;
	Caret       caret;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	/* Focusing the first form field when the window is shown scrolled
	 * the view to the last page */
	ev_document_model_set_page (f.model, 0);
	process_events ();
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	caret_connect (&caret, f.view);
	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	ev_view_set_caret_cursor_position (EV_VIEW (f.view), 0, 5);
	process_events ();
	g_assert_cmpint (caret.page, ==, 0);
	caret.moved = 0;

	/* As the thumbnails do */
	ev_document_model_set_page (f.model, 2);
	process_events ();
	g_assert_cmpint (caret.moved, ==, 1);
	g_assert_cmpint (caret.page, ==, 2);
	g_assert_cmpint (caret.offset, ==, 0);
	caret_probe (&caret, f.view);
	g_assert_cmpint (caret.page, ==, 2);
	g_assert_cmpint (caret.offset, ==, 0);

	/* As "Go to page" does */
	handle_link_to_dest (f.view, ev_link_dest_new_page_label ("2"));
	caret_probe (&caret, f.view);
	g_assert_cmpint (caret.page, ==, 1);

	/* And a link to a position on a page */
	handle_link_to_dest (f.view, ev_link_dest_new_xyz (0, 10, 280, 1, TRUE, TRUE, FALSE));
	caret_probe (&caret, f.view);
	g_assert_cmpint (caret.page, ==, 0);

	view_fixture_clear (&f);
}

/* The selection belongs to the pages of the previous document */
static void
test_view_selection_document_changed (void)
{
	ViewFixture f;
	EvDocument *other;
	gchar      *text;

	if (!view_fixture_init (&f, "test-page-labels.pdf"))
		return;

	ev_view_select_all (EV_VIEW (f.view));
	g_assert_true (ev_view_has_selection (EV_VIEW (f.view)));

	other = ev_test_load_document_or_fail ("shapes.pdf");
	ev_document_model_set_document (f.model, other);
	process_events ();

	g_assert_false (ev_view_has_selection (EV_VIEW (f.view)));
	text = ev_view_get_selected_text (EV_VIEW (f.view));
	g_assert_cmpstr (text, ==, "");
	g_free (text);

	view_fixture_clear (&f);
	g_object_unref (other);
}

/* Moving the caret forward drops the selection and puts the caret after
 * its end: after the last character of the page, the caret offset was
 * looked for past the end of the text layout (seen with ASan) */
static void
test_view_caret_after_selection (void)
{
	ViewFixture f;
	Caret       caret;
	gboolean    handled;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	/* At this scale, the end of the selection is right of the last
	 * character */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 1.0);
	process_events ();

	caret_connect (&caret, f.view);
	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	ev_view_select_all (EV_VIEW (f.view));
	process_events ();
	g_assert_true (ev_view_has_selection (EV_VIEW (f.view)));

	g_signal_emit_by_name (f.view, "move-cursor",
			       GTK_MOVEMENT_VISUAL_POSITIONS, 1, FALSE, &handled);
	process_events ();
	g_assert_false (ev_view_has_selection (EV_VIEW (f.view)));
	g_assert_cmpint (caret.page, ==, ev_document_get_n_pages (f.document) - 1);

	view_fixture_clear (&f);
}

static void
test_view_misc (void)
{
	ViewFixture f;

	gboolean timed_out = FALSE;
	guint timeout_id;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	/* The view stops loading once it draws the rendered page */
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && ev_view_is_loading (EV_VIEW (f.view)))
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);
	g_assert_false (ev_view_is_loading (EV_VIEW (f.view)));

	g_assert_true (ev_view_get_allow_links_change_zoom (EV_VIEW (f.view)));
	ev_view_set_allow_links_change_zoom (EV_VIEW (f.view), FALSE);
	g_assert_false (ev_view_get_allow_links_change_zoom (EV_VIEW (f.view)));

	/* There is no spell checker for GTK 4 yet */
	ev_view_set_enable_spellchecking (EV_VIEW (f.view), TRUE);
	g_assert_false (ev_view_get_enable_spellchecking (EV_VIEW (f.view)));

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

/* Rotation restored from the metadata before the document is set: the
 * view has no pixbuf cache yet, so it must not clear the selection */
static void
test_view_rotation_before_document (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	model = ev_document_model_new ();
	view = GTK_WIDGET (g_object_ref_sink (ev_view_new ()));
	ev_view_set_model (EV_VIEW (view), model);

	ev_document_model_set_rotation (model, 90);

	document = load_shapes_or_skip ();
	if (document != NULL) {
		ev_document_model_set_document (model, document);
		g_assert_cmpint (ev_document_model_get_rotation (model), ==, 90);
		g_object_unref (document);
	}

	g_object_unref (view);
	g_object_unref (model);
}

static void
backlink_cb (EvView  *view,
	     EvLink  *link,
	     EvLink  *backlink,
	     EvLink **out)
{
	g_set_object (out, backlink);
}

/* Handles a link to `page' and returns the page of its backlink */
static gint
handle_page_link (GtkWidget *view,
		  gint       page)
{
	EvLinkDest *dest = ev_link_dest_new_page (page);
	EvLinkAction *action = ev_link_action_new_dest (dest);
	EvLink *link = ev_link_new (NULL, action);
	EvLink *backlink = NULL;
	gulong id;
	gint backlink_page;

	id = g_signal_connect (view, "handle-link", G_CALLBACK (backlink_cb), &backlink);
	ev_view_handle_link (EV_VIEW (view), link);
	g_signal_handler_disconnect (view, id);

	g_assert_nonnull (backlink);
	backlink_page = ev_link_dest_get_page (ev_link_action_get_dest (ev_link_get_action (backlink)));

	g_object_unref (backlink);
	g_object_unref (link);
	g_object_unref (action);
	g_object_unref (dest);

	return backlink_page;
}

/* A link handled before the view is laid out, as the shell does at load
 * for --page-index and --page-label: no page is visible yet, so the
 * backlink must not be built from the visible range */
static void
test_view_link_before_layout (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (!document)
		return;

	model = ev_document_model_new_with_document (document);
	view = GTK_WIDGET (g_object_ref_sink (ev_view_new ()));
	ev_view_set_model (EV_VIEW (view), model);

	g_assert_cmpint (handle_page_link (view, 1), ==, 0);
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);

	g_object_unref (view);

	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE));
	g_object_unref (model);
	g_object_unref (document);
}

/* The visible range is from the previous document until the view is laid
 * out again, as on reload, which handles a link right after setting the
 * document */
static void
test_view_link_after_document_changed (void)
{
	ViewFixture f;
	EvDocument *document;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	ev_document_model_set_continuous (f.model, FALSE);
	ev_document_model_set_page (f.model, 3);
	process_events ();

	document = ev_test_load_document_or_fail ("shapes.pdf");
	ev_document_model_set_document (f.model, document);

	g_assert_cmpint (handle_page_link (f.view, 0), ==, 1);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 0);

	view_fixture_clear (&f);
	g_object_unref (document);
}

/* The document changes before the view is laid out, as when a file is
 * reloaded right after opening it */
static void
test_view_document_changed_before_layout (void)
{
#if EV_TEST_HAVE_PDF
	gint page;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	for (page = 0; page < 2; page++) {
		EvDocument *document = ev_test_load_document_or_fail ("4-page.pdf");
		EvDocument *reloaded = ev_test_load_document_or_fail ("4-page.pdf");
		EvDocumentModel *model = ev_document_model_new_with_document (document);
		GtkWidget *view = GTK_WIDGET (ev_view_new ());
		GtkWidget *scrolled = gtk_scrolled_window_new ();
		GtkWidget *window = gtk_window_new ();

		ev_document_model_set_page (model, page);
		ev_view_set_model (EV_VIEW (view), model);
		ev_document_model_set_document (model, reloaded);

		gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled), view);
		gtk_window_set_default_size (GTK_WINDOW (window), 400, 600);
		gtk_window_set_child (GTK_WINDOW (window), scrolled);
		gtk_window_present (GTK_WINDOW (window));
		ev_test_wait_until (gtk_widget_get_height (view) > 0);
		process_events ();

		g_assert_cmpint (ev_document_model_get_page (model), ==, page);

		gtk_window_destroy (GTK_WINDOW (window));
		process_events ();
		g_object_unref (model);
		g_object_unref (reloaded);
		g_object_unref (document);
	}
#else
	g_test_skip ("PDF backend not built");
#endif
}

static void
test_print_operation (void)
{
	EvDocument *document;
	EvPrintOperation *op;
	GtkPrintSettings *settings;
	GtkPageSetup *setup;

	if (!ev_test_init_gtk ()) {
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

static gboolean
has_message_dialog (void)
{
	PrintDialogs dialogs = { NULL, NULL };

	find_print_dialogs (&dialogs);

	return dialogs.message_dialog != NULL;
}

static void
count_status_cb (EvPrintOperation *op,
		 gint             *n_status)
{
	(*n_status)++;
}

static void
done_cb (EvPrintOperation       *op,
	 GtkPrintOperationResult result,
	 gint                   *done)
{
	*done = result;
}

static gboolean
has_open_file (const gchar *name)
{
	GDir        *dir = g_dir_open ("/proc/self/fd", 0, NULL);
	const gchar *fd;
	gboolean     found = FALSE;

	if (dir == NULL)
		return FALSE;

	while (!found && (fd = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *link = g_build_filename ("/proc/self/fd", fd, NULL);
		g_autofree gchar *path = g_file_read_link (link, NULL);

		found = path != NULL && strstr (path, name) != NULL;
	}
	g_dir_close (dir);

	return found;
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
	GtkPageRange      second_page = { 1, 1 };
	PrintDialogs      dialogs = { NULL, NULL };
	gboolean          timed_out = FALSE;
	gint              n_status = 0;
	gint              done = -1;
	guint             timeout_id;
	gchar            *output, *uri;
	gint              i;
	gint              stdin_flags = fcntl (STDIN_FILENO, F_GETFD);

	if (!ev_test_init_gtk ()) {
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
	gtk_print_settings_set_printer (settings, "Print to File");
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "ps");
	gtk_print_settings_set_print_pages (settings, GTK_PRINT_PAGES_RANGES);
	gtk_print_settings_set_page_ranges (settings, &range, 1);
	ev_print_operation_set_print_settings (op, settings);

	g_signal_connect (op, "status-changed", G_CALLBACK (count_status_cb), &n_status);
	g_signal_connect (op, "done", G_CALLBACK (done_cb), &done);
	ev_print_operation_run (op, NULL);

	find_print_dialogs (&dialogs);
	g_assert_nonnull (dialogs.print_dialog);

	/* The printers are listed asynchronously */
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out &&
	       gtk_print_unix_dialog_get_selected_printer (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog)) == NULL)
		g_main_context_iteration (NULL, TRUE);
	if (timed_out) {
		g_test_skip ("No \"Print to File\" printer");
		goto out;
	}
	g_source_remove (timeout_id);

	/* The selection is rejected with a message, and nothing is exported.
	 * The dialog stays open to try again */
	for (i = 0; i < 2; i++) {
		gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);

		dialogs.message_dialog = NULL;
		timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
		while (!timed_out && dialogs.message_dialog == NULL && n_status < 50) {
			g_main_context_iteration (NULL, TRUE);
			find_print_dialogs (&dialogs);
		}
		if (!timed_out)
			g_source_remove (timeout_id);
		g_assert_cmpint (n_status, ==, 0);
		g_assert_nonnull (dialogs.message_dialog);
		gtk_dialog_response (GTK_DIALOG (dialogs.message_dialog), GTK_RESPONSE_CLOSE);
		ev_test_wait_until (!has_message_dialog ());
		g_assert_false (has_open_file ("evince_print."));

		/* Issue #95: a single page has no even sheets */
		gtk_print_settings_set_page_ranges (settings, &second_page, 1);
		gtk_print_settings_set_page_set (settings, GTK_PAGE_SET_EVEN);
		gtk_print_unix_dialog_set_settings (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog), settings);
	}

	if (g_str_has_suffix (data, ".dvi")) {
		g_autofree gchar *dvipdfm = g_find_program_in_path ("dvipdfm");

		if (dvipdfm == NULL) {
			g_test_skip ("Exporting DVI needs dvipdfm");
			goto out;
		}
	}

	/* A valid selection is exported: the page is in the first sheet */
	gtk_print_settings_set_page_set (settings, GTK_PAGE_SET_ODD);
	gtk_print_unix_dialog_set_settings (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog), settings);
	ev_test_ignore_leaks (TRUE);
	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);
	dialogs.print_dialog = NULL;
	ev_test_wait_until (done != -1);
	ev_test_ignore_leaks (FALSE);
	g_assert_cmpint (done, ==, GTK_PRINT_OPERATION_RESULT_APPLY);
	g_assert_true (g_file_test (output, G_FILE_TEST_EXISTS));

out:
	if (dialogs.print_dialog != NULL)
		gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_CANCEL);
	g_object_unref (settings);
	g_object_unref (op);
	/* The descriptor of a file never created is not 0 */
	g_assert_cmpint (fcntl (STDIN_FILENO, F_GETFD), ==, stdin_flags);
	g_object_unref (document);
	g_unlink (output);
	g_free (output);
	g_free (uri);
}

/* The progress when the first page is printed */
static void
first_progress_cb (EvPrintOperation *op,
		   gdouble          *progress)
{
	if (*progress == 0)
		*progress = ev_print_operation_get_progress (op);
}

/* Issue #95: the sheets that are printed are the ones that the check of the
 * selection and the progress count */
static void
test_print_export_sheets (void)
{
#if EV_TEST_HAVE_PDF
	static const struct {
		GtkPageSet   page_set;
		gint         copies;
		const gchar *pages[7];
	} tests[] = {
		{ GTK_PAGE_SET_EVEN, 1, { "Third" } },
		{ GTK_PAGE_SET_ALL, 2, { "First", "Third", "Fifth", "First", "Third", "Fifth" } },
	};
	GtkPageRange ranges[] = { { 0, 0 }, { 2, 2 }, { 4, 4 } };
	guint        i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		g_autoptr(GError)            error = NULL;
		g_autoptr(GtkPrintSettings)  settings = gtk_print_settings_new ();
		g_autofree gchar            *dir = g_dir_make_tmp ("test-ev-view-XXXXXX", &error);
		g_autofree gchar            *output = g_build_filename (dir, "output.pdf", NULL);
		g_autofree gchar            *uri = g_filename_to_uri (output, NULL, NULL);
		EvDocument                  *document, *exported;
		EvPrintOperation            *op;
		PrintDialogs                 dialogs = { NULL, NULL };
		gint                         n_pages = g_strv_length ((gchar **) tests[i].pages);
		gdouble                      progress = 0;
		gint                         done = -1;
		gint                         j;

		g_assert_no_error (error);
		document = ev_test_load_document_or_fail ("test-page-labels.pdf");
		g_setenv ("EV_PRINT", "export", TRUE);
		op = ev_print_operation_new (document);
		g_unsetenv ("EV_PRINT");

		gtk_print_settings_set_printer (settings, "Print to File");
		gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
		gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "pdf");
		gtk_print_settings_set_print_pages (settings, GTK_PRINT_PAGES_RANGES);
		gtk_print_settings_set_page_ranges (settings, ranges, G_N_ELEMENTS (ranges));
		gtk_print_settings_set_page_set (settings, tests[i].page_set);
		gtk_print_settings_set_n_copies (settings, tests[i].copies);
		gtk_print_settings_set_collate (settings, TRUE);
		ev_print_operation_set_print_settings (op, settings);

		g_signal_connect (op, "status-changed", G_CALLBACK (first_progress_cb), &progress);
		g_signal_connect (op, "done", G_CALLBACK (done_cb), &done);
		ev_print_operation_run (op, NULL);

		find_print_dialogs (&dialogs);
		g_assert_nonnull (dialogs.print_dialog);
		ev_test_wait_until (gtk_print_unix_dialog_get_selected_printer (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog)) != NULL);

		ev_test_ignore_leaks (TRUE);
		gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);
		ev_test_wait_until (done != -1);
		ev_test_ignore_leaks (FALSE);
		g_assert_cmpint (done, ==, GTK_PRINT_OPERATION_RESULT_APPLY);
		g_assert_cmpfloat_with_epsilon (progress, 1.0 / n_pages, 0.001);

		exported = ev_document_factory_get_document (uri, &error);
		g_assert_no_error (error);
		g_assert_cmpint (ev_document_get_n_pages (exported), ==, n_pages);
		for (j = 0; j < n_pages; j++) {
			g_autofree gchar *text = ev_test_get_page_text (exported, j);

			g_assert_true (g_str_has_prefix (text, tests[i].pages[j]));
		}

		g_object_unref (exported);
		g_object_unref (op);
		g_object_unref (document);
		g_unlink (output);
		g_rmdir (dir);
	}
#else
	g_test_skip ("PDF backend not built");
#endif
}

/* A DVI document cannot be printed without dvipdfm: it must be reported,
 * instead of printing an empty file */
static void
test_print_export_failed (void)
{
	g_autoptr(GError)            error = NULL;
	g_autoptr(GtkPrintSettings)  settings = NULL;
	g_autofree gchar            *path = g_strdup (g_getenv ("PATH"));
	g_autofree gchar            *dir = NULL;
	g_autofree gchar            *output = NULL;
	g_autofree gchar            *uri = NULL;
	EvDocument                  *document;
	EvPrintOperation            *op;
	PrintDialogs                 dialogs = { NULL, NULL };
	gint                         done = -1;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document ("shapes.dvi", NULL);
	if (document == NULL) {
		g_test_skip ("Backend not available");
		return;
	}

	dir = g_dir_make_tmp ("test-ev-view-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "output.pdf", NULL);
	uri = g_filename_to_uri (output, NULL, NULL);

	op = ev_print_operation_new (document);
	settings = gtk_print_settings_new ();
	gtk_print_settings_set_printer (settings, "Print to File");
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
	ev_print_operation_set_print_settings (op, settings);
	g_signal_connect (op, "done", G_CALLBACK (done_cb), &done);
	ev_print_operation_run (op, NULL);

	find_print_dialogs (&dialogs);
	g_assert_nonnull (dialogs.print_dialog);
	ev_test_wait_until (gtk_print_unix_dialog_get_selected_printer (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog)) != NULL);

	g_setenv ("PATH", dir, TRUE);
	g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "Error: *dvipdfm*");
	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);
	ev_test_wait_until (done != -1);
	g_setenv ("PATH", path, TRUE);
	g_test_assert_expected_messages ();

	g_assert_cmpint (done, ==, GTK_PRINT_OPERATION_RESULT_ERROR);
	ev_print_operation_get_error (op, &error);
	g_assert_error (error, GTK_PRINT_ERROR, GTK_PRINT_ERROR_GENERAL);
	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

	g_object_unref (op);
	g_object_unref (document);
	g_rmdir (dir);
}

#if EV_TEST_HAVE_PDF
typedef enum {
	EXPORT_EMPTY,
	EXPORT_MISSING,
	EXPORT_VALID
} ExportResult;

static EvFileExporterInterface exporter_iface;
static gchar                  *export_path;
static const gchar            *export_output;
static ExportResult            export_result;

static void
export_begin (EvFileExporter        *exporter,
	      EvFileExporterContext *fc)
{
	g_autoptr(GError) error = NULL;

	/* Not before: the print dialog asks whether to replace it */
	g_file_set_contents (export_output, "Old", -1, &error);
	g_assert_no_error (error);

	g_free (export_path);
	export_path = g_strdup (fc->filename);
	exporter_iface.begin (exporter, fc);
}

static void
export_end (EvFileExporter *exporter)
{
	exporter_iface.end (exporter);
	if (export_result == EXPORT_EMPTY)
		g_assert_cmpint (truncate (export_path, 0), ==, 0);
	else if (export_result == EXPORT_MISSING)
		g_assert_cmpint (g_unlink (export_path), ==, 0);
}
#endif

/* The exporters cannot return errors: one that failed leaves an empty file,
 * or none.  It was printed anyway, over the file chosen by the user */
static void
test_print_export_no_output (void)
{
#if EV_TEST_HAVE_PDF
	static const struct {
		ExportResult result;
		gint         response;
	} tests[] = {
		{ EXPORT_EMPTY, GTK_RESPONSE_OK },
		{ EXPORT_MISSING, GTK_RESPONSE_OK },
		{ EXPORT_EMPTY, GTK_RESPONSE_APPLY /* Preview */ },
		/* The failed ones do not block the next */
		{ EXPORT_VALID, GTK_RESPONSE_OK },
	};
	g_autoptr(GError)           error = NULL;
	g_autoptr(GtkPrintSettings) settings = gtk_print_settings_new ();
	g_autofree gchar           *dir = g_dir_make_tmp ("test-ev-view-XXXXXX", &error);
	g_autofree gchar           *output = g_build_filename (dir, "output.pdf", NULL);
	g_autofree gchar           *uri = g_filename_to_uri (output, NULL, NULL);
	EvFileExporterInterface    *iface;
	EvDocument                 *document;
	GtkWidget                  *window;
	guint                       i;

	g_assert_no_error (error);
	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		g_rmdir (dir);
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	iface = g_type_interface_peek (G_OBJECT_GET_CLASS (document), EV_TYPE_FILE_EXPORTER);
	exporter_iface = *iface;
	iface->begin = export_begin;
	iface->end = export_end;

	gtk_print_settings_set_printer (settings, "Print to File");
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "pdf");
	window = gtk_window_new ();
	export_output = output;

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		g_autofree gchar *contents = NULL;
		EvPrintOperation *op;
		PrintDialogs      dialogs = { NULL, NULL };
		gint              done = -1;

		export_result = tests[i].result;

		g_setenv ("EV_PRINT", "export", TRUE);
		op = ev_print_operation_new (document);
		g_unsetenv ("EV_PRINT");
		ev_print_operation_set_print_settings (op, settings);
		g_signal_connect (op, "done", G_CALLBACK (done_cb), &done);
		ev_print_operation_run (op, GTK_WINDOW (window));

		find_print_dialogs (&dialogs);
		g_assert_nonnull (dialogs.print_dialog);
		ev_test_wait_until (gtk_print_unix_dialog_get_selected_printer (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog)) != NULL);

		ev_test_ignore_leaks (TRUE);
		gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), tests[i].response);
		ev_test_wait_until (done != -1);
		ev_test_ignore_leaks (FALSE);

		g_file_get_contents (output, &contents, NULL, NULL);
		if (tests[i].result == EXPORT_VALID) {
			g_assert_cmpint (done, ==, GTK_PRINT_OPERATION_RESULT_APPLY);
			g_assert_true (g_str_has_prefix (contents, "%PDF"));
		} else {
			g_assert_cmpint (done, ==, GTK_PRINT_OPERATION_RESULT_ERROR);
			ev_print_operation_get_error (op, &error);
			g_assert_error (error, GTK_PRINT_ERROR, GTK_PRINT_ERROR_GENERAL);
			g_assert_cmpstr (contents, ==, "Old");
			g_clear_error (&error);
		}
		g_object_unref (op);
		g_assert_false (g_file_test (export_path, G_FILE_TEST_EXISTS));
		g_assert_false (has_open_file ("evince_print."));
		g_unlink (output);
	}

	*iface = exporter_iface;
	g_clear_pointer (&export_path, g_free);
	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (document);
	g_rmdir (dir);
#else
	g_test_skip ("PDF backend not built");
#endif
}

static gboolean
job_is_running (void)
{
	return ev_job_scheduler_get_running_thread_job () != NULL;
}

/* A print job cancelled while it runs adds an idle to finish the page:
 * finalizing the operation before the job ends must remove it */
static void
test_print_cancel_running_job_then_finalize (void)
{
	EvDocument       *document;
	EvPrintOperation *op;
	GtkPrintSettings *settings;
	PrintDialogs      dialogs = { NULL, NULL };
	gboolean          timed_out = FALSE;
	guint             timeout_id;
	gchar            *output, *uri;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (!document)
		return;

	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("Documents in the sandbox are printed with the exporter");
		g_object_unref (document);
		return;
	}

	op = ev_print_operation_new (document);
	g_assert_nonnull (op);

	output = g_build_filename (g_get_tmp_dir (), "test-ev-view-print-XXXXXX", NULL);
	g_close (g_mkstemp (output), NULL);
	g_unlink (output);
	uri = g_filename_to_uri (output, NULL, NULL);

	settings = gtk_print_settings_new ();
	gtk_print_settings_set_printer (settings, "Print to File");
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, uri);
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_FILE_FORMAT, "ps");
	ev_print_operation_set_print_settings (op, settings);
	g_object_unref (settings);

	ev_print_operation_run (op, NULL);

	find_print_dialogs (&dialogs);
	g_assert_nonnull (dialogs.print_dialog);

	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out &&
	       gtk_print_unix_dialog_get_selected_printer (GTK_PRINT_UNIX_DIALOG (dialogs.print_dialog)) == NULL)
		g_main_context_iteration (NULL, TRUE);
	if (timed_out) {
		g_test_skip ("No \"Print to File\" printer");
		gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_CANCEL);
		goto out;
	}
	g_source_remove (timeout_id);

	/* The job of the first page blocks on the document lock */
	ev_document_doc_mutex_lock ();
	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_OK);

	timed_out = FALSE;
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && !job_is_running ())
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);
	g_assert_false (timed_out);

	ev_print_operation_cancel (op);
	g_object_unref (op);
	op = NULL;
	ev_document_doc_mutex_unlock ();

	timed_out = FALSE;
	timeout_id = g_timeout_add (500, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);

out:
	if (op != NULL)
		g_object_unref (op);
	g_object_unref (document);
	g_unlink (output);
	g_free (output);
	g_free (uri);
}

static gboolean
get_gtk_operation_cb (GSignalInvocationHint *hint,
		      guint                  n_params,
		      const GValue          *params,
		      gpointer               user_data)
{
	g_set_object ((GObject **) user_data, g_value_get_object (&params[0]));

	return FALSE;
}

/* The dialog of GTK has more widgets of this type */
static GtkWidget *
find_page_scaling (GtkWidget *widget)
{
	GtkWidget *child;
	GtkWidget *found = NULL;

	if (GTK_IS_DROP_DOWN (widget)) {
		GListModel *model = gtk_drop_down_get_model (GTK_DROP_DOWN (widget));

		if (GTK_IS_STRING_LIST (model) &&
		    g_strcmp0 (gtk_string_list_get_string (GTK_STRING_LIST (model), 1),
			       "Shrink to Printable Area") == 0)
			return widget;
	}

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_page_scaling (child);

	return found;
}

static gboolean
is_option_active (GtkWidget   *widget,
		  const gchar *label)
{
	GtkWidget *child;
	gboolean   active = FALSE;

	if (GTK_IS_CHECK_BUTTON (widget) &&
	    g_strcmp0 (gtk_check_button_get_label (GTK_CHECK_BUTTON (widget)), label) == 0)
		return gtk_check_button_get_active (GTK_CHECK_BUTTON (widget));

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && !active;
	     child = gtk_widget_get_next_sibling (child))
		active = is_option_active (child, label);

	return active;
}

/* Issue #2027: the options of Page Handling were taken only when the
 * dialog applied its widget, which the print portal does not have. Here
 * the dialog has it, but does not apply it. The paper size and the
 * borders are only for the dialog, as the portal does not show them */
static void
test_print_page_handling_not_applied (gconstpointer data)
{
	gboolean           saved = GPOINTER_TO_INT (data);
#if EV_TEST_HAVE_PDF
	EvDocument        *document;
	EvPrintOperation  *op;
	GtkPrintOperation *gtk_op = NULL;
	GtkPrintSettings  *settings;
	PrintDialogs       dialogs = { NULL, NULL };
	GtkWidget         *page_scaling;
	g_autoptr(GtkPageSetup) setup = gtk_page_setup_new ();
	g_autoptr(GtkPaperSize) paper = gtk_paper_size_copy (gtk_page_setup_get_paper_size (setup));

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("test-dual-sizes.pdf");
	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("Documents in the sandbox are printed with the exporter");
		g_object_unref (document);
		return;
	}

	op = ev_print_operation_new (document);
	settings = gtk_print_settings_new ();
	if (saved) {
		gtk_print_settings_set_bool (settings, "evince-print-setting-page-autorotate", FALSE);
		gtk_print_settings_set_int (settings, "evince-print-setting-page-scale", 2);
		gtk_print_settings_set_bool (settings, "evince-print-setting-page-size", TRUE);
		gtk_print_settings_set_bool (settings, "evince-print-setting-page-draw-borders", TRUE);
	}
	ev_print_operation_set_print_settings (op, settings);
	g_object_unref (settings);

	/* The only way to the operation of GTK, as we do not export it */
	g_signal_add_emission_hook (g_signal_lookup ("create-custom-widget",
						     GTK_TYPE_PRINT_OPERATION),
				    0, get_gtk_operation_cb, &gtk_op, NULL);
	ev_print_operation_run (op, NULL);
	g_assert_nonnull (gtk_op);

	/* The first page is landscape, the second one portrait */
	g_signal_emit_by_name (gtk_op, "request-page-setup", NULL, 0, setup);
	g_assert_cmpint (gtk_page_setup_get_orientation (setup), ==,
			 saved ? GTK_PAGE_ORIENTATION_PORTRAIT : GTK_PAGE_ORIENTATION_LANDSCAPE);
	g_signal_emit_by_name (gtk_op, "request-page-setup", NULL, 1, setup);
	g_assert_cmpint (gtk_page_setup_get_orientation (setup), ==,
			 GTK_PAGE_ORIENTATION_PORTRAIT);
	g_assert_true (gtk_paper_size_is_equal (gtk_page_setup_get_paper_size (setup), paper));

	find_print_dialogs (&dialogs);
	g_assert_nonnull (dialogs.print_dialog);
	g_assert_cmpint (is_option_active (dialogs.print_dialog,
					   "Select page size using document page size"), ==, saved);
	g_assert_cmpint (is_option_active (dialogs.print_dialog,
					   "Draw border around pages"), ==, saved);
	/* Shrink by default, or the saved Fit to Printable Area */
	page_scaling = find_page_scaling (dialogs.print_dialog);
	g_assert_nonnull (page_scaling);
	g_assert_cmpuint (gtk_drop_down_get_selected (GTK_DROP_DOWN (page_scaling)), ==, saved ? 2 : 1);

	/* Now with the widget applied */
	gtk_drop_down_set_selected (GTK_DROP_DOWN (page_scaling), 0);
	g_signal_emit_by_name (gtk_op, "custom-widget-apply", page_scaling);
	settings = ev_print_operation_get_print_settings (op);
	g_assert_cmpint (gtk_print_settings_get_int_with_default (settings, "evince-print-setting-page-scale", -1), ==, 0);

	gtk_dialog_response (GTK_DIALOG (dialogs.print_dialog), GTK_RESPONSE_CANCEL);
	g_object_unref (gtk_op);
	g_object_unref (op);
	g_object_unref (document);
#else
	g_test_skip ("PDF backend not built");
#endif
}
#endif /* GTKUNIXPRINT_ENABLED */

static GtkWidget *
create_view_window (EvDocumentModel *model,
		    GtkWidget      **view)
{
	GtkWidget *window;
	GtkWidget *scrolled_window;

	window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (window), 600, 800);
	scrolled_window = gtk_scrolled_window_new ();
	*view = GTK_WIDGET (ev_view_new ());
	ev_view_set_model (EV_VIEW (*view), model);
	gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled_window), *view);
	gtk_window_set_child (GTK_WINDOW (window), scrolled_window);
	move_pointer_away ();
	gtk_window_present (GTK_WINDOW (window));

	return window;
}

/* Let the jobs of the visible pages finish */
static gboolean
wait_for_page_data (GtkWidget *view)
{
	process_events ();

	return TRUE;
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

	if (!ev_test_init_gtk ()) {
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
	g_assert_true (wait_for_page_data (view));
	g_assert_true (focus_next_form_field (view));

	ev_document_model_set_document (model, other);

	/* Activating uses the focused element of the view */
	g_signal_emit_by_name (view, "activate");
	g_assert_true (focus_next_form_field (view));

	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (model);
	g_object_unref (other);
	g_object_unref (document);

	g_log_set_always_fatal (fatal_mask);
}

static GtkWidget *
find_child (GtkWidget *view,
	    GType      type)
{
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (G_TYPE_CHECK_INSTANCE_TYPE (child, type))
			return child;
	}

	return NULL;
}

/* Focus the text field of test-features.pdf with the keyboard, which adds
 * a GtkEntry to the view */
static GtkWidget *
focus_text_form_field (GtkWidget *view)
{
	GtkWidget *entry = NULL;
	gint       i;

	for (i = 0; i < 10 && entry == NULL; i++) {
		if (!focus_next_form_field (view))
			break;
		entry = find_child (view, GTK_TYPE_ENTRY);
	}

	return entry;
}

/* What GTK does with a key press: it tries the key bindings of the view
 * for the key in order, until one handles it */
static gboolean
activate_key_bindings (GtkWidget       *view,
		       guint            keyval,
		       GdkModifierType  modifiers)
{
	GListModel *controllers = gtk_widget_observe_controllers (view);
	gboolean    handled = FALSE;
	guint       i, j;

	for (i = 0; !handled && i < g_list_model_get_n_items (controllers); i++) {
		g_autoptr(GObject) controller = g_list_model_get_item (controllers, i);

		if (!GTK_IS_SHORTCUT_CONTROLLER (controller))
			continue;

		for (j = 0; !handled && j < g_list_model_get_n_items (G_LIST_MODEL (controller)); j++) {
			g_autoptr(GtkShortcut) shortcut = g_list_model_get_item (G_LIST_MODEL (controller), j);
			GtkShortcutTrigger *trigger = gtk_shortcut_get_trigger (shortcut);

			if (!GTK_IS_KEYVAL_TRIGGER (trigger) ||
			    gtk_keyval_trigger_get_keyval (GTK_KEYVAL_TRIGGER (trigger)) != keyval ||
			    gtk_keyval_trigger_get_modifiers (GTK_KEYVAL_TRIGGER (trigger)) != modifiers)
				continue;

			handled = gtk_shortcut_action_activate (gtk_shortcut_get_action (shortcut), 0, view,
								gtk_shortcut_get_arguments (shortcut));
		}
	}
	g_object_unref (controllers);

	return handled;
}

static GtkWidget *
create_form_field_view (EvDocument       *document,
			EvDocumentModel **model)
{
	GtkWidget *view;

	*model = ev_document_model_new_with_document (document);
	create_view_window (*model, &view);
	g_assert_true (wait_for_page_data (view));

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

	if (!ev_test_init_gtk ()) {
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

	gtk_editable_set_text (GTK_EDITABLE (entry), "Other");
	g_signal_emit_by_name (entry, "changed");
	g_signal_emit_by_name (entry, "changed");

	gtk_window_destroy (GTK_WINDOW (gtk_widget_get_root (view)));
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

	if (!ev_test_init_gtk ()) {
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

	gtk_editable_set_text (GTK_EDITABLE (entry), "evince");
	gtk_editable_set_text (GTK_EDITABLE (entry), "EVINCE");

	/* Activating the entry removes it, which saves the field */
	g_object_add_weak_pointer (G_OBJECT (entry), (gpointer *) &entry);
	g_signal_emit_by_name (entry, "activate");
	while (entry != NULL)
		g_main_context_iteration (NULL, TRUE);

	text = ev_document_forms_form_field_text_get_text (EV_DOCUMENT_FORMS (document),
							   field);
	g_assert_cmpstr (text, ==, "EVINCE");
	g_free (text);

	gtk_window_destroy (GTK_WINDOW (gtk_widget_get_root (view)));
	g_object_unref (field);
	g_object_unref (model);
	g_object_unref (document);

	g_log_set_always_fatal (fatal_mask);
}

/* The field was shown empty, and its edits were not saved */
static void
test_view_form_field_text_multiline (void)
{
	ViewFixture    f;
	EvFormField   *field;
	GtkWidget     *text_view = NULL;
	GtkTextBuffer *buffer;
	gchar         *text;
	gint           i;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	for (i = 0; i < 10 && text_view == NULL; i++) {
		g_assert_true (focus_next_form_field (f.view));
		text_view = find_child (f.view, GTK_TYPE_TEXT_VIEW);
	}
	g_assert_nonnull (text_view);
	field = g_object_ref (g_object_get_data (G_OBJECT (text_view), "form-field"));

	buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (text_view));
	g_object_get (buffer, "text", &text, NULL);
	g_assert_cmpstr (text, ==, "Hello");
	g_free (text);

	/* The field is saved when it loses the focus */
	gtk_text_buffer_set_text (buffer, "Two\nlines", -1);
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	text = ev_document_forms_form_field_text_get_text (EV_DOCUMENT_FORMS (f.document),
							   field);
	g_assert_cmpstr (text, ==, "Two\nlines");
	g_free (text);

	g_object_unref (field);
	view_fixture_clear (&f);
}

/* The view keeps the form fields of the document in its page cache. To
 * see them, the document is of a subclass of the PDF document that keeps
 * the buttons it hands out for the first page */
static EvDocumentFormsInterface *recording_parent_forms_iface;
static GPtrArray *recording_buttons;
/* The choice that has no text, if it is not -1 */
static gint recording_choice_without_text = -1;

static EvMappingList *
recording_get_form_fields (EvDocumentForms *forms,
			   EvPage          *page)
{
	EvMappingList *fields;
	GList         *l;

	fields = recording_parent_forms_iface->get_form_fields (forms, page);
	if (page->index != 0)
		return fields;

	g_ptr_array_set_size (recording_buttons, 0);
	for (l = ev_mapping_list_get_list (fields); l != NULL; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;

		if (EV_IS_FORM_FIELD_BUTTON (field))
			g_ptr_array_add (recording_buttons, g_object_ref (field));
	}

	return fields;
}

static gchar *
recording_choice_get_item (EvDocumentForms *forms,
			   EvFormField     *field,
			   gint             index)
{
	if (index == recording_choice_without_text)
		return NULL;

	return recording_parent_forms_iface->form_field_choice_get_item (forms, field, index);
}

static void
recording_forms_iface_init (EvDocumentFormsInterface *iface)
{
	recording_parent_forms_iface = g_type_interface_peek_parent (iface);
	iface->form_field_choice_get_item = recording_choice_get_item;
	iface->get_form_fields = recording_get_form_fields;
}

static EvDocument *
load_recording_document (const gchar *filename)
{
	static GType type = 0;
	EvDocument  *document;
	GError      *error = NULL;
	gchar       *uri;

	if (type == 0) {
		const GInterfaceInfo forms_info = {
			(GInterfaceInitFunc) recording_forms_iface_init, NULL, NULL
		};
		GTypeQuery query;
		GTypeInfo  info = { 0 };

		/* Loads the PDF backend */
		document = ev_test_load_document_or_fail (filename);
		g_type_query (G_OBJECT_TYPE (document), &query);
		info.class_size = query.class_size;
		info.instance_size = query.instance_size;
		type = g_type_register_static (G_OBJECT_TYPE (document),
					       "TestRecordingDocument", &info, 0);
		g_type_add_interface_static (type, EV_TYPE_DOCUMENT_FORMS, &forms_info);
		g_object_unref (document);
	}

	document = g_object_new (type, NULL);
	uri = ev_test_get_uri (filename);
	ev_document_load (document, uri, &error);
	g_assert_no_error (error);
	g_free (uri);

	return document;
}

/* Checks that the view agrees with the document, and returns the button
 * that is checked */
static guint
get_checked_radio (EvDocument *document)
{
	guint checked = G_MAXUINT;
	guint i;

	g_assert_cmpuint (recording_buttons->len, ==, 3);
	for (i = 0; i < recording_buttons->len; i++) {
		EvFormField *button = g_ptr_array_index (recording_buttons, i);
		gboolean     state;

		state = ev_document_forms_form_field_button_get_state (EV_DOCUMENT_FORMS (document),
								       button);
		g_assert_cmpint (EV_FORM_FIELD_BUTTON (button)->state, ==, state);
		if (state) {
			g_assert_cmpuint (checked, ==, G_MAXUINT);
			checked = i;
		}
	}
	g_assert_cmpuint (checked, !=, G_MAXUINT);

	return checked;
}

/* Like pressing Space on the focused button */
static void
activate_focused_radio (GtkWidget *view)
{
	g_assert_true (activate_key_bindings (view, GDK_KEY_space, 0));
	process_events ();
}

/* Issue #1509: choosing a radio button left the others of its group
 * checked in the view */
static void
test_view_form_field_radio_checked (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *view;
	guint            chosen;
	guint            checked;
	guint            i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if !EV_TEST_HAVE_PDF
	g_test_skip ("PDF backend not built");
	return;
#else
	recording_buttons = g_ptr_array_new_with_free_func (g_object_unref);
	document = load_recording_document ("test-a11y.pdf");
	view = create_form_field_view (document, &model);

	/* Choose each button of the group in turn, then the last one again.
	 * The window may have given the focus to the first one, which is
	 * checked */
	checked = get_checked_radio (document);
	chosen = 1 << checked;
	for (i = 0; i < 3 && chosen != 0x7; i++) {
		g_assert_true (focus_next_form_field (view));
		activate_focused_radio (view);
		checked = get_checked_radio (document);
		chosen |= 1 << checked;
	}
	g_assert_cmpuint (chosen, ==, 0x7);
	activate_focused_radio (view);
	g_assert_cmpuint (get_checked_radio (document), ==, checked);

	gtk_window_destroy (GTK_WINDOW (gtk_widget_get_root (view)));
	g_object_unref (model);
	g_object_unref (document);
	g_clear_pointer (&recording_buttons, g_ptr_array_unref);
#endif
}

/* GTK 4 cannot synthesize events: emit the signal of the controller */
static void
motion_at (GtkWidget *view,
	   gdouble    x,
	   gdouble    y)
{
	GListModel *controllers = gtk_widget_observe_controllers (view);
	guint       i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		g_autoptr(GtkEventController) controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_EVENT_CONTROLLER_MOTION (controller)) {
			g_signal_emit_by_name (controller, "motion", x, y);
			break;
		}
	}
	g_object_unref (controllers);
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

	if (!ev_test_init_gtk ()) {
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
	g_assert_true (wait_for_page_data (view));

	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	/* Named destination that does not exist */
	motion_at (view, page_area.x + border.left + 50, page_area.y + border.top + 150);
	/* Explicit destination to an object that is not a page */
	motion_at (view, page_area.x + border.left + 150, page_area.y + border.top + 150);

	gtk_window_destroy (GTK_WINDOW (window));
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

/* The area of the first link of the first page to a destination in the
 * document, in points */
static EvRectangle
find_goto_dest_link (EvDocument *document)
{
	EvMappingList *links;
	EvMapping     *mapping = NULL;
	EvPage        *page;
	EvRectangle    area;
	GList         *l;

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
	area = mapping->area;
	ev_mapping_list_unref (links);

	return area;
}

/* The link preview is shown after a delay, which was not removed when the
 * view was destroyed */
static void
test_view_link_preview_destroyed (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	EvRectangle      area;
	GtkWidget       *window;
	GtkWidget       *view;
	GdkRectangle     page_area;
	GtkBorder        border;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-links.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	area = find_goto_dest_link (document);

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_data (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	motion_at (view,
		   page_area.x + border.left + (area.x1 + area.x2) / 2,
		   page_area.y + border.top + (area.y1 + area.y2) / 2);

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop_for (500);

	g_object_unref (model);
	g_object_unref (document);
}

/* More than the pages preloaded after the first one */
#define TEST_NO_RENDER_N_PAGES 10

/* A document with a link on the first page to the last one, which is
 * rendered only if @render_last. The pages between them never are. The
 * first page also has a video, below the link */
typedef struct {
	EvDocument parent;
	gboolean   render_last;
} TestNoRenderDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestNoRenderDocumentClass;

GType test_no_render_document_get_type (void);

static void test_no_render_document_links_init (EvDocumentLinksInterface *iface);
static void test_no_render_document_media_init (EvDocumentMediaInterface *iface);

G_DEFINE_TYPE_WITH_CODE (TestNoRenderDocument, test_no_render_document, EV_TYPE_DOCUMENT,
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_LINKS,
						test_no_render_document_links_init)
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_MEDIA,
						test_no_render_document_media_init))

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
	return TEST_NO_RENDER_N_PAGES;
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

	if (rc->page->index != 0 &&
	    !(((TestNoRenderDocument *) document)->render_last &&
	      rc->page->index == TEST_NO_RENDER_N_PAGES - 1))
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
	g_autoptr(EvLinkDest) dest = NULL;
	g_autoptr(EvLinkAction) action = NULL;
	EvMapping *mapping;

	if (page->index != 0)
		return ev_mapping_list_new (page->index, NULL, g_object_unref);

	dest = ev_link_dest_new_page (TEST_NO_RENDER_N_PAGES - 1);
	action = ev_link_action_new_dest (dest);
	mapping = g_new (EvMapping, 1);
	mapping->area.x1 = 10;
	mapping->area.y1 = 10;
	mapping->area.x2 = 100;
	mapping->area.y2 = 50;
	mapping->data = ev_link_new ("To the last page", action);

	return ev_mapping_list_new (0, g_list_prepend (NULL, mapping), g_object_unref);
}

static void
test_no_render_document_links_init (EvDocumentLinksInterface *iface)
{
	iface->get_links = test_no_render_get_links;
}

static EvMappingList *
test_no_render_get_media_mapping (EvDocumentMedia *document_media,
				  EvPage          *page)
{
	EvMapping *mapping;

	if (page->index != 0)
		return NULL;

	mapping = g_new (EvMapping, 1);
	mapping->area.x1 = 10;
	mapping->area.y1 = 100;
	mapping->area.x2 = 150;
	mapping->area.y2 = 200;
	mapping->data = ev_media_new_for_uri (page, "file:///dev/null");

	return ev_mapping_list_new (0, g_list_prepend (NULL, mapping), g_object_unref);
}

static void
test_no_render_document_media_init (EvDocumentMediaInterface *iface)
{
	iface->get_media_mapping = test_no_render_get_media_mapping;
}

static EvDocumentModel *
create_no_render_model_of_type (GType    type,
				gboolean render_last)
{
	g_autoptr(GInputStream) stream = g_memory_input_stream_new ();
	EvDocument      *document;
	EvDocumentModel *model;

	document = g_object_new (type, NULL);
	((TestNoRenderDocument *) document)->render_last = render_last;
	g_assert_true (ev_document_load_stream (document, stream,
						EV_DOCUMENT_LOAD_FLAG_NONE,
						NULL, NULL));

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);
	g_object_unref (document);

	return model;
}

static EvDocumentModel *
create_no_render_model (gboolean render_last)
{
	return create_no_render_model_of_type (test_no_render_document_get_type (), render_last);
}

/* The first page of a TestNoRenderDocument with an image that, without a
 * pixbuf, the document cannot give, as poppler for an image it fails to
 * decode, or the sandbox when the helper fails */
typedef struct {
	TestNoRenderDocument parent;

	GdkPixbuf *pixbuf; /* not owned */
} TestNoImageDocument;

typedef struct {
	TestNoRenderDocumentClass parent_class;
} TestNoImageDocumentClass;

GType test_no_image_document_get_type (void);

static void test_no_image_document_images_init (EvDocumentImagesInterface *iface);

G_DEFINE_TYPE_WITH_CODE (TestNoImageDocument, test_no_image_document,
			 test_no_render_document_get_type (),
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_IMAGES,
						test_no_image_document_images_init))

static void
test_no_image_document_init (TestNoImageDocument *self)
{
}

static void
test_no_image_document_class_init (TestNoImageDocumentClass *klass)
{
}

static EvMappingList *
test_no_image_get_image_mapping (EvDocumentImages *document_images,
				 EvPage           *page)
{
	EvMapping *mapping;

	if (page->index != 0)
		return ev_mapping_list_new (page->index, NULL, g_object_unref);

	mapping = g_new (EvMapping, 1);
	mapping->area.x1 = 10;
	mapping->area.y1 = 220;
	mapping->area.x2 = 150;
	mapping->area.y2 = 280;
	mapping->data = ev_image_new (0, 0);

	return ev_mapping_list_new (0, g_list_prepend (NULL, mapping), g_object_unref);
}

static GdkPixbuf *
test_no_image_get_image (EvDocumentImages *document_images,
			 EvImage          *image)
{
	GdkPixbuf *pixbuf = ((TestNoImageDocument *) document_images)->pixbuf;

	return pixbuf != NULL ? g_object_ref (pixbuf) : NULL;
}

static void
test_no_image_document_images_init (EvDocumentImagesInterface *iface)
{
	iface->get_image_mapping = test_no_image_get_image_mapping;
	iface->get_image = test_no_image_get_image;
}

static GtkDragSource *
get_drag_source (GtkWidget *widget)
{
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers (widget);
	guint i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		g_autoptr(GObject) controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_DRAG_SOURCE (controller))
			return GTK_DRAG_SOURCE (controller);
	}

	return NULL;
}

/* The content of dragging the image of a TestNoImageDocument */
static GdkContentProvider *
drag_image (GdkPixbuf *pixbuf)
{
	GdkContentProvider *content = NULL;
	EvDocumentModel    *model;
	GtkDragSource      *source;
	GtkWidget          *window;
	GtkWidget          *view;
	GdkRectangle        page_area;
	GtkBorder           border;

	model = create_no_render_model_of_type (test_no_image_document_get_type (), FALSE);
	((TestNoImageDocument *) ev_document_model_get_document (model))->pixbuf = pixbuf;
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_data (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	source = get_drag_source (view);
	g_assert_nonnull (source);
	g_signal_emit_by_name (source, "prepare",
			       (gdouble) page_area.x + border.left + 50,
			       (gdouble) page_area.y + border.top + 250,
			       &content);

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop_for (100);

	g_object_unref (model);

	return content;
}

/* Dragging an image that the document cannot give starts no drag */
static void
test_view_drag_missing_image (void)
{
	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	g_assert_null (drag_image (NULL));
}

/* Without a temporary file for the image, the drag has only the image */
static void
test_view_drag_image_no_tmp_file (void)
{
	g_autoptr(GdkContentFormats) formats = NULL;
	g_autoptr(GError)            error = NULL;
	g_autofree gchar            *filename = NULL;
	g_autofree gchar            *tmp_dir = NULL;
	g_autofree gchar            *saved_dir = NULL;
	GdkContentProvider          *content;
	GdkPixbuf                   *pixbuf;
	GValue                       value = G_VALUE_INIT;
	int                          fd;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	/* A file in the place of the temporary directory makes creating
	 * files there fail for any user, root included */
	fd = ev_mkstemp ("drag.XXXXXX", &filename, &error);
	g_assert_no_error (error);
	close (fd);
	g_assert_cmpint (g_unlink (filename), ==, 0);
	tmp_dir = g_path_get_dirname (filename);
	saved_dir = g_strconcat (tmp_dir, ".saved", NULL);
	g_assert_cmpint (g_rename (tmp_dir, saved_dir), ==, 0);
	g_assert_true (g_file_set_contents (tmp_dir, "", 0, &error));
	g_assert_no_error (error);

	pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 4, 3);
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING, "Error saving image: *");
	content = drag_image (pixbuf);
	g_test_assert_expected_messages ();

	g_assert_cmpint (g_unlink (tmp_dir), ==, 0);
	g_assert_cmpint (g_rename (saved_dir, tmp_dir), ==, 0);

	g_assert_nonnull (content);
	formats = gdk_content_provider_ref_formats (content);
	g_assert_false (gdk_content_formats_contain_gtype (formats, G_TYPE_FILE));
	g_value_init (&value, GDK_TYPE_PIXBUF);
	g_assert_true (gdk_content_provider_get_value (content, &value, &error));
	g_assert_no_error (error);
	g_assert_true (g_value_get_object (&value) == pixbuf);

	g_value_unset (&value);
	g_object_unref (content);
	g_assert_finalize_object (pixbuf);
}

/* When the thumbnail of the link preview failed, the popover was removed
 * but not the delay to show it, which then showed a NULL popover */
static void
test_view_link_preview_failed_thumbnail (void)
{
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	GdkRectangle     page_area;
	GtkBorder        border;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	model = create_no_render_model (FALSE);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_data (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	motion_at (view, page_area.x + border.left + 50, page_area.y + border.top + 30);
	run_main_loop_for (1000);

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop_for (100);

	g_object_unref (model);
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

static void
page_scroll (ViewFixture  *f,
	     GtkScrollType scroll)
{
	g_signal_emit_by_name (f->view, "scroll", scroll, GTK_ORIENTATION_VERTICAL);
	wait_for_adjustment_settled (gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f->view)));
}

static gboolean
page_forward_scrolls (ViewFixture *f)
{
	GtkAdjustment *vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f->view));

	gtk_adjustment_set_value (vadjustment, 0);
	page_scroll (f, GTK_SCROLL_PAGE_FORWARD);

	return gtk_adjustment_get_value (vadjustment) > 0;
}

/* The keys that scroll stopped working once a key moved the caret, or
 * activated a form field */
static void
test_view_scroll_after_key_binding (void)
{
	ViewFixture    f;
	GLogLevelFlags fatal_mask;
	gboolean       handled = FALSE;
	gint           i;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	g_assert_true (page_forward_scrolls (&f));

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	g_signal_emit_by_name (f.view, "move-cursor",
			       GTK_MOVEMENT_VISUAL_POSITIONS, 1, FALSE, &handled);
	g_assert_true (handled);
	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), FALSE);
	g_assert_true (page_forward_scrolls (&f));

	view_fixture_clear (&f);

	/* The square annotation of test-features.pdf is not implemented */
	fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	if (!view_fixture_init (&f, "test-features.pdf"))
		return;

	/* So that its only page does not fit in the view */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 4.0);
	wait_for_adjustment_settled (gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view)));
	g_assert_true (page_forward_scrolls (&f));

	/* A text field, which the key does not activate, and a check box */
	for (i = 0; i < 2; i++) {
		g_assert_true (focus_next_form_field (f.view));
		g_signal_emit_by_name (f.view, "activate");
		g_assert_true (page_forward_scrolls (&f));
	}

	view_fixture_clear (&f);

	g_log_set_always_fatal (fatal_mask);
}

static void
go_to_first_page (ViewFixture *f)
{
	ev_document_model_set_page (f->model, 0);
	wait_for_adjustment_settled (gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f->view)));
	g_assert_cmpint (ev_document_model_get_page (f->model), ==, 0);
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

static void
assert_page_keys_move_caret (ViewFixture *f)
{
	Caret caret;
	gint  page;

	go_to_first_page (f);
	caret_connect (&caret, f->view);
	ev_view_set_caret_cursor_position (EV_VIEW (f->view), 0, 1);
	ev_view_set_caret_cursor_position (EV_VIEW (f->view), 0, 0);
	process_events ();
	g_assert_cmpint (caret.page, ==, 0);

	page = 0;
	while (page < 2) {
		caret.moved = 0;
		page_scroll (f, GTK_SCROLL_PAGE_FORWARD);
		g_assert_cmpint (caret.moved, >, 0);
		g_assert_cmpint (caret.page, >=, page);
		page = caret.page;
		g_assert_true (page_is_in_view (f, page));
	}

	while (page > 0) {
		caret.moved = 0;
		page_scroll (f, GTK_SCROLL_PAGE_BACKWARD);
		g_assert_cmpint (caret.moved, >, 0);
		g_assert_cmpint (caret.page, <=, page);
		page = caret.page;
		g_assert_true (page_is_in_view (f, page));
	}

	g_signal_handlers_disconnect_by_func (f->view, caret_moved_cb, &caret);
}

/* Issue #365: Page Up and Page Down left the caret where it was */
static void
test_view_caret_page_keys (void)
{
	ViewFixture f;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);

	/* When the page fits in the view, the keys change the page */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FIT_PAGE);
	assert_page_keys_move_caret (&f);

	/* Otherwise, they scroll */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 3.0);
	assert_page_keys_move_caret (&f);

	view_fixture_clear (&f);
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

/* With the caret on, Home and End move it along the line instead */
static void
test_view_home_end_caret (void)
{
	ViewFixture f;
	GtkAdjustment *vadjustment;
	Caret caret;
	gdouble value;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 3.0);
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	wait_for_adjustment_settled (vadjustment);

	caret_connect (&caret, f.view);
	ev_view_set_caret_cursor_position (EV_VIEW (f.view), 0, 0);

	g_assert_true (move_to_line_end (f.view, 1));
	g_assert_cmpint (caret.offset, >, 0);
	value = gtk_adjustment_get_value (vadjustment);

	g_assert_true (move_to_line_end (f.view, -1));
	g_assert_cmpint (caret.offset, ==, 0);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, value);

	g_signal_handlers_disconnect_by_func (f.view, caret_moved_cb, &caret);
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

/* At scale 1, the window shows only the top of a page */
static GtkWidget *
create_short_view_window (EvDocumentModel *model,
			  GtkWidget      **view)
{
	GtkWidget *window;
	GtkWidget *scrolled_window;

	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);

	window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (window), 400, 200);
	scrolled_window = gtk_scrolled_window_new ();
	*view = GTK_WIDGET (ev_view_new ());
	ev_view_set_model (EV_VIEW (*view), model);
	gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled_window), *view);
	gtk_window_set_child (GTK_WINDOW (window), scrolled_window);
	gtk_window_present (GTK_WINDOW (window));
	process_events ();

	return window;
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
	GtkWidget *view;
	GtkAdjustment *vadjustment;
	GdkRectangle page_area;
	GtkBorder border;
	gdouble scale;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_with_open_note_or_skip (&area);
	if (document == NULL)
		return;

	model = ev_document_model_new_with_document (document);
	window = create_short_view_window (model, &view);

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

	gtk_window_destroy (GTK_WINDOW (window));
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

	if (!ev_test_init_gtk ()) {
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

	gtk_window_destroy (GTK_WINDOW (window));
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

	if (!ev_test_init_gtk ()) {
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

	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	ev_mapping_list_unref (annots);
	g_object_unref (model);
	g_object_unref (document);
}

/* The windows of the notes are created when the page is drawn. The last
 * page is rendered in advance, but its annotations are only loaded once it
 * is visible, so they arrive after the page was drawn.
 */
static void
test_view_annotation_popup_data_after_draw (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvRectangle area = { 20, 20, 44, 44 };
	GtkWidget *window;
	GtkWidget *view;
	gint last_page;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("4-page.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif
	last_page = ev_document_get_n_pages (document) - 1;
	add_open_note (document, last_page, &area);

	model = ev_document_model_new_with_document (document);
	window = create_short_view_window (model, &view);
	g_assert_cmpint (count_shown_annotation_windows (window), ==, 0);

	ev_document_model_set_page (model, last_page);
	g_assert_cmpint (wait_for_open_note (window), ==, 1);

	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	g_object_unref (model);
	g_object_unref (document);
}

/* Issue #2131: GtkEventControllerScroll reports nothing unless its flags
 * have an axis, so the view never saw Ctrl+wheel */
static void
test_view_scroll_controller (void)
{
	GtkEventControllerScrollFlags flags = GTK_EVENT_CONTROLLER_SCROLL_NONE;
	GListModel *controllers;
	GtkWidget *view;
	guint i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	view = GTK_WIDGET (g_object_ref_sink (ev_view_new ()));
	controllers = gtk_widget_observe_controllers (view);
	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		GObject *controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_EVENT_CONTROLLER_SCROLL (controller))
			flags |= gtk_event_controller_scroll_get_flags (GTK_EVENT_CONTROLLER_SCROLL (controller));
		g_object_unref (controller);
	}
	g_assert_true (flags & GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);

	g_object_unref (controllers);
	g_object_unref (view);
}

#ifdef EV_TEST_HAVE_XTEST
/* GTK 4 cannot create input events: send real ones through the XTEST
 * extension of the X server */
static gboolean
xtest_available (GtkWidget *widget)
{
	GdkDisplay *display = gtk_widget_get_display (widget);
	int event_base, error_base, major, minor;

	return GDK_IS_X11_DISPLAY (display) &&
		XTestQueryExtension (gdk_x11_display_get_xdisplay (display),
				     &event_base, &error_base, &major, &minor);
}

static void
xtest_warp (GtkWidget *widget,
	    gdouble    x,
	    gdouble    y)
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
xtest_click (GtkWidget *widget,
	     gdouble    x,
	     gdouble    y,
	     guint      button)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));

	xtest_warp (widget, x, y);
	XTestFakeButtonEvent (xdisplay, button, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, button, False, CurrentTime);
	XSync (xdisplay, False);
}

/* Button 4 is the wheel up, 5 down, with the modifier key held unless it
 * is NoSymbol */
static void
xtest_wheel (GtkWidget *widget,
	     gdouble    x,
	     gdouble    y,
	     guint      button,
	     KeySym     modifier)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));
	KeyCode key = modifier != NoSymbol ? XKeysymToKeycode (xdisplay, modifier) : 0;

	xtest_warp (widget, x, y);
	if (key != 0)
		XTestFakeKeyEvent (xdisplay, key, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, button, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, button, False, CurrentTime);
	if (key != 0)
		XTestFakeKeyEvent (xdisplay, key, False, CurrentTime);
	XSync (xdisplay, False);
}

static void
xtest_ctrl_wheel (GtkWidget *widget,
		  gdouble    x,
		  gdouble    y,
		  guint      button)
{
	xtest_wheel (widget, x, y, button, XK_Control_L);
}

static gboolean
wait_for_scale_change (EvDocumentModel *model,
		       gdouble          scale)
{
	gboolean timed_out = FALSE;
	guint timeout_id;

	timeout_id = g_timeout_add_seconds (5, timeout_cb, &timed_out);
	while (!timed_out && ev_document_model_get_scale (model) == scale)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);

	return !timed_out;
}
#endif

/* Issue #2131: Ctrl+wheel zooms in and out */
static void
test_view_ctrl_wheel_zoom (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture f;
	gdouble scale;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 1.0);
	process_events ();

	xtest_ctrl_wheel (f.view, 100, 100, 4);
	g_assert_true (wait_for_scale_change (f.model, 1.0));
	scale = ev_document_model_get_scale (f.model);
	g_assert_cmpfloat (scale, >, 1.0);

	xtest_ctrl_wheel (f.view, 100, 100, 5);
	g_assert_true (wait_for_scale_change (f.model, scale));
	g_assert_cmpfloat (ev_document_model_get_scale (f.model), <, scale);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

/* GTK 4 cannot synthesize events: emit the signal of the controller */
static gboolean
scroll_view (GtkWidget *view,
	     gdouble    dx,
	     gdouble    dy)
{
	GListModel *controllers = gtk_widget_observe_controllers (view);
	gboolean    handled = FALSE;
	guint       i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		g_autoptr(GtkEventController) controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_EVENT_CONTROLLER_SCROLL (controller)) {
			g_signal_emit_by_name (controller, "scroll", dx, dy, &handled);
			break;
		}
	}
	g_object_unref (controllers);

	return handled;
}

/* The view skips its allocation while the current page is rendered, and
 * nothing allocates it again when the page is ready */
static void
wait_for_zoom_settled (GtkWidget     *view,
		       GtkAdjustment *adjustment)
{
	wait_for_adjustment_settled (adjustment);
	gtk_widget_queue_resize (view);
	wait_for_adjustment_settled (adjustment);
}

#ifdef EV_TEST_HAVE_XTEST
static gboolean
wait_for_page (EvDocumentModel *model,
	       gint             page)
{
	gboolean timed_out = FALSE;
	guint timeout_id;

	timeout_id = g_timeout_add_seconds (5, timeout_cb, &timed_out);
	while (!timed_out && ev_document_model_get_page (model) != page)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);

	return !timed_out;
}
#endif

/* In non-continuous mode, the wheel turns the pages in the directions
 * in which the page fits in the view */
static void
test_view_wheel_page_turn (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *window;
	GtkWidget *scrolled_window;
	GtkWidget *view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("4-page.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_continuous (model, FALSE);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FIT_PAGE);

	/* Wider than the page, so that fitting the width does not fit the
	 * height */
	window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (window), 600, 300);
	scrolled_window = gtk_scrolled_window_new ();
	view = GTK_WIDGET (ev_view_new ());
	ev_view_set_model (EV_VIEW (view), model);
	gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled_window), view);
	gtk_window_set_child (GTK_WINDOW (window), scrolled_window);
	gtk_window_present (GTK_WINDOW (window));
	process_events ();

	g_assert_true (scroll_view (view, 0, 1));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_true (scroll_view (view, 0, -1));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 0);
	g_assert_true (scroll_view (view, 1, 0));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);

	/* High resolution wheels send fractions of a step */
	g_assert_true (scroll_view (view, 0, 0.5));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);
	g_assert_true (scroll_view (view, 0, 0.5));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 2);

	/* Only the width fits: the vertical wheel scrolls the page */
	ev_document_model_set_sizing_mode (model, EV_SIZING_FIT_WIDTH);
	wait_for_zoom_settled (view, gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view)));
	g_assert_false (scroll_view (view, 0, 1));
	g_assert_true (scroll_view (view, -1, 0));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);

	/* In continuous mode, the wheel always scrolls */
	ev_document_model_set_continuous (model, TRUE);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FIT_PAGE);
	process_events ();
	g_assert_false (scroll_view (view, 0, 1));
	g_assert_cmpint (ev_document_model_get_page (model), ==, 1);

#ifdef EV_TEST_HAVE_XTEST
	/* Real wheel events on X11: Shift+wheel turns the page when only
	 * the width fits */
	if (xtest_available (view)) {
		ev_document_model_set_continuous (model, FALSE);
		ev_document_model_set_sizing_mode (model, EV_SIZING_FIT_WIDTH);
		wait_for_zoom_settled (view, gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view)));

		xtest_wheel (view, 100, 100, 5, XK_Shift_L);
		g_assert_true (wait_for_page (model, 2));

		ev_document_model_set_sizing_mode (model, EV_SIZING_FIT_PAGE);
		process_events ();
		xtest_wheel (view, 100, 100, 4, NoSymbol);
		g_assert_true (wait_for_page (model, 1));
	}
#endif

	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	g_object_unref (model);
	g_object_unref (document);
}

#ifdef EV_TEST_HAVE_XTEST
/* The document point under the pointer stays under it while zooming */
static void
assert_zoom_anchor (GtkAdjustment *adjustment,
		    gdouble        old_value,
		    gdouble        old_upper,
		    gdouble        pointer)
{
	gdouble expected;

	expected = (old_value + pointer) * gtk_adjustment_get_upper (adjustment) / old_upper;
	g_assert_cmpfloat_with_epsilon (gtk_adjustment_get_value (adjustment) + pointer,
					expected, 2.0);
}
#endif

/* Ctrl+wheel zooms around the pointer, which was read from uninitialized
 * variables. The margins keep the view away from the origin of the
 * window */
static void
test_view_ctrl_wheel_zoom_anchor (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture f;
	GtkAdjustment *hadjustment;
	GtkAdjustment *vadjustment;
	gdouble hvalue, hupper, vvalue, vupper;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	gtk_widget_set_margin_start (gtk_widget_get_parent (f.view), 100);
	gtk_widget_set_margin_top (gtk_widget_get_parent (f.view), 100);
	hadjustment = gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (f.view));
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));

	/* Zoomed in enough to scroll in both directions */
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 6.0);
	wait_for_adjustment_settled (vadjustment);
	gtk_adjustment_set_value (hadjustment, 100);
	gtk_adjustment_set_value (vadjustment, 200);
	process_events ();

	hvalue = gtk_adjustment_get_value (hadjustment);
	hupper = gtk_adjustment_get_upper (hadjustment);
	vvalue = gtk_adjustment_get_value (vadjustment);
	vupper = gtk_adjustment_get_upper (vadjustment);
	g_assert_cmpfloat (hvalue, ==, 100);
	g_assert_cmpfloat (vvalue, ==, 200);

	xtest_ctrl_wheel (f.view, 100, 150, 4);
	g_assert_true (wait_for_scale_change (f.model, 6.0));
	wait_for_adjustment_settled (vadjustment);
	assert_zoom_anchor (hadjustment, hvalue, hupper, 100);
	assert_zoom_anchor (vadjustment, vvalue, vupper, 150);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

static GtkWidget *
get_link_preview (GtkWidget *view)
{
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (GTK_IS_POPOVER (child))
			return child;
	}

	return NULL;
}

/* Waits until the preview is shown, or until it is removed */
static gboolean
wait_for_link_preview (GtkWidget *view,
		       gboolean   shown)
{
	gboolean timed_out = FALSE;
	guint timeout_id;
	GtkWidget *popover;

	timeout_id = g_timeout_add_seconds (5, timeout_cb, &timed_out);
	while (!timed_out) {
		popover = get_link_preview (view);
		if (shown ? popover != NULL && gtk_widget_get_mapped (popover) : popover == NULL)
			break;
		g_main_context_iteration (NULL, TRUE);
	}
	if (!timed_out)
		g_source_remove (timeout_id);

	return !timed_out;
}

/* The link preview is a child of the view, which removes all its children
 * when the document is rotated or replaced: the preview was freed but still
 * used. Rotated while it waits to be shown, or replaced once it is shown. */
static void
test_view_link_preview_remove_all (gconstpointer data)
{
	gboolean         reload = GPOINTER_TO_INT (data);
	EvDocument      *document;
	EvDocument      *reloaded;
	EvDocumentModel *model;
	EvRectangle      area;
	GtkWidget       *window;
	GtkWidget       *view;
	GdkRectangle     page_area;
	GtkBorder        border;
	gdouble          x, y;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-links.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif

	area = find_goto_dest_link (document);

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_data (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));
	x = page_area.x + border.left + (area.x1 + area.x2) / 2;
	y = page_area.y + border.top + (area.y1 + area.y2) / 2;

	motion_at (view, x, y);
	ev_test_wait_until (get_link_preview (view) != NULL);
	g_assert_nonnull (get_link_preview (view));
	g_assert_false (gtk_widget_get_mapped (get_link_preview (view)));
	if (reload) {
		/* Once the delay to show it ran out. Not until it maps: on
		 * X11 it did not always map when several runs of the test
		 * shared the X server */
		run_main_loop_for (500);
		g_assert_nonnull (get_link_preview (view));
		reloaded = ev_test_load_document_or_fail ("test-links.pdf");
		ev_document_model_set_document (model, reloaded);
		g_object_unref (reloaded);
	} else {
		ev_document_model_set_rotation (model, 90);
	}
	g_assert_null (get_link_preview (view));

	/* Let the delay to show it run out */
	run_main_loop_for (500);
	g_assert_null (get_link_preview (view));

	/* The same link has a preview again, without leaving it first */
	ev_document_model_set_rotation (model, 0);
	run_main_loop_for (100);
	motion_at (view, x, y);
	ev_test_wait_until (get_link_preview (view) != NULL);
	g_assert_nonnull (get_link_preview (view));

	motion_at (view, 1, 1);
	run_main_loop_for (100);
	g_assert_null (get_link_preview (view));

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop_for (100);

	g_object_unref (model);
	g_object_unref (document);
}

/* Converts a point of page 1 of a document whose first page has 200x300
 * points, from the bottom left corner, to coordinates of the view */
static void
page_point_to_view (GtkWidget *view,
		    gdouble   *x,
		    gdouble   *y)
{
	GtkAdjustment *hadjustment = gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (view));
	GtkAdjustment *vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view));
	GdkRectangle page_area;
	GtkBorder border;
	gdouble scale;

	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));
	scale = (gdouble) (page_area.width - border.left - border.right) / 200;
	*x = page_area.x + border.left + *x * scale - gtk_adjustment_get_value (hadjustment);
	*y = page_area.y + border.top + (300 - *y) * scale - gtk_adjustment_get_value (vadjustment);
}

#ifdef EV_TEST_HAVE_XTEST
static void
xtest_warp_to_page_point (GtkWidget *view,
			  gdouble    x,
			  gdouble    y)
{
	page_point_to_view (view, &x, &y);
	xtest_warp (view, x, y);
	run_main_loop_for (100);
}
#endif

/* Hovering links crashed in GTK: the link preview was replaced and removed
 * while GTK dispatched the motion events (GTK #5190) */
static void
test_view_link_preview_hover (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture f;
	GtkAdjustment *vadjustment;
	GtkWidget *popover;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 2.0);
	wait_for_adjustment_settled (vadjustment);

	/* The FitH link, to page 2 */
	xtest_warp_to_page_point (f.view, 140, 90);
	g_assert_true (wait_for_link_preview (f.view, TRUE));

	/* Straight to other links while their previews are shown */
	xtest_warp_to_page_point (f.view, 140, 75);
	g_assert_true (wait_for_link_preview (f.view, TRUE));
	xtest_warp_to_page_point (f.view, 90, 90);
	g_assert_true (wait_for_link_preview (f.view, TRUE));
	xtest_warp_to_page_point (f.view, 40, 75);
	g_assert_true (wait_for_link_preview (f.view, TRUE));
	popover = get_link_preview (f.view);

	/* Onto the preview, which hides it */
	xtest_warp (popover,
		    gtk_widget_get_width (popover) / 2,
		    gtk_widget_get_height (popover) / 2);
	run_main_loop_for (100);
	xtest_warp (f.view, 5, 5);
	g_assert_true (wait_for_link_preview (f.view, FALSE));

	/* Back to a link and out of it */
	xtest_warp_to_page_point (f.view, 140, 90);
	g_assert_true (wait_for_link_preview (f.view, TRUE));
	xtest_warp_to_page_point (f.view, 100, 40);
	g_assert_true (wait_for_link_preview (f.view, FALSE));

	/* Destroyed with a preview that waits to be shown */
	xtest_warp_to_page_point (f.view, 40, 75);
	g_assert_nonnull (get_link_preview (f.view));
	g_assert_false (gtk_widget_get_mapped (get_link_preview (f.view)));

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

/* Issue #1730: a click outside the pages cancels adding an annotation, and
 * the toolbar needs "annot-cancel-add" to release its button.
 */
static void
test_view_add_annotation_outside_page (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture  f;
	GdkRectangle page_area;
	GtkBorder    border;
	gint         cancelled = 0;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 0.5);
	wait_for_adjustment_settled (gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view)));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &page_area, &border));
	g_assert_cmpint (page_area.x, >, 10);

	g_signal_connect_swapped (f.view, "annot-cancel-add",
				  G_CALLBACK (count_cb), &cancelled);
	ev_view_begin_add_annotation (EV_VIEW (f.view), EV_ANNOTATION_TYPE_TEXT);
	xtest_click (f.view, page_area.x / 2.0,
		     page_area.y + page_area.height / 2.0, 1);
	ev_test_wait_until (cancelled > 0);
	g_assert_cmpint (cancelled, ==, 1);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

static guint
count_annotations (EvDocument *document,
		   gint        page_index)
{
	EvPage        *page = ev_document_get_page (document, page_index);
	EvMappingList *annots;
	guint          n_annots = 0;

	annots = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	if (annots != NULL) {
		n_annots = ev_mapping_list_length (annots);
		ev_mapping_list_unref (annots);
	}
	g_object_unref (page);

	return n_annots;
}

static const GdkRGBA annot_color = { 1., 0., 0., 1. };

static void
annot_created_cb (EvView       *view,
		  EvAnnotation *annot,
		  EvDocument   *document)
{
	/* Nothing can show the annotation yet */
	ev_document_doc_mutex_lock ();
	g_assert_cmpuint (count_annotations (document, ev_annotation_get_page_index (annot)), ==, 0);
	ev_document_doc_mutex_unlock ();

	ev_annotation_set_rgba (annot, &annot_color);
	ev_annotation_markup_set_opacity (EV_ANNOTATION_MARKUP (annot), 0.5);
	if (EV_IS_ANNOTATION_TEXT (annot))
		ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (annot),
					     EV_ANNOTATION_TEXT_ICON_CIRCLE);
}

static void
annot_added_cb (EvView        *view,
		EvAnnotation  *annot,
		EvAnnotation **added)
{
	*added = annot;
}

/* The new annotation, read again from a copy of the document */
static void
assert_saved_annotation (EvDocument *document,
			 GType       type)
{
	g_autofree gchar *filename = NULL;
	g_autofree gchar *uri = NULL;
	GError           *error = NULL;
	EvDocument       *saved;
	EvPage           *page;
	EvMappingList    *annots;
	EvAnnotation     *annot;
	GdkRGBA           rgba;
	gint              fd;

	fd = g_file_open_tmp ("test-ev-view-XXXXXX.pdf", &filename, &error);
	g_assert_no_error (error);
	g_close (fd, NULL);
	uri = g_filename_to_uri (filename, NULL, &error);
	g_assert_no_error (error);

	ev_document_doc_mutex_lock ();
	ev_document_save (document, uri, &error);
	ev_document_doc_mutex_unlock ();
	g_assert_no_error (error);

	saved = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	page = ev_document_get_page (saved, 0);
	annots = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (saved), page);
	g_assert_nonnull (annots);
	g_assert_cmpuint (ev_mapping_list_length (annots), ==, 1);
	annot = ev_mapping_list_nth (annots, 0)->data;
	g_assert_true (g_type_is_a (G_OBJECT_TYPE (annot), type));

	ev_annotation_get_rgba (annot, &rgba);
	g_assert_true (gdk_rgba_equal (&rgba, &annot_color));
	g_assert_cmpfloat_with_epsilon (ev_annotation_markup_get_opacity (EV_ANNOTATION_MARKUP (annot)),
					0.5, 0.01);
	if (EV_IS_ANNOTATION_TEXT (annot))
		g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
				 EV_ANNOTATION_TEXT_ICON_CIRCLE);

	ev_mapping_list_unref (annots);
	g_object_unref (page);
	g_object_unref (saved);
	g_unlink (filename);
}

/* Issue #176: the properties of a new annotation can be set before it is
 * shown */
static void
test_view_annot_created_highlight (void)
{
	ViewFixture   f;
	EvAnnotation *added = NULL;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	g_signal_connect (f.view, "annot-created", G_CALLBACK (annot_created_cb), f.document);
	g_signal_connect (f.view, "annot-added", G_CALLBACK (annot_added_cb), &added);
	ev_view_select_all (EV_VIEW (f.view));
	g_assert_true (ev_view_add_text_markup_annotation_for_selected_text (EV_VIEW (f.view)));
	g_assert_nonnull (added);
	assert_saved_annotation (f.document, EV_TYPE_ANNOTATION_TEXT_MARKUP);

	view_fixture_clear (&f);
}

/* The same for a note, with a click */
static void
test_view_annot_created_note (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture   f;
	EvAnnotation *added = NULL;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	g_signal_connect (f.view, "annot-created", G_CALLBACK (annot_created_cb), f.document);
	g_signal_connect (f.view, "annot-added", G_CALLBACK (annot_added_cb), &added);
	ev_view_begin_add_annotation (EV_VIEW (f.view), EV_ANNOTATION_TYPE_TEXT);
	xtest_click (f.view, gtk_widget_get_width (f.view) / 2.0,
		     gtk_widget_get_height (f.view) / 3.0, 1);
	ev_test_wait_until (added != NULL);
	g_assert_nonnull (added);
	assert_saved_annotation (f.document, EV_TYPE_ANNOTATION_TEXT);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

#ifdef EV_TEST_HAVE_XTEST
/* Press the button at a point of the first page, and release it at another */
static void
xtest_drag_in_page (GtkWidget *view,
		    gdouble    x1,
		    gdouble    y1,
		    gdouble    x2,
		    gdouble    y2)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (view));
	gint     i;

	xtest_warp_to_page_point (view, x1, y1);
	XTestFakeButtonEvent (xdisplay, 1, True, CurrentTime);
	for (i = 1; i <= 4; i++)
		xtest_warp_to_page_point (view, x1 + (x2 - x1) * i / 4, y1 + (y2 - y1) * i / 4);
	XTestFakeButtonEvent (xdisplay, 1, False, CurrentTime);
	XSync (xdisplay, False);
}
#endif

/* Highlighting over an image dragged the image, and the highlight never
 * finished: the next one did not show */
static void
test_view_add_annotation_on_image (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture f;
	gint        added = 0;
	gint        cancelled = 0;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	g_signal_connect_swapped (f.view, "annot-added",
				  G_CALLBACK (count_cb), &added);
	g_signal_connect_swapped (f.view, "annot-cancel-add",
				  G_CALLBACK (count_cb), &cancelled);

	/* There is no text to highlight in the image */
	ev_view_begin_add_annotation (EV_VIEW (f.view), EV_ANNOTATION_TYPE_TEXT_MARKUP);
	xtest_drag_in_page (f.view, 140, 240, 170, 210);
	ev_test_wait_until (added + cancelled > 0);
	g_assert_cmpint (cancelled, ==, 1);
	g_assert_cmpint (added, ==, 0);

	ev_view_begin_add_annotation (EV_VIEW (f.view), EV_ANNOTATION_TYPE_TEXT_MARKUP);
	xtest_drag_in_page (f.view, 22, 274, 80, 274);
	ev_test_wait_until (added + cancelled > 1);
	g_assert_cmpint (cancelled, ==, 1);
	g_assert_cmpint (added, ==, 1);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

#ifdef EV_TEST_HAVE_XTEST
static GtkWidget *
get_media_player (GtkWidget *view)
{
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (GTK_IS_VIDEO (child))
			return child;
	}

	return NULL;
}
#endif

/* Issue #1021: a video stayed over the other pages in non-continuous
 * mode. In continuous mode it is removed once its page is not visible */
static void
test_view_media_page_changed (gconstpointer data)
{
#ifdef EV_TEST_HAVE_XTEST
	gboolean         continuous = GPOINTER_TO_INT (data);
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	GtkWidget       *player;
	GtkAdjustment   *vadjustment;
	GdkRectangle     page_area;
	GtkBorder        border;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	model = create_no_render_model (FALSE);
	ev_document_model_set_continuous (model, continuous);
	window = create_view_window (model, &view);

	if (!xtest_available (view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		gtk_window_destroy (GTK_WINDOW (window));
		g_object_unref (model);
		return;
	}

	g_assert_true (wait_for_page_data (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	xtest_click (view,
		     page_area.x + border.left + 80,
		     page_area.y + border.top + 150, 1);
	ev_test_wait_until ((player = get_media_player (view)) != NULL);
	g_assert_nonnull (player);

	/* The player stops when it is freed */
	g_object_add_weak_pointer (G_OBJECT (player), (gpointer *) &player);
	if (continuous) {
		vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view));
		gtk_adjustment_set_value (vadjustment, 50);
		run_main_loop_for (100);
		g_assert_nonnull (player);
		gtk_adjustment_set_value (vadjustment, page_area.height + 100);
	} else {
		ev_document_model_set_page (model, 1);
	}
	ev_test_wait_until (player == NULL);
	g_assert_null (player);

	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	g_object_unref (model);
#else
	g_test_skip ("Built without XTEST");
#endif
}

/* Issues #2133, #2170 and #2163: the arrow keys scroll the view, and keep
 * the focus in it. The "scroll" key bindings must report that they handled
 * the key, or the window moves the focus with it */
static gboolean
activate_scroll_binding (GtkWidget      *view,
			 GtkScrollType   scroll,
			 GtkOrientation  orientation)
{
	GtkShortcutAction *action = gtk_signal_action_new ("scroll");
	GVariant *args = g_variant_ref_sink (g_variant_new ("(ii)", scroll, orientation));
	gboolean handled;

	handled = gtk_shortcut_action_activate (action, 0, view, args);
	g_variant_unref (args);
	g_object_unref (action);

	return handled;
}

static void
test_view_scroll_keys_keep_focus (void)
{
	ViewFixture f;
	GtkAdjustment *vadjustment;
	GtkWidget *box, *entry, *scrolled;
	gint i;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	/* Another focusable widget above the view, as the zoom entry */
	scrolled = gtk_widget_get_parent (f.view);
	g_object_ref (scrolled);
	gtk_window_set_child (GTK_WINDOW (f.window), NULL);
	box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	entry = gtk_entry_new ();
	gtk_box_append (GTK_BOX (box), entry);
	gtk_widget_set_vexpand (scrolled, TRUE);
	gtk_box_append (GTK_BOX (box), scrolled);
	g_object_unref (scrolled);
	gtk_window_set_child (GTK_WINDOW (f.window), box);

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 2.0);
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	wait_for_adjustment_settled (vadjustment);

	g_assert_true (gtk_widget_grab_focus (f.view));
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (f.window)) == f.view);

#ifdef EV_TEST_HAVE_XTEST
	/* Real key presses on X11 */
	if (xtest_available (f.view)) {
		Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (f.view));
		KeySym keys[] = { XK_Down, XK_Down, XK_Down, XK_Up, XK_Up, XK_Up, XK_Up };

		xtest_warp (f.view, 100, 100);
		process_events ();
		for (i = 0; i < (gint) G_N_ELEMENTS (keys); i++) {
			KeyCode code = XKeysymToKeycode (xdisplay, keys[i]);
			gdouble value = gtk_adjustment_get_value (vadjustment);

			XTestFakeKeyEvent (xdisplay, code, True, CurrentTime);
			XTestFakeKeyEvent (xdisplay, code, False, CurrentTime);
			XSync (xdisplay, False);
			run_main_loop_for (100);
			g_assert_true (gtk_window_get_focus (GTK_WINDOW (f.window)) == f.view);
			if (keys[i] == XK_Down)
				g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), >, value);
			else if (value > 0)
				g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), <, value);
		}
	}
#endif
	/* What GTK does with the key bindings, on any display */
	for (i = 0; i < 3; i++) {
		g_assert_true (activate_scroll_binding (f.view, GTK_SCROLL_STEP_FORWARD,
							GTK_ORIENTATION_VERTICAL));
		process_events ();
	}
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), >, 0);
	for (i = 0; i < 4; i++) {
		g_assert_true (activate_scroll_binding (f.view, GTK_SCROLL_STEP_BACKWARD,
							GTK_ORIENTATION_VERTICAL));
		process_events ();
	}
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, 0);
	g_assert_true (activate_scroll_binding (f.view, GTK_SCROLL_PAGE_FORWARD,
						GTK_ORIENTATION_VERTICAL));
	g_assert_true (activate_scroll_binding (f.view, GTK_SCROLL_PAGE_BACKWARD,
						GTK_ORIENTATION_VERTICAL));

	g_assert_true (gtk_window_get_focus (GTK_WINDOW (f.window)) == f.view);

	view_fixture_clear (&f);
}

static void
test_view_zoom_while_loading (void)
{
	ViewFixture f;
	GtkAdjustment *vadjustment;
	gdouble old_upper;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	old_upper = gtk_adjustment_get_upper (vadjustment);

	/* Clear rendered textures so the view enters loading before the resize */
	ev_view_reload (EV_VIEW (f.view));
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 6.0);
	wait_for_adjustment_settled (vadjustment);

	g_assert_cmpfloat (gtk_adjustment_get_upper (vadjustment), >, old_upper * 2.0);
	g_assert_false (ev_view_is_loading (EV_VIEW (f.view)));

	view_fixture_clear (&f);
}

static gboolean
node_has_color (GskRenderNode *node,
		const GdkRGBA *color)
{
	guint i, n;

	switch (gsk_render_node_get_node_type (node)) {
	case GSK_COLOR_NODE:
		return gdk_rgba_equal (gsk_color_node_get_color (node), color);
	case GSK_CONTAINER_NODE:
		n = gsk_container_node_get_n_children (node);
		for (i = 0; i < n; i++) {
			if (node_has_color (gsk_container_node_get_child (node, i), color))
				return TRUE;
		}
		return FALSE;
	case GSK_OPACITY_NODE:
		return node_has_color (gsk_opacity_node_get_child (node), color);
	case GSK_TRANSFORM_NODE:
		return node_has_color (gsk_transform_node_get_child (node), color);
	case GSK_CLIP_NODE:
		return node_has_color (gsk_clip_node_get_child (node), color);
	default:
		return FALSE;
	}
}

/* The previewer's style must apply to its view: like the main window, the
 * view has the background of the window around the pages, not the theme's
 * background for views */
static void
test_previewer_css (void)
{
	const GdkRGBA window_color = { 0., 1., 0., 1. };
	GtkCssProvider *provider;
	GtkCssProvider *colors;
	GtkWidget *window;
	GtkWidget *view;
	GdkPaintable *paintable;
	GtkSnapshot *snapshot;
	GskRenderNode *node;
	gchar *path;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	path = g_test_build_filename (G_TEST_DIST, "..", "previewer",
				      "evince-previewer.css", NULL);
	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_path (provider, path);
	gtk_style_context_add_provider_for_display (gdk_display_get_default (),
						    GTK_STYLE_PROVIDER (provider),
						    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

	/* A color that the theme does not use */
	colors = gtk_css_provider_new ();
	gtk_css_provider_load_from_string (colors, "@define-color theme_bg_color #0f0;");
	gtk_style_context_add_provider_for_display (gdk_display_get_default (),
						    GTK_STYLE_PROVIDER (colors),
						    GTK_STYLE_PROVIDER_PRIORITY_USER);

	view = GTK_WIDGET (ev_view_new ());

	window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (window), 200, 200);
	gtk_window_set_child (GTK_WINDOW (window), view);
	gtk_window_present (GTK_WINDOW (window));
	process_events ();

	paintable = gtk_widget_paintable_new (view);
	snapshot = gtk_snapshot_new ();
	gdk_paintable_snapshot (paintable, snapshot, 200, 200);
	node = gtk_snapshot_free_to_node (snapshot);
	g_assert_nonnull (node);
	g_assert_true (node_has_color (node, &window_color));

	gsk_render_node_unref (node);
	g_object_unref (paintable);
	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	gtk_style_context_remove_provider_for_display (gdk_display_get_default (),
						       GTK_STYLE_PROVIDER (colors));
	gtk_style_context_remove_provider_for_display (gdk_display_get_default (),
						       GTK_STYLE_PROVIDER (provider));
	g_object_unref (colors);
	g_object_unref (provider);
	g_free (path);
}

/*** Fractional scales ***/

/* The first node of @type in @node, or NULL. Blend nodes are searched
 * in their top child, which holds the page. If @transform is not NULL, it
 * is set to the transform of the node found, NULL if there is none */
static GskRenderNode *
find_node (GskRenderNode     *node,
	   GskRenderNodeType  type,
	   GskTransform     **transform)
{
	GskRenderNode *found = NULL;
	guint i;

	if (gsk_render_node_get_node_type (node) == type)
		return node;

	switch (gsk_render_node_get_node_type (node)) {
	case GSK_CONTAINER_NODE:
		for (i = 0; found == NULL && i < gsk_container_node_get_n_children (node); i++)
			found = find_node (gsk_container_node_get_child (node, i), type, transform);
		return found;
	case GSK_TRANSFORM_NODE:
		found = find_node (gsk_transform_node_get_child (node), type, transform);
		if (found != NULL && transform != NULL) {
			GskTransform *inner = *transform;

			*transform = gsk_transform_transform (gsk_transform_ref (gsk_transform_node_get_transform (node)),
							      inner);
			gsk_transform_unref (inner);
		}
		return found;
	case GSK_CLIP_NODE:
		return find_node (gsk_clip_node_get_child (node), type, transform);
	case GSK_ROUNDED_CLIP_NODE:
		return find_node (gsk_rounded_clip_node_get_child (node), type, transform);
	case GSK_BLEND_NODE:
		return find_node (gsk_blend_node_get_top_child (node), type, transform);
	case GSK_DEBUG_NODE:
		return find_node (gsk_debug_node_get_child (node), type, transform);
	default:
		return NULL;
	}
}

static GdkTexture *
find_texture (GskRenderNode *node)
{
	GskRenderNode *found = find_node (node, GSK_TEXTURE_SCALE_NODE, NULL);

	if (found != NULL)
		return gsk_texture_scale_node_get_texture (found);

	found = find_node (node, GSK_TEXTURE_NODE, NULL);

	return found != NULL ? gsk_texture_node_get_texture (found) : NULL;
}

/* What @widget draws, or NULL */
static GskRenderNode *
snapshot_widget (GtkWidget *widget)
{
	GtkSnapshot *snapshot = gtk_snapshot_new ();

	GTK_WIDGET_GET_CLASS (widget)->snapshot (widget, snapshot);

	return gtk_snapshot_free_to_node (snapshot);
}

/* Checks that @node, drawn by @widget, has its texture unfiltered and that
 * each of its pixels is a pixel of the device */
static void
assert_texture_at_device_pixels (GtkWidget     *widget,
				 GskRenderNode *node)
{
	GtkNative       *native = gtk_widget_get_native (widget);
	gdouble          scale = gdk_surface_get_scale (gtk_native_get_surface (native));
	gdouble          surface_x, surface_y, x, y;
	GskTransform    *transform = NULL;
	GdkTexture      *texture;
	graphene_rect_t  bounds, area;
	graphene_point_t origin;

	node = find_node (node, GSK_TEXTURE_SCALE_NODE, &transform);
	g_assert_nonnull (node);
	g_assert_cmpint (gsk_texture_scale_node_get_filter (node), ==, GSK_SCALING_FILTER_NEAREST);

	gsk_render_node_get_bounds (node, &bounds);
	gsk_transform_transform_bounds (transform, &bounds, &area);
	gsk_transform_unref (transform);

	texture = gsk_texture_scale_node_get_texture (node);
	g_assert_cmpfloat_with_epsilon (area.size.width * scale, gdk_texture_get_width (texture), 0.01);
	g_assert_cmpfloat_with_epsilon (area.size.height * scale, gdk_texture_get_height (texture), 0.01);

	g_assert_true (gtk_widget_compute_point (widget, GTK_WIDGET (native), &area.origin, &origin));
	gtk_native_get_surface_transform (native, &surface_x, &surface_y);
	x = (origin.x + surface_x) * scale;
	y = (origin.y + surface_y) * scale;
	g_assert_cmpfloat_with_epsilon (x, round (x), 0.01);
	g_assert_cmpfloat_with_epsilon (y, round (y), 0.01);
}

/* The texture of the first page drawn by a widget, or NULL */
static GdkTexture *
get_page_texture (GtkWidget *view)
{
	GskRenderNode *node = snapshot_widget (view);
	GdkTexture    *texture = NULL;

	if (node != NULL) {
		texture = find_texture (node);
		if (texture != NULL)
			g_object_ref (texture);
		gsk_render_node_unref (node);
	}

	return texture;
}

/* Waits until the view draws the first page with a texture of the given
 * width, and returns the last texture drawn */
static GdkTexture *
wait_for_page_texture (GtkWidget *view,
		       gint       width)
{
	gint64      end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	GdkTexture *texture = NULL;

	do {
		process_events ();
		g_clear_object (&texture);
		texture = get_page_texture (view);
		if (texture != NULL && gdk_texture_get_width (texture) == width)
			break;
		g_usleep (10000);
	} while (g_get_monotonic_time () < end);

	return texture;
}

/* The texture created for the preview of a page that is not in the cache
 * was leaked */
static void
test_view_link_preview_texture_freed (void)
{
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
	GdkRectangle     page_area;
	GtkBorder        border;
	GdkTexture      *texture;
	gint64           end;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	model = create_no_render_model (TRUE);
	window = create_view_window (model, &view);
	g_assert_true (wait_for_page_data (view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (view), 0, &page_area, &border));

	motion_at (view, page_area.x + border.left + 50, page_area.y + border.top + 30);
	g_assert_true (wait_for_link_preview (view, TRUE));

	/* The page replaces a spinner, and is drawn once it has a size */
	end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	do {
		run_main_loop_for (10);
		texture = get_page_texture (gtk_popover_get_child (GTK_POPOVER (get_link_preview (view))));
	} while (texture == NULL && g_get_monotonic_time () < end);
	g_assert_nonnull (texture);

	g_object_add_weak_pointer (G_OBJECT (texture), (gpointer *) &texture);
	g_object_unref (texture);

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (texture == NULL);
	g_assert_null (texture);

	g_object_unref (model);
}

static gdouble
get_surface_scale (ViewFixture *fixture)
{
	return gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (fixture->window)));
}

/* Width of the first page in the view, in logical pixels */
static gint
get_page_width (ViewFixture *fixture)
{
	gdouble width;

	ev_document_get_page_size (fixture->document, 0, &width, NULL);

	return (gint) (width * ev_document_model_get_scale (fixture->model) + 0.5);
}

static gboolean
fractional_fixture_init (ViewFixture *fixture,
			 const gchar *filename)
{
	gdouble scale;

	if (!view_fixture_init (fixture, filename))
		return FALSE;

	scale = get_surface_scale (fixture);
	if (scale == floor (scale)) {
		g_test_skip ("The surface scale is not fractional");
		view_fixture_clear (fixture);
		return FALSE;
	}

	/* An odd page width, 201, so that it is not a whole number of
	 * device pixels at most fractional scales */
	ev_document_model_set_sizing_mode (fixture->model, EV_SIZING_FREE);
	ev_document_model_set_scale (fixture->model, 1.005);

	return TRUE;
}

/* Pages are rendered at the fractional scale of the window, not at the
 * integer scale above it, and scrolling keeps the textures (Papers #597) */
static void
test_view_fractional_scale (void)
{
	ViewFixture    f;
	GtkAdjustment *vadjustment;
	GdkTexture    *texture, *scrolled;
	GskRenderNode *node;
	gint           width;
	gint           i;

	if (!fractional_fixture_init (&f, "shapes.pdf"))
		return;

	width = ceil (get_page_width (&f) * get_surface_scale (&f));
	texture = wait_for_page_texture (f.view, width);
	g_assert_nonnull (texture);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, width);

	node = snapshot_widget (f.view);
	assert_texture_at_device_pixels (f.view, node);
	gsk_render_node_unref (node);

	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	for (i = 0; i < 4; i++) {
		gtk_adjustment_set_value (vadjustment, gtk_adjustment_get_value (vadjustment) + 10);
		process_events ();
	}
	gtk_adjustment_set_value (vadjustment, 0);
	process_events ();

	scrolled = get_page_texture (f.view);
	g_assert_true (scrolled == texture);

	g_object_unref (scrolled);
	g_object_unref (texture);
	view_fixture_clear (&f);
}

/* A change of the fractional scale that keeps the integer scale factor
 * renders the pages again at the new scale */
static void
test_view_fractional_scale_change (void)
{
	ViewFixture f;
	GdkTexture *texture;
	gdouble     old_scale, scale;
	gint64      end;
	gint        width;

	if (!fractional_fixture_init (&f, "shapes.pdf"))
		return;

	width = ceil (get_page_width (&f) * get_surface_scale (&f));
	texture = wait_for_page_texture (f.view, width);
	g_assert_nonnull (texture);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, width);
	g_object_unref (texture);

	old_scale = ev_test_change_monitor_scale (0);
	if (old_scale == 0) {
		g_test_skip ("Cannot change the monitor scale");
		view_fixture_clear (&f);
		return;
	}

	end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	while (fabs (get_surface_scale (&f) - old_scale) < 0.01 &&
	       g_get_monotonic_time () < end) {
		process_events ();
		g_usleep (10000);
	}
	scale = get_surface_scale (&f);
	g_assert_cmpfloat (fabs (scale - old_scale), >, 0.01);

	width = ceil (get_page_width (&f) * scale);
	texture = wait_for_page_texture (f.view, width);

	ev_test_change_monitor_scale (old_scale);

	g_assert_nonnull (texture);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, width);

	g_object_unref (texture);
	view_fixture_clear (&f);
}

/* Issue #2163: Space and Return activate the focused element, but Space
 * does not follow links, as on the web. A key that activates nothing
 * scrolls */
static void
test_view_space_return_scroll (void)
{
	ViewFixture f;
	GtkAdjustment *vadjustment;
	GtkWidget *scrolled;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	/* Shorter than the pages, so that each key can scroll */
	scrolled = gtk_widget_get_parent (f.view);
	gtk_widget_set_size_request (scrolled, -1, 300);
	gtk_widget_set_valign (scrolled, GTK_ALIGN_START);
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 2.0);
	wait_for_adjustment_settled (vadjustment);
	g_assert_true (gtk_widget_grab_focus (f.view));

	/* Nothing is focused */
	gtk_adjustment_set_value (vadjustment, 0);
	activate_key_bindings (f.view, GDK_KEY_space, 0);
	wait_for_adjustment_settled (vadjustment);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), >, 0);
	gtk_adjustment_set_value (vadjustment, 0);
	activate_key_bindings (f.view, GDK_KEY_Return, 0);
	wait_for_adjustment_settled (vadjustment);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), >, 0);

#ifdef EV_TEST_HAVE_XTEST
	/* A click on a link follows it and focuses it */
	if (xtest_available (f.view)) {
		Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (f.view));
		KeyCode space = XKeysymToKeycode (xdisplay, XK_space);
		KeyCode enter = XKeysymToKeycode (xdisplay, XK_Return);
		gint handled = 0;

		g_signal_connect_swapped (f.view, "handle-link", G_CALLBACK (count_cb), &handled);

		/* The FitH link, to page 2 */
		gtk_adjustment_set_value (vadjustment, 300);
		wait_for_adjustment_settled (vadjustment);
		xtest_warp_to_page_point (f.view, 140, 90);
		XTestFakeButtonEvent (xdisplay, 1, True, CurrentTime);
		XTestFakeButtonEvent (xdisplay, 1, False, CurrentTime);
		XSync (xdisplay, False);
		wait_for_adjustment_settled (vadjustment);
		g_assert_cmpint (handled, ==, 1);

		XTestFakeKeyEvent (xdisplay, space, True, CurrentTime);
		XTestFakeKeyEvent (xdisplay, space, False, CurrentTime);
		XSync (xdisplay, False);
		wait_for_adjustment_settled (vadjustment);
		g_assert_cmpint (handled, ==, 1);

		XTestFakeKeyEvent (xdisplay, enter, True, CurrentTime);
		XTestFakeKeyEvent (xdisplay, enter, False, CurrentTime);
		XSync (xdisplay, False);
		wait_for_adjustment_settled (vadjustment);
		g_assert_cmpint (handled, ==, 2);
	}
#endif

	view_fixture_clear (&f);
}

/* Shows the document of @fixture as a presentation in a new window */
static GtkWidget *
present_document (ViewFixture *fixture,
		  gboolean     inverted)
{
	GtkWidget *presentation, *window;

	/* The page fills the height of the window, and its width is not a
	 * whole number of device pixels at most fractional scales (at 150 %
	 * under mutter, 375 logical pixels, 562.5 device pixels) */
	presentation = GTK_WIDGET (ev_view_presentation_new (fixture->document, 0, 0, inverted));
	window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (window), 500, 601);
	gtk_window_set_child (GTK_WINDOW (window), presentation);
	gtk_window_present (GTK_WINDOW (window));

	return presentation;
}

/* Waits until the presentation draws a page of the given height, or of any
 * height if it is 0, and returns what it draws */
static GskRenderNode *
wait_for_presentation (GtkWidget *presentation,
		       gint       height)
{
	gint64         end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	GskRenderNode *node = NULL;

	do {
		GdkTexture *texture;

		process_events ();
		g_clear_pointer (&node, gsk_render_node_unref);
		node = snapshot_widget (presentation);
		texture = node != NULL ? find_texture (node) : NULL;
		if (texture != NULL &&
		    (height == 0 || gdk_texture_get_height (texture) == height))
			break;
		g_usleep (10000);
	} while (g_get_monotonic_time () < end);

	return node;
}

static void
assert_inverted (GskRenderNode *node,
		 gboolean       inverted)
{
	GskRenderNode *blend = find_node (node, GSK_BLEND_NODE, NULL);

	if (inverted) {
		g_assert_nonnull (blend);
		g_assert_cmpint (gsk_blend_node_get_blend_mode (blend), ==, GSK_BLEND_MODE_DIFFERENCE);
	} else {
		g_assert_null (blend);
	}
}

/* The presentation drew its page through a filter at fractional scales,
 * which blurred it, with and without inverted colors */
static void
test_presentation_fractional_scale (gconstpointer data)
{
	gboolean       inverted = GPOINTER_TO_INT (data);
	ViewFixture    f;
	GtkWidget     *presentation;
	GskRenderNode *node;

	if (!fractional_fixture_init (&f, "shapes.pdf"))
		return;

	presentation = present_document (&f, inverted);
	node = wait_for_presentation (presentation, 0);
	g_assert_nonnull (node);
	assert_texture_at_device_pixels (presentation, node);
	assert_inverted (node, inverted);

	gsk_render_node_unref (node);
	gtk_window_destroy (GTK_WINDOW (gtk_widget_get_root (presentation)));
	view_fixture_clear (&f);
}

static void
count_warning (const gchar    *domain,
	       GLogLevelFlags  level,
	       const gchar    *message,
	       gpointer        data)
{
	guint *n_warnings = data;

	g_assert_nonnull (strstr (message, "failed to compile shader"));
	(*n_warnings)++;
}

/* GTK's current renderers do not support the shaders of the transitions:
 * the presentation warns each time it draws one, and draws the page without
 * it. Counts these warnings, until the handler returned is removed */
static guint
count_shader_warnings (guint *n_warnings)
{
	g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	return g_log_set_handler ("EvinceView", G_LOG_LEVEL_WARNING, count_warning, n_warnings);
}

static void
stop_counting_warnings (guint handler_id)
{
	g_log_remove_handler ("EvinceView", handler_id);
	g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING);
}

/* A finished transition was still drawn through its shader */
static void
test_presentation_transition_end (gconstpointer data)
{
	gboolean       inverted = GPOINTER_TO_INT (data);
	ViewFixture    f;
	GtkWidget     *presentation;
	GskRenderNode *node;
	guint          n_warnings = 0, handler_id;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	handler_id = count_shader_warnings (&n_warnings);

	/* A transition of 1.5 seconds */
	presentation = present_document (&f, inverted);
	node = wait_for_presentation (presentation, 0);
	g_assert_nonnull (node);
	assert_inverted (node, inverted);
	gsk_render_node_unref (node);

	run_main_loop_for (2000);
	n_warnings = 0;
	node = snapshot_widget (presentation);
	g_assert_cmpuint (n_warnings, ==, 0);
	assert_texture_at_device_pixels (presentation, node);
	assert_inverted (node, inverted);

	gsk_render_node_unref (node);
	gtk_window_destroy (GTK_WINDOW (gtk_widget_get_root (presentation)));
	view_fixture_clear (&f);
	stop_counting_warnings (handler_id);
}

/* The presentation kept the texture rendered for its first size, e.g. that
 * of the window before it is fullscreen, and scaled it */
static void
test_presentation_resize (void)
{
	ViewFixture    f;
	GtkWidget     *presentation, *window;
	GskRenderNode *node;
	gint           height;
	gint64         end;
	guint          n_warnings = 0, handler_id;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	handler_id = count_shader_warnings (&n_warnings);

	presentation = present_document (&f, FALSE);
	window = GTK_WIDGET (gtk_widget_get_root (presentation));
	node = wait_for_presentation (presentation, 0);
	g_assert_nonnull (node);
	gsk_render_node_unref (node);

	/* Until the transition of the page ends */
	run_main_loop_for (2000);
	n_warnings = 0;

	height = gtk_widget_get_height (presentation);
	gtk_window_set_default_size (GTK_WINDOW (window), 300, 401);
	end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	while (gtk_widget_get_height (presentation) == height && g_get_monotonic_time () < end)
		run_main_loop_for (10);
	g_assert_cmpint (gtk_widget_get_height (presentation), !=, height);

	height = ceil (gtk_widget_get_height (presentation) *
		       gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (window))));
	node = wait_for_presentation (presentation, height);
	assert_texture_at_device_pixels (presentation, node);
	/* The transition does not start again */
	g_assert_cmpuint (n_warnings, ==, 0);

	gsk_render_node_unref (node);
	gtk_window_destroy (GTK_WINDOW (window));
	view_fixture_clear (&f);
	stop_counting_warnings (handler_id);
}

/* The link preview drew the page through a filter at fractional scales,
 * which blurred it */
static void
test_view_link_preview_fractional_scale (void)
{
	ViewFixture    f;
	GdkRectangle   page_area;
	GtkBorder      border;
	GtkWidget     *preview;
	GskRenderNode *node = NULL;
	EvRectangle    area;
	gdouble        scale;
	gint64         end;

	if (!fractional_fixture_init (&f, "test-more.pdf"))
		return;

	g_assert_true (wait_for_page_data (f.view));
	g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &page_area, &border));
	scale = ev_document_model_get_scale (f.model);

	/* The links of the page are loaded in a job: move until the
	 * preview is created */
	area = find_goto_dest_link (f.document);
	end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	while (get_link_preview (f.view) == NULL && g_get_monotonic_time () < end) {
		motion_at (f.view,
			   page_area.x + border.left + (area.x1 + area.x2) / 2 * scale -
			   gtk_adjustment_get_value (gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (f.view))),
			   page_area.y + border.top + (area.y1 + area.y2) / 2 * scale -
			   gtk_adjustment_get_value (gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view))));
		run_main_loop_for (50);
	}
	g_assert_true (wait_for_link_preview (f.view, TRUE));

	/* The page replaces a spinner, and is drawn once it has a size */
	end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	do {
		run_main_loop_for (10);
		preview = gtk_popover_get_child (GTK_POPOVER (get_link_preview (f.view)));
		g_clear_pointer (&node, gsk_render_node_unref);
		node = snapshot_widget (preview);
	} while ((node == NULL || find_texture (node) == NULL) && g_get_monotonic_time () < end);
	g_assert_nonnull (node);
	assert_texture_at_device_pixels (preview, node);

	gsk_render_node_unref (node);
	view_fixture_clear (&f);
}

/* The presentation renders its pages the first time it is drawn. Going
 * back before that crashed, as there was no job for the next page */
static void
test_presentation_previous_page_before_drawing (void)
{
	EvDocument         *document;
	EvViewPresentation *presentation;
	GtkWidget          *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = load_shapes_or_skip ();
	if (document == NULL)
		return;

	presentation = ev_view_presentation_new (document, 1, 0, FALSE);
	window = gtk_window_new ();
	gtk_window_set_child (GTK_WINDOW (window), GTK_WIDGET (presentation));
	gtk_window_present (GTK_WINDOW (window));
	g_assert_true (gtk_widget_get_realized (GTK_WIDGET (presentation)));
	/* Its size, without drawing it */
	gtk_widget_allocate (GTK_WIDGET (presentation), 400, 300, -1, NULL);

	ev_view_presentation_previous_page (presentation);
	g_assert_cmpuint (ev_view_presentation_get_current_page (presentation), ==, 0);
	process_events ();

	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	g_object_unref (document);
}

#ifdef EV_TEST_HAVE_XTEST
static gboolean
record_event_cb (GtkEventController *controller,
		 GdkEvent           *event,
		 guint              *events)
{
	*events |= 1 << gdk_event_get_event_type (event);

	return FALSE;
}
#endif

/* Issue #2135: Autoscroll only moved the view vertically */
static void
test_view_autoscroll_horizontal (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture         f;
	GtkAdjustment      *hadjustment;
	GtkAdjustment      *vadjustment;
	GtkEventController *controller;
	gdouble             h_start, v_start;
	gint                popups = 0;
	guint               events = 0;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	ev_document_model_set_sizing_mode (f.model, EV_SIZING_FREE);
	ev_document_model_set_scale (f.model, 6.0);
	hadjustment = gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (f.view));
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.view));
	wait_for_adjustment_settled (hadjustment);
	h_start = 400;
	v_start = 400;
	gtk_adjustment_set_value (hadjustment, h_start);
	gtk_adjustment_set_value (vadjustment, v_start);
	process_events ();

	controller = gtk_event_controller_legacy_new ();
	gtk_event_controller_set_propagation_phase (controller, GTK_PHASE_CAPTURE);
	g_signal_connect (controller, "event", G_CALLBACK (record_event_cb), &events);
	gtk_widget_add_controller (f.view, controller);

	/* The user moves the pointer from the right click to the menu item.
	 * That must not scroll: the origin is where the pointer is now */
	g_signal_connect_swapped (f.view, "popup", G_CALLBACK (count_cb), &popups);
	xtest_click (f.view, 20, 20, 3);
	ev_test_wait_until (popups > 0);
	g_assert_cmpint (popups, ==, 1);
	/* Releasing the button stops autoscroll, let it happen before */
	ev_test_wait_until (events & (1 << GDK_BUTTON_RELEASE));
	g_assert_true (events & (1 << GDK_BUTTON_RELEASE));
	ev_view_autoscroll_start (EV_VIEW (f.view));
	/* The first motion sets the origin */
	events = 0;
	xtest_warp (f.view, 200, 200);
	ev_test_wait_until (events & (1 << GDK_MOTION_NOTIFY));
	g_assert_true (events & (1 << GDK_MOTION_NOTIFY));
	run_main_loop_for (200);
	g_assert_cmpfloat (gtk_adjustment_get_value (hadjustment), ==, h_start);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, v_start);

	xtest_warp (f.view, 380, 200);
	ev_test_wait_until (gtk_adjustment_get_value (hadjustment) > h_start);
	g_assert_cmpfloat (gtk_adjustment_get_value (hadjustment), >, h_start);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, v_start);

	xtest_warp (f.view, 20, 200);
	ev_test_wait_until (gtk_adjustment_get_value (hadjustment) < h_start);
	g_assert_cmpfloat (gtk_adjustment_get_value (hadjustment), <, h_start);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, v_start);

	ev_view_autoscroll_stop (EV_VIEW (f.view));
	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

typedef struct {
	gboolean  done;
	gchar    *text;
} ClipboardText;

static void
read_text_cb (GObject      *clipboard,
	      GAsyncResult *result,
	      gpointer      user_data)
{
	ClipboardText *data = user_data;

	data->text = gdk_clipboard_read_text_finish (GDK_CLIPBOARD (clipboard), result, NULL);
	data->done = TRUE;
}

static gchar *
read_clipboard_text (GdkClipboard *clipboard)
{
	ClipboardText data = { FALSE, NULL };
	gboolean timed_out = FALSE;
	guint timeout_id;

	gdk_clipboard_read_text_async (clipboard, NULL, read_text_cb, &data);
	timeout_id = g_timeout_add_seconds (5, timeout_cb, &timed_out);
	while (!data.done && !timed_out)
		g_main_context_iteration (NULL, TRUE);
	g_assert_false (timed_out);
	g_source_remove (timeout_id);

	return data.text;
}

/* Issue #2172: the selected text, and a copied link address, go to the
 * primary selection, and the view drops its selection when another one
 * replaces it */
static void
test_view_primary_selection (void)
{
	ViewFixture f;
	GdkClipboard *primary;
	EvLinkAction *action;
	gchar *text;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	primary = gtk_widget_get_primary_clipboard (f.view);

	action = ev_link_action_new_external_uri ("https://www.gnome.org/");
	ev_view_copy_link_address (EV_VIEW (f.view), action);
	g_object_unref (action);
	text = read_clipboard_text (primary);
	g_assert_cmpstr (text, ==, "https://www.gnome.org/");
	g_free (text);

	ev_view_select_all (EV_VIEW (f.view));
	g_assert_true (ev_view_has_selection (EV_VIEW (f.view)));
	gdk_clipboard_set_text (primary, "Elsewhere");
	g_assert_false (ev_view_has_selection (EV_VIEW (f.view)));

#ifdef EV_TEST_HAVE_XTEST
	/* A selection made with the pointer, on X11 */
	if (xtest_available (f.view)) {
		Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (f.view));
		GdkRectangle page_area;
		GtkBorder border;
		gchar *copied;
		gint i;

		g_assert_true (ev_view_get_page_extents (EV_VIEW (f.view), 0, &page_area, &border));
		xtest_warp (f.view, page_area.x + border.left + 1, page_area.y + border.top + 1);
		XTestFakeButtonEvent (xdisplay, 1, True, CurrentTime);
		XSync (xdisplay, False);
		run_main_loop_for (100);
		xtest_warp (f.view, page_area.x + page_area.width - border.right - 1,
			    page_area.y + page_area.height - border.bottom - 1);
		/* The selection is updated in an idle, maybe first for the
		 * start point alone */
		for (i = 0; i < 50 && !ev_view_has_selection (EV_VIEW (f.view)); i++)
			run_main_loop_for (100);
		g_assert_true (ev_view_has_selection (EV_VIEW (f.view)));
		run_main_loop_for (500);
		XTestFakeButtonEvent (xdisplay, 1, False, CurrentTime);
		XSync (xdisplay, False);
		run_main_loop_for (500);
		g_assert_true (ev_view_has_selection (EV_VIEW (f.view)));

		ev_view_copy (EV_VIEW (f.view));
		copied = read_clipboard_text (gtk_widget_get_clipboard (f.view));
		g_assert_nonnull (copied);
		g_assert_cmpstr (copied, !=, "");
		text = read_clipboard_text (primary);
		g_assert_cmpstr (text, ==, copied);
		g_free (text);
		g_free (copied);
	}
#endif

	view_fixture_clear (&f);
}

/* What the view offers when a drag starts at a point of the view */
static GdkContentProvider *
prepare_drag (GtkWidget *view,
	      gdouble    x,
	      gdouble    y)
{
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers (view);
	GdkContentProvider *content = NULL;
	guint i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		g_autoptr(GObject) controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_DRAG_SOURCE (controller))
			g_signal_emit_by_name (controller, "prepare", x, y, &content);
	}

	return content;
}

static gboolean
content_has_type (GdkContentProvider *content,
		  GType               type)
{
	g_autoptr(GdkContentFormats) formats = gdk_content_provider_ref_formats (content);

	return gdk_content_formats_contain_gtype (formats, type);
}

/* Every drag of an image leaked it, and its file */
static void
test_view_drag_image (void)
{
	ViewFixture f;
	GdkContentProvider *content;
	GValue value = G_VALUE_INIT;
	GError *error = NULL;
	GObject *pixbuf, *file;
	gdouble x = 155, y = 225;
	g_autofree gchar *path = NULL;
	g_autofree gchar *dir = NULL;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;

	/* The middle of the image */
	page_point_to_view (f.view, &x, &y);

	/* Without the folder for the file, only the image is offered */
	close (ev_mkstemp ("XXXXXX", &path, &error));
	g_assert_no_error (error);
	dir = g_path_get_dirname (path);
	g_unlink (path);
	g_assert_cmpint (g_rmdir (dir), ==, 0);
	g_file_set_contents (dir, "", 0, &error);
	g_assert_no_error (error);
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING, "Error saving image: *");
	content = prepare_drag (f.view, x, y);
	g_test_assert_expected_messages ();
	g_unlink (dir);
	g_assert_nonnull (content);
	g_assert_true (content_has_type (content, GDK_TYPE_PIXBUF));
	g_assert_false (content_has_type (content, G_TYPE_FILE));
	g_object_unref (content);

	/* The same loaders save the images */
	if (!ev_test_can_decode_images ()) {
		g_test_skip ("Images cannot be saved");
		view_fixture_clear (&f);
		return;
	}

	content = prepare_drag (f.view, x, y);
	g_assert_nonnull (content);

	g_value_init (&value, GDK_TYPE_PIXBUF);
	gdk_content_provider_get_value (content, &value, &error);
	g_assert_no_error (error);
	pixbuf = g_value_get_object (&value);
	g_assert_nonnull (pixbuf);
	g_object_add_weak_pointer (pixbuf, (gpointer *) &pixbuf);
	g_value_unset (&value);

	g_value_init (&value, G_TYPE_FILE);
	gdk_content_provider_get_value (content, &value, &error);
	g_assert_no_error (error);
	file = g_value_get_object (&value);
	g_assert_true (g_file_query_exists (G_FILE (file), NULL));
	g_object_add_weak_pointer (file, (gpointer *) &file);
	g_value_unset (&value);

	g_object_unref (content);
	g_assert_null (pixbuf);
	g_assert_null (file);

	view_fixture_clear (&f);
}

/* The text was offered as bytes in "text/plain", which GTK reads as ASCII */
static void
test_view_drag_text (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture f;
	Display *xdisplay;
	GdkContentProvider *content = NULL;
	GValue value = G_VALUE_INIT;
	GError *error = NULL;
	g_autofree gchar *text = NULL;
	gdouble x = 30, y = 154;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	ev_view_select_all (EV_VIEW (f.view));
	text = ev_view_get_selected_text (EV_VIEW (f.view));

	/* On the text of the first page, which starts at (20, 150) */
	page_point_to_view (f.view, &x, &y);

	xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (f.view));
	xtest_warp (f.view, x, y);
	XTestFakeButtonEvent (xdisplay, 1, True, CurrentTime);
	XSync (xdisplay, False);
	ev_test_wait_until ((content = prepare_drag (f.view, x, y)) != NULL);
	XTestFakeButtonEvent (xdisplay, 1, False, CurrentTime);
	XSync (xdisplay, False);
	run_main_loop_for (100);

	g_assert_nonnull (content);
	g_assert_true (content_has_type (content, G_TYPE_STRING));
	g_value_init (&value, G_TYPE_STRING);
	gdk_content_provider_get_value (content, &value, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (g_value_get_string (&value), ==, text);
	g_value_unset (&value);
	g_object_unref (content);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

typedef struct {
	gint    count;
	gdouble x;
	gdouble y;
} Popup;

static void
popup_cb (EvView  *view,
	  GList   *items,
	  gdouble  x,
	  gdouble  y,
	  Popup   *popup)
{
	popup->count++;
	popup->x = x;
	popup->y = y;
}

#ifdef EV_TEST_HAVE_XTEST
static void
xtest_key (GtkWidget *widget,
	   KeySym     modifier,
	   KeySym     keysym)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));
	KeyCode mod = modifier != NoSymbol ? XKeysymToKeycode (xdisplay, modifier) : 0;
	KeyCode key = XKeysymToKeycode (xdisplay, keysym);

	if (mod != 0)
		XTestFakeKeyEvent (xdisplay, mod, True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, key, True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, key, False, CurrentTime);
	if (mod != 0)
		XTestFakeKeyEvent (xdisplay, mod, False, CurrentTime);
	XSync (xdisplay, False);
	run_main_loop_for (100);
}
#endif

static GskRenderNode *get_last_frame (GtkWidget *widget);

#ifdef EV_TEST_HAVE_XTEST
static void
xtest_modifier (GtkWidget *widget,
		KeySym     keysym,
		gboolean   pressed)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));

	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, keysym), pressed, CurrentTime);
	XSync (xdisplay, False);
}

static GtkWidget *
get_form_field_widget (GtkWidget *view)
{
	GtkWidget *child = gtk_widget_get_first_child (view);

	while (child != NULL && g_object_get_data (G_OBJECT (child), "form-field") == NULL)
		child = gtk_widget_get_next_sibling (child);

	return child;
}

static gboolean
has_open_popup (GtkWidget *widget)
{
	GtkWidget *child;

	if (GTK_IS_POPOVER (widget))
		return gtk_widget_get_mapped (widget);

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (has_open_popup (child))
			return TRUE;
	}

	return FALSE;
}

/* Focus with the keyboard the choice field whose first item is @item, which
 * adds its widget to the view */
static EvFormField *
focus_choice_form_field (ViewFixture *f,
			 const gchar *item)
{
	gint i;

	for (i = 0; i < 20; i++) {
		GtkWidget        *widget;
		EvFormField      *field = NULL;
		g_autofree gchar *first = NULL;

		/* After the last field, the focus moves later to the next page */
		ev_document_model_set_page (f->model, 0);
		g_assert_true (focus_next_form_field (f->view));
		run_main_loop_for (100);
		widget = get_form_field_widget (f->view);
		if (widget != NULL)
			field = g_object_get_data (G_OBJECT (widget), "form-field");
		if (!EV_IS_FORM_FIELD_CHOICE (field))
			continue;

		first = ev_document_forms_form_field_choice_get_item (EV_DOCUMENT_FORMS (f->document),
								      field, 0);
		if (g_strcmp0 (first, item) == 0)
			return g_object_ref (field);
	}

	g_assert_not_reached ();
}

static void
assert_choice_selected (ViewFixture *f,
			EvFormField *field,
			const gchar *expected)
{
	EvDocumentForms     *forms = EV_DOCUMENT_FORMS (f->document);
	g_autoptr(GString)   selected = g_string_new (NULL);
	gint                 i;

	for (i = 0; i < ev_document_forms_form_field_choice_get_n_items (forms, field); i++) {
		g_autofree gchar *item = ev_document_forms_form_field_choice_get_item (forms, field, i);

		if (ev_document_forms_form_field_choice_is_item_selected (forms, field, i))
			g_string_append_printf (selected, "%s;", item);
	}
	g_assert_cmpstr (selected->str, ==, expected);
}

static void
assert_choice_text (ViewFixture *f,
		    EvFormField *field,
		    const gchar *expected)
{
	g_autofree gchar *text = ev_document_forms_form_field_choice_get_text (EV_DOCUMENT_FORMS (f->document),
									       field);

	g_assert_cmpstr (text, ==, expected);
}

/* Whether @widget closes: the focus may open the field again */
static void
assert_key_closes_form_field (ViewFixture *f,
			      KeySym       keysym)
{
	GtkWidget *widget = get_form_field_widget (f->view);

	g_object_add_weak_pointer (G_OBJECT (widget), (gpointer *) &widget);
	xtest_key (f->view, NoSymbol, keysym);
	ev_test_wait_until (widget == NULL);
	g_assert_null (widget);
}

static GtkWidget *
find_label (GtkWidget   *widget,
	    const gchar *text)
{
	GtkWidget *child;
	GtkWidget *label = NULL;

	if (GTK_IS_LABEL (widget))
		return g_str_equal (gtk_label_get_text (GTK_LABEL (widget)), text) ? widget : NULL;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && label == NULL;
	     child = gtk_widget_get_next_sibling (child))
		label = find_label (child, text);

	return label;
}

static void
open_form_field_popup (ViewFixture *f)
{
	GtkWidget *widget = get_form_field_widget (f->view);

	xtest_key (f->view, XK_Alt_L, XK_Down);
	ev_test_wait_until (has_open_popup (widget));
	g_assert_true (has_open_popup (widget));
	run_main_loop_for (300);
}

/* Click on the field that has the focus as if its widget was not shown yet, as
 * when the page is clicked for the first time. Returns the new widget */
static GtkWidget *
click_form_field (ViewFixture *f)
{
	GtkWidget       *widget = get_form_field_widget (f->view);
	graphene_point_t center;

	g_assert_true (gtk_widget_compute_point (widget, f->view,
						 &GRAPHENE_POINT_INIT (gtk_widget_get_width (widget) / 2,
								       gtk_widget_get_height (widget) / 2),
						 &center));
	xtest_click (f->view, 2, 2, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (get_form_field_widget (f->view) == NULL);
	g_assert_null (get_form_field_widget (f->view));
	/* Not a double click */
	run_main_loop_for (500);

	xtest_click (f->view, center.x, center.y, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (get_form_field_widget (f->view) != NULL);
	widget = get_form_field_widget (f->view);
	g_assert_nonnull (widget);

	return widget;
}
#endif

/* A list of choices that cannot be edited */
static void
test_view_form_field_choice (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture  f;
	EvFormField *field;
	GtkWidget   *widget;

	if (!view_fixture_init (&f, "test-combo.pdf"))
		return;
	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	field = focus_choice_form_field (&f, "Red");
	g_assert_false (has_open_popup (get_form_field_widget (f.view)));
	assert_choice_selected (&f, field, "Green;");

	/* Without the popup, the value is saved when the focus is lost */
	xtest_key (f.view, NoSymbol, XK_Down);
	xtest_key (f.view, NoSymbol, XK_Down);
	assert_choice_selected (&f, field, "Green;");
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	assert_choice_selected (&f, field, "Blue;");
	g_object_unref (field);

	/* The wheel, also over a field without the focus */
	field = focus_choice_form_field (&f, "Red");
	widget = get_form_field_widget (f.view);
	xtest_wheel (widget, gtk_widget_get_width (widget) / 2,
		     gtk_widget_get_height (widget) / 2, 4, NoSymbol);
	run_main_loop_for (100);
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	assert_choice_selected (&f, field, "Green;");
	g_object_unref (field);

	/* Issue #294: closing the popup removes the widget, with Escape or
	 * with the same item, which change nothing */
	field = focus_choice_form_field (&f, "Red");
	open_form_field_popup (&f);
	assert_key_closes_form_field (&f, XK_Escape);
	assert_choice_selected (&f, field, "Green;");
	g_object_unref (field);

	field = focus_choice_form_field (&f, "Red");
	open_form_field_popup (&f);
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_selected (&f, field, "Green;");
	g_object_unref (field);

	field = focus_choice_form_field (&f, "Red");
	open_form_field_popup (&f);
	xtest_key (f.view, NoSymbol, XK_Up);
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_selected (&f, field, "Red;");
	g_object_unref (field);

	/* With the mouse, with the field open and with the first click */
	field = focus_choice_form_field (&f, "Red");
	widget = click_form_field (&f);
	ev_test_wait_until (has_open_popup (widget));
	g_assert_true (has_open_popup (widget));
	run_main_loop_for (300);
	g_assert_true (has_open_popup (widget));
	g_object_add_weak_pointer (G_OBJECT (widget), (gpointer *) &widget);
	xtest_click (find_label (widget, "Green"), 5, 5, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (widget == NULL);
	g_assert_null (widget);
	assert_choice_selected (&f, field, "Green;");
	g_object_unref (field);

	field = focus_choice_form_field (&f, "Red");
	widget = get_form_field_widget (f.view);
	xtest_click (widget, gtk_widget_get_width (widget) / 2,
		     gtk_widget_get_height (widget) / 2, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (has_open_popup (widget));
	g_assert_true (has_open_popup (widget));
	run_main_loop_for (300);
	g_object_add_weak_pointer (G_OBJECT (widget), (gpointer *) &widget);
	xtest_click (find_label (widget, "Blue"), 5, 5, GDK_BUTTON_PRIMARY);
	ev_test_wait_until (widget == NULL);
	g_assert_null (widget);
	assert_choice_selected (&f, field, "Blue;");
	g_object_unref (field);

	/* The window is closed with the popup open */
	field = focus_choice_form_field (&f, "Red");
	open_form_field_popup (&f);
	g_object_unref (field);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

static void
test_view_form_field_choice_editable (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture  f;
	EvFormField *field;
	GtkWidget   *widget;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;
	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	/* The entry has the value, also if it is one of the items */
	field = focus_choice_form_field (&f, "Red");
	assert_choice_selected (&f, field, "Green;");
	widget = gtk_widget_get_first_child (get_form_field_widget (f.view));
	g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (widget)), ==, "Green");
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	assert_choice_selected (&f, field, "Green;");
	g_object_unref (field);

	/* The focus selects the text */
	field = focus_choice_form_field (&f, "Red");
	xtest_key (f.view, NoSymbol, XK_x);
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_text (&f, field, "x");
	g_object_unref (field);

	/* Saved also when losing the focus */
	field = focus_choice_form_field (&f, "Red");
	xtest_key (f.view, NoSymbol, XK_y);
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	assert_choice_text (&f, field, "y");
	g_object_unref (field);

	field = focus_choice_form_field (&f, "Red");
	xtest_key (f.view, NoSymbol, XK_Down);
	xtest_key (f.view, NoSymbol, XK_Down);
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_text (&f, field, "Green");
	g_object_unref (field);

	/* A choice can be edited before saving it */
	field = focus_choice_form_field (&f, "Red");
	open_form_field_popup (&f);
	xtest_key (f.view, NoSymbol, XK_Down);
	xtest_key (f.view, NoSymbol, XK_Return);
	run_main_loop_for (500);
	g_assert_nonnull (get_form_field_widget (f.view));
	g_assert_false (has_open_popup (get_form_field_widget (f.view)));
	assert_choice_text (&f, field, "Green");
	xtest_key (f.view, NoSymbol, XK_End);
	xtest_key (f.view, NoSymbol, XK_z);
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_text (&f, field, "Bluez");
	g_object_unref (field);

	/* The first click opens the popup, and typing goes to the entry */
	field = focus_choice_form_field (&f, "Red");
	widget = click_form_field (&f);
	ev_test_wait_until (has_open_popup (widget));
	g_assert_true (has_open_popup (widget));
	run_main_loop_for (300);
	xtest_key (f.view, NoSymbol, XK_v);
	run_main_loop_for (500);
	g_assert_false (has_open_popup (get_form_field_widget (f.view)));
	xtest_key (f.view, NoSymbol, XK_w);
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_text (&f, field, "vw");
	g_object_unref (field);

	/* Escape only closes the popup */
	field = focus_choice_form_field (&f, "Red");
	open_form_field_popup (&f);
	xtest_key (f.view, NoSymbol, XK_Escape);
	run_main_loop_for (500);
	g_assert_nonnull (get_form_field_widget (f.view));
	g_assert_false (has_open_popup (get_form_field_widget (f.view)));
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	assert_choice_text (&f, field, "vw");
	g_object_unref (field);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

static void
test_view_form_field_choice_list (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture  f;
	EvFormField *field;
	GtkWidget   *widget;
	GtkWidget   *label;

	if (!view_fixture_init (&f, "test-more.pdf"))
		return;
	if (!xtest_available (f.view)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		view_fixture_clear (&f);
		return;
	}

	field = focus_choice_form_field (&f, "Apple");
	assert_choice_selected (&f, field, "Apple;Cherry;");
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	assert_choice_selected (&f, field, "Apple;Cherry;");
	g_object_unref (field);

	/* The list shows the selection, and stays open when it changes */
	field = focus_choice_form_field (&f, "Apple");
	widget = get_form_field_widget (f.view);
	label = find_label (widget, "Banana");
	xtest_modifier (f.view, XK_Control_L, TRUE);
	xtest_click (label, 5, 5, GDK_BUTTON_PRIMARY);
	run_main_loop_for (300);
	xtest_modifier (f.view, XK_Control_L, FALSE);
	assert_choice_selected (&f, field, "Apple;Banana;Cherry;");
	g_assert_true (get_form_field_widget (f.view) == widget);

	run_main_loop_for (500);
	xtest_click (label, 5, 5, GDK_BUTTON_PRIMARY);
	run_main_loop_for (300);
	assert_choice_selected (&f, field, "Banana;");

	/* With the keyboard */
	xtest_key (f.view, XK_Shift_L, XK_Down);
	assert_choice_selected (&f, field, "Banana;Cherry;");
	assert_key_closes_form_field (&f, XK_Return);
	assert_choice_selected (&f, field, "Banana;Cherry;");
	g_object_unref (field);

	/* The focus starts in the first selected item */
	field = focus_choice_form_field (&f, "Apple");
	xtest_key (f.view, NoSymbol, XK_Up);
	assert_choice_selected (&f, field, "Apple;");
	g_object_unref (field);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

/* The page has the value of the field too, and libadwaita has entries and
 * buttons that are not opaque */
static void
test_view_form_field_opaque (void)
{
#ifdef EV_TEST_HAVE_XTEST
	ViewFixture f;
	gboolean    has_choice = FALSE;
	gboolean    has_entry = FALSE;
	gint        i;

	/* The other tests do not use libadwaita. Skip here what cannot run: a
	 * subprocess that skips its test does not pass */
	if (!g_test_subprocess ()) {
		if (!view_fixture_init (&f, "test-more.pdf"))
			return;
		view_fixture_clear (&f);

		g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_INHERIT_STDERR);
		g_test_trap_assert_passed ();
		return;
	}

	g_setenv ("ADW_DISABLE_PORTAL", "1", TRUE);
	ev_test_init_gtk ();
	adw_init ();
	g_assert_true (view_fixture_init (&f, "test-more.pdf"));

	for (i = 0; i < 20 && !(has_choice && has_entry); i++) {
		GtkWidget       *widget;
		GskRenderNode   *node;
		cairo_surface_t *surface;
		cairo_t         *cr;
		guint32          pixel;

		/* After the last field, the focus moves later to the next page */
		ev_document_model_set_page (f.model, 0);
		g_assert_true (focus_next_form_field (f.view));
		run_main_loop_for (300);
		widget = get_form_field_widget (f.view);
		if (widget == NULL)
			continue;

		has_choice = has_choice || GTK_IS_BOX (widget);
		has_entry = has_entry || GTK_IS_ENTRY (widget);
		node = get_last_frame (widget);
		g_assert_nonnull (node);
		surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 1, 1);
		cr = cairo_create (surface);
		cairo_translate (cr, - gtk_widget_get_width (widget) / 2, -5);
		gsk_render_node_draw (node, cr);
		cairo_destroy (cr);
		gsk_render_node_unref (node);

		cairo_surface_flush (surface);
		pixel = *(const guint32 *) cairo_image_surface_get_data (surface);
		g_assert_cmpuint (pixel >> 24, ==, 0xff);
		cairo_surface_destroy (surface);
	}
	g_assert_true (has_choice);
	g_assert_true (has_entry);

	view_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

/* The choices without text are not shown: the position in the list is not the
 * one in the document */
static void
test_view_form_field_choice_without_text (void)
{
#if EV_TEST_HAVE_PDF && defined (EV_TEST_HAVE_XTEST)
	ViewFixture  f = { 0 };
	EvFormField *field;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	recording_buttons = g_ptr_array_new_with_free_func (g_object_unref);
	recording_choice_without_text = 0;
	f.document = load_recording_document ("test-combo.pdf");
	f.view = create_form_field_view (f.document, &f.model);
	f.window = GTK_WIDGET (gtk_widget_get_root (f.view));

	if (xtest_available (f.view)) {
		field = focus_choice_form_field (&f, NULL);
		xtest_key (f.view, NoSymbol, XK_Down);
		gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
		g_assert_true (ev_document_forms_form_field_choice_is_item_selected (EV_DOCUMENT_FORMS (f.document),
										     field, 2));
		g_object_unref (field);
	} else {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
	}

	view_fixture_clear (&f);
	recording_choice_without_text = -1;
	g_clear_pointer (&recording_buttons, g_ptr_array_unref);
#else
	g_test_skip ("Built without XTEST or the PDF backend");
#endif
}

/* Shift+F10 and the Menu key show the context menu without a pointer:
 * at the caret, or else at the middle of the view */
static void
test_view_context_menu_key (void)
{
	ViewFixture f;
	Popup popup = { 0 };
	gdouble width, height;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	g_signal_connect (f.view, "popup", G_CALLBACK (popup_cb), &popup);
	width = gtk_widget_get_width (f.view);
	height = gtk_widget_get_height (f.view);

	g_assert_true (gtk_widget_activate_action (f.view, "menu.popup", NULL));
	g_assert_cmpint (popup.count, ==, 1);
	g_assert_cmpfloat (popup.x, ==, width / 2);
	g_assert_cmpfloat (popup.y, ==, height / 2);

	/* The caret is at the start of the text of the first page */
	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	process_events ();
	g_assert_true (gtk_widget_activate_action (f.view, "menu.popup", NULL));
	g_assert_cmpint (popup.count, ==, 2);
	g_assert_true (popup.x != width / 2 || popup.y != height / 2);
	g_assert_true (gtk_widget_contains (f.view, popup.x, popup.y));
	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), FALSE);

#ifdef EV_TEST_HAVE_XTEST
	/* Real key presses on X11 */
	if (xtest_available (f.view)) {
		g_assert_true (gtk_widget_grab_focus (f.view));
		xtest_warp (f.view, 5, 5);
		process_events ();
		xtest_key (f.view, XK_Shift_L, XK_F10);
		g_assert_cmpint (popup.count, ==, 3);
		xtest_key (f.view, NoSymbol, XK_Menu);
		g_assert_cmpint (popup.count, ==, 4);
		g_assert_cmpfloat (popup.x, ==, width / 2);
	}
#endif

	view_fixture_clear (&f);
}

static GskRenderNode *
snapshot_view (GtkWidget *view)
{
	GtkSnapshot *snapshot = gtk_snapshot_new ();

	GTK_WIDGET_GET_CLASS (view)->snapshot (view, snapshot);

	return gtk_snapshot_free_to_node (snapshot);
}

static gboolean
view_snapshot_has_color (GtkWidget     *view,
			 const GdkRGBA *color)
{
	GskRenderNode *node = snapshot_view (view);
	gboolean found;

	g_assert_nonnull (node);
	found = node_has_color (node, color);
	gsk_render_node_unref (node);

	return found;
}

/* Issue #2093: the caret took the colour of the view, which the dark
 * theme makes light, as the pages stay white. Like the pages, the caret
 * is black, or white with inverted colours */
static void
test_view_caret_color (void)
{
	const GdkRGBA black = { 0., 0., 0., 1. };
	const GdkRGBA white = { 1., 1., 1., 1. };
	const GdkRGBA red = { 1., 0., 0., 1. };
	GtkCssProvider *provider;
	ViewFixture f;
	gint i;

	if (!view_fixture_init (&f, "4-page.pdf"))
		return;

	/* A view colour that is neither, and no white or black backgrounds */
	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_string (provider,
					   "evview { color: red; background-color: blue; }");
	gtk_style_context_add_provider_for_display (gdk_display_get_default (),
						    GTK_STYLE_PROVIDER (provider),
						    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_set (gtk_widget_get_settings (f.view), "gtk-cursor-blink", FALSE, NULL);

	ev_view_set_caret_navigation_enabled (EV_VIEW (f.view), TRUE);
	g_assert_true (gtk_widget_grab_focus (f.view));
	process_events ();
	for (i = 0; i < 20 && !gtk_widget_has_focus (f.view); i++)
		run_main_loop_for (100);
	if (!gtk_widget_has_focus (f.view)) {
		g_test_skip ("The window did not get the focus");
		goto out;
	}

	g_assert_true (view_snapshot_has_color (f.view, &black));
	g_assert_false (view_snapshot_has_color (f.view, &red));

	ev_document_model_set_inverted_colors (f.model, TRUE);
	process_events ();
	g_assert_true (view_snapshot_has_color (f.view, &white));
	g_assert_false (view_snapshot_has_color (f.view, &red));

out:
	view_fixture_clear (&f);
	gtk_style_context_remove_provider_for_display (gdk_display_get_default (),
						       GTK_STYLE_PROVIDER (provider));
	g_object_unref (provider);
}

/* The view draws the pages and the results of a search without the style
 * sheet of an application. The tests do not use libadwaita, so the accent is
 * the default one */
static void
test_view_drawing_without_css (void)
{
	const GdkRGBA black = { 0., 0., 0., 1. };
	GskRenderNode *node;
	GskRenderNode *shadow;
	GdkRGBA accent;
	GdkRGBA current;
	EvJob *job;
	ViewFixture f;

	if (!view_fixture_init (&f, "shapes.pdf"))
		return;

	node = snapshot_view (f.view);
	shadow = find_node (node, GSK_OUTSET_SHADOW_NODE, NULL);
	g_assert_nonnull (shadow);
	g_assert_cmpfloat (gsk_outset_shadow_node_get_outline (shadow)->bounds.size.width, >, 0.);
	g_assert_false (node_has_color (node, &black));
	gsk_render_node_unref (node);

	ev_document_model_set_inverted_colors (f.model, TRUE);
	process_events ();
	g_assert_true (view_snapshot_has_color (f.view, &black));
	ev_document_model_set_inverted_colors (f.model, FALSE);

	g_assert_true (gdk_rgba_parse (&accent, "#3584e4"));
	accent.alpha = 0.3;
	current = accent;
	current.alpha = 0.6;
	g_assert_false (view_snapshot_has_color (f.view, &current));

	job = ev_job_find_new (f.document, 0, 2, "Evince", FALSE);
	ev_view_find_started (EV_VIEW (f.view), EV_JOB_FIND (job));
	ev_view_find_set_highlight_search (EV_VIEW (f.view), TRUE);
	while (ev_job_run (job))
		;
	process_events ();
	g_assert_true (view_snapshot_has_color (f.view, &current));

	/* The result of the first page is no longer the current one */
	ev_view_find_set_result (EV_VIEW (f.view), 1, 0);
	ev_document_model_set_page (f.model, 0);
	process_events ();
	g_assert_true (view_snapshot_has_color (f.view, &accent));

	ev_view_find_cancel (EV_VIEW (f.view));
	g_object_unref (job);
	view_fixture_clear (&f);
}

/* The last frame of the widget, or NULL while it has to be drawn */
static GskRenderNode *
get_last_frame (GtkWidget *widget)
{
	GdkPaintable *paintable = gtk_widget_paintable_new (widget);
	GtkSnapshot  *snapshot = gtk_snapshot_new ();

	gdk_paintable_snapshot (paintable, snapshot,
				gtk_widget_get_width (widget),
				gtk_widget_get_height (widget));
	g_object_unref (paintable);

	return gtk_snapshot_free_to_node (snapshot);
}

/* Whether the view is drawn as expected, with or without the border of the
 * focus */
static gboolean
view_frame_has_focus (GtkWidget *view,
		      gboolean   expected)
{
	GskRenderNode *node = get_last_frame (view);
	gboolean       found;

	if (node == NULL)
		return FALSE;

	found = find_node (node, GSK_BORDER_NODE, NULL) != NULL;
	gsk_render_node_unref (node);

	return found == expected;
}

static gboolean
window_has_background (GtkWidget     *window,
		       const GdkRGBA *color)
{
	GskRenderNode *node = get_last_frame (window);
	gboolean       found;

	found = node != NULL && node_has_color (node, color);
	g_clear_pointer (&node, gsk_render_node_unref);

	return found;
}

#if ADW_CHECK_VERSION (1, 6, 0)
/* Whether the last frame of the view has red pixels, or blue ones. The page
 * is black and white, so they come from the accent */
static gboolean
view_frame_has_accent (GtkWidget *view,
		       gboolean   is_red)
{
	GskRenderNode   *node = get_last_frame (view);
	cairo_surface_t *surface;
	cairo_t         *cr;
	const guchar    *data;
	gboolean         found = FALSE;
	gint             width = gtk_widget_get_width (view);
	gint             height = gtk_widget_get_height (view);
	gint             x, y;

	if (node == NULL)
		return FALSE;

	surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
	cr = cairo_create (surface);
	cairo_set_source_rgb (cr, 1., 1., 1.);
	cairo_paint (cr);
	gsk_render_node_draw (node, cr);
	cairo_destroy (cr);
	gsk_render_node_unref (node);

	cairo_surface_flush (surface);
	data = cairo_image_surface_get_data (surface);
	for (y = 0; y < height && !found; y++) {
		const guint32 *row = (const guint32 *) (data + y * cairo_image_surface_get_stride (surface));

		for (x = 0; x < width && !found; x++) {
			gint red = (row[x] >> 16) & 0xff;
			gint blue = row[x] & 0xff;

			found = is_red ? red > blue + 30 : blue > red + 30;
		}
	}
	cairo_surface_destroy (surface);

	return found;
}

/* The results of a search and the selection follow the accent of the system,
 * also when it changes while the document is open */
static void
test_view_accent_color (void)
{
	GSettingsSchema *schema;
	GSettings       *settings;
	EvJob           *job;
	ViewFixture      f;
	gboolean         has_accent;

	schema = g_settings_schema_source_lookup (g_settings_schema_source_get_default (),
						  "org.gnome.desktop.interface", TRUE);
	has_accent = schema != NULL && g_settings_schema_has_key (schema, "accent-color");
	g_clear_pointer (&schema, g_settings_schema_unref);
	if (!has_accent) {
		g_test_skip ("The desktop has no accent color");
		return;
	}

	/* The other tests do not use libadwaita. Skip here what cannot run: a
	 * subprocess that skips its test does not pass */
	if (!g_test_subprocess ()) {
		if (!view_fixture_init (&f, "4-page.pdf"))
			return;
		view_fixture_clear (&f);

		g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_INHERIT_STDERR);
		g_test_trap_assert_passed ();
		return;
	}

	settings = g_settings_new ("org.gnome.desktop.interface");
	g_settings_set_string (settings, "accent-color", "blue");
	g_setenv ("ADW_DISABLE_PORTAL", "1", TRUE);
	ev_test_init_gtk ();
	adw_init ();
	g_assert_true (view_fixture_init (&f, "4-page.pdf"));

	job = ev_job_find_new (f.document, 0, 4, "1", FALSE);
	ev_view_find_started (EV_VIEW (f.view), EV_JOB_FIND (job));
	ev_view_find_set_highlight_search (EV_VIEW (f.view), TRUE);
	while (ev_job_run (job))
		;
	g_assert_true (ev_job_find_has_results (EV_JOB_FIND (job)));
	ev_test_wait_until (view_frame_has_accent (f.view, FALSE));
	g_assert_true (view_frame_has_accent (f.view, FALSE));

	g_settings_set_string (settings, "accent-color", "red");
	ev_test_wait_until (view_frame_has_accent (f.view, TRUE));
	g_assert_true (view_frame_has_accent (f.view, TRUE));

	ev_view_find_cancel (EV_VIEW (f.view));
	g_object_unref (job);

	ev_view_select_all (EV_VIEW (f.view));
	ev_test_wait_until (view_frame_has_accent (f.view, TRUE));
	g_assert_true (view_frame_has_accent (f.view, TRUE));

	g_settings_set_string (settings, "accent-color", "blue");
	ev_test_wait_until (view_frame_has_accent (f.view, FALSE));
	g_assert_true (view_frame_has_accent (f.view, FALSE));

	view_fixture_clear (&f);
	g_object_unref (settings);
}
#endif

/* Each note has its color, also after changing it */
static void
test_view_annotation_popup_color (void)
{
	const GdkRGBA    red = { 1., 0., 0., 1. };
	const GdkRGBA    yellow = { 1., 1., 0., 1. };
	const GdkRGBA    blue = { 0., 0., 1., 1. };
	EvRectangle      area = { 20, 20, 44, 44 };
	EvRectangle      other_area = { 120, 20, 144, 44 };
	EvDocument      *document;
	EvDocumentModel *model;
	EvMappingList   *annots;
	EvPage          *page;
	EvAnnotation    *first, *second;
	GtkWidget       *window, *view, *first_window, *second_window;

	if (!ev_test_init_gtk ()) {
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
	first = ev_mapping_list_nth (annots, 0)->data;
	second = ev_mapping_list_nth (annots, 1)->data;
	ev_annotation_markup_set_label (EV_ANNOTATION_MARKUP (first), "First");
	ev_annotation_markup_set_label (EV_ANNOTATION_MARKUP (second), "Second");
	ev_annotation_set_rgba (first, &blue);
	ev_annotation_set_rgba (second, &yellow);

	model = ev_document_model_new_with_document (document);
	window = create_view_window (model, &view);
	g_assert_cmpint (wait_for_shown_annotation_windows (window, 2, 10000), ==, 2);
	first_window = find_annotation_window (window, "First");
	second_window = find_annotation_window (window, "Second");
	g_assert_nonnull (first_window);
	g_assert_nonnull (second_window);

	ev_test_wait_until (window_has_background (first_window, &blue) &&
			    window_has_background (second_window, &yellow));
	g_assert_true (window_has_background (first_window, &blue));
	g_assert_false (window_has_background (first_window, &yellow));
	g_assert_true (window_has_background (second_window, &yellow));
	g_assert_false (window_has_background (second_window, &blue));

	ev_annotation_set_rgba (first, &red);
	ev_test_wait_until (window_has_background (first_window, &red));
	g_assert_true (window_has_background (first_window, &red));
	g_assert_false (window_has_background (first_window, &blue));
	g_assert_true (window_has_background (second_window, &yellow));

	gtk_window_destroy (GTK_WINDOW (window));
	process_events ();
	ev_mapping_list_unref (annots);
	g_object_unref (model);
	g_object_unref (document);
}

/* The left side of the border of the focus, or -1 without it */
static gfloat
get_focus_x (GtkWidget *view)
{
	GskRenderNode  *node = get_last_frame (view);
	GskRenderNode  *border;
	graphene_rect_t bounds;
	gfloat          x = -1;

	if (node == NULL)
		return -1;

	border = find_node (node, GSK_BORDER_NODE, NULL);
	if (border != NULL) {
		gsk_render_node_get_bounds (border, &bounds);
		x = bounds.origin.x;
	}
	gsk_render_node_unref (node);

	return x;
}

static void
assert_view_draws_focus (GtkWidget *view,
			 gboolean   expected)
{
	ev_test_wait_until (view_frame_has_focus (view, expected));
	g_assert_true (view_frame_has_focus (view, expected));
}

/* The buttons of a form had no mark when they got the focus */
static void
test_view_draws_focus (void)
{
	ViewFixture f;
	gfloat x;
	gint i;

	if (!view_fixture_init (&f, "test-a11y.pdf"))
		return;

	g_assert_true (gtk_widget_grab_focus (f.view));
	for (i = 0; i < 20 && !gtk_widget_has_focus (f.view); i++)
		run_main_loop_for (100);
	if (!gtk_widget_has_focus (f.view)) {
		g_test_skip ("The window did not get the focus");
		view_fixture_clear (&f);
		return;
	}

	gtk_window_set_focus_visible (GTK_WINDOW (f.window), TRUE);
	assert_view_draws_focus (f.view, FALSE);

	g_assert_true (focus_next_form_field (f.view));
	gtk_window_set_focus_visible (GTK_WINDOW (f.window), TRUE);
	assert_view_draws_focus (f.view, TRUE);

	/* The border follows the focus to the next button, on its right */
	x = get_focus_x (f.view);
	g_assert_true (focus_next_form_field (f.view));
	ev_test_wait_until (get_focus_x (f.view) > x);
	g_assert_cmpfloat (get_focus_x (f.view), >, x);

	/* As in the widgets, only when using the keyboard */
	gtk_window_set_focus_visible (GTK_WINDOW (f.window), FALSE);
	assert_view_draws_focus (f.view, FALSE);

	view_fixture_clear (&f);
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
	g_test_add_func ("/libview/view/scroll-controller", test_view_scroll_controller);
	g_test_add_func ("/libview/view/ctrl-wheel-zoom", test_view_ctrl_wheel_zoom);
	g_test_add_func ("/libview/view/ctrl-wheel-zoom-anchor",
			 test_view_ctrl_wheel_zoom_anchor);
	g_test_add_func ("/libview/view/autoscroll-horizontal",
			 test_view_autoscroll_horizontal);
	g_test_add_func ("/libview/view/zoom-while-loading",
			 test_view_zoom_while_loading);
	g_test_add_func ("/libview/view/wheel-page-turn", test_view_wheel_page_turn);
	g_test_add_func ("/libview/view/can-zoom-after-set-model",
			 test_view_can_zoom_after_set_model);
	g_test_add_func ("/libview/view/sizing", test_view_sizing);
	g_test_add_func ("/libview/view/selection", test_view_selection);
	g_test_add_func ("/libview/view/links", test_view_links);
	g_test_add_func ("/libview/view/layers-link", test_view_layers_link);
	g_test_add_func ("/libview/view/find", test_view_find);
	g_test_add_func ("/libview/view/caret", test_view_caret);
	g_test_add_func ("/libview/view/caret-find", test_view_caret_find);
	g_test_add_func ("/libview/view/caret-goto-page", test_view_caret_goto_page);
	g_test_add_func ("/libview/view/caret-page-keys", test_view_caret_page_keys);
	g_test_add_func ("/libview/view/caret-after-selection",
			 test_view_caret_after_selection);
	g_test_add_func ("/libview/view/selection-document-changed",
			 test_view_selection_document_changed);
	g_test_add_func ("/libview/view/scroll-after-key-binding",
			 test_view_scroll_after_key_binding);
	g_test_add_func ("/libview/view/misc", test_view_misc);
	g_test_add_func ("/libview/view/dual-page-fit", test_view_dual_page_fit);
	g_test_add_func ("/libview/view/home-end", test_view_home_end);
	g_test_add_func ("/libview/view/home-end-caret", test_view_home_end_caret);
	g_test_add_func ("/libview/view/add-annotation-outside-page",
			 test_view_add_annotation_outside_page);
	g_test_add_func ("/libview/view/add-annotation-on-image",
			 test_view_add_annotation_on_image);
	g_test_add_func ("/libview/view/annot-created/highlight",
			 test_view_annot_created_highlight);
	g_test_add_func ("/libview/view/annot-created/note",
			 test_view_annot_created_note);
	g_test_add_data_func ("/libview/view/media-page-changed",
			      GINT_TO_POINTER (FALSE),
			      test_view_media_page_changed);
	g_test_add_data_func ("/libview/view/media-page-scrolled",
			      GINT_TO_POINTER (TRUE),
			      test_view_media_page_changed);
	g_test_add_func ("/libview/view/rotation-before-document",
			 test_view_rotation_before_document);
	g_test_add_func ("/libview/view/link-before-layout",
			 test_view_link_before_layout);
	g_test_add_func ("/libview/view/link-after-document-changed",
			 test_view_link_after_document_changed);
	g_test_add_func ("/libview/view/document-changed-before-layout",
			 test_view_document_changed_before_layout);
	/* Before the print operations: after them, process_events () does
	 * not return */
	g_test_add_data_func ("/libview/presentation/fractional-scale",
			      GINT_TO_POINTER (FALSE),
			      test_presentation_fractional_scale);
	g_test_add_data_func ("/libview/presentation/fractional-scale-inverted",
			      GINT_TO_POINTER (TRUE),
			      test_presentation_fractional_scale);
	g_test_add_data_func ("/libview/presentation/transition-end",
			      GINT_TO_POINTER (FALSE),
			      test_presentation_transition_end);
	g_test_add_data_func ("/libview/presentation/transition-end-inverted",
			      GINT_TO_POINTER (TRUE),
			      test_presentation_transition_end);
	g_test_add_func ("/libview/presentation/resize", test_presentation_resize);
	g_test_add_func ("/libview/presentation/previous-page-before-drawing",
			 test_presentation_previous_page_before_drawing);
	g_test_add_func ("/libview/print-operation/properties", test_print_operation);
#if GTKUNIXPRINT_ENABLED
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
	g_test_add_func ("/libview/print-operation/export-sheets", test_print_export_sheets);
	g_test_add_func ("/libview/print-operation/export-failed", test_print_export_failed);
	g_test_add_func ("/libview/print-operation/export-no-output", test_print_export_no_output);
	g_test_add_func ("/libview/print-operation/cancel-running-job-then-finalize",
			 test_print_cancel_running_job_then_finalize);
	g_test_add_data_func ("/libview/print-operation/page-handling-not-applied/default",
			      GINT_TO_POINTER (FALSE),
			      test_print_page_handling_not_applied);
	g_test_add_data_func ("/libview/print-operation/page-handling-not-applied/saved",
			      GINT_TO_POINTER (TRUE),
			      test_print_page_handling_not_applied);
#endif
	g_test_add_func ("/libview/view/focus-document-changed",
			 test_view_focus_document_changed);
	g_test_add_func ("/libview/view/form-field-text-unchanged",
			 test_view_form_field_text_unchanged);
	g_test_add_func ("/libview/view/form-field-text-case",
			 test_view_form_field_text_case);
	g_test_add_func ("/libview/view/form-field-text-multiline",
			 test_view_form_field_text_multiline);
	g_test_add_func ("/libview/view/form-field-choice",
			 test_view_form_field_choice);
	g_test_add_func ("/libview/view/form-field-choice-without-text",
			 test_view_form_field_choice_without_text);
	g_test_add_func ("/libview/view/form-field-choice-editable",
			 test_view_form_field_choice_editable);
	g_test_add_func ("/libview/view/form-field-choice-list",
			 test_view_form_field_choice_list);
	g_test_add_func ("/libview/view/form-field-opaque",
			 test_view_form_field_opaque);
	g_test_add_func ("/libview/view/form-field-radio-checked",
			 test_view_form_field_radio_checked);
	g_test_add_func ("/libview/view/link-preview-invalid-dest",
			 test_view_link_preview_invalid_dest);
	g_test_add_func ("/libview/view/link-preview-destroyed",
			 test_view_link_preview_destroyed);
	g_test_add_func ("/libview/view/drag-missing-image",
			 test_view_drag_missing_image);
	g_test_add_func ("/libview/view/drag-image-no-tmp-file",
			 test_view_drag_image_no_tmp_file);
	g_test_add_func ("/libview/view/link-preview-failed-thumbnail",
			 test_view_link_preview_failed_thumbnail);
	g_test_add_func ("/libview/view/link-preview-texture-freed",
			 test_view_link_preview_texture_freed);
	g_test_add_func ("/libview/view/space-return-scroll",
			 test_view_space_return_scroll);
	g_test_add_data_func ("/libview/view/link-preview-remove-all/rotate",
			      GINT_TO_POINTER (FALSE),
			      test_view_link_preview_remove_all);
	g_test_add_data_func ("/libview/view/link-preview-remove-all/reload",
			      GINT_TO_POINTER (TRUE),
			      test_view_link_preview_remove_all);
	g_test_add_func ("/libview/view/primary-selection", test_view_primary_selection);
	g_test_add_func ("/libview/view/drag-image", test_view_drag_image);
	g_test_add_func ("/libview/view/drag-text", test_view_drag_text);
	g_test_add_func ("/libview/view/context-menu-key", test_view_context_menu_key);
	g_test_add_func ("/libview/view/link-preview-hover",
			 test_view_link_preview_hover);
	g_test_add_func ("/libview/view/annotation-popup-visible",
			 test_view_annotation_popup_visible);
	g_test_add_func ("/libview/view/annotation-popup-document-changed",
			 test_view_annotation_popup_document_changed);
	g_test_add_func ("/libview/view/annotation-popup-same-name",
			 test_view_annotation_popup_same_name);
	g_test_add_func ("/libview/view/scroll-keys-keep-focus",
			 test_view_scroll_keys_keep_focus);
	g_test_add_func ("/libview/view/annotation-popup-data-after-draw",
			 test_view_annotation_popup_data_after_draw);
	g_test_add_func ("/libview/view/previewer-css", test_previewer_css);
	g_test_add_func ("/libview/view/drawing-without-css",
			 test_view_drawing_without_css);
#if ADW_CHECK_VERSION (1, 6, 0)
	g_test_add_func ("/libview/view/accent-color", test_view_accent_color);
#endif
	g_test_add_func ("/libview/view/draws-focus", test_view_draws_focus);
	g_test_add_func ("/libview/view/annotation-popup-color",
			 test_view_annotation_popup_color);
	g_test_add_func ("/libview/view/fractional-scale",
			 test_view_fractional_scale);
	g_test_add_func ("/libview/view/fractional-scale-change",
			 test_view_fractional_scale_change);
	g_test_add_func ("/libview/view/link-preview-fractional-scale",
			 test_view_link_preview_fractional_scale);
	g_test_add_func ("/libview/view/caret-color", test_view_caret_color);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
