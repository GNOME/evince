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

/* Behaviour specific to each backend, see data/README for the documents */

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>

#include "ev-document-private.h"
#include "ev-test-utils.h"

#if defined (__SANITIZE_ADDRESS__)
#define EV_TEST_ASAN 1
#elif defined (__has_feature)
#if __has_feature (address_sanitizer)
#define EV_TEST_ASAN 1
#endif
#endif

#define RED   0xff0000
#define GREEN 0x00ff00
#define BLUE  0x0000ff
#define GREY  0x808080
#define WHITE 0xffffff

static gboolean
skip_unless (gboolean     built,
	     const gchar *backend)
{
	if (!built)
		g_test_skip_printf ("%s backend not built", backend);

	return built;
}

/* The comics backend decodes its pages with gdk-pixbuf */
static gboolean
skip_unless_comics (void)
{
	if (!skip_unless (EV_TEST_HAVE_COMICS, "Comics"))
		return FALSE;

	if (!ev_test_can_decode_images ()) {
		g_test_skip ("Images cannot be decoded");
		return FALSE;
	}

	return TRUE;
}

static gchar *
tmp_filename (const gchar *template)
{
	g_autoptr(GError) error = NULL;
	gchar *filename = NULL;
	gint fd;

	fd = g_file_open_tmp (template, &filename, &error);
	g_assert_no_error (error);
	close (fd);

	return filename;
}

static int
open_test_file (const gchar *filename)
{
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data",
							filename, NULL);
	int fd;

	fd = g_open (path, O_RDONLY | O_CLOEXEC, 0);
	g_assert_cmpint (fd, !=, -1);

	return fd;
}

static void
export_pages (EvDocument           *document,
	      EvFileExporterFormat  format,
	      const gchar          *filename)
{
	EvFileExporter *exporter = EV_FILE_EXPORTER (document);
	EvFileExporterContext fc = { format, filename, 0,
				     ev_document_get_n_pages (document) - 1,
				     200, 300, FALSE, 1 };
	gint i;

	ev_document_doc_mutex_lock ();
	ev_file_exporter_begin (exporter, &fc);
	for (i = fc.first_page; i <= fc.last_page; i++) {
		EvPage *page = ev_document_get_page (document, i);
		EvRenderContext *rc = ev_render_context_new (page, 0, 1.0);

		ev_file_exporter_begin_page (exporter);
		ev_file_exporter_do_page (exporter, rc);
		ev_file_exporter_end_page (exporter);

		g_object_unref (rc);
		g_object_unref (page);
	}
	ev_file_exporter_end (exporter);
	ev_document_doc_mutex_unlock ();
}

/* Exports @filename to PostScript and loads the result with the PS backend */
static void
assert_exports_to_ps (const gchar *filename,
		      gint         n_pages)
{
	EvDocument *document = ev_test_load_document_or_fail (filename);
	g_autofree gchar *output = tmp_filename ("test-ev-formats-XXXXXX.ps");
	g_autofree gchar *uri = g_filename_to_uri (output, NULL, NULL);
	g_autoptr(GError) error = NULL;
	EvFileExporterCapabilities caps;
	EvDocument *exported;

	g_assert_true (EV_IS_FILE_EXPORTER (document));
	caps = ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (document));
	g_assert_true (caps & EV_FILE_EXPORTER_CAN_GENERATE_PS);

	export_pages (document, EV_FILE_FORMAT_PS, output);
	g_object_unref (document);

	exported = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (exported), ==, n_pages);
	g_object_unref (exported);
	g_unlink (output);
}

/* Comics */

static void
assert_comics_order (const gchar *filename)
{
	EvDocument *document = ev_test_load_document_or_fail (filename);
	const guint32 colours[] = { RED, GREEN, GREY, BLUE };
	gdouble width, height;
	gint i;

	/* Natural order; AppleDouble and non-image files are ignored */
	g_assert_cmpint (ev_document_get_n_pages (document), ==, G_N_ELEMENTS (colours));
	g_assert_false (ev_document_is_page_size_uniform (document));

	for (i = 0; i < (gint) G_N_ELEMENTS (colours); i++) {
		cairo_surface_t *surface = ev_test_render_page (document, i, 0, 1.0);

		ev_test_assert_pixel (surface, 5, 5, colours[i]);
		cairo_surface_destroy (surface);
	}

	ev_document_get_page_size (document, 2, &width, &height);
	g_assert_cmpfloat (width, ==, 40);
	g_assert_cmpfloat (height, ==, 60);
	ev_document_get_page_size (document, 3, &width, &height);
	g_assert_cmpfloat (width, ==, 20);
	g_assert_cmpfloat (height, ==, 30);

	/* Going back to an earlier page reopens the archive */
	for (i = G_N_ELEMENTS (colours) - 1; i >= 0; i--) {
		cairo_surface_t *surface = ev_test_render_page (document, i, 0, 0.5);

		ev_test_assert_pixel (surface, 2, 2, colours[i]);
		cairo_surface_destroy (surface);
	}

	g_object_unref (document);
}

static void
test_comics_zip_order (void)
{
	if (skip_unless_comics ())
		assert_comics_order ("test-order.cbz");
}

static void
test_comics_tar_order (void)
{
	if (skip_unless_comics ())
		assert_comics_order ("test-order.cbt");
}

static void
test_comics_rotated (void)
{
	EvDocument *document;
	cairo_surface_t *surface;

	if (!skip_unless_comics ())
		return;

	document = ev_test_load_document_or_fail ("test-order.cbz");
	surface = ev_test_render_page (document, 2, 90, 0.5);
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 30);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 20);
	ev_test_assert_pixel (surface, 15, 10, GREY);
	cairo_surface_destroy (surface);
	g_object_unref (document);
}

static void
test_comics_no_pages (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	if (!skip_unless (EV_TEST_HAVE_COMICS, "Comics"))
		return;

	document = ev_test_load_document ("test-no-pages.cbz", &error);
	g_assert_null (document);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
}

/* The size an entry declares is not allocated up front */
static void
test_comics_huge_size (void)
{
	EvDocument *document;
	EvPage *page;
	EvRenderContext *rc;
	cairo_surface_t *surface;

	if (!skip_unless_comics ())
		return;

	/* libarchive fails the first read of p2.png: it holds less data
	 * than it declares */
	if (!ev_test_loads_in_sandbox ("shapes.cbz"))
		g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
				       "Fatal error reading 'p2.png'*");
	document = ev_test_load_document_or_fail ("test-huge-size.cbz");
	g_test_assert_expected_messages ();

	/* p1.png is read in several blocks */
	surface = ev_test_render_page (document, 0, 0, 1.0);
	ev_test_assert_pixel (surface, 5, 5, RED);
	cairo_surface_destroy (surface);

	page = ev_document_get_page (document, 1);
	rc = ev_render_context_new (page, 0, 1.0);
	if (ev_test_document_is_sandboxed (document))
		g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
				       "Sandboxed rendering of page 1 failed*");
	else
		g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
				       "Fatal error reading 'p2.png'*");
	ev_document_doc_mutex_lock ();
	surface = ev_document_render (document, rc);
	ev_document_doc_mutex_unlock ();
	g_test_assert_expected_messages ();
	g_assert_null (surface);

	g_object_unref (rc);
	g_object_unref (page);
	g_object_unref (document);
}

/* TIFF */

static void
test_tiff_resolution (void)
{
	EvDocument *document;
	cairo_surface_t *surface;
	gdouble width, height;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	/* 200x150 pixels at 72x36 dpi are shown as a 200x300 page */
	document = ev_test_load_document_or_fail ("shapes-aniso.tiff");
	ev_document_get_page_size (document, 0, &width, &height);
	g_assert_cmpfloat (width, ==, 200);
	g_assert_cmpfloat (height, ==, 300);

	surface = ev_test_render_page (document, 0, 0, 1.0);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 300);
	ev_test_assert_pixel (surface, 50, 50, RED);
	ev_test_assert_pixel (surface, 150, 250, BLUE);
	ev_test_assert_pixel (surface, 50, 250, WHITE);
	cairo_surface_destroy (surface);

	g_object_unref (document);
}

static void
test_tiff_thumbnail (void)
{
	EvDocument *document;
	EvPage *page;
	EvRenderContext *rc;
	GdkPixbuf *pixbuf;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	document = ev_test_load_document_or_fail ("shapes.tiff");
	page = ev_document_get_page (document, 1);
	rc = ev_render_context_new (page, 180, 0.5);
	ev_document_doc_mutex_lock ();
	pixbuf = ev_document_get_thumbnail (document, rc);
	ev_document_doc_mutex_unlock ();
	g_assert_nonnull (pixbuf);
	g_assert_cmpint (gdk_pixbuf_get_width (pixbuf), ==, 100);
	g_assert_cmpint (gdk_pixbuf_get_height (pixbuf), ==, 150);
	g_object_unref (pixbuf);
	g_object_unref (rc);
	g_object_unref (page);
	g_object_unref (document);
}

static void
test_tiff_export (void)
{
	if (!skip_unless (EV_TEST_HAVE_TIFF && EV_TEST_HAVE_PS, "TIFF or PostScript"))
		return;

	assert_exports_to_ps ("shapes.tiff", 2);
}

static gchar *
export_tiff_to_string (const gchar *filename)
{
	EvDocument *document = ev_test_load_document_or_fail (filename);
	g_autofree gchar *output = tmp_filename ("test-ev-formats-XXXXXX.ps");
	g_autoptr(GError) error = NULL;
	gchar *contents = NULL;

	export_pages (document, EV_FILE_FORMAT_PS, output);
	g_object_unref (document);

	g_file_get_contents (output, &contents, NULL, &error);
	g_assert_no_error (error);
	g_unlink (output);

	return contents;
}

/* Only the bytes of the image are exported, not what follows them in memory */
static void
test_tiff_export_bad_samples (void)
{
	g_autofree gchar *contents = NULL;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	contents = export_tiff_to_string ("test-bad-samples.tiff");

	/* The three pages without enough samples for their colours are left out */
	g_assert_nonnull (strstr (contents, "%%Page: 3 3\n"));
	g_assert_null (strstr (contents, "%%Page: 4 4\n"));

	g_assert_nonnull (strstr (contents, "\nfalse 3 colorimage\nf00f00ffa0f00f00ffa0\nend\n"));
	g_assert_nonnull (strstr (contents, "\nfalse 4 colorimage\n10203040\nend\n"));
	g_assert_nonnull (strstr (contents, "\nimage\n10\nend\n"));
}

static void
test_tiff_export_huge_strip (void)
{
	g_autofree gchar *contents = NULL;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

#ifdef EV_TEST_ASAN
	g_test_skip ("AddressSanitizer aborts when an allocation fails");
	return;
#endif

	if (ev_test_loads_in_sandbox ("shapes.tiff")) {
		g_autoptr(GError) error = NULL;

		/* The sandbox refuses pages this large */
		g_assert_null (ev_test_load_document ("test-huge-strip.tiff", &error));
		g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
		return;
	}

	contents = export_tiff_to_string ("test-huge-strip.tiff");
	g_assert_nonnull (strstr (contents, "%%Page: 1 1\n"));
}

static void
test_tiff_load_fd (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;
	cairo_surface_t *surface;
	gdouble width, height;
	int fd;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	fd = open_test_file ("shapes.tiff");
	document = ev_document_factory_get_document_for_fd (fd, "image/tiff",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_no_error (error);
	g_assert_nonnull (document);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	ev_document_get_page_size (document, 1, &width, &height);
	g_assert_cmpfloat (width, ==, 200);
	g_assert_cmpfloat (height, ==, 300);

	surface = ev_test_render_page (document, 0, 0, 1.0);
	ev_test_assert_pixel (surface, 50, 50, RED);
	cairo_surface_destroy (surface);

	/* The document owns the descriptor */
	g_object_unref (document);
	g_assert_cmpint (fcntl (fd, F_GETFD), ==, -1);
	g_assert_cmpint (errno, ==, EBADF);
}

/* Also when loading fails */
static void
test_tiff_load_fd_invalid (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;
	int fd;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	fd = open_test_file ("shapes.pdf");
	document = ev_document_factory_get_document_for_fd (fd, "image/tiff",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_null (document);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
	g_assert_cmpint (fcntl (fd, F_GETFD), ==, -1);
	g_assert_cmpint (errno, ==, EBADF);
}

/* Saving copies the file the descriptor refers to */
static void
test_tiff_save_fd (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *saved = NULL;
	gsize expected_len, saved_len;
	EvDocument *document;
	cairo_surface_t *surface;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	document = ev_document_factory_get_document_for_fd (open_test_file ("shapes.tiff"),
							    "image/tiff",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_no_error (error);

	output = tmp_filename ("test-ev-formats-XXXXXX.tiff");
	uri = g_filename_to_uri (output, NULL, NULL);
	g_assert_true (ev_document_save (document, uri, &error));
	g_assert_no_error (error);

	source = g_test_build_filename (G_TEST_DIST, "data", "shapes.tiff", NULL);
	g_assert_true (g_file_get_contents (source, &expected, &expected_len, NULL));
	g_assert_true (g_file_get_contents (output, &saved, &saved_len, NULL));
	g_assert_cmpmem (saved, saved_len, expected, expected_len);

	/* Saving does not disturb reading the document */
	surface = ev_test_render_page (document, 0, 0, 1.0);
	ev_test_assert_pixel (surface, 50, 50, RED);
	cairo_surface_destroy (surface);

	g_object_unref (document);
	g_unlink (output);
}

/* A save that fails does not touch the file it would replace */
static void
test_tiff_save_fd_error (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *contents = NULL;
	EvDocument *document;
	int fd, dir_fd;

	if (!skip_unless (EV_TEST_HAVE_TIFF, "TIFF"))
		return;

	fd = open_test_file ("shapes.tiff");
	document = ev_document_factory_get_document_for_fd (fd, "image/tiff",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_no_error (error);
	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("The sandbox saves from its own copy of the descriptor");
		g_object_unref (document);
		return;
	}

	output = tmp_filename ("test-ev-formats-XXXXXX.tiff");
	uri = g_filename_to_uri (output, NULL, NULL);
	g_assert_true (g_file_set_contents (output, "previous", -1, NULL));

	/* Reading from a directory fails */
	dir_fd = g_open (g_get_tmp_dir (), O_RDONLY, 0);
	g_assert_cmpint (dir_fd, !=, -1);
	g_assert_cmpint (dup2 (dir_fd, fd), ==, fd);
	close (dir_fd);

	g_assert_false (ev_document_save (document, uri, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_IS_DIRECTORY);

	g_assert_true (g_file_get_contents (output, &contents, NULL, NULL));
	g_assert_cmpstr (contents, ==, "previous");

	g_object_unref (document);
	g_unlink (output);
}

/* DjVu */

static void
test_djvu_find (void)
{
	EvDocument *document;
	EvPage *page;
	GList *matches;
	EvFindRectangle *rect;

	if (!skip_unless (EV_TEST_HAVE_DJVU, "DjVu"))
		return;

	document = ev_test_load_document_or_fail ("shapes.djvu");
	g_assert_true (EV_IS_DOCUMENT_FIND (document));

	page = ev_document_get_page (document, 0);
	matches = ev_document_find_find_text (EV_DOCUMENT_FIND (document), page,
					      "page", EV_FIND_DEFAULT);
	g_assert_cmpuint (g_list_length (matches), ==, 1);
	rect = matches->data;
	/* The words are at y = 280..304 pixels from the bottom, at 144 dpi */
	g_assert_cmpfloat (rect->y1, <, rect->y2);
	g_assert_cmpfloat_with_epsilon (rect->y1, 300 - 152, 2);
	g_assert_cmpfloat_with_epsilon (rect->y2, 300 - 140, 2);
	g_list_free_full (matches, (GDestroyNotify) ev_find_rectangle_free);

	matches = ev_document_find_find_text (EV_DOCUMENT_FIND (document), page,
					      "PAGE", EV_FIND_CASE_SENSITIVE);
	g_assert_null (matches);

	matches = ev_document_find_find_text (EV_DOCUMENT_FIND (document), page,
					      "evince", EV_FIND_DEFAULT);
	g_assert_cmpuint (g_list_length (matches), ==, 1);
	g_list_free_full (matches, (GDestroyNotify) ev_find_rectangle_free);
	g_object_unref (page);

	page = ev_document_get_page (document, 1);
	matches = ev_document_find_find_text (EV_DOCUMENT_FIND (document), page,
					      "one", EV_FIND_DEFAULT);
	g_assert_null (matches);
	g_object_unref (page);

	g_object_unref (document);
}

static void
test_djvu_text (void)
{
	EvDocument *document;
	EvPage *page;
	cairo_region_t *region;
	EvRectangle points = { 10, 150, 190, 156 };
	gchar *text;

	if (!skip_unless (EV_TEST_HAVE_DJVU, "DjVu"))
		return;

	document = ev_test_load_document_or_fail ("shapes.djvu");
	page = ev_document_get_page (document, 0);

	region = ev_document_text_get_text_mapping (EV_DOCUMENT_TEXT (document), page);
	g_assert_nonnull (region);
	/* The words are 24 pixels high from y = 280 at 144 dpi, that is
	 * 148..160 points from the top */
	g_assert_true (cairo_region_contains_point (region, 30, 154));
	g_assert_false (cairo_region_contains_point (region, 30, 50));
	cairo_region_destroy (region);

	text = ev_selection_get_selected_text (EV_SELECTION (document), page,
					       EV_SELECTION_STYLE_GLYPH, &points);
	g_assert_nonnull (text);
	g_assert_nonnull (strstr (text, "Evince"));
	g_free (text);

	g_object_unref (page);
	g_object_unref (document);
}

static EvLinkAction *
get_link_action (EvMappingList *list,
		 gdouble        x,
		 gdouble        y)
{
	EvLink *link = ev_mapping_list_get_data (list, x, y);

	g_assert_true (EV_IS_LINK (link));

	return ev_link_get_action (link);
}

static void
test_djvu_outline (void)
{
	EvDocument *document;
	EvDocumentLinks *links;
	GListModel *model, *children;
	EvOutlineItem *item;
	EvLink *link;
	EvLinkDest *dest;

	if (!skip_unless (EV_TEST_HAVE_DJVU, "DjVu"))
		return;

	document = ev_test_load_document_or_fail ("test-links.djvu");
	links = EV_DOCUMENT_LINKS (document);
	g_assert_true (ev_document_links_has_document_links (links));

	model = ev_document_links_get_links_model (links);
	g_assert_nonnull (model);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 3);

	/* "#2" is a page label, as djview does */
	item = g_list_model_get_item (model, 1);
	g_assert_cmpstr (ev_outline_item_get_title (item), ==, "Chapter 2");
	link = ev_outline_item_get_link (item);
	dest = ev_link_action_get_dest (ev_link_get_action (link));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_PAGE_LABEL);
	g_assert_cmpstr (ev_link_dest_get_page_label (dest), ==, "2");
	g_assert_cmpint (ev_document_links_get_link_page (links, link), ==, 1);

	children = ev_outline_item_get_children (item);
	g_assert_cmpuint (g_list_model_get_n_items (children), ==, 1);
	g_object_unref (item);
	item = g_list_model_get_item (children, 0);
	g_assert_cmpstr (ev_outline_item_get_title (item), ==, "Section");
	g_assert_null (ev_outline_item_get_children (item));
	g_object_unref (item);

	/* An entry without a destination has no link */
	item = g_list_model_get_item (model, 2);
	g_assert_cmpstr (ev_outline_item_get_title (item), ==, "No link");
	g_assert_null (ev_outline_item_get_link (item));
	g_object_unref (item);

	g_assert_cmpint (ev_document_links_find_link_page (links, "#2"), ==, 1);

	g_object_unref (model);
	g_object_unref (document);
}

static void
test_djvu_links (void)
{
	EvDocument *document;
	EvDocumentLinks *links;
	EvMappingList *list;
	EvLinkAction *action;
	EvLinkDest *dest;
	EvPage *page;

	if (!skip_unless (EV_TEST_HAVE_DJVU, "DjVu"))
		return;

	document = ev_test_load_document_or_fail ("test-links.djvu");
	links = EV_DOCUMENT_LINKS (document);

	page = ev_document_get_page (document, 0);
	list = ev_document_links_get_links (links, page);
	g_object_unref (page);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 3);

	/* Areas are converted to points from the top left: (240, 400) and
	 * 100x40 pixels at 144 dpi become (120, 80)-(170, 100) */
	action = get_link_action (list, 145, 90);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_EXTERNAL_URI);
	g_assert_cmpstr (ev_link_action_get_uri (action), ==, "https://www.gnome.org/");

	/* Polygons use their bounding box */
	dest = ev_link_action_get_dest (get_link_action (list, 45, 235));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_PAGE_LABEL);
	g_assert_cmpstr (ev_link_dest_get_page_label (dest), ==, "2");

	/* "#+1" on the first page goes to the second one */
	dest = ev_link_action_get_dest (get_link_action (list, 45, 90));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_PAGE);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 1);
	ev_mapping_list_unref (list);

	page = ev_document_get_page (document, 1);
	list = ev_document_links_get_links (links, page);
	g_object_unref (page);
	dest = ev_link_action_get_dest (get_link_action (list, 45, 90));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_PAGE);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 0);
	ev_mapping_list_unref (list);

	g_object_unref (document);
}

static void
test_djvu_no_outline (void)
{
	EvDocument *document;

	if (!skip_unless (EV_TEST_HAVE_DJVU, "DjVu"))
		return;

	document = ev_test_load_document_or_fail ("shapes.djvu");
	g_assert_false (ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document)));
	g_assert_null (ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document)));
	g_object_unref (document);
}

static void
test_djvu_export (void)
{
	if (!skip_unless (EV_TEST_HAVE_DJVU && EV_TEST_HAVE_PS, "DjVu or PostScript"))
		return;

	assert_exports_to_ps ("shapes.djvu", 2);
}

/* PostScript */

static void
test_ps_info (void)
{
	EvDocument *document;
	EvDocumentInfo *info;
	EvDocumentBackendInfo backend = { NULL, NULL };

	if (!skip_unless (EV_TEST_HAVE_PS, "PostScript"))
		return;

	document = ev_test_load_document_or_fail ("shapes.ps");
	info = ev_document_get_info (document);
	g_assert_cmpstr (info->title, ==, "Evince test document");
	g_assert_cmpint (info->n_pages, ==, 2);
	/* The format is the version from the %!PS-Adobe header */
	g_assert_nonnull (strstr (info->format, "PS-Adobe-3.0"));
	g_assert_cmpfloat_with_epsilon (info->paper_width, 200 * 25.4 / 72, 0.5);
	g_assert_cmpfloat_with_epsilon (info->paper_height, 300 * 25.4 / 72, 0.5);

	g_assert_true (ev_document_get_backend_info (document, &backend));
	g_assert_cmpstr (backend.name, ==, "libspectre");

	g_object_unref (document);
}

static void
test_ps_export (void)
{
	EvDocument *document;
	g_autofree gchar *output = NULL;
	g_autofree gchar *uri = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument *exported;

	if (!skip_unless (EV_TEST_HAVE_PS, "PostScript"))
		return;

	assert_exports_to_ps ("shapes.ps", 2);

	if (!EV_TEST_HAVE_PDF)
		return;

	/* Exporting to PDF uses Ghostscript */
	document = ev_test_load_document_or_fail ("shapes.ps");
	g_assert_true (ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (document)) &
		       EV_FILE_EXPORTER_CAN_GENERATE_PDF);
	output = tmp_filename ("test-ev-formats-XXXXXX.pdf");
	export_pages (document, EV_FILE_FORMAT_PDF, output);
	g_object_unref (document);

	uri = g_filename_to_uri (output, NULL, NULL);
	exported = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (exported), ==, 2);
	g_object_unref (exported);
	g_unlink (output);
}

/* XPS */

static void
test_xps_links (void)
{
	EvDocument *document;
	EvDocumentLinks *links;
	EvMappingList *list;
	EvLinkAction *action;
	EvLinkDest *dest;
	EvPage *page;

	if (!skip_unless (EV_TEST_HAVE_XPS, "XPS"))
		return;

	document = ev_test_load_document_or_fail ("test-links.xps");
	links = EV_DOCUMENT_LINKS (document);
	g_assert_false (ev_document_links_has_document_links (links));
	g_assert_null (ev_document_links_get_links_model (links));

	page = ev_document_get_page (document, 0);
	list = ev_document_links_get_links (links, page);
	g_object_unref (page);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);

	action = get_link_action (list, 50, 70);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_GOTO_DEST);
	dest = ev_link_action_get_dest (action);
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_NAMED);
	g_assert_cmpstr (ev_link_dest_get_named_dest (dest), ==, "second");
	g_assert_cmpint (ev_document_links_get_dest_page (links, dest), ==, 1);
	g_assert_cmpint (ev_document_links_find_link_page (links, "second"), ==, 1);

	dest = ev_document_links_find_link_dest (links, "second");
	g_assert_nonnull (dest);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 1);
	g_assert_cmpfloat (ev_link_dest_get_left (dest, NULL), ==, 50);
	g_assert_cmpfloat (ev_link_dest_get_top (dest, NULL), ==, 100);
	g_object_unref (dest);
	g_assert_null (ev_document_links_find_link_dest (links, "missing"));

	action = get_link_action (list, 50, 30);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_EXTERNAL_URI);
	if (g_strcmp0 (ev_link_action_get_uri (action), "https://www.gnome.org/") != 0)
		g_test_incomplete ("libgxps resolves external URIs as paths relative to the "
				   "page, giving \"/Documents/1/Pages/https:/www.gnome.org\"");

	ev_mapping_list_unref (list);
	g_object_unref (document);
}

static void
test_xps_link_without_anchor (void)
{
	if (!skip_unless (EV_TEST_HAVE_XPS, "XPS"))
		return;

	if (g_test_subprocess ()) {
		EvDocument *document = ev_test_load_document_or_fail ("test-links.xps");
		EvPage *page = ev_document_get_page (document, 1);
		EvMappingList *list;

		/* A link to the document itself, without an anchor */
		list = ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page);
		g_assert_cmpuint (ev_mapping_list_length (list), ==, 1);

		ev_mapping_list_unref (list);
		g_object_unref (page);
		g_object_unref (document);
		return;
	}

	g_test_trap_subprocess (NULL, 0, 0);
	g_test_trap_assert_passed ();
	g_test_trap_assert_stderr_unmatched ("*CRITICAL*");
}

static void
test_xps_print (void)
{
	EvDocument *document;
	EvPage *page;
	cairo_surface_t *surface;
	cairo_t *cr;

	if (!skip_unless (EV_TEST_HAVE_XPS, "XPS"))
		return;

	document = ev_test_load_document_or_fail ("shapes.xps");
	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("Documents in the sandbox are printed with the exporter");
		g_object_unref (document);
		return;
	}

	g_assert_true (EV_IS_DOCUMENT_PRINT (document));

	surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 200, 300);
	cr = cairo_create (surface);
	page = ev_document_get_page (document, 0);
	ev_document_doc_mutex_lock ();
	ev_document_print_print_page (EV_DOCUMENT_PRINT (document), page, cr);
	ev_document_doc_mutex_unlock ();
	cairo_destroy (cr);

	ev_test_assert_pixel (surface, 50, 50, RED);
	ev_test_assert_pixel (surface, 150, 50, GREEN);
	cairo_surface_destroy (surface);

	g_object_unref (page);
	g_object_unref (document);
}

/* DVI */

static void
test_dvi_info (void)
{
	EvDocument *document;
	EvDocumentInfo *info;

	if (!skip_unless (EV_TEST_HAVE_DVI, "DVI"))
		return;

	document = ev_test_load_document_or_fail ("shapes.dvi");
	info = ev_document_get_info (document);
	g_assert_nonnull (info);
	g_assert_true (EV_IS_FILE_EXPORTER (document));
	g_object_unref (document);
}

/* dvipdfm must find the figures, which are next to the document */
static void
test_dvi_export_figure (void)
{
	g_autofree gchar *dvipdfm = g_find_program_in_path ("dvipdfm");
	g_autofree gchar *gs = g_find_program_in_path ("gs");
	g_autofree gchar *output = NULL;
	g_autofree gchar *uri = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument *document, *exported;
	cairo_surface_t *surface;

	if (!skip_unless (EV_TEST_HAVE_DVI && EV_TEST_HAVE_PDF, "DVI or PDF"))
		return;
	if (dvipdfm == NULL || gs == NULL) {
		g_test_skip ("dvipdfm or Ghostscript not installed");
		return;
	}

	output = tmp_filename ("test-ev-formats-XXXXXX.pdf");
	uri = g_filename_to_uri (output, NULL, NULL);

	document = ev_test_load_document_or_fail ("test-figure.dvi");
	export_pages (document, EV_FILE_FORMAT_PDF, output);
	g_object_unref (document);

	exported = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	surface = ev_test_render_page (exported, 0, 0, 1.0);
	ev_test_assert_pixel (surface, 72 + 50, 72 + 50, RED);

	cairo_surface_destroy (surface);
	g_object_unref (exported);
	g_unlink (output);
}

/* What dvipdfm wrote before failing must not be printed */
static void
test_dvi_export_failed (void)
{
	const gchar *script = "#!/bin/sh\n"
			      "while [ \"$1\" != -o ]; do shift; done\n"
			      "echo truncated > \"$2\"\n"
			      "exit 1\n";
	g_autofree gchar *path = g_strdup (g_getenv ("PATH"));
	g_autofree gchar *dir = NULL;
	g_autofree gchar *dvipdfm = NULL;
	g_autofree gchar *output = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	if (!skip_unless (EV_TEST_HAVE_DVI, "DVI"))
		return;
	if (ev_test_loads_in_sandbox ("shapes.dvi")) {
		g_test_skip ("The sandbox runs dvipdfm from its own PATH");
		return;
	}

	dir = g_dir_make_tmp ("test-ev-formats-XXXXXX", &error);
	g_assert_no_error (error);
	dvipdfm = g_build_filename (dir, "dvipdfm", NULL);
	g_file_set_contents_full (dvipdfm, script, -1, G_FILE_SET_CONTENTS_NONE, 0700, &error);
	g_assert_no_error (error);
	output = tmp_filename ("test-ev-formats-XXXXXX.pdf");

	document = ev_test_load_document_or_fail ("shapes.dvi");
	g_setenv ("PATH", dir, TRUE);
	g_test_expect_message (NULL, G_LOG_LEVEL_WARNING, "Error: dvipdfm *");
	export_pages (document, EV_FILE_FORMAT_PDF, output);
	g_test_assert_expected_messages ();
	g_setenv ("PATH", path, TRUE);
	g_object_unref (document);

	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

	g_unlink (dvipdfm);
	g_rmdir (dir);
}

/* The documents drawn with other fonts than theirs are marked, so that the
 * window can tell the user */
static void
test_dvi_missing_fonts (void)
{
	const struct {
		const gchar *filename;
		gboolean     missing;
	} tests[] = {
		{ "test-font.dvi", FALSE },
		{ "test-missing-font.dvi", TRUE },
		{ "test-missing-subfont.dvi", TRUE },
	};
	guint i;

	if (!skip_unless (EV_TEST_HAVE_DVI, "DVI"))
		return;

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		EvDocument *document = ev_test_load_document_or_fail (tests[i].filename);

		g_test_message ("%s", tests[i].filename);
		/* The sandbox does not find the fonts of the tests */
		g_assert_cmpint (g_object_get_data (G_OBJECT (document),
						    EV_DOCUMENT_MISSING_FONTS_KEY) != NULL,
				 ==, tests[i].missing || ev_test_document_is_sandboxed (document));
		g_object_unref (document);
	}
}

int
main (int argc, char *argv[])
{
	gchar *fonts_dir;
	int result;

	g_test_init (&argc, &argv, NULL);

	/* Only the TeX fonts of the tests, and do not generate others */
	fonts_dir = g_test_build_filename (G_TEST_DIST, "data", "texfonts", NULL);
	g_setenv ("PKFONTS", fonts_dir, TRUE);
	g_setenv ("VFFONTS", fonts_dir, TRUE);
	g_setenv ("MKTEXPK", "0", TRUE);
	g_free (fonts_dir);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/backends/comics/zip-order", test_comics_zip_order);
	g_test_add_func ("/backends/comics/tar-order", test_comics_tar_order);
	g_test_add_func ("/backends/comics/rotated", test_comics_rotated);
	g_test_add_func ("/backends/comics/no-pages", test_comics_no_pages);
	g_test_add_func ("/backends/comics/huge-size", test_comics_huge_size);
	g_test_add_func ("/backends/tiff/resolution", test_tiff_resolution);
	g_test_add_func ("/backends/tiff/thumbnail", test_tiff_thumbnail);
	g_test_add_func ("/backends/tiff/export", test_tiff_export);
	g_test_add_func ("/backends/tiff/export-bad-samples", test_tiff_export_bad_samples);
	g_test_add_func ("/backends/tiff/export-huge-strip", test_tiff_export_huge_strip);
	g_test_add_func ("/backends/tiff/load-fd", test_tiff_load_fd);
	g_test_add_func ("/backends/tiff/load-fd-invalid", test_tiff_load_fd_invalid);
	g_test_add_func ("/backends/tiff/save-fd", test_tiff_save_fd);
	g_test_add_func ("/backends/tiff/save-fd-error", test_tiff_save_fd_error);
	g_test_add_func ("/backends/djvu/find", test_djvu_find);
	g_test_add_func ("/backends/djvu/text", test_djvu_text);
	g_test_add_func ("/backends/djvu/outline", test_djvu_outline);
	g_test_add_func ("/backends/djvu/links", test_djvu_links);
	g_test_add_func ("/backends/djvu/no-outline", test_djvu_no_outline);
	g_test_add_func ("/backends/djvu/export", test_djvu_export);
	g_test_add_func ("/backends/ps/info", test_ps_info);
	g_test_add_func ("/backends/ps/export", test_ps_export);
	g_test_add_func ("/backends/xps/links", test_xps_links);
	g_test_add_func ("/backends/xps/link-without-anchor", test_xps_link_without_anchor);
	g_test_add_func ("/backends/xps/print", test_xps_print);
	g_test_add_func ("/backends/dvi/info", test_dvi_info);
	g_test_add_func ("/backends/dvi/export-figure", test_dvi_export_figure);
	g_test_add_func ("/backends/dvi/export-failed", test_dvi_export_failed);
	g_test_add_func ("/backends/dvi/missing-fonts", test_dvi_missing_fonts);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
