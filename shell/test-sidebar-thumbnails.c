/*
 * Copyright (C) 2026 Darafei Praliaskouski
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "config.h"

#include "ev-sidebar-thumbnails-private.h"

static void
test_thumbnail_target_size_uses_logical_pixels (void)
{
	gint width = 0;
	gint height = 0;

	ev_sidebar_thumbnails_get_target_size (800, 600, 0, &width, &height);
	g_assert_cmpint (width, ==, 160);
	g_assert_cmpint (height, ==, 120);
}

static void
test_thumbnail_target_size_rotates_logical_pixels (void)
{
	gint width = 0;
	gint height = 0;

	ev_sidebar_thumbnails_get_target_size (800, 600, 90, &width, &height);
	g_assert_cmpint (width, ==, 120);
	g_assert_cmpint (height, ==, 160);
}

static void
test_thumbnail_target_size_fits_portrait_pages (void)
{
	gint width = 0;
	gint height = 0;

	ev_sidebar_thumbnails_get_target_size (600, 800, 0, &width, &height);
	g_assert_cmpint (width, ==, 120);
	g_assert_cmpint (height, ==, 160);

	ev_sidebar_thumbnails_get_target_size (600, 800, 90, &width, &height);
	g_assert_cmpint (width, ==, 160);
	g_assert_cmpint (height, ==, 120);
}

static void
test_thumbnail_target_size_clamps_extreme_aspect_ratio (void)
{
	gint width = 0;
	gint height = 0;

	ev_sidebar_thumbnails_get_target_size (10000, 1, 0, &width, &height);
	g_assert_cmpint (width, ==, 160);
	g_assert_cmpint (height, ==, 1);
}

static void
test_thumbnail_texture_uses_page_pixels_after_surface_destroy (void)
{
	cairo_surface_t *surface;
	cairo_t *cr;
	GdkTexture *texture;
	guint32 *pixels;

	surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 161, 120);
	cr = cairo_create (surface);
	cairo_set_source_rgb (cr, 0.0, 0.2, 1.0);
	cairo_paint (cr);
	cairo_destroy (cr);
	/* The size is in device pixels */
	cairo_surface_set_device_scale (surface, 2, 2);

	texture = ev_sidebar_thumbnails_texture_new_for_surface (surface);
	cairo_surface_destroy (surface);

	g_assert_cmpint (gdk_texture_get_width (texture), ==, 161);
	g_assert_cmpint (gdk_texture_get_height (texture), ==, 120);

	pixels = g_new (guint32, 161 * 120);
	gdk_texture_download (texture, (guchar *) pixels, 161 * 4);
	for (gint i = 0; i < 161 * 120; i++)
		g_assert_cmphex (pixels[i], ==, 0xff0033ff);

	g_free (pixels);
	g_object_unref (texture);
}

int
main (int argc, char **argv)
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/sidebar-thumbnails/target-size/logical-pixels",
			 test_thumbnail_target_size_uses_logical_pixels);
	g_test_add_func ("/sidebar-thumbnails/target-size/rotated-logical-pixels",
			 test_thumbnail_target_size_rotates_logical_pixels);
	g_test_add_func ("/sidebar-thumbnails/target-size/fits-portrait-pages",
			 test_thumbnail_target_size_fits_portrait_pages);
	g_test_add_func ("/sidebar-thumbnails/target-size/clamps-extreme-aspect-ratio",
			 test_thumbnail_target_size_clamps_extreme_aspect_ratio);
	g_test_add_func ("/sidebar-thumbnails/texture/page-pixels-after-surface-destroy",
			 test_thumbnail_texture_uses_page_pixels_after_surface_destroy);

	return g_test_run ();
}
