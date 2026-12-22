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

#include "ev-test-utils.h"

#define PIXEL_TOLERANCE 48

gchar *
ev_test_get_uri (const gchar *filename)
{
	g_autofree gchar *path = NULL;
	gchar *uri;

	path = g_test_build_filename (G_TEST_DIST, "data", filename, NULL);
	uri = g_filename_to_uri (path, NULL, NULL);
	g_assert_nonnull (uri);

	return uri;
}

EvDocument *
ev_test_load_document (const gchar *filename,
		       GError     **error)
{
	g_autofree gchar *uri = ev_test_get_uri (filename);

	return ev_document_factory_get_document (uri, error);
}

EvDocument *
ev_test_load_document_or_fail (const gchar *filename)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	document = ev_test_load_document (filename, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT (document));

	return document;
}

gchar *
ev_test_get_page_text (EvDocument *document,
		       gint        index)
{
	EvPage *page;
	gchar *text;

	g_assert_true (EV_IS_DOCUMENT_TEXT (document));

	page = ev_document_get_page (document, index);
	text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page);
	g_object_unref (page);

	return text;
}

cairo_surface_t *
ev_test_render_page (EvDocument *document,
		     gint        index,
		     gint        rotation,
		     gdouble     scale)
{
	EvPage *page;
	EvRenderContext *rc;
	cairo_surface_t *surface;

	page = ev_document_get_page (document, index);
	rc = ev_render_context_new (page, rotation, scale);

	ev_document_doc_mutex_lock ();
	surface = ev_document_render (document, rc);
	ev_document_doc_mutex_unlock ();

	g_object_unref (rc);
	g_object_unref (page);

	g_assert_nonnull (surface);
	g_assert_cmpint (cairo_surface_status (surface), ==, CAIRO_STATUS_SUCCESS);
	g_assert_cmpint (cairo_surface_get_type (surface), ==, CAIRO_SURFACE_TYPE_IMAGE);

	return surface;
}

static guint32
get_pixel (cairo_surface_t *surface,
	   gint             x,
	   gint             y)
{
	guchar *data = cairo_image_surface_get_data (surface);
	gint stride = cairo_image_surface_get_stride (surface);
	guint32 pixel = *(guint32 *) (data + y * stride + x * 4);
	guint alpha;
	guint r, g, b;

	if (cairo_image_surface_get_format (surface) == CAIRO_FORMAT_RGB24)
		return pixel & 0xffffff;

	alpha = pixel >> 24;
	if (alpha == 0)
		return 0xffffff;

	/* Unpremultiply and composite on white, as the views do */
	r = ((pixel >> 16) & 0xff) * 255 / alpha;
	g = ((pixel >> 8) & 0xff) * 255 / alpha;
	b = (pixel & 0xff) * 255 / alpha;
	r = (r * alpha + 255 * (255 - alpha)) / 255;
	g = (g * alpha + 255 * (255 - alpha)) / 255;
	b = (b * alpha + 255 * (255 - alpha)) / 255;

	return (r << 16) | (g << 8) | b;
}

void
ev_test_assert_pixel (cairo_surface_t *surface,
		      gint             x,
		      gint             y,
		      guint32          rgb)
{
	guint32 pixel;
	gint i;

	g_assert_cmpint (cairo_surface_get_type (surface), ==, CAIRO_SURFACE_TYPE_IMAGE);
	g_assert_cmpint (x, >=, 0);
	g_assert_cmpint (y, >=, 0);
	g_assert_cmpint (x, <, cairo_image_surface_get_width (surface));
	g_assert_cmpint (y, <, cairo_image_surface_get_height (surface));

	cairo_surface_flush (surface);
	pixel = get_pixel (surface, x, y);

	for (i = 0; i < 24; i += 8) {
		gint got = (pixel >> i) & 0xff;
		gint expected = (rgb >> i) & 0xff;

		if (ABS (got - expected) > PIXEL_TOLERANCE) {
			g_autofree gchar *msg = NULL;

			msg = g_strdup_printf ("pixel (%d, %d) is #%06x, expected #%06x",
					       x, y, pixel, rgb);
			g_assertion_message (G_LOG_DOMAIN, __FILE__, __LINE__,
					     G_STRFUNC, msg);
		}
	}
}

static const guint8 png_1x1[] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
	0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
	0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
	0x0c, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0x00,
	0x00, 0x03, 0x01, 0x01, 0x00, 0xc9, 0xfe, 0x92, 0xef, 0x00, 0x00, 0x00,
	0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
};

/* gdk-pixbuf can fail to decode any image, e.g. when its loaders run in a
 * sandbox that cannot be created inside a flatpak build */
gboolean
ev_test_can_decode_images (void)
{
	static gint can_decode = -1;
	GdkPixbufLoader *loader;
	gboolean written;

	if (can_decode != -1)
		return can_decode;

	loader = gdk_pixbuf_loader_new ();
	written = gdk_pixbuf_loader_write (loader, png_1x1, sizeof (png_1x1), NULL);
	can_decode = gdk_pixbuf_loader_close (loader, NULL) && written &&
		     gdk_pixbuf_loader_get_pixbuf (loader) != NULL;
	g_object_unref (loader);

	return can_decode;
}

/* gtk_init_check() returns TRUE when it is called again after it failed,
 * so the tests would go on without a display */
gboolean
ev_test_init_gtk (void)
{
	static gint have_display = -1;

	if (have_display == -1) {
		have_display = gtk_init_check ();
		/* Do not look for the printers of the system or the network */
		if (have_display)
			g_object_set (gtk_settings_get_default (),
				      "gtk-print-backends", "file", NULL);
	}

	return have_display;
}

/* Only in the builds with LeakSanitizer */
extern void __lsan_disable (void) __attribute__ ((weak));
extern void __lsan_enable (void) __attribute__ ((weak));

/* For the calls to libraries that leak, e.g. GTK leaks the stream of the
 * files that it prints */
void
ev_test_ignore_leaks (gboolean ignore)
{
	if (ignore && __lsan_disable != NULL)
		__lsan_disable ();
	else if (!ignore && __lsan_enable != NULL)
		__lsan_enable ();
}

#define DISPLAY_CONFIG "org.gnome.Mutter.DisplayConfig"
#define DISPLAY_CONFIG_PATH "/org/gnome/Mutter/DisplayConfig"

/* Sets the scale of the first monitor of a mutter on the session bus to
 * another supported scale with the same integer scale factor, and returns
 * the old one, or 0 if it cannot */
gdouble
ev_test_change_monitor_scale (gdouble new_scale)
{
	GDBusConnection *bus;
	GVariant        *state, *monitors, *monitor, *modes, *mode = NULL, *props;
	GVariant        *scales, *logical_monitors, *logical;
	const gchar     *connector, *mode_id;
	gdouble          old_scale = 0, scale;
	guint            serial;
	gsize            i;
	GError          *error = NULL;

	bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
	if (bus == NULL)
		return 0;

	state = g_dbus_connection_call_sync (bus, DISPLAY_CONFIG, DISPLAY_CONFIG_PATH,
					     DISPLAY_CONFIG, "GetCurrentState",
					     NULL, NULL, G_DBUS_CALL_FLAGS_NONE,
					     -1, NULL, NULL);
	if (state == NULL) {
		g_object_unref (bus);
		return 0;
	}

	g_variant_get_child (state, 0, "u", &serial);
	monitors = g_variant_get_child_value (state, 1);
	monitor = g_variant_get_child_value (monitors, 0);
	g_variant_get_child (monitor, 0, "(&ssss)", &connector, NULL, NULL, NULL);
	modes = g_variant_get_child_value (monitor, 1);

	logical_monitors = g_variant_get_child_value (state, 2);
	logical = g_variant_get_child_value (logical_monitors, 0);
	g_variant_get_child (logical, 2, "d", &old_scale);

	for (i = 0; i < g_variant_n_children (modes); i++) {
		gboolean current = FALSE;

		mode = g_variant_get_child_value (modes, i);
		props = g_variant_get_child_value (mode, 6);
		g_variant_lookup (props, "is-current", "b", &current);
		g_variant_unref (props);
		if (current)
			break;
		g_clear_pointer (&mode, g_variant_unref);
	}
	g_assert_nonnull (mode);
	g_variant_get_child (mode, 0, "&s", &mode_id);

	/* Pick another supported scale with the same scale factor */
	scales = g_variant_get_child_value (mode, 5);
	scale = new_scale;
	for (i = 0; new_scale == 0 && i < g_variant_n_children (scales); i++) {
		g_variant_get_child (scales, i, "d", &scale);
		if (ceil (scale) == ceil (old_scale) && scale != floor (scale) &&
		    fabs (scale - old_scale) > 0.01)
			new_scale = scale;
	}

	if (new_scale != 0) {
		GVariant *reply;

		reply = g_dbus_connection_call_sync (bus, DISPLAY_CONFIG, DISPLAY_CONFIG_PATH,
						     DISPLAY_CONFIG, "ApplyMonitorsConfig",
						     g_variant_new_parsed ("(%u, uint32 1, [(0, 0, %d, uint32 0, true, [(%s, %s, @a{sv} {})])], @a{sv} {})",
									   serial, new_scale, connector, mode_id),
						     NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
		g_assert_no_error (error);
		g_variant_unref (reply);
	} else {
		old_scale = 0;
	}

	g_variant_unref (scales);
	g_variant_unref (mode);
	g_variant_unref (logical);
	g_variant_unref (logical_monitors);
	g_variant_unref (modes);
	g_variant_unref (monitor);
	g_variant_unref (monitors);
	g_variant_unref (state);
	g_object_unref (bus);

	return old_scale;
}
