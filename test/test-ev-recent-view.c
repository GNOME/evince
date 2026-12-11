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

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "ev-application.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-jobs.h"
#include "ev-recent-view.h"
#include "ev-test-utils.h"
#include "ev-window.h"

static const gchar *recent_files[] = {
	"3-page.pdf",
	"4-page.pdf",
	"shapes.pdf",
	"test-links.pdf",
};

#define OPENED_FILE "test-more.pdf"

static gchar   *opened_uri;
static guint    n_recent_jobs_finished;
static guint    n_recent_jobs_cancelled;
static gboolean opened_uri_loaded;

/* A job that keeps the scheduler thread busy until released, so that the
 * jobs of the recent view stay queued */
typedef struct {
	EvJob parent;
} TestBlockJob;

typedef struct {
	EvJobClass parent_class;
} TestBlockJobClass;

static GType test_block_job_get_type (void);
G_DEFINE_TYPE (TestBlockJob, test_block_job, EV_TYPE_JOB)

static GMutex   block_mutex;
static GCond    block_cond;
static gboolean block_released;

static gboolean
test_block_job_run (EvJob *job)
{
	g_mutex_lock (&block_mutex);
	while (!block_released)
		g_cond_wait (&block_cond, &block_mutex);
	g_mutex_unlock (&block_mutex);

	ev_job_succeeded (job);

	return FALSE;
}

static void
test_block_job_init (TestBlockJob *job)
{
}

static void
test_block_job_class_init (TestBlockJobClass *klass)
{
	EV_JOB_CLASS (klass)->run = test_block_job_run;
}

static void
block_scheduler (void)
{
	EvJob *job;

	g_mutex_lock (&block_mutex);
	block_released = FALSE;
	g_mutex_unlock (&block_mutex);

	job = g_object_new (test_block_job_get_type (), NULL);
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_URGENT);
	g_object_unref (job);
}

static void
release_scheduler (void)
{
	g_mutex_lock (&block_mutex);
	block_released = TRUE;
	g_cond_broadcast (&block_cond);
	g_mutex_unlock (&block_mutex);
}

static gboolean
is_recent_job (EvJob *job)
{
	if (EV_IS_JOB_THUMBNAIL_CAIRO (job))
		return TRUE;

	return EV_IS_JOB_LOAD (job) &&
		!g_str_equal (EV_JOB_LOAD (job)->uri, opened_uri);
}

static gboolean
job_finished_hook (GSignalInvocationHint *hint,
		   guint                  n_param_values,
		   const GValue          *param_values,
		   gpointer               user_data)
{
	EvJob *job = g_value_get_object (&param_values[0]);

	if (is_recent_job (job))
		n_recent_jobs_finished++;
	else if (EV_IS_JOB_LOAD (job))
		opened_uri_loaded = TRUE;

	return TRUE;
}

static gboolean
job_cancelled_hook (GSignalInvocationHint *hint,
		    guint                  n_param_values,
		    const GValue          *param_values,
		    gpointer               user_data)
{
	EvJob *job = g_value_get_object (&param_values[0]);

	if (is_recent_job (job))
		n_recent_jobs_cancelled++;

	return TRUE;
}

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

static void
run_main_loop (guint ms)
{
	gboolean timed_out = FALSE;

	g_timeout_add (ms, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
}

static void
wait_for_flag (gboolean *flag)
{
	gboolean timed_out = FALSE;
	guint    id;

	id = g_timeout_add_seconds (60, timeout_cb, &timed_out);
	while (!*flag && !timed_out)
		g_main_context_iteration (NULL, TRUE);
	g_assert_false (timed_out);
	g_source_remove (id);
}

static void
marker_finished_cb (EvJob    *job,
		    gboolean *done)
{
	*done = TRUE;
}

/* Let the scheduler run what is queued, and wait until a job queued after
 * the recent view's jobs has finished */
static void
release_scheduler_and_wait (void)
{
	EvJob   *marker;
	gboolean done = FALSE;

	release_scheduler ();

	marker = g_object_new (test_block_job_get_type (), NULL);
	g_signal_connect (marker, "finished",
			  G_CALLBACK (marker_finished_cb), &done);
	ev_job_scheduler_push_job (marker, EV_JOB_PRIORITY_NONE);
	wait_for_flag (&done);
	g_object_unref (marker);

	run_main_loop (200);
}

static void
reset_counters (void)
{
	n_recent_jobs_finished = 0;
	n_recent_jobs_cancelled = 0;
	opened_uri_loaded = FALSE;
}

static GtkWidget *
find_grid_view (GtkWidget *widget)
{
	GtkWidget *child;

	if (GTK_IS_GRID_VIEW (widget))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *grid = find_grid_view (child);

		if (grid != NULL)
			return grid;
	}

	return NULL;
}

static GtkWidget *
assert_recent_view_populated (GtkWidget *recent_view)
{
	GtkWidget *grid;

	grid = find_grid_view (recent_view);
	g_assert_nonnull (grid);
	g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (gtk_grid_view_get_model (GTK_GRID_VIEW (grid)))),
			  ==, G_N_ELEMENTS (recent_files));

	/* Let the view queue its jobs behind the blocked scheduler */
	run_main_loop (500);

	return grid;
}

static void
test_recent_view_activate (void)
{
	GtkWidget *recent_view;
	GtkWidget *grid;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	reset_counters ();
	block_scheduler ();

	recent_view = g_object_ref_sink (ev_recent_view_new ());
	grid = assert_recent_view_populated (recent_view);

	g_signal_emit_by_name (grid, "activate", 0);

	release_scheduler_and_wait ();
	g_test_message ("Recent view jobs cancelled: %u", n_recent_jobs_cancelled);
	g_assert_cmpuint (n_recent_jobs_finished, ==, 0);

	g_object_unref (recent_view);
}

static void
test_recent_view_window_destroy (void)
{
	GtkWidget *window;
	GtkWidget *recent_view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	reset_counters ();
	block_scheduler ();

	window = gtk_window_new ();
	recent_view = ev_recent_view_new ();
	gtk_window_set_child (GTK_WINDOW (window), recent_view);
	assert_recent_view_populated (recent_view);

	gtk_window_destroy (GTK_WINDOW (window));

	release_scheduler_and_wait ();
	g_test_message ("Recent view jobs cancelled: %u", n_recent_jobs_cancelled);
	g_assert_cmpuint (n_recent_jobs_finished, ==, 0);
}

/* The window loads the document at a lower priority than the jobs of the
 * recent view, which ran first */
static void
test_window_open_from_recent_view (void)
{
	EvWindow *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	reset_counters ();
	block_scheduler ();

	window = ev_window_new ();
	ev_window_open_recent_view (window);
	g_assert_nonnull (find_grid_view (GTK_WIDGET (window)));
	run_main_loop (500);

	ev_window_open_uri (window, opened_uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);

	release_scheduler ();
	wait_for_flag (&opened_uri_loaded);
	run_main_loop (200);

	g_test_message ("Recent view jobs cancelled: %u", n_recent_jobs_cancelled);
	g_assert_cmpuint (n_recent_jobs_finished, ==, 0);

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop (500);
}

static void
recent_manager_changed_cb (GtkRecentManager *manager,
			   gboolean         *changed)
{
	*changed = TRUE;
}

static void
add_recent_files (void)
{
	GtkRecentManager *manager = gtk_recent_manager_get_default ();
	gboolean          changed = FALSE;
	gulong            handler_id;
	guint             i;

	handler_id = g_signal_connect (manager, "changed",
				       G_CALLBACK (recent_manager_changed_cb),
				       &changed);

	for (i = 0; i < G_N_ELEMENTS (recent_files); i++) {
		GtkRecentData data = { 0, };
		g_autofree gchar *uri = ev_test_get_uri (recent_files[i]);

		data.mime_type = (gchar *) "application/pdf";
		data.app_name = (gchar *) g_get_application_name ();
		data.app_exec = (gchar *) "evince %u";
		g_assert_true (gtk_recent_manager_add_full (manager, uri, &data));
	}

	/* The views refresh when the manager emits "changed", once for the
	 * new items and again when it reloads the file it wrote; get it out of
	 * the way before the tests */
	wait_for_flag (&changed);
	do {
		changed = FALSE;
		run_main_loop (500);
	} while (changed);
	g_signal_handler_disconnect (manager, handler_id);
}

static void
remove_dir_recursively (GFile *dir)
{
	GFileEnumerator *enumerator;
	GFileInfo       *info;
	GFile           *child;

	enumerator = g_file_enumerate_children (dir, G_FILE_ATTRIBUTE_STANDARD_TYPE,
						G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
						NULL, NULL);
	if (enumerator != NULL) {
		while (g_file_enumerator_iterate (enumerator, &info, &child, NULL, NULL) &&
		       info != NULL) {
			if (g_file_info_get_file_type (info) == G_FILE_TYPE_DIRECTORY)
				remove_dir_recursively (child);
			else
				g_file_delete (child, NULL, NULL);
		}
		g_object_unref (enumerator);
	}

	g_file_delete (dir, NULL, NULL);
}

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	GFile         *tmp_dir;
	gchar         *tmp_path;
	int            result;

	/* Keep the user's recent files, thumbnails and settings out of the
	 * test: set before anything reads them */
	tmp_path = g_dir_make_tmp ("test-ev-recent-view-XXXXXX", &error);
	g_assert_no_error (error);
	for (const gchar **var = (const gchar *[]) { "XDG_DATA_HOME", "XDG_CACHE_HOME",
						     "XDG_CONFIG_HOME", "XDG_STATE_HOME", NULL };
	     *var != NULL; var++) {
		g_autofree gchar *dir = g_build_filename (tmp_path, *var, NULL);

		g_assert_cmpint (g_mkdir (dir, 0700), ==, 0);
		g_setenv (*var, dir, TRUE);
	}

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_type_class_ref (EV_TYPE_JOB);
	g_signal_add_emission_hook (g_signal_lookup ("finished", EV_TYPE_JOB), 0,
				    job_finished_hook, NULL, NULL);
	g_signal_add_emission_hook (g_signal_lookup ("cancelled", EV_TYPE_JOB), 0,
				    job_cancelled_hook, NULL, NULL);

	opened_uri = ev_test_get_uri (OPENED_FILE);

	if (ev_test_init_gtk ()) {
		/* The windows belong to the application */
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);

		add_recent_files ();
	}

	g_test_add_func ("/shell/recent-view/activate",
			 test_recent_view_activate);
	g_test_add_func ("/shell/recent-view/window-destroy",
			 test_recent_view_window_destroy);
	g_test_add_func ("/shell/recent-view/window-open",
			 test_window_open_from_recent_view);

	result = g_test_run ();

	g_free (opened_uri);
	g_clear_object (&application);
	ev_shutdown ();

	tmp_dir = g_file_new_for_path (tmp_path);
	remove_dir_recursively (tmp_dir);
	g_object_unref (tmp_dir);
	g_free (tmp_path);

	return result;
}
