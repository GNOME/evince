/* this file is part of evince, a gnome document viewer */

#pragma once

#if !defined (EVINCE_COMPILATION)
#error "This is a private header."
#endif

#include <glib.h>
#include <gdk/gdk.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <cairo.h>

#include "ev-sidebar-thumbnails.h"

typedef struct _EvJob EvJob;

#define EV_SIDEBAR_THUMBNAIL_SIZE 160

/* A cell of the sidebar */
#define EV_TYPE_SIDEBAR_THUMBNAIL (ev_sidebar_thumbnail_get_type ())
G_DECLARE_FINAL_TYPE (EvSidebarThumbnail, ev_sidebar_thumbnail, EV, SIDEBAR_THUMBNAIL, GObject)

struct _EvSidebarThumbnail {
	GObject     parent_instance;

	gint        page; /* -1 for the blank cell */
	gchar      *label;
	GdkTexture *loading_icon;
	GdkTexture *texture;
	EvJob      *job;
};

/* For the tests */
void ev_sidebar_thumbnails_set_memory_limit (EvSidebarThumbnails *sidebar_thumbnails,
					     gsize                limit);

static inline void
ev_sidebar_thumbnails_get_target_size (gdouble page_width,
					gdouble page_height,
					gint    rotation,
					gint   *width,
					gint   *height)
{
	gint thumbnail_width, thumbnail_height;

	g_return_if_fail (page_width > 0);
	g_return_if_fail (page_height > 0);
	g_return_if_fail (width != NULL);
	g_return_if_fail (height != NULL);

	/* All the pages fit in the same square */
	if (page_width >= page_height) {
		thumbnail_width = EV_SIDEBAR_THUMBNAIL_SIZE;
		thumbnail_height = MAX ((gint) (EV_SIDEBAR_THUMBNAIL_SIZE * page_height / page_width + 0.5), 1);
	} else {
		thumbnail_width = MAX ((gint) (EV_SIDEBAR_THUMBNAIL_SIZE * page_width / page_height + 0.5), 1);
		thumbnail_height = EV_SIDEBAR_THUMBNAIL_SIZE;
	}

	if (rotation == 90 || rotation == 270) {
		*width = thumbnail_height;
		*height = thumbnail_width;
	} else {
		*width = thumbnail_width;
		*height = thumbnail_height;
	}
}

static inline GdkPixbuf *
ev_sidebar_thumbnails_pixbuf_new_for_surface (cairo_surface_t *surface)
{
	g_return_val_if_fail (cairo_surface_get_type (surface) == CAIRO_SURFACE_TYPE_IMAGE, NULL);
	g_return_val_if_fail (cairo_image_surface_get_width (surface) > 0, NULL);
	g_return_val_if_fail (cairo_image_surface_get_height (surface) > 0, NULL);

	return gdk_pixbuf_get_from_surface (surface,
					    0, 0,
					    cairo_image_surface_get_width (surface),
					    cairo_image_surface_get_height (surface));
}
