/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8; c-indent-level: 8 -*- */
/* this file is part of evince, a gnome document viewer
 *
 *  Copyright (C) 2004 Red Hat, Inc.
 *  Copyright (C) 2004, 2005 Anders Carlsson <andersca@gnome.org>
 *
 *  Authors:
 *    Jonathan Blandford <jrb@alum.mit.edu>
 *    Anders Carlsson <andersca@gnome.org>
 *
 * Evince is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Evince is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <math.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gi18n.h>
#include <gtk/gtk.h>

#include "ev-document-misc.h"
#include "ev-job-scheduler.h"
#include "ev-sidebar.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails-private.h"
#include "ev-sidebar-thumbnails.h"
#include "ev-thumbnail-image.h"
#include "ev-utils.h"
#include "ev-window.h"

/* Space for the page labels, when the thumbnails are narrow */
#define MIN_CELL_WIDTH 100

/* For the thumbnails that are kept: about 600 pages, or 150 at scale 2 */
#define THUMBNAILS_MEMORY_LIMIT (64 * 1024 * 1024)

/* The same as GTK, in milliseconds */
#define SCROLL_DURATION 200

typedef struct _EvThumbsSize
{
	gint width;
	gint height;
} EvThumbsSize;

typedef struct _EvThumbsSizeCache {
	gboolean uniform;
	gint uniform_width;
	gint uniform_height;
	EvThumbsSize *sizes;
} EvThumbsSizeCache;

struct _EvSidebarThumbnailsPrivate {
	GtkWidget *swindow;
	GtkWidget *grid_view;
	GtkSingleSelection *selection;
	GListStore *thumbnails;
	GHashTable *loading_icons;
	EvDocument *document;
	EvDocumentModel *model;
	EvThumbsSizeCache *size_cache;
	gint width;
	gint cell_width;
	gdouble scale;

	gint n_pages;

	int rotation;
	gboolean inverted_colors;
	gboolean blank_first_dual_mode; /* flag for when we're using a blank first thumbnail
					 * for dual mode with !odd_left preference. Issue #30 */
	/* Rows near the visible ones: with a thumbnail, or a job to get it */
	gint start_row, end_row;

	/* Of all the thumbnails, in bytes */
	gsize memory;
	gsize memory_limit;

	AdwAnimation *scroll_animation;
	gint          scroll_row;
	gdouble       scroll_offset;
};

enum {
	PROP_0,
	PROP_WIDGET,
	PROP_DOCUMENT_MODEL,
};

static void         clear_thumbnails                       (EvSidebarThumbnails     *sidebar_thumbnails);
static gboolean     ev_sidebar_thumbnails_support_document (EvSidebarPage           *sidebar_page,
							    EvDocument              *document);
static void         ev_sidebar_thumbnails_set_model	   (EvSidebarPage   *sidebar_page,
							    EvDocumentModel *model);
static void         ev_sidebar_thumbnails_page_iface_init  (EvSidebarPageInterface  *iface);
static void         thumbnail_job_completed_callback       (EvJobThumbnailCairo     *job,
							    EvSidebarThumbnails     *sidebar_thumbnails);
static void         check_toggle_blank_first_dual_mode     (EvSidebarThumbnails     *sidebar_thumbnails);
static void         check_toggle_blank_first_dual_mode_real (EvSidebarThumbnails    *sidebar_thumbnails,
							     gboolean                resize_sidebar);

G_DEFINE_TYPE_EXTENDED (EvSidebarThumbnails,
                        ev_sidebar_thumbnails,
                        GTK_TYPE_BOX,
                        0,
                        G_ADD_PRIVATE (EvSidebarThumbnails)
                        G_IMPLEMENT_INTERFACE (EV_TYPE_SIDEBAR_PAGE,
					       ev_sidebar_thumbnails_page_iface_init))

/* The items of the grid */
enum {
	THUMBNAIL_PROP_0,
	THUMBNAIL_PROP_PAINTABLE,
	N_THUMBNAIL_PROPS
};

static GParamSpec *thumbnail_props[N_THUMBNAIL_PROPS];

G_DEFINE_TYPE (EvSidebarThumbnail, ev_sidebar_thumbnail, G_TYPE_OBJECT)

static void
ev_sidebar_thumbnail_get_property (GObject    *object,
				   guint       prop_id,
				   GValue     *value,
				   GParamSpec *pspec)
{
	EvSidebarThumbnail *thumbnail = EV_SIDEBAR_THUMBNAIL (object);

	switch (prop_id) {
	case THUMBNAIL_PROP_PAINTABLE:
		g_value_set_object (value, thumbnail->texture != NULL ?
				    thumbnail->texture : thumbnail->loading_icon);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_sidebar_thumbnail_finalize (GObject *object)
{
	EvSidebarThumbnail *thumbnail = EV_SIDEBAR_THUMBNAIL (object);

	g_clear_object (&thumbnail->loading_icon);
	g_clear_object (&thumbnail->texture);
	g_clear_object (&thumbnail->job);
	g_free (thumbnail->label);

	G_OBJECT_CLASS (ev_sidebar_thumbnail_parent_class)->finalize (object);
}

static void
ev_sidebar_thumbnail_class_init (EvSidebarThumbnailClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);

	object_class->get_property = ev_sidebar_thumbnail_get_property;
	object_class->finalize = ev_sidebar_thumbnail_finalize;

	thumbnail_props[THUMBNAIL_PROP_PAINTABLE] =
		g_param_spec_object ("paintable", NULL, NULL,
				     GDK_TYPE_PAINTABLE,
				     G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
	g_object_class_install_properties (object_class, N_THUMBNAIL_PROPS, thumbnail_props);
}

static void
ev_sidebar_thumbnail_init (EvSidebarThumbnail *thumbnail)
{
	/* The blank cell has no page */
	thumbnail->page = -1;
}

static void
ev_sidebar_thumbnail_set_texture (EvSidebarThumbnail *thumbnail,
				  GdkTexture         *texture)
{
	if (g_set_object (&thumbnail->texture, texture))
		g_object_notify_by_pspec (G_OBJECT (thumbnail),
					  thumbnail_props[THUMBNAIL_PROP_PAINTABLE]);
}

/* Thumbnails dimensions cache */
#define EV_THUMBNAILS_SIZE_CACHE_KEY "ev-thumbnails-size-cache"

static void
get_thumbnail_size_for_page (EvDocument *document,
			     guint       page,
			     gint       *width,
			     gint       *height)
{
	gdouble w, h;

	ev_document_get_page_size (document, page, &w, &h);
	ev_sidebar_thumbnails_get_target_size (w, h, 0, width, height);
}

static EvThumbsSizeCache *
ev_thumbnails_size_cache_new (EvDocument *document)
{
	EvThumbsSizeCache *cache;
	gint               i, n_pages;
	EvThumbsSize      *thumb_size;

	cache = g_new0 (EvThumbsSizeCache, 1);

	if (ev_document_is_page_size_uniform (document)) {
		cache->uniform = TRUE;
		get_thumbnail_size_for_page (document, 0,
					     &cache->uniform_width,
					     &cache->uniform_height);
		return cache;
	}

	n_pages = ev_document_get_n_pages (document);

	/* Check for potential integer overflow in allocation - Issue #2094 */
	if ((gsize)n_pages > G_MAXSIZE / sizeof(EvThumbsSize))
		g_error ("Exiting program due to abnormal page count detected: %d", n_pages);

	cache->sizes = g_new0 (EvThumbsSize, n_pages);

	for (i = 0; i < n_pages; i++) {
		thumb_size = &(cache->sizes[i]);
		get_thumbnail_size_for_page (document, i,
					     &thumb_size->width,
					     &thumb_size->height);
	}

	return cache;
}

static void
ev_thumbnails_size_cache_get_size (EvThumbsSizeCache *cache,
				   gint               page,
				   gint               rotation,
				   gint              *width,
				   gint              *height)
{
	gint w, h;

	if (cache->uniform) {
		w = cache->uniform_width;
		h = cache->uniform_height;
	} else {
		EvThumbsSize *thumb_size;

		thumb_size = &(cache->sizes[page]);

		w = thumb_size->width;
		h = thumb_size->height;
	}

	if (rotation == 0 || rotation == 180) {
		if (width) *width = w;
		if (height) *height = h;
	} else {
		if (width) *width = h;
		if (height) *height = w;
	}
}

static void
ev_thumbnails_size_cache_free (EvThumbsSizeCache *cache)
{
	g_clear_pointer (&cache->sizes, g_free);
	g_free (cache);
}

static EvThumbsSizeCache *
ev_thumbnails_size_cache_get (EvDocument *document)
{
	EvThumbsSizeCache *cache;

	cache = g_object_get_data (G_OBJECT (document), EV_THUMBNAILS_SIZE_CACHE_KEY);
	if (!cache) {
		cache = ev_thumbnails_size_cache_new (document);
		g_object_set_data_full (G_OBJECT (document),
					EV_THUMBNAILS_SIZE_CACHE_KEY,
					cache,
					(GDestroyNotify)ev_thumbnails_size_cache_free);
	}

	return cache;
}

/* The sidebar keeps the thumbnail alive */
static EvSidebarThumbnail *
get_thumbnail (EvSidebarThumbnails *sidebar_thumbnails,
	       gint                 row)
{
	g_autoptr (EvSidebarThumbnail) thumbnail =
		g_list_model_get_item (G_LIST_MODEL (sidebar_thumbnails->priv->thumbnails), row);

	return thumbnail;
}

static gint
get_n_rows (EvSidebarThumbnails *sidebar_thumbnails)
{
	return g_list_model_get_n_items (G_LIST_MODEL (sidebar_thumbnails->priv->thumbnails));
}

/* The row of a child of the grid, or -1 if it has no cell */
static gint
get_cell_row (GtkWidget *child)
{
	GtkWidget *cell = gtk_widget_get_first_child (child);

	if (cell == NULL)
		return -1;

	return gtk_list_item_get_position (g_object_get_data (G_OBJECT (cell), "list-item"));
}

/* GtkGridView does not tell what it shows, so look for the cells that are
 * inside of it. The ones that it hides keep their old position */
static gboolean
get_visible_range (EvSidebarThumbnails *sidebar_thumbnails,
		   gint                *start_row,
		   gint                *end_row)
{
	GtkWidget *grid_view = sidebar_thumbnails->priv->grid_view;
	gint       height = gtk_widget_get_height (grid_view);
	GtkWidget *child;

	*start_row = G_MAXINT;
	*end_row = -1;

	for (child = gtk_widget_get_first_child (grid_view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		graphene_rect_t bounds;
		gint            row = get_cell_row (child);

		if (row < 0 ||
		    !gtk_widget_get_child_visible (child) ||
		    !gtk_widget_compute_bounds (child, grid_view, &bounds) ||
		    bounds.size.height <= 0 ||
		    bounds.origin.y >= height ||
		    bounds.origin.y + bounds.size.height <= 0)
			continue;

		*start_row = MIN (*start_row, row);
		*end_row = MAX (*end_row, row);
	}

	return *end_row >= 0;
}

static void
ev_sidebar_thumbnails_dispose (GObject *object)
{
	EvSidebarThumbnails *sidebar_thumbnails = EV_SIDEBAR_THUMBNAILS (object);

	if (sidebar_thumbnails->priv->model != NULL) {
		g_signal_handlers_disconnect_by_data (sidebar_thumbnails->priv->model,
						      sidebar_thumbnails);
		g_clear_object (&sidebar_thumbnails->priv->model);
		clear_thumbnails (sidebar_thumbnails);
	}

	if (sidebar_thumbnails->priv->scroll_animation != NULL) {
		g_signal_handlers_disconnect_by_data (sidebar_thumbnails->priv->scroll_animation,
						      sidebar_thumbnails);
		adw_animation_pause (sidebar_thumbnails->priv->scroll_animation);
		g_clear_object (&sidebar_thumbnails->priv->scroll_animation);
	}

	g_clear_pointer (&sidebar_thumbnails->priv->loading_icons,
			 g_hash_table_destroy);

	G_OBJECT_CLASS (ev_sidebar_thumbnails_parent_class)->dispose (object);
}

static void
ev_sidebar_thumbnails_get_property (GObject    *object,
				    guint       prop_id,
				    GValue     *value,
				    GParamSpec *pspec)
{
	EvSidebarThumbnails *sidebar = EV_SIDEBAR_THUMBNAILS (object);

	switch (prop_id) {
	case PROP_WIDGET:
		g_value_set_object (value, sidebar->priv->grid_view);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
ev_sidebar_thumbnails_set_property (GObject      *object,
			       guint         prop_id,
			       const GValue *value,
			       GParamSpec   *pspec)
{
	EvSidebarThumbnails *sidebar_thumbnails = EV_SIDEBAR_THUMBNAILS (object);

	switch (prop_id)
	{
	case PROP_DOCUMENT_MODEL:
		ev_sidebar_thumbnails_set_model (EV_SIDEBAR_PAGE (sidebar_thumbnails),
			EV_DOCUMENT_MODEL (g_value_get_object (value)));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

/* How far the row is from being in sight, in pixels. GtkGridView only gives
 * a position to the cells in sight, so add the height of the lines from them
 * to the row. Fails when the row is too far to have a cell */
static gboolean
get_distance_to_row (EvSidebarThumbnails *sidebar_thumbnails,
		     gint                 target_row,
		     gdouble             *distance)
{
	GtkWidget *grid_view = sidebar_thumbnails->priv->grid_view;
	gint       start_row, end_row, first_row = -1, n_columns = 0;
	gint       target_line, start_line, end_line, line = -1, line_height = 0;
	gint       width = 0;
	gdouble    top = 0, bottom = 0, before = 0, after = 0;
	gboolean   found = FALSE;

	if (!get_visible_range (sidebar_thumbnails, &start_row, &end_row))
		return FALSE;

	for (GtkWidget *child = gtk_widget_get_first_child (grid_view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		graphene_rect_t bounds;
		gint            row = get_cell_row (child);

		if (row < start_row || row > end_row ||
		    !gtk_widget_compute_bounds (child, grid_view, &bounds))
			continue;

		if (row == start_row) {
			top = bounds.origin.y;
			width = ceil (bounds.size.width);
		}
		if (bounds.origin.y == top)
			n_columns++;
		bottom = MAX (bottom, bounds.origin.y + bounds.size.height);
	}

	if (n_columns == 0)
		return FALSE;

	target_line = target_row / n_columns;
	start_line = start_row / n_columns;
	end_line = end_row / n_columns;

	for (GtkWidget *child = gtk_widget_get_first_child (grid_view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		gint row = get_cell_row (child);
		gint min_width, height;

		if (row < 0)
			continue;
		if (first_row < 0)
			first_row = row;
		found = found || row == target_row;

		if (row / n_columns != line) {
			line = row / n_columns;
			line_height = 0;
		}
		if (!(line >= target_line && line < start_line) &&
		    !(line > end_line && line <= target_line))
			continue;

		/* The highest cell gives the height of the line. The width is
		 * without the margins, so it can be less than what a cell needs */
		gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1,
				    &min_width, NULL, NULL, NULL);
		gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, MAX (width, min_width),
				    NULL, &height, NULL, NULL);
		if (height > line_height) {
			if (line < start_line)
				before += height - line_height;
			else
				after += height - line_height;
			line_height = height;
		}
	}

	if (!found || first_row > target_line * n_columns)
		return FALSE;

	if (target_line <= start_line)
		*distance = MIN (top - before, 0);
	else if (target_line >= end_line)
		*distance = MAX (bottom + after - gtk_widget_get_height (grid_view), 0);
	else
		*distance = 0;

	return TRUE;
}

static void
scroll_to_row (EvSidebarThumbnails *sidebar_thumbnails,
	       gint                 row)
{
	gtk_grid_view_scroll_to (GTK_GRID_VIEW (sidebar_thumbnails->priv->grid_view), row,
				 GTK_LIST_SCROLL_NONE, NULL);
}

/* It moves by steps, as GtkGridView might change the value of the adjustment
 * when it learns the height of more lines */
static void
scroll_animation_value_cb (gdouble              offset,
			   EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	GtkAdjustment *vadjustment = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (priv->grid_view));

	gtk_adjustment_set_value (vadjustment, gtk_adjustment_get_value (vadjustment) +
				  offset - priv->scroll_offset);
	priv->scroll_offset = offset;
}

static void
scroll_animation_done_cb (EvSidebarThumbnails *sidebar_thumbnails)
{
	scroll_to_row (sidebar_thumbnails, sidebar_thumbnails->priv->scroll_row);
}

/* GtkGridView does not animate the scroll, as GtkIconView did */
static void
animate_to_row (EvSidebarThumbnails *sidebar_thumbnails,
		gint                 row,
		gdouble              distance)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;

	if (priv->scroll_animation == NULL) {
		AdwAnimationTarget *target;

		target = adw_callback_animation_target_new ((AdwAnimationTargetFunc) scroll_animation_value_cb,
							    sidebar_thumbnails, NULL);
		priv->scroll_animation = adw_timed_animation_new (priv->grid_view, 0, 0,
								  SCROLL_DURATION, target);
		g_signal_connect_swapped (priv->scroll_animation, "done",
					  G_CALLBACK (scroll_animation_done_cb),
					  sidebar_thumbnails);
	}

	priv->scroll_row = row;
	priv->scroll_offset = 0;
	adw_timed_animation_set_value_to (ADW_TIMED_ANIMATION (priv->scroll_animation), distance);
	adw_animation_play (priv->scroll_animation);
}

static void
ev_sidebar_thumbnails_set_current_page (EvSidebarThumbnails *sidebar,
					gint                 page,
					gboolean             animate)
{
	EvSidebarThumbnailsPrivate *priv = sidebar->priv;
	gint                        row = priv->blank_first_dual_mode ? page + 1 : page;
	gdouble                     distance;

	if (row < 0 || row >= get_n_rows (sidebar))
		return;

	if (priv->scroll_animation != NULL)
		adw_animation_pause (priv->scroll_animation);

	gtk_single_selection_set_selected (priv->selection, row);
	if (animate && gtk_widget_get_mapped (priv->grid_view) &&
	    get_distance_to_row (sidebar, row, &distance) && distance != 0)
		animate_to_row (sidebar, row, distance);
	else
		scroll_to_row (sidebar, row);
}

static void
ev_sidebar_check_reset_current_page (EvSidebarThumbnails *sidebar)
{
	gint page, row, start_row, end_row;

	if (!sidebar->priv->model)
		return;

	page = ev_document_model_get_page (sidebar->priv->model);
	row = sidebar->priv->blank_first_dual_mode ? page + 1 : page;
	if (!get_visible_range (sidebar, &start_row, &end_row) ||
	    row < start_row || row > end_row)
		ev_sidebar_thumbnails_set_current_page (sidebar, page, FALSE);
}

GtkWidget *
ev_sidebar_thumbnails_new (void)
{
	return GTK_WIDGET (g_object_new (EV_TYPE_SIDEBAR_THUMBNAILS, NULL));
}

void
ev_sidebar_thumbnails_set_memory_limit (EvSidebarThumbnails *sidebar_thumbnails,
					gsize                limit)
{
	sidebar_thumbnails->priv->memory_limit = limit;
}

/* Adds the frame to a page, in device pixels */
static GdkTexture *
get_framed_texture (EvSidebarThumbnails *sidebar_thumbnails,
		    cairo_surface_t     *page)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	cairo_surface_t            *surface;
	GdkPixbuf                  *pixbuf;
	GdkTexture                 *texture;

	cairo_surface_set_device_scale (page, priv->scale, priv->scale);
	surface = ev_document_misc_render_thumbnail_surface_with_frame (GTK_WIDGET (sidebar_thumbnails),
									page, -1, -1);
	if (priv->inverted_colors)
		ev_document_misc_invert_surface (surface);

	pixbuf = ev_sidebar_thumbnails_pixbuf_new_for_surface (surface);
	texture = gdk_texture_new_for_pixbuf (pixbuf);
	g_object_unref (pixbuf);
	cairo_surface_destroy (surface);

	return texture;
}

/* The size of the thumbnail of a page, in device pixels */
static void
get_size_for_page (EvSidebarThumbnails *sidebar_thumbnails,
		   gint                 page,
		   gint                *width,
		   gint                *height)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;

	ev_thumbnails_size_cache_get_size (priv->size_cache, page, priv->rotation,
					   width, height);
	*width = MAX (round (*width * priv->scale), 1);
	*height = MAX (round (*height * priv->scale), 1);
}

static GdkTexture *
ev_sidebar_thumbnails_get_loading_icon (EvSidebarThumbnails *sidebar_thumbnails,
					gint                 page)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	GdkTexture *icon;
	gchar      *key;
	gint        width, height;

	get_size_for_page (sidebar_thumbnails, page, &width, &height);
	key = g_strdup_printf ("%dx%d", width, height);
	icon = g_hash_table_lookup (priv->loading_icons, key);
	if (!icon) {
		cairo_surface_t *surface;
		cairo_t         *cr;

		/* A blank page, with the same frame as the thumbnails */
		surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
		cr = cairo_create (surface);
		cairo_set_source_rgb (cr, 1., 1., 1.);
		cairo_paint (cr);
		cairo_destroy (cr);

		icon = get_framed_texture (sidebar_thumbnails, surface);
		cairo_surface_destroy (surface);
		g_hash_table_insert (priv->loading_icons, key, icon);
	} else {
		g_free (key);
	}

	return icon;
}

static gsize
get_texture_memory (GdkTexture *texture)
{
	if (texture == NULL)
		return 0;

	return (gsize) gdk_texture_get_width (texture) * gdk_texture_get_height (texture) * 4;
}

static void
set_thumbnail_texture (EvSidebarThumbnails *sidebar_thumbnails,
		       EvSidebarThumbnail  *thumbnail,
		       GdkTexture          *texture)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;

	priv->memory -= get_texture_memory (thumbnail->texture);
	priv->memory += get_texture_memory (texture);
	ev_sidebar_thumbnail_set_texture (thumbnail, texture);
}

/* Drops the thumbnails that are farthest from the visible ones, until the
 * rest fit in the limit */
static void
drop_far_thumbnails (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	gint                        first = 0;
	gint                        last = get_n_rows (sidebar_thumbnails) - 1;

	while (priv->memory > priv->memory_limit &&
	       (first < priv->start_row || last > priv->end_row)) {
		gint row = priv->start_row - first > last - priv->end_row ? first++ : last--;

		set_thumbnail_texture (sidebar_thumbnails,
				       get_thumbnail (sidebar_thumbnails, row), NULL);
	}
}

static void
cancel_jobs (EvSidebarThumbnails *sidebar_thumbnails,
	     gint                 start_row,
	     gint                 end_row)
{
	for (gint row = start_row; row <= end_row; row++) {
		EvSidebarThumbnail *thumbnail = get_thumbnail (sidebar_thumbnails, row);

		if (thumbnail->job != NULL) {
			g_signal_handlers_disconnect_by_func (thumbnail->job,
							      thumbnail_job_completed_callback,
							      sidebar_thumbnails);
			ev_job_cancel (thumbnail->job);
			g_clear_object (&thumbnail->job);
		}
	}
}

/* Drops all the thumbnails, and the jobs to get them */
static void
clear_thumbnails (EvSidebarThumbnails *sidebar_thumbnails)
{
	gint n_rows = get_n_rows (sidebar_thumbnails);

	cancel_jobs (sidebar_thumbnails, 0, n_rows - 1);
	for (gint row = 0; row < n_rows; row++)
		set_thumbnail_texture (sidebar_thumbnails,
				       get_thumbnail (sidebar_thumbnails, row), NULL);
}

static void
add_range (EvSidebarThumbnails *sidebar_thumbnails,
	   gint                 start_row,
	   gint                 end_row)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;

	for (gint row = start_row; row <= end_row; row++) {
		EvSidebarThumbnail *thumbnail = get_thumbnail (sidebar_thumbnails, row);
		gint                width, height;

		if (thumbnail->page < 0 || thumbnail->job != NULL || thumbnail->texture != NULL)
			continue;

		get_size_for_page (sidebar_thumbnails, thumbnail->page, &width, &height);
		thumbnail->job = ev_job_thumbnail_cairo_new_with_target_size (priv->document,
									      thumbnail->page,
									      priv->rotation,
									      width, height);
		g_object_set_data (G_OBJECT (thumbnail->job), "thumbnail", thumbnail);
		g_signal_connect (thumbnail->job, "finished",
				  G_CALLBACK (thumbnail_job_completed_callback),
				  sidebar_thumbnails);
		ev_job_scheduler_push_job (thumbnail->job, EV_JOB_PRIORITY_HIGH);
	}
}

static void
update_visible_range (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	gint start_row, end_row, n_visible;

	if (!get_visible_range (sidebar_thumbnails, &start_row, &end_row))
		return;

	/* Preload before and after current visible scrolling range, the same amount of
	 * thumbs in it, to help prevent thumbnail creation happening in the user's sight.
	 * https://bugzilla.gnome.org/show_bug.cgi?id=342110#c15 */
	n_visible = end_row - start_row + 1;
	start_row = MAX (0, start_row - n_visible);
	end_row = MIN (get_n_rows (sidebar_thumbnails) - 1, end_row + n_visible);

	if (start_row == priv->start_row && end_row == priv->end_row)
		return;

	if (priv->start_row >= 0) {
		cancel_jobs (sidebar_thumbnails, priv->start_row,
			     MIN (start_row - 1, priv->end_row));
		cancel_jobs (sidebar_thumbnails, MAX (end_row + 1, priv->start_row),
			     priv->end_row);
	}

	add_range (sidebar_thumbnails, start_row, end_row);

	priv->start_row = start_row;
	priv->end_row = end_row;
}

static void
insert_blank_first (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	g_autoptr (EvSidebarThumbnail) blank = g_object_new (EV_TYPE_SIDEBAR_THUMBNAIL, NULL);

	g_list_store_insert (priv->thumbnails, 0, blank);
	if (priv->start_row >= 0) {
		priv->start_row++;
		priv->end_row++;
	}
}

static void
remove_blank_first (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;

	g_list_store_remove (priv->thumbnails, 0);
	if (priv->start_row >= 0) {
		priv->start_row = MAX (priv->start_row - 1, 0);
		priv->end_row--;
	}
}

/* Starts again with the thumbnails of the document */
static void
ev_sidebar_thumbnails_reload (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	GPtrArray *thumbnails;
	gint       max_width = 0;

	if (priv->document == NULL)
		return;

	clear_thumbnails (sidebar_thumbnails);
	g_hash_table_remove_all (priv->loading_icons);
	priv->start_row = -1;
	priv->end_row = -1;

	thumbnails = g_ptr_array_new_full (priv->n_pages + 1, g_object_unref);
	if (priv->blank_first_dual_mode)
		g_ptr_array_add (thumbnails, g_object_new (EV_TYPE_SIDEBAR_THUMBNAIL, NULL));

	for (gint i = 0; i < priv->n_pages; i++) {
		EvSidebarThumbnail *thumbnail = g_object_new (EV_TYPE_SIDEBAR_THUMBNAIL, NULL);
		GdkTexture         *loading_icon = ev_sidebar_thumbnails_get_loading_icon (sidebar_thumbnails, i);

		thumbnail->page = i;
		thumbnail->label = ev_document_get_page_label (priv->document, i);
		thumbnail->loading_icon = g_object_ref (loading_icon);
		max_width = MAX (max_width, gdk_texture_get_width (loading_icon));
		g_ptr_array_add (thumbnails, thumbnail);
	}

	/* The same for all the cells, or the number of columns would depend
	 * on the ones in sight */
	priv->cell_width = MAX (ceil (max_width / priv->scale), MIN_CELL_WIDTH);

	g_list_store_splice (priv->thumbnails, 0, get_n_rows (sidebar_thumbnails),
			     thumbnails->pdata, thumbnails->len);
	g_ptr_array_unref (thumbnails);

	ev_sidebar_thumbnails_set_current_page (sidebar_thumbnails,
						ev_document_model_get_page (priv->model),
						FALSE);
}

static void
ev_sidebar_thumbnails_selection_changed (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	EvSidebarThumbnail         *thumbnail = gtk_single_selection_get_selected_item (priv->selection);

	if (thumbnail == NULL)
		return;

	if (thumbnail->page < 0) {
		gtk_single_selection_set_selected (priv->selection, GTK_INVALID_LIST_POSITION);
		return;
	}

	ev_document_model_set_page (priv->model, thumbnail->page);
}

static void
setup_cell (EvSidebarThumbnails *sidebar_thumbnails,
	    GtkListItem         *list_item)
{
	GtkWidget *cell = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *image = g_object_new (EV_TYPE_THUMBNAIL_IMAGE,
					 "halign", GTK_ALIGN_CENTER,
					 "valign", GTK_ALIGN_END,
					 "vexpand", TRUE,
					 NULL);
	GtkWidget *label = g_object_new (GTK_TYPE_LABEL,
					 "justify", GTK_JUSTIFY_CENTER,
					 "max-width-chars", 1,
					 "wrap", TRUE,
					 "wrap-mode", PANGO_WRAP_CHAR,
					 NULL);

	gtk_box_append (GTK_BOX (cell), image);
	gtk_box_append (GTK_BOX (cell), label);
	g_object_set_data (G_OBJECT (cell), "list-item", list_item);
	gtk_list_item_set_child (list_item, cell);
}

static void
bind_cell (EvSidebarThumbnails *sidebar_thumbnails,
	   GtkListItem         *list_item)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	EvSidebarThumbnail *thumbnail = gtk_list_item_get_item (list_item);
	GtkWidget *cell = gtk_list_item_get_child (list_item);
	GtkWidget *image = gtk_widget_get_first_child (cell);
	GtkWidget *label = gtk_widget_get_last_child (cell);
	gboolean   has_page = thumbnail->page >= 0;

	gtk_widget_set_size_request (cell, priv->cell_width, -1);
	if (has_page) {
		g_autofree gchar *markup = g_markup_printf_escaped ("<i>%s</i>", thumbnail->label);

		gtk_widget_set_size_request (image,
					     ceil (gdk_texture_get_width (thumbnail->loading_icon) / priv->scale),
					     ceil (gdk_texture_get_height (thumbnail->loading_icon) / priv->scale));
		gtk_label_set_markup (GTK_LABEL (label), markup);
	} else {
		gtk_widget_set_size_request (image, -1, -1);
		gtk_label_set_text (GTK_LABEL (label), NULL);
	}

	gtk_list_item_set_selectable (list_item, has_page);
	gtk_list_item_set_focusable (list_item, has_page);
	gtk_list_item_set_accessible_label (list_item, has_page ? thumbnail->label : "");

	g_object_set_data (G_OBJECT (cell), "binding",
			   g_object_bind_property (thumbnail, "paintable",
						   image, "paintable",
						   G_BINDING_SYNC_CREATE));
}

static void
unbind_cell (EvSidebarThumbnails *sidebar_thumbnails,
	     GtkListItem         *list_item)
{
	GtkWidget *cell = gtk_list_item_get_child (list_item);

	g_binding_unbind (g_object_steal_data (G_OBJECT (cell), "binding"));
}

/* The grid is laid out: find what it shows */
static void
ev_sidebar_thumbnails_after_paint_cb (EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	gint                        width = gtk_widget_get_width (priv->swindow);

	if (width != priv->width) {
		priv->width = width;

		/* Might have a new number of columns, reset current page */
		check_toggle_blank_first_dual_mode_real (sidebar_thumbnails, FALSE);
	}

	update_visible_range (sidebar_thumbnails);
}

static void
ev_sidebar_thumbnails_map (GtkWidget *widget)
{
	GTK_WIDGET_CLASS (ev_sidebar_thumbnails_parent_class)->map (widget);

	g_signal_connect_object (gtk_widget_get_frame_clock (widget), "after-paint",
				 G_CALLBACK (ev_sidebar_thumbnails_after_paint_cb),
				 widget, G_CONNECT_SWAPPED);
}

static void
ev_sidebar_thumbnails_unmap (GtkWidget *widget)
{
	g_signal_handlers_disconnect_by_func (gtk_widget_get_frame_clock (widget),
					      ev_sidebar_thumbnails_after_paint_cb,
					      widget);

	GTK_WIDGET_CLASS (ev_sidebar_thumbnails_parent_class)->unmap (widget);
}

static void
ev_sidebar_thumbnails_update_scale (EvSidebarThumbnails *sidebar_thumbnails)
{
	gdouble scale = ev_widget_get_surface_scale (GTK_WIDGET (sidebar_thumbnails));

	if (scale == sidebar_thumbnails->priv->scale)
		return;

	sidebar_thumbnails->priv->scale = scale;
	ev_sidebar_thumbnails_reload (sidebar_thumbnails);
}

static void
ev_sidebar_thumbnails_realize (GtkWidget *widget)
{
	GTK_WIDGET_CLASS (ev_sidebar_thumbnails_parent_class)->realize (widget);

	/* The scale of the window was not known until now */
	ev_sidebar_thumbnails_update_scale (EV_SIDEBAR_THUMBNAILS (widget));

	g_signal_connect_object (gtk_native_get_surface (gtk_widget_get_native (widget)),
				 "notify::scale",
				 G_CALLBACK (ev_sidebar_thumbnails_update_scale),
				 widget, G_CONNECT_SWAPPED);
}

static void
ev_sidebar_thumbnails_unrealize (GtkWidget *widget)
{
	g_signal_handlers_disconnect_by_func (gtk_native_get_surface (gtk_widget_get_native (widget)),
					      ev_sidebar_thumbnails_update_scale,
					      widget);

	GTK_WIDGET_CLASS (ev_sidebar_thumbnails_parent_class)->unrealize (widget);
}

static void
ev_sidebar_thumbnails_init (EvSidebarThumbnails *ev_sidebar_thumbnails)
{
	EvSidebarThumbnailsPrivate *priv;

	priv = ev_sidebar_thumbnails->priv = ev_sidebar_thumbnails_get_instance_private (ev_sidebar_thumbnails);
	priv->scale = 1;
	priv->start_row = -1;
	priv->end_row = -1;
	priv->memory_limit = THUMBNAILS_MEMORY_LIMIT;
	priv->loading_icons = g_hash_table_new_full (g_str_hash, g_str_equal,
						     g_free, g_object_unref);

	gtk_widget_init_template (GTK_WIDGET (ev_sidebar_thumbnails));
}

static void
page_changed_cb (EvSidebarThumbnails *sidebar,
		 gint                 old_page,
		 gint                 new_page)
{
	ev_sidebar_thumbnails_set_current_page (sidebar, new_page, TRUE);
}

static void
ev_sidebar_thumbnails_rotation_changed_cb (EvDocumentModel     *model,
					   GParamSpec          *pspec,
					   EvSidebarThumbnails *sidebar_thumbnails)
{
	gint rotation = ev_document_model_get_rotation (model);

	sidebar_thumbnails->priv->rotation = rotation;
	ev_sidebar_thumbnails_reload (sidebar_thumbnails);
}

static void
ev_sidebar_thumbnails_inverted_colors_changed_cb (EvDocumentModel     *model,
						  GParamSpec          *pspec,
						  EvSidebarThumbnails *sidebar_thumbnails)
{
	gboolean inverted_colors = ev_document_model_get_inverted_colors (model);

	sidebar_thumbnails->priv->inverted_colors = inverted_colors;
	ev_sidebar_thumbnails_reload (sidebar_thumbnails);
}

static void
thumbnail_job_completed_callback (EvJobThumbnailCairo *job,
				  EvSidebarThumbnails *sidebar_thumbnails)
{
	EvSidebarThumbnail *thumbnail = g_object_get_data (G_OBJECT (job), "thumbnail");
	GdkTexture         *texture;

	/* It keeps the job, not to try again while the page is near */
	if (ev_job_is_failed (EV_JOB (job)))
		return;

	texture = get_framed_texture (sidebar_thumbnails, job->thumbnail_surface);
	set_thumbnail_texture (sidebar_thumbnails, thumbnail, texture);
	g_object_unref (texture);
	g_clear_object (&thumbnail->job);
	drop_far_thumbnails (sidebar_thumbnails);
}

static void
ev_sidebar_thumbnails_document_changed_cb (EvDocumentModel     *model,
					   GParamSpec          *pspec,
					   EvSidebarThumbnails *sidebar_thumbnails)
{
	EvDocument *document = ev_document_model_get_document (model);
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;
	gboolean is_first_document = priv->document == NULL;

	if (ev_document_get_n_pages (document) <= 0 ||
	    !ev_document_check_dimensions (document)) {
		return;
	}

	priv->size_cache = ev_thumbnails_size_cache_get (document);
	priv->document = document;
	priv->n_pages = ev_document_get_n_pages (document);
	priv->rotation = ev_document_model_get_rotation (model);
	priv->inverted_colors = ev_document_model_get_inverted_colors (model);
	ev_sidebar_thumbnails_reload (sidebar_thumbnails);

	/* Only the first document makes the sidebar match the page layout */
	check_toggle_blank_first_dual_mode_real (sidebar_thumbnails, is_first_document);
}

static void
ev_sidebar_thumbnails_set_model (EvSidebarPage   *sidebar_page,
				 EvDocumentModel *model)
{
	EvSidebarThumbnails *sidebar_thumbnails = EV_SIDEBAR_THUMBNAILS (sidebar_page);
	EvSidebarThumbnailsPrivate *priv = sidebar_thumbnails->priv;

	if (priv->model == model)
		return;

	g_set_object (&priv->model, model);
	g_signal_connect (model, "notify::document",
			  G_CALLBACK (ev_sidebar_thumbnails_document_changed_cb),
			  sidebar_page);
	g_signal_connect_swapped (model, "page-changed",
				  G_CALLBACK (page_changed_cb),
				  sidebar_page);
	g_signal_connect (model, "notify::rotation",
			  G_CALLBACK (ev_sidebar_thumbnails_rotation_changed_cb),
			  sidebar_page);
	g_signal_connect (model, "notify::inverted-colors",
			  G_CALLBACK (ev_sidebar_thumbnails_inverted_colors_changed_cb),
			  sidebar_page);
	g_signal_connect_swapped (model, "notify::page-layout",
				  G_CALLBACK (check_toggle_blank_first_dual_mode),
				  sidebar_page);
	g_signal_connect_swapped (model, "notify::dual-odd-left",
				  G_CALLBACK (check_toggle_blank_first_dual_mode),
				  sidebar_page);
}

static gboolean
ev_sidebar_thumbnails_support_document (EvSidebarPage   *sidebar_page,
				        EvDocument *document)
{
	return TRUE;
}

static void
ev_sidebar_thumbnails_page_iface_init (EvSidebarPageInterface *iface)
{
	iface->support_document = ev_sidebar_thumbnails_support_document;
	iface->set_model = ev_sidebar_thumbnails_set_model;
}

static EvWindow *
ev_sidebar_thumbnails_get_ev_window (EvSidebarThumbnails *sidebar)
{
	GtkRoot *toplevel;

	toplevel = gtk_widget_get_root (GTK_WIDGET (sidebar));

	if (toplevel && EV_IS_WINDOW (toplevel))
		return EV_WINDOW (toplevel);

	return NULL;
}

static EvSidebar *
ev_sidebar_thumbnails_get_ev_sidebar (EvSidebarThumbnails *sidebar)
{
	return EV_SIDEBAR (gtk_widget_get_ancestor (GTK_WIDGET (sidebar),
						    EV_TYPE_SIDEBAR));
}

static void
ev_sidebar_thumbnails_get_column_widths (EvSidebarThumbnails *sidebar,
					 gint *one_column_width,
					 gint *two_columns_width,
					 gint *three_columns_width)
{
	EvSidebarThumbnailsPrivate *priv = sidebar->priv;
	GtkWidget *child = gtk_widget_get_first_child (priv->grid_view);
	gint       column_width, width;

	/* The grid cannot be narrower than one column */
	gtk_widget_measure (priv->grid_view, GTK_ORIENTATION_HORIZONTAL, -1,
			    &width, NULL, NULL, NULL);
	gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1,
			    &column_width, NULL, NULL, NULL);

	/* The grid does not fill its cells until it is in a window */
	if (gtk_widget_get_first_child (child) == NULL) {
		width += priv->cell_width;
		column_width += priv->cell_width;
	}

	if (one_column_width)
		*one_column_width = width;
	if (two_columns_width)
		*two_columns_width = width + column_width;
	if (three_columns_width)
		*three_columns_width = width + 2 * column_width;
}

static void
ev_sidebar_thumbnails_get_sidebar_width (EvSidebarThumbnails *sidebar,
					 gint *sidebar_width)
{
	EvWindow *ev_window;
	EvSidebarThumbnailsPrivate *priv;

	if (!sidebar_width)
		return;

	priv = sidebar->priv;

	if (priv->width == 0) {
		ev_window = ev_sidebar_thumbnails_get_ev_window (sidebar);
		if (ev_window)
			*sidebar_width = ev_window_get_metadata_sidebar_size (ev_window);
		else
			*sidebar_width = 0;
	} else {
		*sidebar_width = priv->width;
	}
}

static void
ev_sidebar_thumbnails_set_sidebar_width (EvSidebarThumbnails *sidebar,
					 gint sidebar_width)
{
	EvWindow *ev_window;
	EvSidebarThumbnailsPrivate *priv;

	if (sidebar_width <= 0)
		return;

	ev_window = ev_sidebar_thumbnails_get_ev_window (sidebar);
	if (ev_window) {
		priv = sidebar->priv;
		priv->width = sidebar_width;
		ev_window_set_divider_position (ev_window, sidebar_width);
		ev_sidebar_check_reset_current_page (sidebar);
	}
}

/* Returns whether the thumbnail sidebar is currently showing
 * items in a two columns layout */
static gboolean
ev_sidebar_thumbnails_is_two_columns (EvSidebarThumbnails *sidebar)
{
	gint sidebar_width, two_columns_width, three_columns_width;

	ev_sidebar_thumbnails_get_column_widths (sidebar, NULL, &two_columns_width,
						 &three_columns_width);
	ev_sidebar_thumbnails_get_sidebar_width (sidebar, &sidebar_width);

	return sidebar_width >= two_columns_width &&
	       sidebar_width < three_columns_width;
}

/* Returns whether the thumbnail sidebar is currently showing
 * items in a one column layout */
static gboolean
ev_sidebar_thumbnails_is_one_column (EvSidebarThumbnails *sidebar)
{
	gint sidebar_width, one_column_width, two_columns_width;

	ev_sidebar_thumbnails_get_column_widths (sidebar, &one_column_width,
						 &two_columns_width, NULL);
	ev_sidebar_thumbnails_get_sidebar_width (sidebar, &sidebar_width);

	return sidebar_width >= one_column_width &&
	       sidebar_width < two_columns_width;
}

/* If thumbnail sidebar is currently being displayed then
 * it resizes it to be of one column width layout */
static void
ev_sidebar_thumbnails_to_one_column (EvSidebarThumbnails *sidebar)
{
	gint one_column_width;

	ev_sidebar_thumbnails_get_column_widths (sidebar, &one_column_width,
						 NULL, NULL);
	ev_sidebar_thumbnails_set_sidebar_width (sidebar, one_column_width);
}

/* If thumbnail sidebar is currently being displayed then
 * it resizes it to be of two columns width layout */
static void
ev_sidebar_thumbnails_to_two_columns (EvSidebarThumbnails *sidebar)
{
	gint two_columns_width;

	ev_sidebar_thumbnails_get_column_widths (sidebar, NULL,
						 &two_columns_width, NULL);
	ev_sidebar_thumbnails_set_sidebar_width (sidebar, two_columns_width);
}

/* This function checks whether the conditions to insert a blank first item
 * in dual mode are met and activates/deactivates the mode accordingly (that
 * is setting priv->blank_first_dual_mode on/off).
 *
 * Aditionally, we resize the sidebar when asked to do so by following
 * parameter:
 * @resize_sidebar: When true, we will resize sidebar to be one or
 * two columns width, according to whether dual mode is currently off/on.
 * Exception is when user has set sidebar to >=3 columns width, in that
 * case we won't do any resizing to not affect that custom setting */
static void
check_toggle_blank_first_dual_mode_real (EvSidebarThumbnails *sidebar_thumbnails,
					 gboolean resize_sidebar)
{
	EvSidebarThumbnailsPrivate *priv;
	EvSidebar *sidebar;
	gboolean should_be_enabled, is_two_columns, is_one_column, odd_pages_left, dual_mode;

	priv = sidebar_thumbnails->priv;

	if (priv->document == NULL)
		return;

	dual_mode = ev_document_model_get_page_layout (priv->model) == EV_PAGE_LAYOUT_DUAL;
	odd_pages_left = ev_document_model_get_dual_page_odd_pages_left (priv->model);
	should_be_enabled = dual_mode && !odd_pages_left;

	is_two_columns = ev_sidebar_thumbnails_is_two_columns (sidebar_thumbnails);
	is_one_column = !is_two_columns && ev_sidebar_thumbnails_is_one_column (sidebar_thumbnails);
	if (should_be_enabled)
		should_be_enabled = is_two_columns || resize_sidebar;

	if (should_be_enabled && !priv->blank_first_dual_mode) {
		/* Do enable it */
		if (is_two_columns || is_one_column) {
			priv->blank_first_dual_mode = TRUE;
			insert_blank_first (sidebar_thumbnails);
		}
		if (resize_sidebar && is_one_column) {
			sidebar = ev_sidebar_thumbnails_get_ev_sidebar (sidebar_thumbnails);
			/* If sidebar is set to show thumbnails */
			if (sidebar && ev_sidebar_get_current_page (sidebar) == GTK_WIDGET (sidebar_thumbnails)) {
				ev_sidebar_thumbnails_to_two_columns (sidebar_thumbnails);
			}
		}
	} else if (!should_be_enabled && priv->blank_first_dual_mode) {
		/* Do disable it */
		priv->blank_first_dual_mode = FALSE;
		remove_blank_first (sidebar_thumbnails);

		if (resize_sidebar && is_two_columns) {
			sidebar = ev_sidebar_thumbnails_get_ev_sidebar (sidebar_thumbnails);
			/* If dual_mode disabled and is_two_cols and sidebar is set to show thumbnails */
			if (!dual_mode && sidebar && is_two_columns &&
			    ev_sidebar_get_current_page (sidebar) == GTK_WIDGET (sidebar_thumbnails)) {
				ev_sidebar_thumbnails_to_one_column (sidebar_thumbnails);
			}
		} else if (resize_sidebar && !is_one_column) {
			ev_sidebar_check_reset_current_page (sidebar_thumbnails);
		}
	} else if (resize_sidebar) {
		/* Match sidebar width with dual_mode when sidebar has currently a width of 1 or 2 columns */
		if (dual_mode && is_one_column) {
			sidebar = ev_sidebar_thumbnails_get_ev_sidebar (sidebar_thumbnails);
			if (sidebar && ev_sidebar_get_current_page (sidebar) == GTK_WIDGET (sidebar_thumbnails)) {
				ev_sidebar_thumbnails_to_two_columns (sidebar_thumbnails);
			}
		} else if (!dual_mode && is_two_columns) {
			sidebar = ev_sidebar_thumbnails_get_ev_sidebar (sidebar_thumbnails);
			if (sidebar && ev_sidebar_get_current_page (sidebar) == GTK_WIDGET (sidebar_thumbnails)) {
				ev_sidebar_thumbnails_to_one_column (sidebar_thumbnails);
			}
		} else {
			ev_sidebar_check_reset_current_page (sidebar_thumbnails);
		}
	} else {
		ev_sidebar_check_reset_current_page (sidebar_thumbnails);
	}
}

/* Callback when dual_mode or odd_left preferences are enabled/disabled by the user */
static void
check_toggle_blank_first_dual_mode (EvSidebarThumbnails *sidebar_thumbnails)
{
	check_toggle_blank_first_dual_mode_real (sidebar_thumbnails, TRUE);
}

static void
ev_sidebar_thumbnails_class_init (EvSidebarThumbnailsClass *ev_sidebar_thumbnails_class)
{
	GObjectClass *g_object_class;
	GtkWidgetClass *widget_class;

	g_object_class = G_OBJECT_CLASS (ev_sidebar_thumbnails_class);
	widget_class = GTK_WIDGET_CLASS (ev_sidebar_thumbnails_class);

	g_object_class->dispose = ev_sidebar_thumbnails_dispose;
	g_object_class->get_property = ev_sidebar_thumbnails_get_property;
	g_object_class->set_property = ev_sidebar_thumbnails_set_property;
	widget_class->map = ev_sidebar_thumbnails_map;
	widget_class->unmap = ev_sidebar_thumbnails_unmap;
	widget_class->realize = ev_sidebar_thumbnails_realize;
	widget_class->unrealize = ev_sidebar_thumbnails_unrealize;

	gtk_widget_class_set_css_name (widget_class, "evsidebarthumbnails");

	g_type_ensure (EV_TYPE_SIDEBAR_THUMBNAIL);

	gtk_widget_class_set_template_from_resource (widget_class,
				"/org/gnome/evince/ui/sidebar-thumbnails.ui");
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarThumbnails, grid_view);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarThumbnails, selection);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarThumbnails, swindow);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarThumbnails, thumbnails);

	gtk_widget_class_bind_template_callback (widget_class, ev_sidebar_thumbnails_selection_changed);
	gtk_widget_class_bind_template_callback (widget_class, setup_cell);
	gtk_widget_class_bind_template_callback (widget_class, bind_cell);
	gtk_widget_class_bind_template_callback (widget_class, unbind_cell);

	g_object_class_override_property (g_object_class, PROP_WIDGET, "main-widget");
	g_object_class_override_property (g_object_class, PROP_DOCUMENT_MODEL, "document-model");
}
