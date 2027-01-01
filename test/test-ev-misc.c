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

#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#ifdef G_OS_UNIX
#include <signal.h>
#include <sys/resource.h>
#endif

#include "ev-test-utils.h"

#define RED   0xff0000
#define GREEN 0x00ff00
#define BLUE  0x0000ff
#define WHITE 0xffffff
#define BLACK 0x000000

static guint32
pixbuf_rgb (GdkPixbuf *pixbuf,
	    gint       x,
	    gint       y)
{
	guchar *p = gdk_pixbuf_get_pixels (pixbuf) +
		    y * gdk_pixbuf_get_rowstride (pixbuf) +
		    x * gdk_pixbuf_get_n_channels (pixbuf);

	return (p[0] << 16) | (p[1] << 8) | p[2];
}

static void
test_surface_pixbuf (void)
{
	GdkPixbuf *pixbuf;
	GdkPixbuf *back;
	cairo_surface_t *surface;

	pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 4, 3);
	gdk_pixbuf_fill (pixbuf, 0x00ff00ff);

	surface = ev_document_misc_surface_from_pixbuf (pixbuf);
	g_assert_cmpint (cairo_image_surface_get_format (surface), ==, CAIRO_FORMAT_RGB24);
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 4);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 3);
	ev_test_assert_pixel (surface, 2, 1, GREEN);

	back = ev_document_misc_pixbuf_from_surface (surface);
	g_assert_cmpint (gdk_pixbuf_get_width (back), ==, 4);
	g_assert_cmpint (gdk_pixbuf_get_height (back), ==, 3);
	g_assert_cmphex (pixbuf_rgb (back, 3, 2), ==, GREEN);

	g_object_unref (back);
	cairo_surface_destroy (surface);
	g_object_unref (pixbuf);

	pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, TRUE, 8, 2, 2);
	gdk_pixbuf_fill (pixbuf, 0x0000ffff);
	surface = ev_document_misc_surface_from_pixbuf (pixbuf);
	g_assert_cmpint (cairo_image_surface_get_format (surface), ==, CAIRO_FORMAT_ARGB32);
	ev_test_assert_pixel (surface, 1, 1, BLUE);
	cairo_surface_destroy (surface);
	g_object_unref (pixbuf);
}

/* All the values of a premultiplied component for each alpha: column a, row c */
static cairo_surface_t *
create_premultiplied_surface (cairo_format_t format)
{
	cairo_surface_t *surface = cairo_image_surface_create (format, 256, 256);
	gint             x, y;

	for (y = 0; y < 256; y++) {
		guint32 *row = (guint32 *) (cairo_image_surface_get_data (surface) +
					    y * cairo_image_surface_get_stride (surface));

		for (x = 0; x < 256; x++) {
			guint c = MIN (x, y);

			row[x] = (guint32) x << 24 | c << 16 | (x - c) << 8 | c / 2;
		}
	}
	cairo_surface_mark_dirty (surface);

	return surface;
}

static guint
unpremultiply (guint value,
	       guint alpha)
{
	return alpha == 0 ? 0 : (value * 255 + alpha / 2) / alpha;
}

static void
test_pixbuf_from_surface (void)
{
	g_autoptr (GdkPixbuf) alpha = NULL;
	g_autoptr (GdkPixbuf) opaque = NULL;
	g_autoptr (GdkPixbuf) mask = NULL;
	g_autoptr (GdkPixbuf) rgb16 = NULL;
	cairo_surface_t      *surface;
	gint                  x, y;

	/* The size is in device pixels */
	surface = create_premultiplied_surface (CAIRO_FORMAT_ARGB32);
	cairo_surface_set_device_scale (surface, 2, 2);
	alpha = ev_document_misc_pixbuf_from_surface (surface);
	cairo_surface_destroy (surface);
	g_assert_true (gdk_pixbuf_get_has_alpha (alpha));
	g_assert_cmpint (gdk_pixbuf_get_width (alpha), ==, 256);
	g_assert_cmpint (gdk_pixbuf_get_height (alpha), ==, 256);

	/* The unused byte of each pixel is ignored */
	surface = create_premultiplied_surface (CAIRO_FORMAT_RGB24);
	opaque = ev_document_misc_pixbuf_from_surface (surface);
	cairo_surface_destroy (surface);
	g_assert_false (gdk_pixbuf_get_has_alpha (opaque));

	for (y = 0; y < 256; y++) {
		for (x = 0; x < 256; x++) {
			guchar *p = gdk_pixbuf_get_pixels (alpha) +
				    y * gdk_pixbuf_get_rowstride (alpha) + x * 4;
			guint   c = MIN (x, y);

			g_assert_cmpuint (p[0], ==, unpremultiply (c, x));
			g_assert_cmpuint (p[1], ==, unpremultiply (x - c, x));
			g_assert_cmpuint (p[2], ==, unpremultiply (c / 2, x));
			g_assert_cmpuint (p[3], ==, x);
			g_assert_cmphex (pixbuf_rgb (opaque, x, y), ==, c << 16 | (x - c) << 8 | c / 2);
		}
	}

	/* Other formats, with a width that is not a multiple of four */
	surface = cairo_image_surface_create (CAIRO_FORMAT_A8, 5, 3);
	memset (cairo_image_surface_get_data (surface), 0x80, 3 * cairo_image_surface_get_stride (surface));
	cairo_surface_mark_dirty (surface);
	mask = ev_document_misc_pixbuf_from_surface (surface);
	cairo_surface_destroy (surface);
	g_assert_true (gdk_pixbuf_get_has_alpha (mask));
	g_assert_cmpint (gdk_pixbuf_get_width (mask), ==, 5);
	g_assert_cmphex (pixbuf_rgb (mask, 4, 2), ==, BLACK);
	g_assert_cmpuint (gdk_pixbuf_get_pixels (mask)[3], ==, 0x80);

	surface = cairo_image_surface_create (CAIRO_FORMAT_RGB16_565, 5, 3);
	memset (cairo_image_surface_get_data (surface), 0xff, 3 * cairo_image_surface_get_stride (surface));
	cairo_surface_mark_dirty (surface);
	rgb16 = ev_document_misc_pixbuf_from_surface (surface);
	cairo_surface_destroy (surface);
	g_assert_false (gdk_pixbuf_get_has_alpha (rgb16));
	g_assert_cmpint (gdk_pixbuf_get_width (rgb16), ==, 5);
	g_assert_cmphex (pixbuf_rgb (rgb16, 4, 2), ==, WHITE);
}

/* @value is already multiplied by the alpha; GTK chooses how to round it */
static void
assert_premultiplied (guint value,
		      guint component,
		      guint alpha)
{
	g_assert_cmpuint (value, <=, alpha);
	g_assert_cmpint (ABS ((gint) value * 255 - (gint) (component * alpha)), <=, 255);
}

static void
test_surface_from_pixbuf (gconstpointer data)
{
	gboolean              has_alpha = GPOINTER_TO_INT (data);
	g_autoptr (GdkPixbuf) parent = gdk_pixbuf_new (GDK_COLORSPACE_RGB, has_alpha, 8, 260, 260);
	g_autoptr (GdkPixbuf) pixbuf = NULL;
	gint                  n_channels = gdk_pixbuf_get_n_channels (parent);
	cairo_surface_t      *surface;
	gint                  x, y;

	gdk_pixbuf_fill (parent, 0xffffffff);
	/* A part of another one: the rows are longer than the width */
	pixbuf = gdk_pixbuf_new_subpixbuf (parent, 2, 1, 255, 256);
	for (y = 0; y < 256; y++) {
		for (x = 0; x < 255; x++) {
			guchar *p = gdk_pixbuf_get_pixels (pixbuf) +
				    y * gdk_pixbuf_get_rowstride (pixbuf) + x * n_channels;

			p[0] = y;
			p[1] = 255 - y;
			p[2] = y / 2;
			if (has_alpha)
				p[3] = x;
		}
	}

	surface = ev_document_misc_surface_from_pixbuf (pixbuf);
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 255);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 256);
	cairo_surface_flush (surface);
	for (y = 0; y < 256; y++) {
		guint32 *row = (guint32 *) (cairo_image_surface_get_data (surface) +
					    y * cairo_image_surface_get_stride (surface));

		for (x = 0; x < 255; x++) {
			guint alpha = has_alpha ? x : 255;

			if (has_alpha)
				g_assert_cmpuint (row[x] >> 24, ==, alpha);
			assert_premultiplied (row[x] >> 16 & 0xff, y, alpha);
			assert_premultiplied (row[x] >> 8 & 0xff, 255 - y, alpha);
			assert_premultiplied (row[x] & 0xff, y / 2, alpha);
		}
	}
	cairo_surface_destroy (surface);
}

/* A 20x10 surface: red on the left half, blue on the right half */
static cairo_surface_t *
create_two_colour_surface (void)
{
	cairo_surface_t *surface;
	cairo_t *cr;

	surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 20, 10);
	cr = cairo_create (surface);
	cairo_set_source_rgb (cr, 1, 0, 0);
	cairo_rectangle (cr, 0, 0, 10, 10);
	cairo_fill (cr);
	cairo_set_source_rgb (cr, 0, 0, 1);
	cairo_rectangle (cr, 10, 0, 10, 10);
	cairo_fill (cr);
	cairo_destroy (cr);

	return surface;
}

static void
test_surface_rotate_and_scale (void)
{
	cairo_surface_t *surface = create_two_colour_surface ();
	cairo_surface_t *result;

	/* Nothing to do: the same surface is returned */
	result = ev_document_misc_surface_rotate_and_scale (surface, 20, 10, 0);
	g_assert_true (result == surface);
	cairo_surface_destroy (result);

	result = ev_document_misc_surface_rotate_and_scale (surface, 40, 20, 0);
	g_assert_cmpint (cairo_image_surface_get_width (result), ==, 40);
	g_assert_cmpint (cairo_image_surface_get_height (result), ==, 20);
	ev_test_assert_pixel (result, 5, 10, RED);
	ev_test_assert_pixel (result, 35, 10, BLUE);
	cairo_surface_destroy (result);

	/* Rotated clockwise: the left half ends up on top */
	result = ev_document_misc_surface_rotate_and_scale (surface, 20, 10, 90);
	g_assert_cmpint (cairo_image_surface_get_width (result), ==, 10);
	g_assert_cmpint (cairo_image_surface_get_height (result), ==, 20);
	ev_test_assert_pixel (result, 5, 3, RED);
	ev_test_assert_pixel (result, 5, 17, BLUE);
	cairo_surface_destroy (result);

	result = ev_document_misc_surface_rotate_and_scale (surface, 20, 10, 180);
	g_assert_cmpint (cairo_image_surface_get_width (result), ==, 20);
	ev_test_assert_pixel (result, 3, 5, BLUE);
	ev_test_assert_pixel (result, 17, 5, RED);
	cairo_surface_destroy (result);

	result = ev_document_misc_surface_rotate_and_scale (surface, 40, 20, 270);
	g_assert_cmpint (cairo_image_surface_get_width (result), ==, 20);
	g_assert_cmpint (cairo_image_surface_get_height (result), ==, 40);
	ev_test_assert_pixel (result, 10, 5, BLUE);
	ev_test_assert_pixel (result, 10, 35, RED);
	cairo_surface_destroy (result);

	cairo_surface_destroy (surface);
}

static void
test_invert (void)
{
	cairo_surface_t *surface = create_two_colour_surface ();

	ev_document_misc_invert_surface (surface);
	ev_test_assert_pixel (surface, 5, 5, 0x00ffff);
	ev_test_assert_pixel (surface, 15, 5, 0xffff00);
	cairo_surface_destroy (surface);
}

static void
test_format_date (void)
{
	g_autoptr(GDateTime) dt = g_date_time_new_utc (2026, 1, 2, 3, 4, 5);
	g_autofree gchar *formatted = NULL;

	formatted = ev_document_misc_format_datetime (dt);
	g_assert_nonnull (formatted);
	g_assert_nonnull (strstr (formatted, "2026"));
	g_assert_nonnull (strstr (formatted, "03:04:05"));
}

static void
test_document_info (void)
{
	EvDocumentInfo *info = ev_document_info_new ();
	EvDocumentInfo *copy;
	GDateTime *created = g_date_time_new_from_unix_utc (1767225600);
	GDateTime *modified = g_date_time_new_from_unix_utc (1767312000);

	g_assert_null (ev_document_info_get_created_datetime (info));
	g_assert_null (ev_document_info_get_modified_datetime (info));
	g_assert_false (info->fields_mask & EV_DOCUMENT_INFO_CREATION_DATETIME);

	info->title = g_strdup ("Title");
	info->n_pages = 3;
	info->fields_mask |= EV_DOCUMENT_INFO_TITLE | EV_DOCUMENT_INFO_N_PAGES;

	ev_document_info_take_created_datetime (info, created);
	ev_document_info_take_modified_datetime (info, modified);
	g_assert_true (ev_document_info_get_created_datetime (info) == created);
	g_assert_true (ev_document_info_get_modified_datetime (info) == modified);
	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_CREATION_DATETIME);
	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_MOD_DATETIME);

	copy = ev_document_info_copy (info);
	g_assert_cmpstr (copy->title, ==, "Title");
	g_assert_true (copy->title != info->title);
	g_assert_cmpint (copy->n_pages, ==, 3);
	g_assert_cmpuint (copy->fields_mask, ==, info->fields_mask);
	g_assert_true (g_date_time_equal (ev_document_info_get_created_datetime (copy), created));
	g_assert_true (g_date_time_equal (ev_document_info_get_modified_datetime (copy), modified));
	ev_document_info_free (copy);

	/* Taking NULL clears the date */
	ev_document_info_take_modified_datetime (info, NULL);
	g_assert_null (ev_document_info_get_modified_datetime (info));
	g_assert_false (info->fields_mask & EV_DOCUMENT_INFO_MOD_DATETIME);

	ev_document_info_free (info);
	ev_document_info_free (NULL);
}

static void
test_document_info_copy_no_dates (void)
{
	if (g_test_subprocess ()) {
		EvDocumentInfo *info = ev_document_info_new ();
		EvDocumentInfo *copy;

		copy = ev_document_info_copy (info);
		g_assert_null (ev_document_info_get_created_datetime (copy));
		ev_document_info_free (copy);
		ev_document_info_free (info);
		return;
	}

	g_test_trap_subprocess (NULL, 0, 0);
	g_test_trap_assert_passed ();
	g_test_trap_assert_stderr_unmatched ("*CRITICAL*");
}

static void
test_document_license (void)
{
	EvDocumentLicense *license = ev_document_license_new ();
	EvDocumentLicense *copy;

	g_assert_null (ev_document_license_get_text (license));
	g_assert_null (ev_document_license_get_uri (license));
	g_assert_null (ev_document_license_get_web_statement (license));

	license->text = g_strdup ("Some rights reserved");
	license->uri = g_strdup ("https://creativecommons.org/licenses/by/4.0/");

	copy = ev_document_license_copy (license);
	g_assert_cmpstr (ev_document_license_get_text (copy), ==, "Some rights reserved");
	g_assert_cmpstr (ev_document_license_get_uri (copy), ==,
			 "https://creativecommons.org/licenses/by/4.0/");
	g_assert_null (ev_document_license_get_web_statement (copy));

	g_assert_null (ev_document_license_copy (NULL));

	ev_document_license_free (copy);
	ev_document_license_free (license);
}

#define XMP_HEADER \
	"<?xml version=\"1.0\"?>" \
	"<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">" \
	"<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">" \
	"<rdf:Description rdf:about=\"\"" \
	" xmlns:dc=\"http://purl.org/dc/elements/1.1/\"" \
	" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"" \
	" xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\"" \
	" xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\"" \
	" xmlns:pdfxid=\"http://www.npes.org/pdfx/ns/id/\"" \
	" xmlns:xmpRights=\"http://ns.adobe.com/xap/1.0/rights/\"" \
	" xmlns:cc=\"http://creativecommons.org/ns#\""
#define XMP_FOOTER "</rdf:Description></rdf:RDF></x:xmpmeta>"

static const gchar xmp_full[] =
	XMP_HEADER " pdfaid:part=\"1\" pdfaid:conformance=\"B\">"
	"<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">XMP title</rdf:li></rdf:Alt></dc:title>"
	"<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">XMP subject</rdf:li></rdf:Alt></dc:description>"
	"<dc:creator><rdf:Seq><rdf:li>Ada</rdf:li><rdf:li>Grace</rdf:li></rdf:Seq></dc:creator>"
	"<dc:subject><rdf:Bag><rdf:li>one</rdf:li><rdf:li>two</rdf:li><rdf:li>three</rdf:li></rdf:Bag></dc:subject>"
	"<xmp:CreatorTool>Test tool</xmp:CreatorTool>"
	"<xmp:CreateDate>2026-01-01T00:00:00Z</xmp:CreateDate>"
	"<xmp:ModifyDate>2026-01-02T00:00:00Z</xmp:ModifyDate>"
	"<xmp:MetadataDate>2026-01-02T00:00:00Z</xmp:MetadataDate>"
	"<pdf:Producer>Test producer</pdf:Producer>"
	"<xmpRights:Marked>True</xmpRights:Marked>"
	"<xmpRights:UsageTerms><rdf:Alt><rdf:li xml:lang=\"x-default\">Use freely</rdf:li></rdf:Alt></xmpRights:UsageTerms>"
	"<xmpRights:WebStatement>https://example.com/rights</xmpRights:WebStatement>"
	"<cc:license rdf:resource=\"https://creativecommons.org/licenses/by/4.0/\"/>"
	XMP_FOOTER;

static void
test_xmp (void)
{
	EvDocumentInfo *info = ev_document_info_new ();
	EvDocumentLicense *license;

	g_assert_true (ev_document_info_set_from_xmp (info, xmp_full, -1));

	g_assert_cmpstr (info->title, ==, "XMP title");
	g_assert_cmpstr (info->subject, ==, "XMP subject");
	g_assert_cmpstr (info->author, ==, "Ada, Grace");
	g_assert_cmpstr (info->keywords, ==, "one, two, three");
	g_assert_cmpstr (info->creator, ==, "Test tool");
	g_assert_cmpstr (info->producer, ==, "Test producer");
	g_assert_cmpstr (info->format, ==, "PDF/A - 1b");
	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_TITLE);
	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_FORMAT);
	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_PRODUCER);
	g_assert_cmpint (g_date_time_to_unix (ev_document_info_get_created_datetime (info)),
			 ==, 1767225600);
	g_assert_cmpint (g_date_time_to_unix (ev_document_info_get_modified_datetime (info)),
			 ==, 1767312000);

	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_LICENSE);
	license = info->license;
	g_assert_nonnull (license);
	g_assert_cmpstr (ev_document_license_get_text (license), ==, "Use freely");
	g_assert_cmpstr (ev_document_license_get_uri (license), ==,
			 "https://creativecommons.org/licenses/by/4.0/");
	g_assert_cmpstr (ev_document_license_get_web_statement (license), ==,
			 "https://example.com/rights");

	ev_document_info_free (info);
}

static void
test_xmp_variants (void)
{
	/* Without x:xmpmeta, with a PDF/X version and a public domain mark */
	static const gchar xmp_pdfx[] =
		"<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
		"<rdf:Description rdf:about=\"\""
		" xmlns:pdfxid=\"http://www.npes.org/pdfx/ns/id/\""
		" xmlns:xmpRights=\"http://ns.adobe.com/xap/1.0/rights/\""
		" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
		"<pdfxid:GTS_PDFXVersion>PDF/X-4</pdfxid:GTS_PDFXVersion>"
		"<dc:creator><rdf:Seq><rdf:li>Solo</rdf:li></rdf:Seq></dc:creator>"
		"<xmpRights:Marked>False</xmpRights:Marked>"
		"</rdf:Description></rdf:RDF>";
	/* PDF/A given as child nodes and licence text in dc:rights */
	static const gchar xmp_dc_rights[] =
		XMP_HEADER ">"
		"<pdfaid:part>2</pdfaid:part><pdfaid:conformance>U</pdfaid:conformance>"
		"<xmpRights:Marked>True</xmpRights:Marked>"
		"<dc:rights><rdf:Alt><rdf:li xml:lang=\"x-default\">All rights reserved</rdf:li></rdf:Alt></dc:rights>"
		XMP_FOOTER;
	/* Marked, but without any licence details */
	static const gchar xmp_marked_only[] =
		XMP_HEADER "><xmpRights:Marked>True</xmpRights:Marked>" XMP_FOOTER;
	EvDocumentInfo *info;

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_pdfx, strlen (xmp_pdfx)));
	g_assert_cmpstr (info->format, ==, "PDF/X-4");
	g_assert_cmpstr (info->author, ==, "Solo");
	g_assert_null (info->title);
	g_assert_false (info->fields_mask & EV_DOCUMENT_INFO_TITLE);
	g_assert_nonnull (info->license);
	g_assert_nonnull (ev_document_license_get_text (info->license));
	g_assert_null (ev_document_license_get_uri (info->license));
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_dc_rights, -1));
	g_assert_cmpstr (info->format, ==, "PDF/A - 2u");
	g_assert_cmpstr (ev_document_license_get_text (info->license), ==, "All rights reserved");
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_marked_only, -1));
	g_assert_null (info->license);
	g_assert_false (info->fields_mask & EV_DOCUMENT_INFO_LICENSE);
	ev_document_info_free (info);
}

/* Issue #1224: documents with only pdf:Keywords had no keywords */
static void
test_xmp_pdf_keywords (void)
{
	static const gchar xmp_element[] =
		XMP_HEADER "><pdf:Keywords> GNOME, Evince </pdf:Keywords>" XMP_FOOTER;
	static const gchar xmp_attribute[] =
		XMP_HEADER " pdf:Keywords=\"GNOME\">" XMP_FOOTER;
	/* Without x:xmpmeta */
	static const gchar xmp_no_xmpmeta[] =
		"<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
		"<rdf:Description rdf:about=\"\""
		" xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\" pdf:Keywords=\"Bare\"/>"
		"</rdf:RDF>";
	static const gchar xmp_both[] =
		XMP_HEADER " pdf:Keywords=\"PDF keywords\">"
		"<dc:subject><rdf:Bag><rdf:li>DC subject</rdf:li></rdf:Bag></dc:subject>"
		XMP_FOOTER;
	/* Malformed values: empty, only spaces, and an array */
	static const gchar xmp_empty[] =
		XMP_HEADER " pdf:Keywords=\"\">" XMP_FOOTER;
	static const gchar xmp_spaces[] =
		XMP_HEADER "><pdf:Keywords> \n\t</pdf:Keywords>" XMP_FOOTER;
	static const gchar xmp_empty_array[] =
		XMP_HEADER "><pdf:Keywords><rdf:Bag/></pdf:Keywords>" XMP_FOOTER;
	static const gchar xmp_array[] =
		XMP_HEADER "><pdf:Keywords><rdf:Bag><rdf:li>Item</rdf:li></rdf:Bag></pdf:Keywords>"
		XMP_FOOTER;
	static const gchar xmp_empty_items[] =
		XMP_HEADER "><dc:creator><rdf:Seq><rdf:li/></rdf:Seq></dc:creator>"
		"<dc:subject><rdf:Bag><rdf:li/><rdf:li> </rdf:li></rdf:Bag></dc:subject>"
		XMP_FOOTER;
	static const gchar xmp_empty_items_and_pdf[] =
		XMP_HEADER " pdf:Keywords=\"GNOME\">"
		"<dc:subject><rdf:Bag><rdf:li/><rdf:li> </rdf:li></rdf:Bag></dc:subject>"
		XMP_FOOTER;
	/* Not well-formed: the element is not closed */
	static const gchar xmp_unclosed[] =
		XMP_HEADER "><pdf:Keywords>Unclosed" XMP_FOOTER;
	const gchar *empty[] = { xmp_empty, xmp_spaces, xmp_empty_array, xmp_empty_items };
	EvDocumentInfo *info;
	guint i;

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_element, -1));
	g_assert_cmpstr (info->keywords, ==, "GNOME, Evince");
	g_assert_true (info->fields_mask & EV_DOCUMENT_INFO_KEYWORDS);
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_attribute, -1));
	g_assert_cmpstr (info->keywords, ==, "GNOME");
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_no_xmpmeta, -1));
	g_assert_cmpstr (info->keywords, ==, "Bare");
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_both, -1));
	g_assert_cmpstr (info->keywords, ==, "DC subject");
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_empty_items_and_pdf, -1));
	g_assert_cmpstr (info->keywords, ==, "GNOME");
	ev_document_info_free (info);

	/* The values of the info dictionary are kept */
	for (i = 0; i < G_N_ELEMENTS (empty); i++) {
		info = ev_document_info_new ();
		info->keywords = g_strdup ("Info keywords");
		info->author = g_strdup ("Info author");
		info->fields_mask |= EV_DOCUMENT_INFO_KEYWORDS | EV_DOCUMENT_INFO_AUTHOR;
		g_assert_true (ev_document_info_set_from_xmp (info, empty[i], -1));
		g_assert_cmpstr (info->keywords, ==, "Info keywords");
		g_assert_cmpstr (info->author, ==, "Info author");
		ev_document_info_free (info);
	}

	info = ev_document_info_new ();
	g_assert_true (ev_document_info_set_from_xmp (info, xmp_array, -1));
	g_assert_cmpstr (info->keywords, ==, "Item");
	ev_document_info_free (info);

	info = ev_document_info_new ();
	g_assert_false (ev_document_info_set_from_xmp (info, xmp_unclosed, -1));
	g_assert_null (info->keywords);
	ev_document_info_free (info);
}

static void
test_xmp_outdated (void)
{
	EvDocumentInfo *info = ev_document_info_new ();

	/* The info dictionary was modified after the metadata, so it wins */
	info->title = g_strdup ("Info title");
	info->fields_mask |= EV_DOCUMENT_INFO_TITLE;
	ev_document_info_take_modified_datetime (info, g_date_time_new_utc (2027, 1, 1, 0, 0, 0));

	g_assert_true (ev_document_info_set_from_xmp (info, xmp_full, -1));
	g_assert_cmpstr (info->title, ==, "Info title");
	g_assert_null (info->author);
	g_assert_cmpint (g_date_time_get_year (ev_document_info_get_modified_datetime (info)),
			 ==, 2027);
	/* The licence is read anyway */
	g_assert_nonnull (info->license);

	ev_document_info_free (info);
}

static void
test_xmp_invalid (void)
{
	EvDocumentInfo *info = ev_document_info_new ();
	const gchar *garbage = "this is not < xml";

	g_assert_false (ev_document_info_set_from_xmp (info, garbage, -1));
	g_assert_null (info->title);

	ev_document_info_free (info);
}

static void
test_render_context (void)
{
	EvPage *page = ev_page_new (4);
	EvPage *other = ev_page_new (5);
	EvRenderContext *rc;
	gint width, height;
	gdouble scale_x, scale_y;

	rc = ev_render_context_new (page, 0, 2.0);
	g_assert_true (rc->page == page);
	g_assert_cmpint (rc->rotation, ==, 0);
	g_assert_cmpfloat (rc->scale, ==, 2.0);
	g_assert_cmpint (rc->target_width, ==, -1);
	g_assert_cmpint (rc->target_height, ==, -1);

	/* Sizes are rounded to the nearest pixel */
	ev_render_context_compute_scaled_size (rc, 100.3, 50.2, &width, &height);
	g_assert_cmpint (width, ==, 201);
	g_assert_cmpint (height, ==, 100);
	ev_render_context_compute_scaled_size (rc, 100.3, 50.2, NULL, NULL);

	ev_render_context_set_rotation (rc, 90);
	ev_render_context_compute_scaled_size (rc, 100, 50, &width, &height);
	g_assert_cmpint (width, ==, 200);
	g_assert_cmpint (height, ==, 100);
	ev_render_context_compute_transformed_size (rc, 100, 50, &width, &height);
	g_assert_cmpint (width, ==, 100);
	g_assert_cmpint (height, ==, 200);

	ev_render_context_set_rotation (rc, 180);
	ev_render_context_compute_transformed_size (rc, 100, 50, &width, &height);
	g_assert_cmpint (width, ==, 200);
	g_assert_cmpint (height, ==, 100);

	ev_render_context_set_scale (rc, 0.5);
	ev_render_context_compute_scales (rc, 100, 50, &scale_x, &scale_y);
	g_assert_cmpfloat_with_epsilon (scale_x, 0.5, 1e-9);
	g_assert_cmpfloat_with_epsilon (scale_y, 0.5, 1e-9);

	/* The target size is given for the rotated page */
	ev_render_context_set_rotation (rc, 270);
	ev_render_context_set_target_size (rc, 60, 300);
	ev_render_context_compute_scaled_size (rc, 100, 50, &width, &height);
	g_assert_cmpint (width, ==, 300);
	g_assert_cmpint (height, ==, 60);
	ev_render_context_compute_transformed_size (rc, 100, 50, &width, &height);
	g_assert_cmpint (width, ==, 60);
	g_assert_cmpint (height, ==, 300);
	ev_render_context_compute_scales (rc, 100, 50, &scale_x, &scale_y);
	g_assert_cmpfloat_with_epsilon (scale_x, 3.0, 1e-9);
	g_assert_cmpfloat_with_epsilon (scale_y, 1.2, 1e-9);

	ev_render_context_set_rotation (rc, 0);
	ev_render_context_compute_scaled_size (rc, 100, 50, &width, &height);
	g_assert_cmpint (width, ==, 60);
	g_assert_cmpint (height, ==, 300);

	ev_render_context_set_page (rc, other);
	g_assert_true (rc->page == other);
	g_assert_cmpint (rc->page->index, ==, 5);

	g_object_unref (rc);

	rc = ev_render_context_new (NULL, 0, 1.0);
	g_assert_null (rc->page);
	g_object_unref (rc);

	g_object_unref (page);
	g_object_unref (other);
}

static void
test_image (void)
{
	EvImage *image = ev_image_new (2, 7);
	GdkPixbuf *pixbuf;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *filename = NULL;
	GdkPixbuf *loaded;
	const gchar *uri;

	g_assert_cmpint (ev_image_get_page (image), ==, 2);
	g_assert_cmpint (ev_image_get_id (image), ==, 7);
	g_assert_null (ev_image_get_tmp_uri (image));

	/* Saving and loading the image use gdk-pixbuf */
	if (!ev_test_can_decode_images ()) {
		g_test_skip ("Images cannot be decoded");
		g_object_unref (image);
		return;
	}

	pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 5, 6);
	gdk_pixbuf_fill (pixbuf, 0xff0000ff);

	uri = ev_image_save_tmp (image, pixbuf);
	g_assert_nonnull (uri);
	g_assert_true (g_str_has_prefix (uri, "file://"));
	g_assert_cmpstr (ev_image_get_tmp_uri (image), ==, uri);
	/* Saving again returns the same file */
	g_assert_true (ev_image_save_tmp (image, pixbuf) == uri);

	filename = g_filename_from_uri (uri, NULL, NULL);
	g_assert_true (g_str_has_suffix (filename, ".png"));
	loaded = gdk_pixbuf_new_from_file (filename, &error);
	g_assert_no_error (error);
	g_assert_cmpint (gdk_pixbuf_get_width (loaded), ==, 5);
	g_assert_cmpint (gdk_pixbuf_get_height (loaded), ==, 6);
	g_assert_cmphex (pixbuf_rgb (loaded, 1, 1), ==, RED);
	g_object_unref (loaded);

	/* The temporary file goes away with the image */
	g_object_unref (image);
	g_assert_false (g_file_test (filename, G_FILE_TEST_EXISTS));

	image = ev_image_new_from_pixbuf (pixbuf);
	g_assert_true (ev_image_get_pixbuf (image) == pixbuf);
	g_assert_cmpint (ev_image_get_page (image), ==, 0);
	g_object_unref (image);

	g_object_unref (pixbuf);
}

static void
test_media (void)
{
	EvPage *page = ev_page_new (3);
	EvMedia *media = ev_media_new_for_uri (page, "file:///movie.ogv");

	g_assert_cmpstr (ev_media_get_uri (media), ==, "file:///movie.ogv");
	g_assert_cmpuint (ev_media_get_page_index (media), ==, 3);
	g_assert_false (ev_media_get_show_controls (media));
	ev_media_set_show_controls (media, TRUE);
	g_assert_true (ev_media_get_show_controls (media));

	g_object_unref (media);
	g_object_unref (page);
}

static void
test_transition_effect (void)
{
	EvTransitionEffect *effect;
	EvTransitionEffectType type;
	EvTransitionEffectAlignment alignment;
	EvTransitionEffectDirection direction;
	gdouble duration, scale;
	gint angle;

	effect = ev_transition_effect_new (EV_TRANSITION_EFFECT_SPLIT,
					   "alignment", EV_TRANSITION_ALIGNMENT_VERTICAL,
					   "direction", EV_TRANSITION_DIRECTION_OUTWARD,
					   "duration-real", 1.5,
					   "angle", 90,
					   "scale", 0.5,
					   "rectangular", TRUE,
					   NULL);
	g_object_get (effect,
		      "type", &type,
		      "alignment", &alignment,
		      "direction", &direction,
		      "duration-real", &duration,
		      "angle", &angle,
		      "scale", &scale,
		      NULL);
	g_assert_cmpint (type, ==, EV_TRANSITION_EFFECT_SPLIT);
	g_assert_cmpint (alignment, ==, EV_TRANSITION_ALIGNMENT_VERTICAL);
	g_assert_cmpint (direction, ==, EV_TRANSITION_DIRECTION_OUTWARD);
	g_assert_cmpfloat (duration, ==, 1.5);
	g_assert_cmpint (angle, ==, 90);
	g_assert_cmpfloat (scale, ==, 0.5);
	g_object_unref (effect);

	effect = ev_transition_effect_new (EV_TRANSITION_EFFECT_FADE, NULL);
	g_object_get (effect, "type", &type, "scale", &scale, "duration-real", &duration, NULL);
	g_assert_cmpint (type, ==, EV_TRANSITION_EFFECT_FADE);
	g_assert_cmpfloat (scale, ==, 1.0);
	g_assert_cmpfloat (duration, ==, 0);
	g_object_unref (effect);
}

static void
test_transition_effect_rectangular (void)
{
	if (g_test_subprocess ()) {
		EvTransitionEffect *effect;
		gboolean rectangular = FALSE;

		effect = ev_transition_effect_new (EV_TRANSITION_EFFECT_BOX,
						   "rectangular", TRUE,
						   NULL);
		g_object_get (effect, "rectangular", &rectangular, NULL);
		g_assert_true (rectangular);
		g_object_unref (effect);
		return;
	}

	g_test_trap_subprocess (NULL, 0, 0);
	g_test_trap_assert_passed ();
}

static void
test_mkstemp (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	GFile *file;
	int fd;

	fd = ev_mkstemp ("test.XXXXXX", &name, &error);
	g_assert_no_error (error);
	g_assert_cmpint (fd, >=, 0);
	g_assert_true (g_file_test (name, G_FILE_TEST_IS_REGULAR));
	g_assert_true (g_str_has_prefix (name, g_get_tmp_dir ()));
	g_assert_cmpint (write (fd, "x", 1), ==, 1);
	close (fd);

	file = g_file_new_for_path (name);
	g_assert_true (ev_file_is_temp (file));
	g_object_unref (file);

	/* Only files in Evince's own temporary directory are removed */
	ev_tmp_filename_unlink (name);
	g_assert_false (g_file_test (name, G_FILE_TEST_EXISTS));
	ev_tmp_filename_unlink (NULL);

	file = ev_mkstemp_file ("test-file.XXXXXX", &error);
	g_assert_no_error (error);
	g_assert_nonnull (file);
	g_assert_true (g_file_query_exists (file, NULL));
	ev_tmp_file_unlink (file);
	g_assert_false (g_file_query_exists (file, NULL));
	g_object_unref (file);
	ev_tmp_file_unlink (NULL);

	dir = ev_mkdtemp ("test-dir.XXXXXX", &error);
	g_assert_no_error (error);
	g_assert_true (g_file_test (dir, G_FILE_TEST_IS_DIR));
	g_assert_cmpint (g_rmdir (dir), ==, 0);

	/* A template without XXXXXX is an error */
	fd = ev_mkstemp ("no-template", NULL, &error);
	g_assert_cmpint (fd, ==, -1);
	g_assert_nonnull (error);
	g_clear_error (&error);

	g_assert_null (ev_mkdtemp ("no-template", &error));
	g_assert_nonnull (error);
	g_clear_error (&error);

	file = g_file_new_for_uri ("http://example.com/file.pdf");
	g_assert_false (ev_file_is_temp (file));
	g_object_unref (file);

	path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	file = g_file_new_for_path (path);
	if (!g_str_has_prefix (path, g_get_tmp_dir ()))
		g_assert_false (ev_file_is_temp (file));
	/* Files outside of the temporary directory are never removed */
	ev_tmp_filename_unlink (path);
	g_assert_true (g_file_query_exists (file, NULL));
	g_object_unref (file);
}

static void
test_tmp_uri_unlink (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *uri = NULL;
	GFile *file;

	file = ev_mkstemp_file ("test-uri.XXXXXX", &error);
	g_assert_no_error (error);
	uri = g_file_get_uri (file);

	ev_tmp_uri_unlink (uri);
	g_assert_false (g_file_query_exists (file, NULL));
	ev_tmp_uri_unlink (NULL);

	/* Deleting it twice warns */
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING, "Unable to delete temp file*");
	ev_tmp_uri_unlink (uri);
	g_test_assert_expected_messages ();

	g_object_unref (file);
}

static gchar *
make_tmp_copy (const gchar *data_file)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = ev_test_get_uri (data_file);
	g_autofree gchar *name = NULL;
	gchar *uri;
	int fd;

	fd = ev_mkstemp ("copy.XXXXXX", &name, &error);
	g_assert_no_error (error);
	close (fd);

	uri = g_filename_to_uri (name, NULL, NULL);
	g_assert_true (ev_xfer_uri_simple (source, uri, &error));
	g_assert_no_error (error);

	return uri;
}

static void
assert_same_contents (const gchar *uri_a,
		      const gchar *uri_b)
{
	g_autoptr(GFile) a = g_file_new_for_uri (uri_a);
	g_autoptr(GFile) b = g_file_new_for_uri (uri_b);
	g_autofree gchar *contents_a = NULL;
	g_autofree gchar *contents_b = NULL;
	gsize len_a, len_b;

	g_assert_true (g_file_load_contents (a, NULL, &contents_a, &len_a, NULL, NULL));
	g_assert_true (g_file_load_contents (b, NULL, &contents_b, &len_b, NULL, NULL));
	g_assert_cmpmem (contents_a, len_a, contents_b, len_b);
}

static void
test_xfer_uri (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = ev_test_get_uri ("shapes.ps");
	g_autofree gchar *copy = make_tmp_copy ("shapes.ps");
	g_autofree gchar *missing = ev_test_get_uri ("does-not-exist.ps");
	g_autofree gchar *other = ev_test_get_uri ("3-page.pdf");

	assert_same_contents (source, copy);

	/* Copying over an existing file replaces it */
	g_assert_true (ev_xfer_uri_simple (other, copy, &error));
	g_assert_no_error (error);
	assert_same_contents (other, copy);

	/* A NULL source does nothing */
	g_assert_true (ev_xfer_uri_simple (NULL, copy, &error));
	g_assert_no_error (error);

	g_assert_false (ev_xfer_uri_simple (missing, copy, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
	g_clear_error (&error);

	ev_tmp_uri_unlink (copy);
}

static void
test_mime_type (void)
{
	const struct {
		const gchar *file;
		const gchar *mime_type;
	} files[] = {
		{ "shapes.pdf", "application/pdf" },
		{ "shapes.ps", "application/postscript" },
		{ "shapes.djvu", "image/vnd.djvu" },
		{ "shapes.tiff", "image/tiff" },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *uri = ev_test_get_uri (files[i].file);
		g_autofree gchar *fast = NULL;
		g_autofree gchar *slow = NULL;

		fast = ev_file_get_mime_type (uri, TRUE, &error);
		g_assert_no_error (error);
		/* shared-mime-info may report a subtype, e.g. multipage DjVu */
		g_assert_true (g_str_has_prefix (fast, files[i].mime_type));

		slow = ev_file_get_mime_type (uri, FALSE, &error);
		g_assert_no_error (error);
		g_assert_true (g_str_has_prefix (slow, files[i].mime_type));
	}
}

static void
test_mime_type_errors (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *missing = ev_test_get_uri ("does-not-exist.pdf");

	g_assert_null (ev_file_get_mime_type (missing, TRUE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
	g_clear_error (&error);

	g_assert_null (ev_file_get_mime_type (missing, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
}

static void
test_mime_type_from_fd (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *mime_type = NULL;
	int fd;

	path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	fd = g_open (path, O_RDONLY, 0);
	g_assert_cmpint (fd, >=, 0);
	g_assert_cmpint (lseek (fd, 0, SEEK_SET), ==, 0);

	mime_type = ev_file_get_mime_type_from_fd (fd, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (mime_type, ==, "application/pdf");
	/* The file offset is restored */
	g_assert_cmpint (lseek (fd, 0, SEEK_CUR), ==, 0);
	close (fd);

	/* Pipes cannot seek */
	{
		int fds[2];

		g_assert_cmpint (pipe (fds), ==, 0);
		g_assert_null (ev_file_get_mime_type_from_fd (fds[0], &error));
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
		g_clear_error (&error);
		close (fds[0]);
		close (fds[1]);
	}
}

static void
test_compression (gconstpointer data)
{
	EvCompressionType type = GPOINTER_TO_INT (data);
	const gchar *programs[] = { NULL, "bzip2", "gzip", "xz" };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *program = NULL;
	g_autofree gchar *source = ev_test_get_uri ("shapes.ps");
	g_autofree gchar *compressed = NULL;
	g_autofree gchar *uncompressed = NULL;
	g_autofree gchar *mime_type = NULL;

	program = g_find_program_in_path (programs[type]);
	if (program == NULL) {
		g_test_skip_printf ("%s is not installed", programs[type]);
		return;
	}

	compressed = ev_file_compress (source, type, &error);
	g_assert_no_error (error);
	g_assert_nonnull (compressed);

	mime_type = ev_file_get_mime_type (compressed, FALSE, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (mime_type, !=, "application/postscript");

	uncompressed = ev_file_uncompress (compressed, type, &error);
	g_assert_no_error (error);
	g_assert_nonnull (uncompressed);
	assert_same_contents (source, uncompressed);

	ev_tmp_uri_unlink (compressed);
	ev_tmp_uri_unlink (uncompressed);
}

static void
test_compression_none (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = ev_test_get_uri ("shapes.ps");

	g_assert_null (ev_file_uncompress (source, EV_COMPRESSION_NONE, &error));
	g_assert_no_error (error);
	g_assert_null (ev_file_compress (source, EV_COMPRESSION_NONE, &error));
	g_assert_no_error (error);

	/* Only local files can be uncompressed */
	g_assert_null (ev_file_uncompress ("http://example.com/a.ps.gz",
					   EV_COMPRESSION_GZIP, &error));
	g_assert_nonnull (error);
}

static void
test_uncompress_invalid (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = ev_test_get_uri ("shapes.ps");
	g_autofree gchar *program = g_find_program_in_path ("gzip");
	gchar *result;

	if (program == NULL) {
		g_test_skip ("gzip is not installed");
		return;
	}

	/* shapes.ps is not compressed, so gzip fails */
	result = ev_file_uncompress (source, EV_COMPRESSION_GZIP, &error);
	g_assert_null (result);
	g_assert_nonnull (error);
}

#ifdef G_OS_UNIX
/* As with a full disk: the file was returned as it was, truncated */
static void
test_uncompress_truncated (void)
{
	const rlim_t limits[] = { 1024, 1500 };
	g_autofree gchar *source = ev_test_get_uri ("shapes.pdf");
	g_autofree gchar *compressed = NULL;
	g_autofree gchar *program = g_find_program_in_path ("gzip");
	g_autoptr(GError) error = NULL;
	struct rlimit limit;
	rlim_t old_limit;
	void (*old_handler) (int);
	guint i;

	if (program == NULL) {
		g_test_skip ("gzip is not installed");
		return;
	}

	compressed = ev_file_compress (source, EV_COMPRESSION_GZIP, &error);
	g_assert_no_error (error);

	old_handler = signal (SIGXFSZ, SIG_IGN);
	g_assert_cmpint (getrlimit (RLIMIT_FSIZE, &limit), ==, 0);
	old_limit = limit.rlim_cur;

	for (i = 0; i < G_N_ELEMENTS (limits); i++) {
		g_autofree gchar *uncompressed = NULL;

		limit.rlim_cur = limits[i];
		g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &limit), ==, 0);
		uncompressed = ev_file_uncompress (compressed, EV_COMPRESSION_GZIP, &error);
		limit.rlim_cur = old_limit;
		g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &limit), ==, 0);

		g_assert_null (uncompressed);
		g_assert_nonnull (error);
		g_clear_error (&error);
	}

	signal (SIGXFSZ, old_handler);
	ev_tmp_uri_unlink (compressed);
}
#endif

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libdocument/misc/surface-pixbuf", test_surface_pixbuf);
	g_test_add_func ("/libdocument/misc/pixbuf-from-surface", test_pixbuf_from_surface);
	g_test_add_data_func ("/libdocument/misc/surface-from-pixbuf/alpha",
			      GINT_TO_POINTER (TRUE), test_surface_from_pixbuf);
	g_test_add_data_func ("/libdocument/misc/surface-from-pixbuf/opaque",
			      GINT_TO_POINTER (FALSE), test_surface_from_pixbuf);
	g_test_add_func ("/libdocument/misc/surface-rotate-and-scale", test_surface_rotate_and_scale);
	g_test_add_func ("/libdocument/misc/invert", test_invert);
	g_test_add_func ("/libdocument/misc/format-date", test_format_date);
	g_test_add_func ("/libdocument/document-info/info", test_document_info);
	g_test_add_func ("/libdocument/document-info/copy-no-dates", test_document_info_copy_no_dates);
	g_test_add_func ("/libdocument/document-info/license", test_document_license);
	g_test_add_func ("/libdocument/document-info/xmp", test_xmp);
	g_test_add_func ("/libdocument/document-info/xmp-variants", test_xmp_variants);
	g_test_add_func ("/libdocument/document-info/xmp-pdf-keywords", test_xmp_pdf_keywords);
	g_test_add_func ("/libdocument/document-info/xmp-outdated", test_xmp_outdated);
	g_test_add_func ("/libdocument/document-info/xmp-invalid", test_xmp_invalid);
	g_test_add_func ("/libdocument/render-context/sizes", test_render_context);
	g_test_add_func ("/libdocument/image/image", test_image);
	g_test_add_func ("/libdocument/media/media", test_media);
	g_test_add_func ("/libdocument/transition-effect/properties", test_transition_effect);
	g_test_add_func ("/libdocument/transition-effect/rectangular",
			 test_transition_effect_rectangular);
	g_test_add_func ("/libdocument/file-helpers/mkstemp", test_mkstemp);
	g_test_add_func ("/libdocument/file-helpers/tmp-uri-unlink", test_tmp_uri_unlink);
	g_test_add_func ("/libdocument/file-helpers/xfer-uri", test_xfer_uri);
	g_test_add_func ("/libdocument/file-helpers/mime-type", test_mime_type);
	g_test_add_func ("/libdocument/file-helpers/mime-type-errors", test_mime_type_errors);
	g_test_add_func ("/libdocument/file-helpers/mime-type-from-fd", test_mime_type_from_fd);
	g_test_add_data_func ("/libdocument/file-helpers/compression/bzip2",
			      GINT_TO_POINTER (EV_COMPRESSION_BZIP2), test_compression);
	g_test_add_data_func ("/libdocument/file-helpers/compression/gzip",
			      GINT_TO_POINTER (EV_COMPRESSION_GZIP), test_compression);
	g_test_add_data_func ("/libdocument/file-helpers/compression/xz",
			      GINT_TO_POINTER (EV_COMPRESSION_LZMA), test_compression);
	g_test_add_func ("/libdocument/file-helpers/compression-none", test_compression_none);
	g_test_add_func ("/libdocument/file-helpers/uncompress-invalid", test_uncompress_invalid);
#ifdef G_OS_UNIX
	g_test_add_func ("/libdocument/file-helpers/uncompress-truncated", test_uncompress_truncated);
#endif

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
