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

#include <math.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "ev-application.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-jobs.h"
#include "ev-recent-view.h"
#include "ev-thumbnail-item.h"
#include "ev-test-utils.h"
#include "ev-window.h"

#ifdef HAVE_LIBGNOME_DESKTOP
#define GNOME_DESKTOP_USE_UNSTABLE_API
#include <libgnome-desktop/gnome-desktop-thumbnail.h>
#endif

/* Size of the thumbnails, in logical pixels */
#define THUMBNAIL_SIZE 128

#define WAIT_USEC (20 * G_USEC_PER_SEC)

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

typedef struct {
	GtkWidget  *window;
	GtkWidget  *grid;
	GListModel *items; /* The recent files, and the ones opened by other tests */
} ScaleFixture;

static gdouble
get_surface_scale (ScaleFixture *f)
{
	return gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (f->window)));
}

static void
scale_fixture_init (ScaleFixture *f)
{
	GtkWidget *recent_view = ev_recent_view_new ();

	f->window = gtk_window_new ();
	/* A single row of thumbnails has to scroll too */
	gtk_window_set_default_size (GTK_WINDOW (f->window), 800, 160);
	gtk_window_set_child (GTK_WINDOW (f->window), recent_view);
	gtk_window_present (GTK_WINDOW (f->window));
	f->grid = find_grid_view (recent_view);
	f->items = G_LIST_MODEL (gtk_grid_view_get_model (GTK_GRID_VIEW (f->grid)));
}

/* The longest side of the thumbnail of an item in pixels, or 0 if it is
 * still an icon */
static gint
get_thumbnail_size (ScaleFixture *f,
		    guint         i)
{
	g_autoptr (EvThumbnailItem) item = g_list_model_get_item (f->items, i);
	g_autoptr (GdkPaintable)    paintable = NULL;

	g_object_get (item, "paintable", &paintable, NULL);
	if (!GDK_IS_TEXTURE (paintable))
		return 0;

	return MAX (gdk_texture_get_width (GDK_TEXTURE (paintable)),
		    gdk_texture_get_height (GDK_TEXTURE (paintable)));
}

/* Waits until all the thumbnails have the given size */
static void
assert_thumbnails_size (ScaleFixture *f,
			gint          size)
{
	gint64 end = g_get_monotonic_time () + WAIT_USEC;

	for (guint i = 0; i < g_list_model_get_n_items (f->items); i++) {
		while (get_thumbnail_size (f, i) != size &&
		       g_get_monotonic_time () < end)
			run_main_loop (20);
		g_assert_cmpint (get_thumbnail_size (f, i), ==, size);
	}
}

static gboolean
is_whole (gfloat value)
{
	return fabs (value - round (value)) < 0.01;
}

/* Counts the textures drawn as they are: neither scaled nor between two
 * device pixels */
static guint
count_unscaled_textures (GskRenderNode *node,
			 GskTransform  *transform)
{
	guint count = 0;

	switch (gsk_render_node_get_node_type (node)) {
	case GSK_CONTAINER_NODE:
		for (guint i = 0; i < gsk_container_node_get_n_children (node); i++)
			count += count_unscaled_textures (gsk_container_node_get_child (node, i), transform);
		return count;
	case GSK_CLIP_NODE:
		return count_unscaled_textures (gsk_clip_node_get_child (node), transform);
	case GSK_SHADOW_NODE:
		return count_unscaled_textures (gsk_shadow_node_get_child (node), transform);
	case GSK_TRANSFORM_NODE: {
		GskTransform *child;

		child = gsk_transform_transform (gsk_transform_ref (transform),
						 gsk_transform_node_get_transform (node));
		count = count_unscaled_textures (gsk_transform_node_get_child (node), child);
		gsk_transform_unref (child);
		return count;
	}
	case GSK_TEXTURE_NODE:
	case GSK_TEXTURE_SCALE_NODE: {
		GdkTexture     *texture;
		graphene_rect_t rect;

		texture = gsk_render_node_get_node_type (node) == GSK_TEXTURE_NODE ?
			gsk_texture_node_get_texture (node) :
			gsk_texture_scale_node_get_texture (node);
		gsk_render_node_get_bounds (node, &rect);
		gsk_transform_transform_bounds (transform, &rect, &rect);
		g_test_message ("Texture of %dx%d drawn at %g,%g %gx%g",
				gdk_texture_get_width (texture),
				gdk_texture_get_height (texture),
				rect.origin.x, rect.origin.y,
				rect.size.width, rect.size.height);

		return fabs (rect.size.width - gdk_texture_get_width (texture)) < 0.01 &&
			fabs (rect.size.height - gdk_texture_get_height (texture)) < 0.01 &&
			is_whole (rect.origin.x) && is_whole (rect.origin.y);
	}
	default:
		return 0;
	}
}

static guint
count_unscaled_thumbnails (ScaleFixture *f)
{
	gdouble           scale = get_surface_scale (f);
	GdkPaintable     *paintable;
	GtkSnapshot      *snapshot;
	GskRenderNode    *node;
	GskTransform     *transform;
	graphene_point_t  origin;
	double            x, y;
	guint             count = 0;

	/* From the grid to the surface, in device pixels */
	g_assert_true (gtk_widget_compute_point (f->grid, f->window,
						 &GRAPHENE_POINT_INIT (0, 0), &origin));
	gtk_native_get_surface_transform (GTK_NATIVE (f->window), &x, &y);
	transform = gsk_transform_scale (NULL, scale, scale);
	transform = gsk_transform_translate (transform,
					     &GRAPHENE_POINT_INIT (origin.x + x, origin.y + y));

	paintable = gtk_widget_paintable_new (f->grid);
	snapshot = gtk_snapshot_new ();
	gdk_paintable_snapshot (paintable, snapshot,
				gtk_widget_get_width (f->grid),
				gtk_widget_get_height (f->grid));
	node = gtk_snapshot_free_to_node (snapshot);
	if (node != NULL) {
		count = count_unscaled_textures (node, transform);
		gsk_render_node_unref (node);
	}
	gsk_transform_unref (transform);
	g_object_unref (paintable);

	return count;
}

/* Waits until the first row of thumbnails, all that is shown entirely, is
 * drawn unscaled */
static void
assert_thumbnails_drawn_unscaled (ScaleFixture *f)
{
	gint64 end = g_get_monotonic_time () + WAIT_USEC;

	while (count_unscaled_thumbnails (f) < 4 && g_get_monotonic_time () < end)
		run_main_loop (50);
	g_assert_cmpuint (count_unscaled_thumbnails (f), >=, 4);
}

/* gdk-pixbuf can use glycin, which needs bwrap to save an image, and bwrap
 * does not work in some containers, as the ones of the CI */
static gboolean
can_save_thumbnails (void)
{
	g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 1, 1);
	g_autoptr (GError)    error = NULL;
	g_autofree gchar     *buffer = NULL;
	gsize                 size;

	gdk_pixbuf_fill (pixbuf, 0);
	if (gdk_pixbuf_save_to_buffer (pixbuf, &buffer, &size, "png", &error, NULL))
		return TRUE;

	g_test_message ("Cannot save thumbnails: %s", error->message);

	return FALSE;
}

/* The thumbnails are rendered at the scale of the surface, also when it
 * is fractional, and when it changes */
static void
test_recent_view_scale (void)
{
	ScaleFixture   f;
	GtkAdjustment *vadjustment;
	gdouble        old_scale, scale;
	gint64         end;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	scale_fixture_init (&f);
	run_main_loop (500);
	scale = get_surface_scale (&f);
	g_test_message ("Scale %g", scale);
	assert_thumbnails_size (&f, round (THUMBNAIL_SIZE * scale));
	assert_thumbnails_drawn_unscaled (&f);

	/* One logical pixel can be a fraction of a device pixel */
	vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (f.grid));
	gtk_adjustment_set_value (vadjustment, 1);
	run_main_loop (200);
	g_assert_cmpfloat (gtk_adjustment_get_value (vadjustment), ==, 1);
	assert_thumbnails_drawn_unscaled (&f);

	if (scale != floor (scale)) {
		old_scale = ev_test_change_monitor_scale (0);
		g_assert_cmpfloat (old_scale, !=, 0);

		end = g_get_monotonic_time () + WAIT_USEC;
		while (fabs (get_surface_scale (&f) - scale) < 0.01 &&
		       g_get_monotonic_time () < end)
			run_main_loop (20);
		scale = get_surface_scale (&f);
		g_test_message ("Scale %g", scale);
		assert_thumbnails_size (&f, round (THUMBNAIL_SIZE * scale));
		run_main_loop (200);
		assert_thumbnails_drawn_unscaled (&f);

		ev_test_change_monitor_scale (old_scale);
	}

	gtk_window_destroy (GTK_WINDOW (f.window));
	run_main_loop (200);
}

#ifdef HAVE_LIBGNOME_DESKTOP
/* The cache that the recent view uses at a scale, and the size of its
 * thumbnails */
static GnomeDesktopThumbnailFactory *
get_thumbnail_factory (gdouble  scale,
		       gint    *size)
{
	*size = scale > 2 ? 512 : 256;

	return gnome_desktop_thumbnail_factory_new (scale > 2 ?
						    GNOME_DESKTOP_THUMBNAIL_SIZE_XLARGE :
						    GNOME_DESKTOP_THUMBNAIL_SIZE_LARGE);
}

static time_t
get_mtime (const gchar *uri)
{
	g_autoptr (GFile)     file = g_file_new_for_uri (uri);
	g_autoptr (GFileInfo) info = g_file_query_info (file, G_FILE_ATTRIBUTE_TIME_MODIFIED,
							G_FILE_QUERY_INFO_NONE, NULL, NULL);

	return g_file_info_get_attribute_uint64 (info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
}

/* Saves a red square, unlike the pages */
static void
save_red_thumbnail (GnomeDesktopThumbnailFactory *factory,
		    const gchar                  *uri,
		    gint                          size)
{
	g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, size, size);

	gdk_pixbuf_fill (pixbuf, 0xff0000ff);
#if defined(GNOME_DESKTOP_PLATFORM_VERSION) && GNOME_DESKTOP_PLATFORM_VERSION >= 43
	gnome_desktop_thumbnail_factory_save_thumbnail (factory, pixbuf, uri, get_mtime (uri), NULL, NULL);
#else
	gnome_desktop_thumbnail_factory_save_thumbnail (factory, pixbuf, uri, get_mtime (uri));
#endif
}

/* The longest side of the thumbnail of a file in the cache, or 0 */
static gint
get_cached_size (GnomeDesktopThumbnailFactory *factory,
		 const gchar                  *uri)
{
	g_autofree gchar *path = gnome_desktop_thumbnail_factory_lookup (factory, uri, get_mtime (uri));
	gint              width = 0, height = 0;

	if (path != NULL)
		gdk_pixbuf_get_file_info (path, &width, &height);

	return MAX (width, height);
}

/* Whether the item of a file shows a square, i.e. the red thumbnail */
static gboolean
shows_square (ScaleFixture *f,
	      const gchar  *uri)
{
	for (guint i = 0; i < g_list_model_get_n_items (f->items); i++) {
		g_autoptr (EvThumbnailItem) item = g_list_model_get_item (f->items, i);
		g_autoptr (GdkPaintable)    paintable = NULL;
		g_autofree gchar           *item_uri = NULL;

		g_object_get (item, "uri", &item_uri, "paintable", &paintable, NULL);
		if (g_str_equal (item_uri, uri))
			return GDK_IS_TEXTURE (paintable) &&
				gdk_texture_get_width (GDK_TEXTURE (paintable)) ==
				gdk_texture_get_height (GDK_TEXTURE (paintable));
	}

	g_assert_not_reached ();
}
#endif /* HAVE_LIBGNOME_DESKTOP */

/* A thumbnail in the cache that is smaller than needed is shown only until
 * the page is rendered, and replaced in the cache */
static void
test_recent_view_small_cached_thumbnail (void)
{
#ifdef HAVE_LIBGNOME_DESKTOP
	ScaleFixture                             f;
	g_autoptr (GnomeDesktopThumbnailFactory) factory = NULL;
	g_autofree gchar                        *uri = ev_test_get_uri (recent_files[0]);
	gdouble                                  scale;
	gint                                     cache_size;
	gint64                                   end;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	if (!can_save_thumbnails ()) {
		g_test_skip ("The thumbnails cannot be saved");
		return;
	}

	scale_fixture_init (&f);
	scale = get_surface_scale (&f);
	assert_thumbnails_size (&f, round (THUMBNAIL_SIZE * scale));
	gtk_window_destroy (GTK_WINDOW (f.window));
	run_main_loop (200);

	factory = get_thumbnail_factory (scale, &cache_size);
	save_red_thumbnail (factory, uri, THUMBNAIL_SIZE / 2);

	reset_counters ();
	block_scheduler ();
	scale_fixture_init (&f);
	end = g_get_monotonic_time () + WAIT_USEC;
	while (!shows_square (&f, uri) && g_get_monotonic_time () < end)
		run_main_loop (20);
	g_assert_true (shows_square (&f, uri));

	release_scheduler ();
	end = g_get_monotonic_time () + WAIT_USEC;
	while ((shows_square (&f, uri) || get_cached_size (factory, uri) != cache_size) &&
	       g_get_monotonic_time () < end)
		run_main_loop (20);
	g_assert_false (shows_square (&f, uri));
	g_assert_cmpint (get_cached_size (factory, uri), ==, cache_size);
	assert_thumbnails_size (&f, round (THUMBNAIL_SIZE * scale));

	gtk_window_destroy (GTK_WINDOW (f.window));
	run_main_loop (200);
#else
	g_test_skip ("Built without libgnome-desktop");
#endif
}

/* The thumbnails are saved with the size of the cache, not of the view, and
 * the ones that are large enough are not rendered again */
static void
test_recent_view_cached_thumbnail (void)
{
#ifdef HAVE_LIBGNOME_DESKTOP
	ScaleFixture                             f;
	g_autoptr (GnomeDesktopThumbnailFactory) factory = NULL;
	g_autofree gchar                        *red_uri = ev_test_get_uri (recent_files[0]);
	gint                                     cache_size;
	gdouble                                  scale;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	if (!can_save_thumbnails ()) {
		g_test_skip ("The thumbnails cannot be saved");
		return;
	}

	scale_fixture_init (&f);
	scale = get_surface_scale (&f);
	assert_thumbnails_size (&f, round (THUMBNAIL_SIZE * scale));
	factory = get_thumbnail_factory (scale, &cache_size);

	for (guint i = 0; i < G_N_ELEMENTS (recent_files); i++) {
		g_autofree gchar *uri = ev_test_get_uri (recent_files[i]);
		gint64            end = g_get_monotonic_time () + WAIT_USEC;

		while (get_cached_size (factory, uri) != cache_size &&
		       g_get_monotonic_time () < end)
			run_main_loop (20);
		g_assert_cmpint (get_cached_size (factory, uri), ==, cache_size);
	}
	gtk_window_destroy (GTK_WINDOW (f.window));
	run_main_loop (200);

	save_red_thumbnail (factory, red_uri, cache_size);
	scale_fixture_init (&f);
	assert_thumbnails_size (&f, round (THUMBNAIL_SIZE * scale));
	run_main_loop (500);
	g_assert_true (shows_square (&f, red_uri));

	gtk_window_destroy (GTK_WINDOW (f.window));
	run_main_loop (200);
#else
	g_test_skip ("Built without libgnome-desktop");
#endif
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

	/* The recent view warns about each thumbnail that it cannot save */
	if (!can_save_thumbnails ())
		g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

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
	g_test_add_func ("/shell/recent-view/scale",
			 test_recent_view_scale);
	g_test_add_func ("/shell/recent-view/small-cached-thumbnail",
			 test_recent_view_small_cached_thumbnail);
	g_test_add_func ("/shell/recent-view/cached-thumbnail",
			 test_recent_view_cached_thumbnail);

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
