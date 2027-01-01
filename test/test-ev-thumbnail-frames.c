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

/* The frames of the page thumbnails: how libevdocument draws them, and
 * the ones of the thumbnail sidebar */

#include <config.h>

#include <math.h>

#include <gtk/gtk.h>

#include "ev-document-misc.h"
#include "ev-init.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails.h"
#include "ev-test-utils.h"

#define PAGE_WIDTH  160
#define PAGE_HEIGHT 120

typedef struct {
	GtkWidget       *window;
	GtkWidget       *sidebar;
	EvDocumentModel *model;
	gdouble          scale;
} Fixture;

static gboolean
fixture_init (Fixture *f)
{
	gint i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}

	f->model = ev_document_model_new ();
	f->sidebar = ev_sidebar_thumbnails_new ();
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (f->sidebar), f->model);
	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 300, 500);
	gtk_window_set_child (GTK_WINDOW (f->window), f->sidebar);
	gtk_window_present (GTK_WINDOW (f->window));

	/* The scale of the monitor arrives after the window is mapped */
	for (i = 0; i < 50; i++) {
		while (g_main_context_iteration (NULL, FALSE));
		g_usleep (10000);
	}

	f->scale = gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (f->window)));
	g_test_message ("Scale %g", f->scale);

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_object_unref (f->model);
}

/* The width in device pixels of the black border on the left side; the
 * page must begin right after it, without a blurred pixel in between */
static gint
get_border_width (cairo_surface_t *surface)
{
	gint y = cairo_image_surface_get_height (surface) / 2;
	gint x;

	cairo_surface_flush (surface);
	for (x = 0; x < cairo_image_surface_get_width (surface); x++) {
		guint32 *row = (guint32 *) (cairo_image_surface_get_data (surface) +
					    y * cairo_image_surface_get_stride (surface));
		guint32  pixel = row[x] & 0xffffff;

		if (pixel == 0xffffff)
			break;
		g_assert_cmphex (pixel, ==, 0);
	}

	return x;
}

static void
check_frame (Fixture         *f,
	     cairo_surface_t *frame)
{
	gint    border = MAX (floor (f->scale), 1);
	gdouble scale_x, scale_y;

	cairo_surface_get_device_scale (frame, &scale_x, &scale_y);
	g_assert_cmpfloat (scale_x, ==, f->scale);
	g_assert_cmpfloat (scale_y, ==, f->scale);
	g_assert_cmpint (cairo_image_surface_get_width (frame), ==, PAGE_WIDTH + 2 * border);
	g_assert_cmpint (cairo_image_surface_get_height (frame), ==, PAGE_HEIGHT + 2 * border);
	g_assert_cmpint (get_border_width (frame), ==, border);
}

/* The frame of a page of a given size in device pixels is the same with
 * and without its thumbnail, at any scale */
static void
test_frame_at_surface_scale (void)
{
	Fixture          f;
	cairo_surface_t *page, *frame;
	cairo_t         *cr;

	if (!fixture_init (&f))
		return;

	frame = ev_document_misc_render_loading_thumbnail_surface (f.sidebar, PAGE_WIDTH,
								   PAGE_HEIGHT, FALSE);
	check_frame (&f, frame);
	cairo_surface_destroy (frame);

	page = cairo_image_surface_create (CAIRO_FORMAT_RGB24, PAGE_WIDTH, PAGE_HEIGHT);
	cr = cairo_create (page);
	cairo_set_source_rgb (cr, 1., 1., 1.);
	cairo_paint (cr);
	cairo_destroy (cr);
	cairo_surface_set_device_scale (page, f.scale, f.scale);
	frame = ev_document_misc_render_thumbnail_surface_with_frame (f.sidebar, page, -1, -1);
	check_frame (&f, frame);
	cairo_surface_destroy (frame);
	cairo_surface_destroy (page);

	fixture_clear (&f);
}

/* The page is white, or black with inverted colors, until there is a
 * thumbnail. The frame is always black */
static void
test_loading_page_color (void)
{
	Fixture          f;
	cairo_surface_t *frame;

	if (!fixture_init (&f))
		return;

	frame = ev_document_misc_render_loading_thumbnail_surface (f.sidebar, PAGE_WIDTH,
								   PAGE_HEIGHT, FALSE);
	ev_test_assert_pixel (frame, 0, 0, 0x000000);
	ev_test_assert_pixel (frame, PAGE_WIDTH / 2, PAGE_HEIGHT / 2, 0xffffff);
	cairo_surface_destroy (frame);

	frame = ev_document_misc_render_loading_thumbnail_surface (f.sidebar, PAGE_WIDTH,
								   PAGE_HEIGHT, TRUE);
	ev_test_assert_pixel (frame, 0, 0, 0x000000);
	ev_test_assert_pixel (frame, PAGE_WIDTH / 2, PAGE_HEIGHT / 2, 0x000000);
	cairo_surface_destroy (frame);

	fixture_clear (&f);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/thumbnail-frames/surface-scale",
			 test_frame_at_surface_scale);
	g_test_add_func ("/shell/thumbnail-frames/loading-page-color",
			 test_loading_page_color);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
