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

/*
 * Tests for the sandboxed document helper.  The functional tests run
 * twice: with the helper unsandboxed ("none", always available) and
 * sandboxed (bwrap, or flatpak-spawn inside flatpak; skipped when the
 * sandbox cannot be created).  Both must give the same results as
 * loading the document in-process.  The isolation tests run a probe
 * through the same launcher and check that it cannot escape.
 */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <linux/landlock.h>
#include <seccomp.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>

#include <evince-document.h>

/* Exported for the backends, for the alternate names of form fields */
#define EVINCE_COMPILATION
#include "ev-document-private.h"
#include "ev-form-field-private.h"
#undef EVINCE_COMPILATION

#include "ev-sandbox.h"
#include "ev-sandbox-document.h"
#include "ev-sandbox-marshal.h"
#include "ev-sandbox-protocol.h"
#include "ev-sandbox-seccomp.h"
#include "ev-test-utils.h"

/* Rendering must match in-process rendering; allow a little noise
 * from font configuration differences */
#define MAX_CHANNEL_DIFFERENCE   16
#define MAX_DIFFERENT_PIXELS_PCT 0.5

typedef struct {
	const gchar *filename;
	gint         n_pages;
} BackendDocument;

static const BackendDocument backend_documents[] = {
	{ "shapes.pdf", 2 },
	{ "shapes.ps", 2 },
	{ "shapes.djvu", 2 },
	{ "shapes.dvi", 2 },
	{ "shapes.tiff", 2 },
	{ "shapes.cbz", 2 },
	{ "shapes.xps", 2 },
};

static EvSandboxMethod sandbox_method;

static gchar *
get_data_path (const gchar *filename)
{
	return g_test_build_filename (G_TEST_DIST, "data", filename, NULL);
}

static gchar *
get_data_uri (const gchar *filename)
{
	g_autofree gchar *path = get_data_path (filename);

	return g_filename_to_uri (path, NULL, NULL);
}

static gboolean
kernel_has_landlock (void)
{
	return syscall (__NR_landlock_create_ruleset, NULL, 0,
			LANDLOCK_CREATE_RULESET_VERSION) >= 1;
}

/* For CI runners and machines known to support the sandbox: fail
 * instead of skipping */
static gboolean
sandbox_required (void)
{
	return g_getenv ("EV_TEST_SANDBOX_REQUIRED") != NULL;
}

static gboolean
require_method (EvSandboxMethod method)
{
	g_autoptr(GError) error = NULL;

	if (!g_file_test (_ev_sandbox_get_helper_path (), G_FILE_TEST_IS_EXECUTABLE)) {
		g_test_skip ("Document helper not found");
		return FALSE;
	}

	if (!_ev_sandbox_check (method, &error)) {
		g_autofree gchar *message = NULL;

		message = g_strdup_printf ("Sandbox method %s unavailable: %s",
					   _ev_sandbox_method_to_string (method),
					   error->message);
		if (sandbox_required ())
			g_error ("%s", message);
		g_test_skip (message);
		return FALSE;
	}

	if (method != EV_SANDBOX_METHOD_NONE && sandbox_required () && !kernel_has_landlock ())
		g_error ("No Landlock in this kernel: a sandboxed document could modify itself");

	return TRUE;
}

/* Where the kernel has Landlock, the helper must apply it */
static EvSandboxFlags
get_test_flags (void)
{
	return kernel_has_landlock () ? EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK : EV_SANDBOX_FLAGS_NONE;
}

/* Whether the backend for the format of @filename is built and, for the
 * comics backend, gdk-pixbuf can decode its pages */
static gboolean
backend_built (const gchar *filename)
{
	static const struct {
		const gchar *extension;
		gboolean     built;
	} formats[] = {
		{ ".pdf", EV_TEST_HAVE_PDF },
		{ ".ps", EV_TEST_HAVE_PS },
		{ ".djvu", EV_TEST_HAVE_DJVU },
		{ ".dvi", EV_TEST_HAVE_DVI },
		{ ".tiff", EV_TEST_HAVE_TIFF },
		{ ".cbz", EV_TEST_HAVE_COMICS },
		{ ".xps", EV_TEST_HAVE_XPS },
	};
	guint i;

	if (g_str_has_suffix (filename, ".cbz") && !ev_test_can_decode_images ())
		return FALSE;

	for (i = 0; i < G_N_ELEMENTS (formats); i++) {
		if (g_str_has_suffix (filename, formats[i].extension))
			return formats[i].built;
	}

	g_assert_not_reached ();
}

static gboolean
require_backend (const gchar *filename)
{
	if (backend_built (filename))
		return TRUE;

	g_test_skip ("Backend not built, or images cannot be decoded");
	return FALSE;
}

static EvDocument *
load_in_process (const gchar *filename,
		 GError     **error)
{
	g_autofree gchar *uri = get_data_uri (filename);
	EvDocument *document = ev_document_factory_get_document (uri, error);

	/* EV_SANDBOX is cleared by main (): the reference is not a proxy */
	if (document != NULL)
		g_assert_false (g_str_has_prefix (G_OBJECT_TYPE_NAME (document), "EvSandboxDocument"));

	return document;
}

/* The reference of a document: %NULL when its backend is not built, and
 * a failure to load it when it is */
static EvDocument *
load_reference (const gchar *filename)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	if (!backend_built (filename))
		return NULL;

	document = load_in_process (filename, &error);
	g_assert_no_error (error);
	g_assert_nonnull (document);

	return document;
}

/* As the factory does: the proxy has the interfaces of the backend */
static EvDocument *
load_sandboxed (EvSandboxMethod method,
		const gchar    *filename,
		GError        **error)
{
	g_autofree gchar *uri = get_data_uri (filename);
	EvDocument *document;

	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, error);
	if (document == NULL)
		return NULL;

	return _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						EV_DOCUMENT_LOAD_FLAG_NONE, NULL, error);
}

static EvDocument *
load_sandboxed_or_fail (EvSandboxMethod method,
			const gchar    *filename)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	document = load_sandboxed (method, filename, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT (document));

	return document;
}

static cairo_surface_t *
render_page (EvDocument *document,
	     gint        index,
	     gint        rotation,
	     gdouble     scale)
{
	EvRenderContext *rc;
	cairo_surface_t *surface;
	EvPage *page;

	page = ev_document_get_page (document, index);
	rc = ev_render_context_new (page, rotation, scale);
	surface = ev_document_render (document, rc);
	g_object_unref (rc);
	g_object_unref (page);

	return surface;
}

/* Compares two surfaces as ARGB32 images, allowing @max_difference in a
 * channel, and @max_different_pct percent of the pixels to differ more */
static void
assert_surfaces_match_within (cairo_surface_t *expected,
			      cairo_surface_t *actual,
			      gint             max_channel_difference,
			      gdouble          max_different_pct)
{
	cairo_surface_t *images[2];
	gint width, height, i, x, y;
	gsize different = 0;
	gint max_difference = 0;

	g_assert_nonnull (expected);
	g_assert_nonnull (actual);

	width = cairo_image_surface_get_width (expected);
	height = cairo_image_surface_get_height (expected);
	g_assert_cmpint (cairo_image_surface_get_width (actual), ==, width);
	g_assert_cmpint (cairo_image_surface_get_height (actual), ==, height);

	for (i = 0; i < 2; i++) {
		cairo_t *cr;

		images[i] = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
		cr = cairo_create (images[i]);
		cairo_set_source_surface (cr, i == 0 ? expected : actual, 0, 0);
		cairo_set_operator (cr, CAIRO_OPERATOR_SOURCE);
		cairo_paint (cr);
		cairo_destroy (cr);
		cairo_surface_flush (images[i]);
	}

	for (y = 0; y < height; y++) {
		const guint8 *row0, *row1;
		gint stride = cairo_image_surface_get_stride (images[0]);

		row0 = cairo_image_surface_get_data (images[0]) + y * stride;
		row1 = cairo_image_surface_get_data (images[1]) + y * stride;
		for (x = 0; x < width; x++) {
			gint c, pixel_difference = 0;

			for (c = 0; c < 4; c++)
				pixel_difference = MAX (pixel_difference,
							ABS (row0[4 * x + c] - row1[4 * x + c]));
			if (pixel_difference > max_channel_difference)
				different++;
			max_difference = MAX (max_difference, pixel_difference);
		}
	}

	if (max_difference > 0)
		g_test_message ("%" G_GSIZE_FORMAT " pixels differ (max channel difference %d)",
				different, max_difference);
	g_assert_cmpfloat (100.0 * different / ((gdouble) width * height), <=,
			   max_different_pct);

	cairo_surface_destroy (images[0]);
	cairo_surface_destroy (images[1]);
}

static void
assert_surfaces_match (cairo_surface_t *expected,
		       cairo_surface_t *actual)
{
	assert_surfaces_match_within (expected, actual, MAX_CHANNEL_DIFFERENCE,
				      MAX_DIFFERENT_PIXELS_PCT);
}

static void
test_load (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *document;
	EvDocument *reference;
	gint i;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "4-page.pdf");
	reference = load_in_process ("4-page.pdf", NULL);
	g_assert_nonnull (reference);

	g_assert_cmpstr (_ev_sandbox_document_get_backend (EV_SANDBOX_DOCUMENT (document)),
			 ==, G_OBJECT_TYPE_NAME (reference));
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 4);
	g_assert_cmpint (ev_document_is_page_size_uniform (document), ==,
			 ev_document_is_page_size_uniform (reference));

	for (i = 0; i < 4; i++) {
		gdouble w1, h1, w2, h2;

		ev_document_get_page_size (reference, i, &w1, &h1);
		ev_document_get_page_size (document, i, &w2, &h2);
		g_assert_cmpfloat (w1, ==, w2);
		g_assert_cmpfloat (h1, ==, h2);
	}

	g_assert_cmpstr (ev_document_get_title (document), ==, ev_document_get_title (reference));

	g_object_unref (reference);
	g_object_unref (document);
}

static void
test_page_text (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *document;
	gint i;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "4-page.pdf");
	g_assert_true (EV_IS_DOCUMENT_TEXT (document));

	for (i = 0; i < ev_document_get_n_pages (document); i++) {
		g_autofree gchar *expected = g_strdup_printf ("%d", i + 1);
		g_autofree gchar *text = NULL;
		EvPage *page;

		page = ev_document_get_page (document, i);
		text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page);
		g_object_unref (page);

		g_assert_nonnull (text);
		g_assert_cmpstr (g_strstrip (text), ==, expected);
	}

	g_object_unref (document);
}

static void
test_page_labels (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	const gchar *expected[] = { "i", "ii", "I", "II", "III" };
	EvDocument *document;
	guint i;

	if (!require_method (method) || !require_backend ("test-page-labels.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "test-page-labels.pdf");

	g_assert_cmpint (ev_document_get_n_pages (document), ==, G_N_ELEMENTS (expected));
	g_assert_true (ev_document_has_text_page_labels (document));

	for (i = 0; i < G_N_ELEMENTS (expected); i++) {
		g_autofree gchar *label = ev_document_get_page_label (document, i);

		g_assert_cmpstr (label, ==, expected[i]);
	}

	g_object_unref (document);
}

/* Documents without labels (or with the labels of every page equal to
 * its number) have none in the proxy either, as in-process */
static void
test_page_labels_unlabeled (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	const gchar *files[G_N_ELEMENTS (backend_documents) + 1];
	guint i, n_tested = 0;

	if (!require_method (method))
		return;

	files[0] = "4-page.pdf";
	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++)
		files[i + 1] = backend_documents[i].filename;

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autoptr(GError) error = NULL;
		EvDocument *document;
		EvDocument *reference;
		gint page;

		reference = load_reference (files[i]);
		if (reference == NULL)
			continue;

		document = load_sandboxed (method, files[i], &error);
		g_assert_no_error (error);

		g_test_message ("%s: labels %d, longest %d", files[i],
				ev_document_has_text_page_labels (reference),
				ev_document_get_max_label_len (reference));
		g_assert_cmpint (ev_document_has_text_page_labels (document), ==,
				 ev_document_has_text_page_labels (reference));
		g_assert_cmpint (ev_document_get_max_label_len (document), ==,
				 ev_document_get_max_label_len (reference));
		for (page = 0; page < ev_document_get_n_pages (reference); page++) {
			g_autofree gchar *expected = ev_document_get_page_label (reference, page);
			g_autofree gchar *label = ev_document_get_page_label (document, page);

			g_assert_cmpstr (label, ==, expected);
		}

		g_object_unref (reference);
		g_object_unref (document);
		n_tested++;
	}

	if (n_tested == 0)
		g_test_skip ("Backends not built");
}

static void
test_password (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *uri = get_data_uri ("test-password.pdf");
	EvDocument *document;

	if (!require_method (method) || !require_backend ("test-password.pdf"))
		return;

	/* Same sequence as EvJobLoad and the password dialog */
	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);

	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_assert_nonnull (document);
	g_assert_true (EV_IS_DOCUMENT_SECURITY (document));
	g_clear_error (&error);

	ev_document_security_set_password (EV_DOCUMENT_SECURITY (document), "wrong");
	g_assert_false (ev_document_load (document, uri, &error));
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_clear_error (&error);

	ev_document_security_set_password (EV_DOCUMENT_SECURITY (document), "evince");
	g_assert_true (ev_document_load (document, uri, &error));
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);

	g_object_unref (document);
}

static void
test_render (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	static const struct {
		gint    page;
		gint    rotation;
		gdouble scale;
	} cases[] = {
		{ 0, 0, 1.0 },
		{ 1, 0, 1.0 },
		{ 3, 0, 1.0 },
		{ 0, 90, 1.5 },
		{ 2, 180, 0.5 },
		{ 1, 270, 2.0 },
	};
	EvDocument *document;
	EvDocument *reference;
	guint i;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "4-page.pdf");
	reference = load_in_process ("4-page.pdf", NULL);
	g_assert_nonnull (reference);

	for (i = 0; i < G_N_ELEMENTS (cases); i++) {
		cairo_surface_t *expected, *actual;

		expected = render_page (reference, cases[i].page, cases[i].rotation, cases[i].scale);
		actual = render_page (document, cases[i].page, cases[i].rotation, cases[i].scale);

		assert_surfaces_match (expected, actual);

		cairo_surface_destroy (expected);
		cairo_surface_destroy (actual);
	}

	g_object_unref (reference);
	g_object_unref (document);
}

/* Backends without load_fd() get the document through /proc/self/fd */
static void
test_backends (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint i, n_tested = 0;

	if (!require_method (method))
		return;

	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++) {
		const BackendDocument *doc = &backend_documents[i];
		g_autoptr(GError) error = NULL;
		cairo_surface_t *expected, *actual;
		EvDocument *document;
		EvDocument *reference;

		reference = load_reference (doc->filename);
		if (reference == NULL) {
			g_test_message ("%s: backend not built", doc->filename);
			continue;
		}

		document = load_sandboxed (method, doc->filename, &error);
		g_assert_no_error (error);
		g_assert_cmpstr (_ev_sandbox_document_get_backend (EV_SANDBOX_DOCUMENT (document)),
				 ==, G_OBJECT_TYPE_NAME (reference));
		g_assert_cmpint (ev_document_get_n_pages (document), ==, doc->n_pages);

		expected = render_page (reference, 0, 0, 1.0);
		actual = render_page (document, 0, 0, 1.0);
		assert_surfaces_match (expected, actual);
		cairo_surface_destroy (expected);
		cairo_surface_destroy (actual);

		g_object_unref (document);
		g_object_unref (reference);
		n_tested++;
	}

	g_test_message ("%u backends tested", n_tested);
	g_assert_cmpuint (n_tested, >, 0);
}

/* Interfaces that the proxy implements when the backend does */
static GType (* const proxied_interfaces[]) (void) = {
	ev_document_security_get_type,
	ev_document_text_get_type,
	ev_document_links_get_type,
	ev_document_find_get_type,
	ev_selection_get_type,
	ev_document_attachments_get_type,
	ev_document_images_get_type,
	ev_document_layers_get_type,
	ev_document_fonts_get_type,
	ev_document_transition_get_type,
	ev_file_exporter_get_type,
	ev_document_annotations_get_type,
	ev_document_forms_get_type,
};

/* Not yet: the proxy must not claim them */
static GType (* const unproxied_interfaces[]) (void) = {
	ev_document_media_get_type,
	ev_document_print_get_type,
};

/* Optional methods that callers test for NULL; those not proxied yet
 * must be missing from the proxy */
static const struct {
	GType      (*get_type) (void);
	gsize        offset;
	const gchar *name;
	gboolean     proxied;
} optional_methods[] = {
	{ ev_document_text_get_type, G_STRUCT_OFFSET (EvDocumentTextInterface, get_text), "get_text", TRUE },
	{ ev_document_text_get_type, G_STRUCT_OFFSET (EvDocumentTextInterface, get_text_mapping), "get_text_mapping", TRUE },
	{ ev_document_text_get_type, G_STRUCT_OFFSET (EvDocumentTextInterface, get_text_layout), "get_text_layout", TRUE },
	{ ev_document_text_get_type, G_STRUCT_OFFSET (EvDocumentTextInterface, get_text_attrs), "get_text_attrs", TRUE },
	{ ev_document_find_get_type, G_STRUCT_OFFSET (EvDocumentFindInterface, find_text), "find_text", TRUE },
	{ ev_document_find_get_type, G_STRUCT_OFFSET (EvDocumentFindInterface, get_supported_options), "get_supported_options", TRUE },
	{ ev_selection_get_type, G_STRUCT_OFFSET (EvSelectionInterface, render_selection), "render_selection", TRUE },
	{ ev_selection_get_type, G_STRUCT_OFFSET (EvSelectionInterface, get_selection_region), "get_selection_region", TRUE },
	{ ev_document_annotations_get_type, G_STRUCT_OFFSET (EvDocumentAnnotationsInterface, add_annotation), "add_annotation", TRUE },
	{ ev_document_annotations_get_type, G_STRUCT_OFFSET (EvDocumentAnnotationsInterface, remove_annotation), "remove_annotation", TRUE },
	{ ev_document_annotations_get_type, G_STRUCT_OFFSET (EvDocumentAnnotationsInterface, over_markup), "over_markup", TRUE },
	{ ev_document_forms_get_type, G_STRUCT_OFFSET (EvDocumentFormsInterface, reset_form), "reset_form", TRUE },
};

static gboolean
has_method (EvDocument *document,
	    GType       iface_type,
	    gsize       offset)
{
	gpointer vtable = g_type_interface_peek (G_OBJECT_GET_CLASS (document), iface_type);

	return vtable != NULL && G_STRUCT_MEMBER (gpointer, vtable, offset) != NULL;
}

/* The proxy's type answers EV_IS_DOCUMENT_TEXT() and the like as the
 * backend's type does, for every backend */
static void
test_interfaces (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint i, j, n_tested = 0;

	if (!require_method (method))
		return;

	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++) {
		const BackendDocument *doc = &backend_documents[i];
		g_autoptr(GError) error = NULL;
		EvDocument *document;
		EvDocument *reference;

		reference = load_reference (doc->filename);
		if (reference == NULL)
			continue;

		document = load_sandboxed (method, doc->filename, &error);
		g_assert_no_error (error);
		g_assert_true (G_OBJECT_TYPE (document) != EV_TYPE_SANDBOX_DOCUMENT);
		g_assert_true (EV_IS_SANDBOX_DOCUMENT (document));

		for (j = 0; j < G_N_ELEMENTS (proxied_interfaces); j++) {
			GType type = proxied_interfaces[j] ();

			g_test_message ("%s: %s %d", doc->filename, g_type_name (type),
					g_type_is_a (G_OBJECT_TYPE (reference), type));
			g_assert_cmpint (g_type_is_a (G_OBJECT_TYPE (document), type), ==,
					 g_type_is_a (G_OBJECT_TYPE (reference), type));
		}
		for (j = 0; j < G_N_ELEMENTS (unproxied_interfaces); j++)
			g_assert_false (g_type_is_a (G_OBJECT_TYPE (document), unproxied_interfaces[j] ()));

		for (j = 0; j < G_N_ELEMENTS (optional_methods); j++) {
			GType type = optional_methods[j].get_type ();

			if (!g_type_is_a (G_OBJECT_TYPE (document), type))
				continue;
			g_test_message ("%s: %s.%s", doc->filename, g_type_name (type),
					optional_methods[j].name);
			if (optional_methods[j].proxied)
				g_assert_cmpint (has_method (document, type, optional_methods[j].offset), ==,
						 has_method (reference, type, optional_methods[j].offset));
			else
				g_assert_false (has_method (document, type, optional_methods[j].offset));
		}

		/* One type per set of interfaces */
		{
			EvDocument *other = load_sandboxed (method, doc->filename, &error);

			g_assert_no_error (error);
			g_assert_true (G_OBJECT_TYPE (other) == G_OBJECT_TYPE (document));
			g_object_unref (other);
		}

		g_object_unref (document);
		g_object_unref (reference);
		n_tested++;
	}

	g_assert_cmpuint (n_tested, >, 0);
}

/* As EvPrintOperationExport does, with one page per sheet */
static void
export_document (EvDocument          *document,
		 EvFileExporterFormat format,
		 const gchar         *filename)
{
	EvFileExporter *exporter = EV_FILE_EXPORTER (document);
	EvFileExporterContext fc = { 0, };
	gint i, n_pages = ev_document_get_n_pages (document);

	fc.format = format;
	fc.filename = filename;
	fc.last_page = n_pages - 1;
	ev_document_get_page_size (document, 0, &fc.paper_width, &fc.paper_height);
	fc.pages_per_sheet = 1;

	ev_file_exporter_begin (exporter, &fc);
	for (i = 0; i < n_pages; i++) {
		EvPage *page = ev_document_get_page (document, i);
		EvRenderContext *rc = ev_render_context_new (page, 0, 1.0);

		ev_file_exporter_begin_page (exporter);
		ev_file_exporter_do_page (exporter, rc);
		ev_file_exporter_end_page (exporter);
		g_object_unref (rc);
		g_object_unref (page);
	}
	ev_file_exporter_end (exporter);
}

static goffset
get_file_size (const gchar *path)
{
	GStatBuf statbuf;

	return g_stat (path, &statbuf) == 0 ? statbuf.st_size : -1;
}

/* The backends that can print, except DVI without dvipdfm */
static gboolean
can_export (EvDocument  *document,
	    const gchar *filename)
{
	g_autofree gchar *dvipdfm = g_find_program_in_path ("dvipdfm");

	return EV_IS_FILE_EXPORTER (document) &&
		(dvipdfm != NULL || !g_str_has_suffix (filename, ".dvi"));
}

/* An export that was cancelled has no end: the next one starts again */
static void
test_export_cancelled (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	EvFileExporterContext fc = { EV_FILE_FORMAT_PDF, NULL, 0, 1, 200, 300, FALSE, 1 };
	EvDocument *document, *exported;
	EvPage *page;
	EvRenderContext *rc;
	gint fd;

	if (!require_method (method) || !require_backend ("shapes.pdf"))
		return;

	fd = g_file_open_tmp ("ev-sandbox-export-XXXXXX", &path, &error);
	g_assert_no_error (error);
	close (fd);
	uri = g_filename_to_uri (path, NULL, NULL);

	document = load_sandboxed_or_fail (method, "shapes.pdf");
	page = ev_document_get_page (document, 0);
	rc = ev_render_context_new (page, 0, 1.0);
	fc.filename = path;
	ev_file_exporter_begin (EV_FILE_EXPORTER (document), &fc);
	ev_file_exporter_begin_page (EV_FILE_EXPORTER (document));
	ev_file_exporter_do_page (EV_FILE_EXPORTER (document), rc);
	g_object_unref (rc);
	g_object_unref (page);
	g_assert_cmpint (get_file_size (path), ==, 0);

	export_document (document, EV_FILE_FORMAT_PDF, path);
	g_object_unref (document);

	exported = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (exported), ==, 2);
	g_object_unref (exported);
	g_unlink (path);
}

/* The helper exports the same document as the backend in process */
static void
test_export (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *tmp_dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *reference_path = NULL;
	g_autofree gchar *reference_uri = NULL;
	guint i, n_tested = 0;

	if (!require_method (method))
		return;

	tmp_dir = g_dir_make_tmp ("ev-sandbox-export-XXXXXX", &error);
	g_assert_no_error (error);
	path = g_build_filename (tmp_dir, "sandboxed", NULL);
	uri = g_filename_to_uri (path, NULL, NULL);
	reference_path = g_build_filename (tmp_dir, "in-process", NULL);
	reference_uri = g_filename_to_uri (reference_path, NULL, NULL);

	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++) {
		const gchar *filename = backend_documents[i].filename;
		EvDocument *document, *reference;
		EvDocument *exported, *exported_reference;
		EvFileExporterCapabilities caps;
		EvFileExporterFormat format;
		gint page;

		reference = load_in_process (filename, NULL);
		if (reference == NULL || !can_export (reference, filename)) {
			g_clear_object (&reference);
			continue;
		}
		document = load_sandboxed_or_fail (method, filename);

		caps = ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (reference));
		g_assert_cmpint (ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (document)), ==, caps);
		format = caps & EV_FILE_EXPORTER_CAN_GENERATE_PDF ? EV_FILE_FORMAT_PDF : EV_FILE_FORMAT_PS;

		export_document (reference, format, reference_path);
		export_document (document, format, path);
		g_test_message ("%s: %" G_GOFFSET_FORMAT " bytes, in process %" G_GOFFSET_FORMAT, filename,
				get_file_size (path), get_file_size (reference_path));
		g_assert_cmpint (get_file_size (path), >, 0);
		g_object_unref (reference);
		g_object_unref (document);

		/* If the backend for the format was built */
		exported_reference = ev_document_factory_get_document (reference_uri, NULL);
		if (exported_reference != NULL) {
			exported = ev_document_factory_get_document (uri, &error);
			g_assert_no_error (error);
			g_assert_cmpint (ev_document_get_n_pages (exported), ==, 2);
			for (page = 0; page < 2; page++) {
				cairo_surface_t *expected = render_page (exported_reference, page, 0, 1.0);
				cairo_surface_t *actual = render_page (exported, page, 0, 1.0);

				assert_surfaces_match (expected, actual);
				cairo_surface_destroy (expected);
				cairo_surface_destroy (actual);
			}
			g_object_unref (exported);
			g_object_unref (exported_reference);
		}

		g_unlink (path);
		g_unlink (reference_path);
		n_tested++;
	}

	g_rmdir (tmp_dir);
	g_test_message ("%u backends tested", n_tested);
	g_assert_cmpuint (n_tested, >, 0);
}

/* ev_link_new() and ev_link_action_new_dest() take a reference of their
 * argument; these drop the caller's */
static EvLink *
link_new (const gchar  *title,
	  EvLinkAction *action)
{
	EvLink *link = ev_link_new (title, action);

	g_object_unref (action);
	return link;
}

static EvLinkAction *
action_new_dest (EvLinkDest *dest)
{
	EvLinkAction *action = ev_link_action_new_dest (dest);

	g_object_unref (dest);
	return action;
}

/* Radio button groups are ids that the backend makes from pointers:
 * only whether a layer has one can be compared across processes */
static void
assert_layers_equal (EvLayer *expected,
		     EvLayer *actual)
{
	g_assert_true (EV_IS_LAYER (actual));
	g_assert_cmpint (ev_layer_is_parent (actual), ==, ev_layer_is_parent (expected));
	g_assert_cmpint (ev_layer_get_rb_group (actual) != 0, ==, ev_layer_get_rb_group (expected) != 0);
}

/* What EvView does when a layers-state link is followed */
static void
follow_layers_link (EvDocument   *document,
		    EvLinkAction *action)
{
	EvDocumentLayers *document_layers = EV_DOCUMENT_LAYERS (document);
	GList *l;

	for (l = ev_link_action_get_show_list (action); l != NULL; l = l->next)
		ev_document_layers_show_layer (document_layers, l->data);
	for (l = ev_link_action_get_hide_list (action); l != NULL; l = l->next)
		ev_document_layers_hide_layer (document_layers, l->data);
	for (l = ev_link_action_get_toggle_list (action); l != NULL; l = l->next) {
		if (ev_document_layers_layer_is_visible (document_layers, l->data))
			ev_document_layers_hide_layer (document_layers, l->data);
		else
			ev_document_layers_show_layer (document_layers, l->data);
	}
}

static void
assert_layer_lists_equal (GList *expected,
			  GList *actual)
{
	g_assert_cmpuint (g_list_length (actual), ==, g_list_length (expected));
	for (; expected != NULL; expected = expected->next, actual = actual->next)
		assert_layers_equal (expected->data, actual->data);
}

static void
assert_links_equal (EvLink *expected,
		    EvLink *actual)
{
	EvLinkAction *expected_action, *actual_action;

	if (expected == NULL || actual == NULL) {
		g_assert_true (expected == actual);
		return;
	}

	g_assert_cmpstr (ev_link_get_title (actual), ==, ev_link_get_title (expected));
	expected_action = ev_link_get_action (expected);
	actual_action = ev_link_get_action (actual);
	if (expected_action == NULL || actual_action == NULL) {
		g_assert_true (expected_action == actual_action);
		return;
	}
	g_assert_cmpint (ev_link_action_get_action_type (actual_action), ==,
			 ev_link_action_get_action_type (expected_action));
	if (ev_link_action_get_action_type (expected_action) == EV_LINK_ACTION_TYPE_LAYERS_STATE) {
		/* Not compared by ev_link_action_equal() */
		assert_layer_lists_equal (ev_link_action_get_show_list (expected_action),
					  ev_link_action_get_show_list (actual_action));
		assert_layer_lists_equal (ev_link_action_get_hide_list (expected_action),
					  ev_link_action_get_hide_list (actual_action));
		assert_layer_lists_equal (ev_link_action_get_toggle_list (expected_action),
					  ev_link_action_get_toggle_list (actual_action));
		return;
	}
	g_assert_true (ev_link_action_equal (expected_action, actual_action));
	g_assert_cmpstr (ev_link_action_get_name (actual_action), ==,
			 ev_link_action_get_name (expected_action));
	if (ev_link_action_get_dest (expected_action) != NULL) {
		EvLinkDest *a = ev_link_action_get_dest (expected_action);
		EvLinkDest *b = ev_link_action_get_dest (actual_action);

		g_assert_nonnull (b);
		g_assert_true (ev_link_dest_equal (a, b));
		g_assert_cmpfloat (ev_link_dest_get_bottom (a), ==, ev_link_dest_get_bottom (b));
		g_assert_cmpfloat (ev_link_dest_get_right (a), ==, ev_link_dest_get_right (b));
		g_assert_cmpstr (ev_link_dest_get_page_label (a), ==, ev_link_dest_get_page_label (b));
	}
}

static void
assert_link_models_equal (GListModel *expected,
			  GListModel *actual,
			  guint      *n_items)
{
	guint i, n;

	g_assert_cmpint (expected == NULL, ==, actual == NULL);
	if (expected == NULL)
		return;

	n = g_list_model_get_n_items (expected);
	g_assert_cmpuint (g_list_model_get_n_items (actual), ==, n);
	for (i = 0; i < n; i++) {
		g_autoptr(EvOutlineItem) a = g_list_model_get_item (expected, i);
		g_autoptr(EvOutlineItem) b = g_list_model_get_item (actual, i);

		g_assert_cmpstr (ev_outline_item_get_title (b), ==, ev_outline_item_get_title (a));
		g_assert_cmpint (ev_outline_item_get_expand (b), ==, ev_outline_item_get_expand (a));
		g_assert_cmpstr (ev_outline_item_get_page_label (b), ==, ev_outline_item_get_page_label (a));
		assert_links_equal (ev_outline_item_get_link (a), ev_outline_item_get_link (b));
		(*n_items)++;

		assert_link_models_equal (ev_outline_item_get_children (a),
					  ev_outline_item_get_children (b), n_items);
	}
}

/* The kinds of link actions seen by assert_document_links_equal() */
static guint seen_action_types;

static void
assert_document_links_equal (EvDocument *reference,
			     EvDocument *document,
			     guint      *n_outline_items,
			     guint      *n_links)
{
	EvDocumentLinks *expected = EV_DOCUMENT_LINKS (reference);
	EvDocumentLinks *actual = EV_DOCUMENT_LINKS (document);
	gint i;

	g_assert_cmpint (ev_document_links_has_document_links (actual), ==,
			 ev_document_links_has_document_links (expected));

	if (ev_document_links_has_document_links (expected)) {
		g_autoptr(GListModel) model_a = ev_document_links_get_links_model (expected);
		g_autoptr(GListModel) model_b = ev_document_links_get_links_model (actual);

		g_assert_nonnull (model_b);
		assert_link_models_equal (model_a, model_b, n_outline_items);
	}

	for (i = 0; i < ev_document_get_n_pages (reference); i++) {
		EvPage *page_a = ev_document_get_page (reference, i);
		EvPage *page_b = ev_document_get_page (document, i);
		EvMappingList *list_a = ev_document_links_get_links (expected, page_a);
		EvMappingList *list_b = ev_document_links_get_links (actual, page_b);
		guint j;

		g_assert_nonnull (list_b);
		g_assert_cmpuint (ev_mapping_list_get_page (list_b), ==, i);
		g_assert_cmpuint (ev_mapping_list_length (list_b), ==,
				  list_a ? ev_mapping_list_length (list_a) : 0);
		for (j = 0; list_a != NULL && j < ev_mapping_list_length (list_a); j++) {
			EvMapping *a = ev_mapping_list_nth (list_a, j);
			EvMapping *b = ev_mapping_list_nth (list_b, j);

			g_assert_cmpfloat (a->area.x1, ==, b->area.x1);
			g_assert_cmpfloat (a->area.y1, ==, b->area.y1);
			g_assert_cmpfloat (a->area.x2, ==, b->area.x2);
			g_assert_cmpfloat (a->area.y2, ==, b->area.y2);
			assert_links_equal (a->data, b->data);
			if (n_links != NULL && ev_link_get_action (b->data) != NULL)
				seen_action_types |= 1 << ev_link_action_get_action_type (ev_link_get_action (b->data));
			/* What EvView does to follow it */
			g_assert_cmpint (ev_document_links_get_link_page (actual, b->data), ==,
					 ev_document_links_get_link_page (expected, a->data));
			(*n_links)++;
		}

		if (list_a != NULL)
			ev_mapping_list_unref (list_a);
		ev_mapping_list_unref (list_b);
		g_object_unref (page_a);
		g_object_unref (page_b);
	}
}

/* Outline, links of each kind, named destinations */
static void
test_links (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	static const gchar *names[] = { "target", "section.1", "subsection.1.1", "page.2",
					"does-not-exist", "" };
	EvDocument *document;
	EvDocument *reference;
	guint i, n_outline_items = 0, n_links = 0;

	if (!require_method (method) || !require_backend ("links.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "links.pdf");
	reference = load_in_process ("links.pdf", NULL);
	g_assert_nonnull (reference);
	g_assert_true (EV_IS_DOCUMENT_LINKS (document));

	seen_action_types = 0;
	assert_document_links_equal (reference, document, &n_outline_items, &n_links);
	g_test_message ("%u outline items, %u links", n_outline_items, n_links);
	g_assert_cmpuint (n_outline_items, >=, 5);
	g_assert_cmpuint (n_links, >=, 5);
	g_assert_cmphex (seen_action_types, ==,
			 1 << EV_LINK_ACTION_TYPE_GOTO_DEST | 1 << EV_LINK_ACTION_TYPE_GOTO_REMOTE |
			 1 << EV_LINK_ACTION_TYPE_EXTERNAL_URI | 1 << EV_LINK_ACTION_TYPE_LAUNCH);

	for (i = 0; i < G_N_ELEMENTS (names); i++) {
		EvLinkDest *a = ev_document_links_find_link_dest (EV_DOCUMENT_LINKS (reference), names[i]);
		EvLinkDest *b = ev_document_links_find_link_dest (EV_DOCUMENT_LINKS (document), names[i]);

		g_test_message ("%s: page %d", names[i],
				ev_document_links_find_link_page (EV_DOCUMENT_LINKS (reference), names[i]));
		if (a == NULL) {
			g_assert_null (b);
		} else {
			g_assert_nonnull (b);
			g_assert_true (ev_link_dest_equal (a, b));
		}
		g_clear_object (&a);
		g_clear_object (&b);

		/* Twice: the second answer may come from the cache */
		g_assert_cmpint (ev_document_links_find_link_page (EV_DOCUMENT_LINKS (document), names[i]), ==,
				 ev_document_links_find_link_page (EV_DOCUMENT_LINKS (reference), names[i]));
		g_assert_cmpint (ev_document_links_find_link_page (EV_DOCUMENT_LINKS (document), names[i]), ==,
				 ev_document_links_find_link_page (EV_DOCUMENT_LINKS (reference), names[i]));
	}

	g_object_unref (reference);
	g_object_unref (document);
}

/* Every backend that has links answers as in-process */
static void
test_backend_links (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint i, n_tested = 0;

	if (!require_method (method))
		return;

	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++) {
		g_autoptr(GError) error = NULL;
		EvDocument *document;
		EvDocument *reference;
		guint n_outline_items = 0, n_links = 0;

		reference = load_reference (backend_documents[i].filename);
		if (reference == NULL || !EV_IS_DOCUMENT_LINKS (reference)) {
			g_clear_object (&reference);
			continue;
		}

		document = load_sandboxed (method, backend_documents[i].filename, &error);
		g_assert_no_error (error);
		assert_document_links_equal (reference, document, &n_outline_items, &n_links);
		g_test_message ("%s: %u outline items, %u links", backend_documents[i].filename,
				n_outline_items, n_links);

		g_object_unref (reference);
		g_object_unref (document);
		n_tested++;
	}

	g_assert_cmpuint (n_tested, >, 0);
}

static void
assert_find_results_equal (GList    *expected,
			   GList    *actual,
			   gboolean  extended)
{
	g_assert_cmpuint (g_list_length (actual), ==, g_list_length (expected));
	for (; expected != NULL; expected = expected->next, actual = actual->next) {
		EvRectangle *a = expected->data, *b = actual->data;

		g_assert_cmpfloat (a->x1, ==, b->x1);
		g_assert_cmpfloat (a->y1, ==, b->y1);
		g_assert_cmpfloat (a->x2, ==, b->x2);
		g_assert_cmpfloat (a->y2, ==, b->y2);
		if (extended) {
			EvFindRectangle *fa = expected->data, *fb = actual->data;

			g_assert_cmpint (fa->next_line, ==, fb->next_line);
			g_assert_cmpint (fa->after_hyphen, ==, fb->after_hyphen);
		}
	}
}

/* Returns the number of results found */
static guint
assert_find_equal (EvDocument *reference,
		   EvDocument *document)
{
	static const gchar *terms[] = { "needle", "Needle", "needles", "hyphenated",
					"extraordinarily", "the", "Diamond", "nowhere-to-be-found" };
	static const EvFindOptions options[] = {
		EV_FIND_DEFAULT, EV_FIND_CASE_SENSITIVE, EV_FIND_WHOLE_WORDS_ONLY,
		EV_FIND_CASE_SENSITIVE | EV_FIND_WHOLE_WORDS_ONLY
	};
	EvDocumentFind *expected = EV_DOCUMENT_FIND (reference);
	EvDocumentFind *actual = EV_DOCUMENT_FIND (document);
	guint i, j, n_found = 0;
	gint page_index;

	g_assert_cmpint (ev_document_find_get_supported_options (actual), ==,
			 ev_document_find_get_supported_options (expected));

	for (page_index = 0; page_index < ev_document_get_n_pages (reference); page_index++) {
		EvPage *page_a = ev_document_get_page (reference, page_index);
		EvPage *page_b = ev_document_get_page (document, page_index);

		for (i = 0; i < G_N_ELEMENTS (terms); i++) {
			for (j = 0; j < G_N_ELEMENTS (options); j++) {
				GList *a, *b;

				a = ev_document_find_find_text (expected, page_a, terms[i], options[j]);
				b = ev_document_find_find_text (actual, page_b, terms[i], options[j]);
				g_test_message ("page %d, \"%s\", options %d: %u results",
						page_index, terms[i], options[j], g_list_length (a));
				n_found += g_list_length (a);
				assert_find_results_equal (a, b, TRUE);
				g_list_free_full (a, (GDestroyNotify) ev_find_rectangle_free);
				g_list_free_full (b, (GDestroyNotify) ev_find_rectangle_free);
			}
		}

		g_object_unref (page_a);
		g_object_unref (page_b);
	}

	return n_found;
}

static void
test_find (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint i, n_tested = 0;
	const gchar *files[G_N_ELEMENTS (backend_documents) + 1];

	if (!require_method (method))
		return;

	files[0] = "links.pdf";
	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++)
		files[i + 1] = backend_documents[i].filename;

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autoptr(GError) error = NULL;
		EvDocument *document;
		EvDocument *reference;
		guint n_found;

		reference = load_reference (files[i]);
		if (reference == NULL || !EV_IS_DOCUMENT_FIND (reference)) {
			g_clear_object (&reference);
			continue;
		}

		document = load_sandboxed (method, files[i], &error);
		g_assert_no_error (error);
		g_assert_true (EV_IS_DOCUMENT_FIND (document));
		n_found = assert_find_equal (reference, document);
		g_test_message ("%s: %u results", files[i], n_found);
		if (i == 0)
			g_assert_cmpuint (n_found, >, 10);

		g_object_unref (reference);
		g_object_unref (document);
		n_tested++;
	}

	g_assert_cmpuint (n_tested, >=, 2);
}

static gchar *
attrs_to_string (PangoAttrList *attrs)
{
	return attrs != NULL ? pango_attr_list_to_string (attrs) : NULL;
}

/* Everything EvPageCache asks for: text, mapping, layout, attributes */
static void
assert_text_equal (EvDocument *reference,
		   EvDocument *document,
		   guint      *n_chars)
{
	EvDocumentText *expected = EV_DOCUMENT_TEXT (reference);
	EvDocumentText *actual = EV_DOCUMENT_TEXT (document);
	gint i;

	for (i = 0; i < ev_document_get_n_pages (reference); i++) {
		EvPage *page_a = ev_document_get_page (reference, i);
		EvPage *page_b = ev_document_get_page (document, i);
		g_autofree gchar *text_a = ev_document_text_get_text (expected, page_a);
		g_autofree gchar *text_b = ev_document_text_get_text (actual, page_b);
		g_autofree EvRectangle *areas_a = NULL;
		g_autofree EvRectangle *areas_b = NULL;
		g_autofree gchar *attrs_a = NULL;
		g_autofree gchar *attrs_b = NULL;
		cairo_region_t *region_a, *region_b;
		PangoAttrList *attrs;
		guint n_a = 0, n_b = 0, j;

		/* The helper sends "" for NULL */
		g_assert_cmpstr (text_b, ==, text_a ? text_a : "");
		if (text_a != NULL)
			*n_chars += g_utf8_strlen (text_a, -1);

		g_assert_cmpint (ev_document_text_get_text_layout (actual, page_b, &areas_b, &n_b), ==,
				 ev_document_text_get_text_layout (expected, page_a, &areas_a, &n_a));
		g_assert_cmpuint (n_b, ==, n_a);
		for (j = 0; j < n_a; j++) {
			g_assert_cmpfloat (areas_a[j].x1, ==, areas_b[j].x1);
			g_assert_cmpfloat (areas_a[j].y1, ==, areas_b[j].y1);
			g_assert_cmpfloat (areas_a[j].x2, ==, areas_b[j].x2);
			g_assert_cmpfloat (areas_a[j].y2, ==, areas_b[j].y2);
		}

		region_a = ev_document_text_get_text_mapping (expected, page_a);
		region_b = ev_document_text_get_text_mapping (actual, page_b);
		g_assert_true ((region_a == NULL) == (region_b == NULL));
		if (region_a != NULL) {
			g_assert_true (cairo_region_equal (region_a, region_b));
			cairo_region_destroy (region_a);
			cairo_region_destroy (region_b);
		}

		attrs = ev_document_text_get_text_attrs (expected, page_a);
		attrs_a = attrs_to_string (attrs);
		g_clear_pointer (&attrs, pango_attr_list_unref);
		attrs = ev_document_text_get_text_attrs (actual, page_b);
		attrs_b = attrs_to_string (attrs);
		g_clear_pointer (&attrs, pango_attr_list_unref);
		g_assert_cmpstr (attrs_b, ==, attrs_a);

		g_object_unref (page_a);
		g_object_unref (page_b);
	}
}

static void
test_text (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	const gchar *files[G_N_ELEMENTS (backend_documents) + 3];
	guint i, n_tested = 0;

	if (!require_method (method))
		return;

	files[0] = "links.pdf";
	files[1] = "4-page.pdf";
	files[2] = "test-rtl.pdf";
	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++)
		files[i + 3] = backend_documents[i].filename;

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autoptr(GError) error = NULL;
		EvDocument *document;
		EvDocument *reference;
		guint n_chars = 0;

		reference = load_reference (files[i]);
		if (reference == NULL || !EV_IS_DOCUMENT_TEXT (reference)) {
			g_clear_object (&reference);
			continue;
		}

		document = load_sandboxed (method, files[i], &error);
		g_assert_no_error (error);
		assert_text_equal (reference, document, &n_chars);
		g_test_message ("%s: %u characters", files[i], n_chars);
		if (i == 0)
			g_assert_cmpuint (n_chars, >, 100);

		g_object_unref (reference);
		g_object_unref (document);
		n_tested++;
	}

	g_assert_cmpuint (n_tested, >=, 3);
}

static void
test_selection (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	static const gchar *files[] = { "links.pdf", "shapes.djvu" };
	static const EvSelectionStyle styles[] = {
		EV_SELECTION_STYLE_GLYPH, EV_SELECTION_STYLE_WORD, EV_SELECTION_STYLE_LINE
	};
	GdkRGBA text = { 1., 1., 1., 1. };
	GdkRGBA base = { 0x1000 / 65535., 0x2000 / 65535., 0xc000 / 65535., 1. };
	guint i, j, n_tested = 0, n_built = 0;

	if (!require_method (method))
		return;

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		if (backend_built (files[i]))
			n_built++;
	}
	if (n_built == 0) {
		g_test_skip ("Backends not built");
		return;
	}

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autoptr(GError) error = NULL;
		EvSelectionInterface *iface;
		EvDocument *document;
		EvDocument *reference;
		gdouble width, height;
		gint index;

		reference = load_reference (files[i]);
		if (reference == NULL || !EV_IS_SELECTION (reference)) {
			g_clear_object (&reference);
			continue;
		}
		iface = EV_SELECTION_GET_IFACE (reference);

		document = load_sandboxed (method, files[i], &error);
		g_assert_no_error (error);
		g_assert_true (EV_IS_SELECTION (document));

		for (index = 0; index < ev_document_get_n_pages (reference); index++) {
			ev_document_get_page_size (reference, index, &width, &height);

			for (j = 0; j < G_N_ELEMENTS (styles); j++) {
				EvRectangle points = { width * 0.2, height * 0.1, width * 0.7, height * 0.3 };
				EvPage *page_a = ev_document_get_page (reference, index);
				EvPage *page_b = ev_document_get_page (document, index);
				EvRenderContext *rc_a = ev_render_context_new (page_a, 0, 1.5);
				EvRenderContext *rc_b = ev_render_context_new (page_b, 0, 1.5);
				g_autofree gchar *text_a = NULL;
				g_autofree gchar *text_b = NULL;

				text_a = ev_selection_get_selected_text (EV_SELECTION (reference), page_a,
									 styles[j], &points);
				text_b = ev_selection_get_selected_text (EV_SELECTION (document), page_b,
									 styles[j], &points);
				g_assert_cmpstr (text_b, ==, text_a ? text_a : "");

				if (iface->get_selection_region != NULL) {
					cairo_region_t *a, *b;

					a = ev_selection_get_selection_region (EV_SELECTION (reference), rc_a,
									       styles[j], &points);
					b = ev_selection_get_selection_region (EV_SELECTION (document), rc_b,
									       styles[j], &points);
					g_assert_true ((a == NULL) == (b == NULL));
					if (a != NULL) {
						g_assert_true (cairo_region_equal (a, b));
						cairo_region_destroy (a);
						cairo_region_destroy (b);
					}
				}

				/* As EvPixbufCache and EvView: scale 0, the target size gives it */
				if (iface->get_selection_region != NULL) {
					EvRenderContext *sized_a = ev_render_context_new (page_a, 0, 0.);
					EvRenderContext *sized_b = ev_render_context_new (page_b, 0, 0.);
					cairo_region_t *a, *b;

					ev_render_context_set_target_size (sized_a, width * 1.5, height * 1.5);
					ev_render_context_set_target_size (sized_b, width * 1.5, height * 1.5);
					a = ev_selection_get_selection_region (EV_SELECTION (reference), sized_a,
									       styles[j], &points);
					b = ev_selection_get_selection_region (EV_SELECTION (document), sized_b,
									       styles[j], &points);
					g_assert_true ((a == NULL) == (b == NULL));
					if (a != NULL) {
						g_assert_true (cairo_region_equal (a, b));
						cairo_region_destroy (a);
						cairo_region_destroy (b);
					}
					g_object_unref (sized_a);
					g_object_unref (sized_b);
				}

				if (iface->render_selection != NULL) {
					cairo_surface_t *a = NULL, *b = NULL, *reused;

					/* As EvJobRender: poppler needs the page rendered first */
					cairo_surface_destroy (ev_document_render (reference, rc_a));
					cairo_surface_destroy (ev_document_render (document, rc_b));

					ev_selection_render_selection (EV_SELECTION (reference), rc_a, &a,
								       &points, NULL, styles[j], &text, &base);
					ev_selection_render_selection (EV_SELECTION (document), rc_b, &b,
								       &points, NULL, styles[j], &text, &base);
					assert_surfaces_match_within (a, b, 0, 0);

					/* Drawn into the caller's surface, with the old selection */
					reused = b;
					ev_selection_render_selection (EV_SELECTION (reference), rc_a, &a,
								       &points, &points, styles[j], &text, &base);
					ev_selection_render_selection (EV_SELECTION (document), rc_b, &b,
								       &points, &points, styles[j], &text, &base);
					g_assert_true (b == reused);
					assert_surfaces_match_within (a, b, 0, 0);

					cairo_surface_destroy (a);
					cairo_surface_destroy (b);
				}

				g_object_unref (rc_a);
				g_object_unref (rc_b);
				g_object_unref (page_a);
				g_object_unref (page_b);
			}
		}

		g_object_unref (reference);
		g_object_unref (document);
		n_tested++;
	}

	g_assert_cmpuint (n_tested, ==, n_built);
}

static void
assert_info_equal (EvDocumentInfo *a,
		   EvDocumentInfo *b)
{
	GDateTime *da, *db;

	g_assert_true ((a == NULL) == (b == NULL));
	if (a == NULL)
		return;

	/* The extended bit belongs to the boxed type, not to the backend */
	g_assert_cmphex (b->fields_mask, ==, a->fields_mask);
	g_assert_cmpstr (b->title, ==, a->title);
	g_assert_cmpstr (b->format, ==, a->format);
	g_assert_cmpstr (b->author, ==, a->author);
	g_assert_cmpstr (b->subject, ==, a->subject);
	g_assert_cmpstr (b->keywords, ==, a->keywords);
	g_assert_cmpstr (b->creator, ==, a->creator);
	g_assert_cmpstr (b->producer, ==, a->producer);
	g_assert_cmpstr (b->linearized, ==, a->linearized);
	g_assert_cmpstr (b->security, ==, a->security);
	if (a->fields_mask & EV_DOCUMENT_INFO_LAYOUT)
		g_assert_cmpint (b->layout, ==, a->layout);
	if (a->fields_mask & EV_DOCUMENT_INFO_START_MODE)
		g_assert_cmpint (b->mode, ==, a->mode);
	if (a->fields_mask & EV_DOCUMENT_INFO_UI_HINTS)
		g_assert_cmpuint (b->ui_hints, ==, a->ui_hints);
	if (a->fields_mask & EV_DOCUMENT_INFO_PERMISSIONS)
		g_assert_cmpuint (b->permissions, ==, a->permissions);
	if (a->fields_mask & EV_DOCUMENT_INFO_N_PAGES)
		g_assert_cmpint (b->n_pages, ==, a->n_pages);
	if (a->fields_mask & EV_DOCUMENT_INFO_PAPER_SIZE) {
		g_assert_cmpfloat (b->paper_width, ==, a->paper_width);
		g_assert_cmpfloat (b->paper_height, ==, a->paper_height);
	}
	if (a->fields_mask & EV_DOCUMENT_INFO_CONTAINS_JS)
		g_assert_cmpint (b->contains_js, ==, a->contains_js);
	if (a->fields_mask & EV_DOCUMENT_INFO_LICENSE) {
		g_assert_true ((a->license == NULL) == (b->license == NULL));
		if (a->license != NULL) {
			g_assert_cmpstr (b->license->text, ==, a->license->text);
			g_assert_cmpstr (b->license->uri, ==, a->license->uri);
			g_assert_cmpstr (b->license->web_statement, ==, a->license->web_statement);
		}
	}

	da = ev_document_info_get_created_datetime (a);
	db = ev_document_info_get_created_datetime (b);
	g_assert_true ((da == NULL) == (db == NULL));
	if (da != NULL)
		g_assert_true (g_date_time_equal (da, db));
	da = ev_document_info_get_modified_datetime (a);
	db = ev_document_info_get_modified_datetime (b);
	g_assert_true ((da == NULL) == (db == NULL));
	if (da != NULL)
		g_assert_true (g_date_time_equal (da, db));
}

static gboolean
supports_synctex (EvDocument *document)
{
	EvDocumentClass *klass = EV_DOCUMENT_GET_CLASS (document);

	return klass->support_synctex != NULL && klass->support_synctex (document);
}

/* Document info, backend info, SyncTeX support, thumbnails */
static void
test_backend_info (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	const gchar *files[G_N_ELEMENTS (backend_documents) + 2];
	guint i, n_tested = 0;

	if (!require_method (method))
		return;

	files[0] = "links.pdf";
	files[1] = "test-page-labels.pdf";
	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++)
		files[i + 2] = backend_documents[i].filename;

	for (i = 0; i < G_N_ELEMENTS (files); i++) {
		g_autoptr(GError) error = NULL;
		EvDocumentBackendInfo info_a = { NULL, NULL }, info_b = { NULL, NULL };
		EvDocument *document;
		EvDocument *reference;
		gboolean has_a, has_b;
		gint rotation;

		reference = load_reference (files[i]);
		if (reference == NULL)
			continue;

		document = load_sandboxed (method, files[i], &error);
		g_assert_no_error (error);

		assert_info_equal (ev_document_get_info (reference), ev_document_get_info (document));

		has_a = ev_document_get_backend_info (reference, &info_a);
		has_b = ev_document_get_backend_info (document, &info_b);
		g_test_message ("%s: backend %s %s", files[i], info_a.name, info_a.version);
		g_assert_cmpint (has_b, ==, has_a);
		g_assert_cmpstr (info_b.name, ==, info_a.name);
		g_assert_cmpstr (info_b.version, ==, info_a.version);

		g_assert_cmpint (supports_synctex (document), ==, supports_synctex (reference));

		for (rotation = 0; rotation < 360; rotation += 90) {
			EvPage *page_a = ev_document_get_page (reference, 0);
			EvPage *page_b = ev_document_get_page (document, 0);
			EvRenderContext *rc_a = ev_render_context_new (page_a, rotation, 0.25);
			EvRenderContext *rc_b = ev_render_context_new (page_b, rotation, 0.25);
			cairo_surface_t *a, *b;
			GdkPixbuf *pa, *pb;

			ev_render_context_set_target_size (rc_a, 100, 140);
			ev_render_context_set_target_size (rc_b, 100, 140);

			a = ev_document_get_thumbnail_surface (reference, rc_a);
			b = ev_document_get_thumbnail_surface (document, rc_b);
			assert_surfaces_match (a, b);
			cairo_surface_destroy (a);
			cairo_surface_destroy (b);

			pa = ev_document_get_thumbnail (reference, rc_a);
			pb = ev_document_get_thumbnail (document, rc_b);
			g_assert_nonnull (pa);
			g_assert_nonnull (pb);
			a = ev_document_misc_surface_from_pixbuf (pa);
			b = ev_document_misc_surface_from_pixbuf (pb);
			assert_surfaces_match (a, b);
			cairo_surface_destroy (a);
			cairo_surface_destroy (b);
			g_object_unref (pa);
			g_object_unref (pb);

			g_object_unref (rc_a);
			g_object_unref (rc_b);
			g_object_unref (page_a);
			g_object_unref (page_b);
		}

		g_object_unref (reference);
		g_object_unref (document);
		n_tested++;
	}

	g_assert_cmpuint (n_tested, >=, 3);
}

/* Replies that a compromised helper could send */

static GVariant *
dest_value (guint32      type,
	    gint32       page,
	    gdouble      coordinate,
	    guint32      change,
	    GVariant    *named)
{
	return g_variant_ref_sink (g_variant_new ("(uidddddu@aay@as)", type, page,
						  coordinate, 1.0, 2.0, 3.0, 1.5, change,
						  named != NULL ? named : _ev_sandbox_optional_new ("ay", NULL),
						  _ev_sandbox_optional_new ("s", NULL)));
}

static void
assert_dest_refused (GVariant *value)
{
	g_autoptr(GError) error = NULL;
	EvLinkDest *dest;

	dest = _ev_sandbox_link_dest_parse (value, 10, &error);
	g_assert_null (dest);
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_variant_unref (value);
}

static void
test_marshal_dest (void)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(EvLinkDest) xyz = ev_link_dest_new_xyz (3, 10.0, 20.0, 1.5, TRUE, FALSE, TRUE);
	g_autoptr(EvLinkDest) named = ev_link_dest_new_named ("chapter\x01one");
	g_autoptr(EvLinkDest) parsed = NULL;
	g_autoptr(GVariant) value = NULL;
	GVariant *two[2];

	/* Round trips */
	value = g_variant_ref_sink (_ev_sandbox_link_dest_serialize (xyz));
	parsed = _ev_sandbox_link_dest_parse (value, 10, &error);
	g_assert_no_error (error);
	g_assert_true (ev_link_dest_equal (xyz, parsed));
	g_clear_object (&parsed);
	g_clear_pointer (&value, g_variant_unref);

	value = g_variant_ref_sink (_ev_sandbox_link_dest_serialize (named));
	parsed = _ev_sandbox_link_dest_parse (value, 10, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (ev_link_dest_get_named_dest (parsed), ==, "chapter\x01one");

	/* Page out of range, unknown type, NaN, huge, unknown flags */
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_PAGE, 10, 0, 0, NULL));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_PAGE, -2, 0, 0, NULL));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_UNKNOWN + 1, 0, 0, 0, NULL));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_XYZ, 0, NAN, 0, NULL));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_XYZ, 0, INFINITY, 0, NULL));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_XYZ, 0, 1e300, 0, NULL));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_XYZ, 0, 0, 1 << 3, NULL));

	/* Named destinations: NUL inside, no NUL at the end, two values */
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_NAMED, 0, 0, 0,
					 _ev_sandbox_optional_new ("ay",
								   g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, "a\0b", 4, 1))));
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_NAMED, 0, 0, 0,
					 _ev_sandbox_optional_new ("ay",
								   g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, "ab", 2, 1))));
	two[0] = g_variant_new_bytestring ("a");
	two[1] = g_variant_new_bytestring ("b");
	assert_dest_refused (dest_value (EV_LINK_DEST_TYPE_NAMED, 0, 0, 0,
					 g_variant_new_array (G_VARIANT_TYPE_BYTESTRING, two, 2)));
}

static void
test_marshal_links (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *long_uri = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'a');
	g_autoptr(EvLink) good = NULL;
	g_autoptr(EvLink) remote = NULL;
	g_autoptr(EvLink) too_long = NULL;
	g_autoptr(EvLink) bad_page = NULL;
	g_autoptr(EvLinkDest) remote_dest = ev_link_dest_new_page (500);
	g_autoptr(GVariant) value = NULL;
	EvMappingList *list;
	GVariantBuilder builder;
	EvMapping *mapping;

	good = link_new ("Good", action_new_dest (ev_link_dest_new_page (1)));
	/* Pages of another document are not this one's */
	remote = link_new (NULL, ev_link_action_new_remote (remote_dest, "other.pdf"));
	too_long = link_new ("Long", ev_link_action_new_external_uri (long_uri));
	bad_page = link_new ("Bad", action_new_dest (ev_link_dest_new_page (99)));

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_MAPPING_TYPE));
	g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", 1.0, 2.0, 3.0, 4.0,
			       _ev_sandbox_link_serialize (good, NULL));
	g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", NAN, 2.0, 3.0, 4.0,
			       _ev_sandbox_link_serialize (good, NULL));
	g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", 1.0, 2.0, 3.0, 4.0,
			       _ev_sandbox_link_serialize (too_long, NULL));
	g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", 1.0, 2.0, 3.0, 4.0,
			       _ev_sandbox_link_serialize (bad_page, NULL));
	g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", 5.0, 6.0, 7.0, 8.0,
			       _ev_sandbox_link_serialize (remote, NULL));
	value = g_variant_ref_sink (g_variant_builder_end (&builder));

	/* The bad links are left out, the others kept in order */
	list = _ev_sandbox_link_mapping_parse (value, 0, 2, FALSE, &error);
	g_assert_no_error (error);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	mapping = ev_mapping_list_nth (list, 0);
	g_assert_cmpfloat (mapping->area.x2, ==, 3.0);
	assert_links_equal (good, mapping->data);
	mapping = ev_mapping_list_nth (list, 1);
	assert_links_equal (remote, mapping->data);
	ev_mapping_list_unref (list);
}

typedef struct {
	guint32      depth;
	const gchar *title;
	gint32       named_page;
} OutlineItem;

static GVariant *
outline_value (const OutlineItem *items,
	       guint              n_items)
{
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_OUTLINE_ITEM_TYPE));
	for (i = 0; i < n_items; i++) {
		g_autoptr(EvLink) link = link_new (items[i].title,
						   action_new_dest (ev_link_dest_new_named ("n")));

		g_variant_builder_add (&builder, "(u@asb@a" EV_SANDBOX_LINK_TYPE "i)",
				       items[i].depth,
				       _ev_sandbox_optional_new ("s", g_variant_new_string (items[i].title)),
				       FALSE,
				       _ev_sandbox_optional_new (EV_SANDBOX_LINK_TYPE,
								 _ev_sandbox_link_serialize (link, NULL)),
				       items[i].named_page);
	}

	return g_variant_ref_sink (_ev_sandbox_optional_new ("a" EV_SANDBOX_OUTLINE_ITEM_TYPE,
							     g_variant_builder_end (&builder)));
}

static void
count_named_page (const gchar *name,
		  gint         page,
		  gpointer     user_data)
{
	g_assert_cmpstr (name, ==, "n");
	g_assert_cmpint (page, ==, 1);
	(*(guint *) user_data)++;
}

static void
assert_outline_refused (const OutlineItem *items,
			guint              n_items)
{
	g_autoptr(GVariant) value = outline_value (items, n_items);
	g_autoptr(GError) error = NULL;
	GListModel *model;

	model = _ev_sandbox_links_model_parse (value, 2, FALSE, NULL, NULL, &error);
	g_assert_null (model);
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

static void
test_marshal_outline (void)
{
	static const OutlineItem good[] = {
		{ 0, "One &amp; two", 1 },
		{ 1, "<span size='900000'>Big</span>", 1 },
		{ 2, "Not <markup", 7 },
		{ 0, "Last", -2 },
	};
	static const OutlineItem first_deep[] = { { 1, "a", 0 } };
	static const OutlineItem jump[] = { { 0, "a", 0 }, { 2, "b", 0 } };
	OutlineItem too_deep[EV_SANDBOX_MAX_OUTLINE_DEPTH + 2];
	g_autoptr(GVariant) value = outline_value (good, G_N_ELEMENTS (good));
	g_autoptr(GVariant) none = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GListModel) model = NULL;
	g_autoptr(EvOutlineItem) item = NULL;
	g_autoptr(EvOutlineItem) child = NULL;
	g_autoptr(EvOutlineItem) grandchild = NULL;
	g_autoptr(EvOutlineItem) last = NULL;
	guint i, n_named = 0;

	model = _ev_sandbox_links_model_parse (value, 2, FALSE, count_named_page, &n_named, &error);
	g_assert_no_error (error);
	g_assert_nonnull (model);
	/* Page 7 is out of range: not remembered */
	g_assert_cmpuint (n_named, ==, 2);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 2);

	/* Titles are plain text, kept as they are */
	item = g_list_model_get_item (model, 0);
	g_assert_cmpstr (ev_outline_item_get_title (item), ==, "One &amp; two");
	g_assert_cmpuint (g_list_model_get_n_items (ev_outline_item_get_children (item)), ==, 1);
	child = g_list_model_get_item (ev_outline_item_get_children (item), 0);
	g_assert_cmpstr (ev_outline_item_get_title (child), ==, "<span size='900000'>Big</span>");
	g_assert_cmpuint (g_list_model_get_n_items (ev_outline_item_get_children (child)), ==, 1);
	grandchild = g_list_model_get_item (ev_outline_item_get_children (child), 0);
	g_assert_cmpstr (ev_outline_item_get_title (grandchild), ==, "Not <markup");

	/* Items without children have no list of them, as in the backends */
	g_assert_null (ev_outline_item_get_children (grandchild));
	last = g_list_model_get_item (model, 1);
	g_assert_cmpstr (ev_outline_item_get_title (last), ==, "Last");
	g_assert_null (ev_outline_item_get_children (last));

	/* No outline at all */
	none = g_variant_ref_sink (_ev_sandbox_optional_new ("a" EV_SANDBOX_OUTLINE_ITEM_TYPE, NULL));
	g_assert_null (_ev_sandbox_links_model_parse (none, 2, FALSE, NULL, NULL, &error));
	g_assert_no_error (error);

	assert_outline_refused (first_deep, G_N_ELEMENTS (first_deep));
	assert_outline_refused (jump, G_N_ELEMENTS (jump));
	for (i = 0; i < G_N_ELEMENTS (too_deep); i++) {
		too_deep[i].depth = i;
		too_deep[i].title = "deep";
		too_deep[i].named_page = 0;
	}
	assert_outline_refused (too_deep, G_N_ELEMENTS (too_deep));
}

/* Attribute ranges are byte offsets into the page's text */
static void
test_marshal_text_attrs (void)
{
	g_autoptr(GVariant) to_end = g_variant_ref_sink (g_variant_new_parsed ("[(uint32 0, uint32 3, 'size', <1000>)]"));
	g_autoptr(GVariant) past_end = g_variant_ref_sink (g_variant_new_parsed ("[(uint32 0, uint32 4, 'size', <1000>)]"));
	g_autoptr(GError) error = NULL;
	PangoAttrList *attrs;

	attrs = _ev_sandbox_text_attrs_parse (to_end, 3, &error);
	g_assert_no_error (error);
	g_assert_nonnull (attrs);
	pango_attr_list_unref (attrs);

	g_assert_null (_ev_sandbox_text_attrs_parse (past_end, 3, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

/* Coordinates whose absolute value does not fit in an int32 */
static void
test_marshal_region (void)
{
	g_autoptr(GVariant) min_x = g_variant_ref_sink (g_variant_new_parsed ("[(-2147483648, 0, 1, 1)]"));
	g_autoptr(GVariant) min_y = g_variant_ref_sink (g_variant_new_parsed ("[(0, -2147483648, 1, 1)]"));
	g_autoptr(GVariant) valid = g_variant_ref_sink (g_variant_new_parsed ("[(-16, -16, 1, 1)]"));
	g_autoptr(GError) error = NULL;
	cairo_region_t *region;

	region = _ev_sandbox_region_parse (valid, &error);
	g_assert_no_error (error);
	g_assert_cmpint (cairo_region_num_rectangles (region), ==, 1);
	cairo_region_destroy (region);

	g_assert_null (_ev_sandbox_region_parse (min_x, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_assert_null (_ev_sandbox_region_parse (min_y, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

/* SyncTeX results out of range */
static void
test_marshal_synctex (void)
{
	static const gchar *bad_links[] = {
		"[(b'', 1, -1)]",
		"[(b'a', -1, -1)]",
		"[(b'a', 1, -2)]",
		"[([byte 0x61], 1, -1)]",
		"[([byte 0x61, 0x00, 0x62, 0x00], 1, -1)]",
		"[(b'a', 1, -1), (b'a', 1, -1)]",
	};
	static const gchar *bad_mappings[] = {
		"[(-1, (0.0, 0.0, 1.0, 1.0))]",
		"[(2, (0.0, 0.0, 1.0, 1.0))]",
		"[(0, (nan, 0.0, 1.0, 1.0))]",
		"[(0, (0.0, 0.0, 1e300, 1.0))]",
	};
	g_autoptr(GVariant) link_value = g_variant_ref_sink (g_variant_new_parsed ("[(b'a.tex', 3, -1)]"));
	g_autoptr(GVariant) mapping_value = g_variant_ref_sink (g_variant_new_parsed ("[(1, (1.0, 2.0, 3.0, 4.0))]"));
	g_autoptr(GVariant) none = g_variant_ref_sink (g_variant_new_parsed ("@a" EV_SANDBOX_SOURCE_LINK_TYPE " []"));
	g_autoptr(GError) error = NULL;
	EvSourceLink *link = NULL;
	EvMapping *mapping = NULL;
	guint i;

	g_assert_true (_ev_sandbox_source_link_parse (link_value, &link, &error));
	g_assert_no_error (error);
	g_assert_cmpstr (link->filename, ==, "a.tex");
	g_assert_cmpint (link->line, ==, 3);
	g_assert_cmpint (link->col, ==, -1);
	ev_source_link_free (link);

	g_assert_true (_ev_sandbox_source_link_parse (none, &link, &error));
	g_assert_null (link);

	g_assert_true (_ev_sandbox_synctex_mapping_parse (mapping_value, 2, &mapping, &error));
	g_assert_no_error (error);
	g_assert_cmpint (GPOINTER_TO_INT (mapping->data), ==, 1);
	g_assert_cmpfloat (mapping->area.y2, ==, 4.0);
	g_free (mapping);

	for (i = 0; i < G_N_ELEMENTS (bad_links); i++) {
		g_autoptr(GVariant) value = g_variant_ref_sink (g_variant_new_parsed (bad_links[i]));

		g_test_message ("%s", bad_links[i]);
		g_assert_false (_ev_sandbox_source_link_parse (value, &link, &error));
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
		g_assert_null (link);
		g_clear_error (&error);
	}

	for (i = 0; i < G_N_ELEMENTS (bad_mappings); i++) {
		g_autoptr(GVariant) value = g_variant_ref_sink (g_variant_new_parsed (bad_mappings[i]));

		g_test_message ("%s", bad_mappings[i]);
		g_assert_false (_ev_sandbox_synctex_mapping_parse (value, 2, &mapping, &error));
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
		g_assert_null (mapping);
		g_clear_error (&error);
	}
}

/* Saved as callers do: EvAttachment gives its data no other way */
static gchar *
get_attachment_data (EvAttachment *attachment,
		     gsize        *length)
{
	g_autoptr(GFileIOStream) stream = NULL;
	g_autoptr(GFile) file = NULL;
	g_autoptr(GError) error = NULL;
	gchar *contents = NULL;

	file = g_file_new_tmp ("ev-sandbox-attachment-XXXXXX", &stream, &error);
	g_assert_no_error (error);
	g_assert_true (ev_attachment_save (attachment, file, &error));
	g_assert_no_error (error);
	g_assert_true (g_file_load_contents (file, NULL, &contents, length, NULL, &error));
	g_assert_no_error (error);
	g_file_delete (file, NULL, NULL);

	return contents;
}

static void
assert_datetimes_equal (GDateTime *expected,
			GDateTime *actual)
{
	if (expected == NULL)
		g_assert_null (actual);
	else
		g_assert_true (actual != NULL && g_date_time_equal (expected, actual));
}

/* The attachments of test-attachments.pdf */
static const gchar *attachment_names[] = {
	"hello.txt",
	"bytes.bin",
	"empty.txt",
};

static void
test_attachments (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *reference, *document;
	GList *expected, *actual, *e, *a;
	guint i;

	if (!require_method (method) || !require_backend ("test-attachments.pdf"))
		return;

	reference = load_reference ("test-attachments.pdf");
	document = load_sandboxed_or_fail (method, "test-attachments.pdf");
	g_assert_true (EV_IS_DOCUMENT_ATTACHMENTS (document));
	g_assert_true (ev_document_attachments_has_attachments (EV_DOCUMENT_ATTACHMENTS (document)));

	expected = ev_document_attachments_get_attachments (EV_DOCUMENT_ATTACHMENTS (reference));
	actual = ev_document_attachments_get_attachments (EV_DOCUMENT_ATTACHMENTS (document));
	g_assert_cmpuint (g_list_length (expected), ==, G_N_ELEMENTS (attachment_names));
	g_assert_cmpuint (g_list_length (actual), ==, G_N_ELEMENTS (attachment_names));
	g_assert_nonnull (ev_attachment_get_modification_datetime (expected->data));
	g_assert_nonnull (ev_attachment_get_creation_datetime (expected->data));

	for (e = expected, a = actual, i = 0; e != NULL; e = e->next, a = a->next, i++) {
		g_autofree gchar *expected_data = NULL;
		g_autofree gchar *actual_data = NULL;
		gsize expected_length, actual_length;

		g_test_message ("%s", attachment_names[i]);
		g_assert_cmpstr (ev_attachment_get_name (e->data), ==, attachment_names[i]);
		g_assert_cmpstr (ev_attachment_get_name (a->data), ==, attachment_names[i]);
		g_assert_cmpstr (ev_attachment_get_description (a->data), ==,
				 ev_attachment_get_description (e->data));
		assert_datetimes_equal (ev_attachment_get_modification_datetime (e->data),
					ev_attachment_get_modification_datetime (a->data));
		assert_datetimes_equal (ev_attachment_get_creation_datetime (e->data),
					ev_attachment_get_creation_datetime (a->data));

		expected_data = get_attachment_data (e->data, &expected_length);
		actual_data = get_attachment_data (a->data, &actual_length);
		g_assert_cmpmem (actual_data, actual_length, expected_data, expected_length);
		/* Guessed from the name and the data */
		g_assert_cmpstr (ev_attachment_get_mime_type (a->data), ==,
				 ev_attachment_get_mime_type (e->data));
	}

	g_list_free_full (expected, g_object_unref);
	g_list_free_full (actual, g_object_unref);
	g_object_unref (reference);
	g_object_unref (document);

	document = load_sandboxed_or_fail (method, "shapes.pdf");
	g_assert_true (EV_IS_DOCUMENT_ATTACHMENTS (document));
	g_assert_false (ev_document_attachments_has_attachments (EV_DOCUMENT_ATTACHMENTS (document)));
	g_assert_null (ev_document_attachments_get_attachments (EV_DOCUMENT_ATTACHMENTS (document)));
	g_object_unref (document);
}

static void
assert_pixbufs_equal (GdkPixbuf *expected,
		      GdkPixbuf *actual)
{
	gint height = gdk_pixbuf_get_height (expected);
	gsize row = gdk_pixbuf_get_width (expected) * gdk_pixbuf_get_n_channels (expected);
	gint y;

	g_assert_cmpint (gdk_pixbuf_get_width (actual), ==, gdk_pixbuf_get_width (expected));
	g_assert_cmpint (gdk_pixbuf_get_height (actual), ==, height);
	g_assert_cmpint (gdk_pixbuf_get_has_alpha (actual), ==, gdk_pixbuf_get_has_alpha (expected));
	g_assert_cmpint (gdk_pixbuf_get_n_channels (actual), ==, gdk_pixbuf_get_n_channels (expected));

	for (y = 0; y < height; y++)
		g_assert_cmpmem (gdk_pixbuf_read_pixels (actual) + y * gdk_pixbuf_get_rowstride (actual), row,
				 gdk_pixbuf_read_pixels (expected) + y * gdk_pixbuf_get_rowstride (expected), row);
}

static EvMappingList *
get_image_mapping (EvDocument *document,
		   gint        index)
{
	g_autoptr(EvPage) page = ev_document_get_page (document, index);

	return ev_document_images_get_image_mapping (EV_DOCUMENT_IMAGES (document), page);
}

/* The images of test-images.pdf, the second one with transparent,
 * translucent and opaque pixels */
static void
test_images (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *reference, *document;
	EvMappingList *expected, *actual;
	g_autoptr(EvImage) unknown = NULL;
	g_autoptr(EvImage) no_page = NULL;
	guint i;

	if (!require_method (method) || !require_backend ("test-images.pdf"))
		return;

	reference = load_reference ("test-images.pdf");
	document = load_sandboxed_or_fail (method, "test-images.pdf");
	g_assert_true (EV_IS_DOCUMENT_IMAGES (document));

	expected = get_image_mapping (reference, 0);
	actual = get_image_mapping (document, 0);
	g_assert_cmpuint (ev_mapping_list_length (expected), ==, 2);
	g_assert_cmpuint (ev_mapping_list_length (actual), ==, 2);
	g_assert_cmpint (ev_mapping_list_get_page (actual), ==, 0);

	for (i = 0; i < 2; i++) {
		EvMapping *e = ev_mapping_list_nth (expected, i);
		EvMapping *a = ev_mapping_list_nth (actual, i);
		g_autoptr(GdkPixbuf) expected_pixbuf = NULL;
		g_autoptr(GdkPixbuf) actual_pixbuf = NULL;

		g_assert_cmpfloat (a->area.x1, ==, e->area.x1);
		g_assert_cmpfloat (a->area.y1, ==, e->area.y1);
		g_assert_cmpfloat (a->area.x2, ==, e->area.x2);
		g_assert_cmpfloat (a->area.y2, ==, e->area.y2);
		g_assert_cmpint (ev_image_get_page (a->data), ==, 0);
		g_assert_cmpint (ev_image_get_id (a->data), ==, ev_image_get_id (e->data));

		expected_pixbuf = ev_document_images_get_image (EV_DOCUMENT_IMAGES (reference), e->data);
		actual_pixbuf = ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), a->data);
		g_assert_nonnull (expected_pixbuf);
		g_assert_nonnull (actual_pixbuf);
		/* The third pixel of the image with alpha is half transparent */
		if (e->area.x1 == 100)
			g_assert_cmpint (gdk_pixbuf_read_pixels (expected_pixbuf)[2 * 4 + 3], ==, 0x80);
		assert_pixbufs_equal (expected_pixbuf, actual_pixbuf);
	}
	ev_mapping_list_unref (expected);
	ev_mapping_list_unref (actual);

	/* An image that the backend does not know is no failure, as
	 * in-process; a page that the document does not have is */
	unknown = ev_image_new (0, 99);
	g_assert_null (ev_document_images_get_image (EV_DOCUMENT_IMAGES (reference), unknown));
	g_assert_null (ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), unknown));
	no_page = ev_image_new (1, 0);
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "*Sandboxed image failed*Invalid page 1*");
	g_assert_null (ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), no_page));
	g_test_assert_expected_messages ();

	g_object_unref (reference);
	g_object_unref (document);

	document = load_sandboxed_or_fail (method, "shapes.pdf");
	g_assert_true (EV_IS_DOCUMENT_IMAGES (document));
	actual = get_image_mapping (document, 0);
	g_assert_cmpuint (ev_mapping_list_length (actual), ==, 0);
	ev_mapping_list_unref (actual);
	g_object_unref (document);
}

static gint
new_sealed_memfd (const gchar *data,
		  gsize        size)
{
	g_autoptr(GError) error = NULL;
	gint fd = _ev_sandbox_memfd_new ("test", &error);

	g_assert_no_error (error);
	g_assert_true (_ev_sandbox_memfd_write (fd, data, size, &error));
	g_assert_true (_ev_sandbox_memfd_seal (fd, &error));
	g_assert_no_error (error);

	return fd;
}

/* Strings are UTF-8 on D-Bus; GVariant gives "" for one that is not */
static void
test_marshal_attachments (void)
{
	g_autoptr(GDateTime) mtime = g_date_time_new_from_iso8601 ("2026-01-02T03:04:05+01:00", NULL);
	g_autoptr(EvAttachment) attachment = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) list = NULL;
	g_autoptr(GBytes) bytes = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *contents = NULL;
	GList *attachments = NULL;
	const gchar *serialized;
	gchar *name;
	gsize size, length;
	gint fd;

	attachment = ev_attachment_new ("abc", "A file", mtime, NULL, 3, g_strdup ("xyz"));
	value = g_variant_ref_sink (_ev_sandbox_attachment_serialize (attachment, 3));
	list = g_variant_ref_sink (g_variant_new_array (NULL, &value, 1));
	fd = new_sealed_memfd ("xyz", 3);

	g_assert_true (_ev_sandbox_attachments_parse (list, fd, &attachments, &error));
	g_assert_no_error (error);
	g_assert_cmpuint (g_list_length (attachments), ==, 1);
	g_assert_cmpstr (ev_attachment_get_name (attachments->data), ==, "abc");
	g_assert_cmpstr (ev_attachment_get_description (attachments->data), ==, "A file");
	assert_datetimes_equal (mtime, ev_attachment_get_modification_datetime (attachments->data));
	g_assert_null (ev_attachment_get_creation_datetime (attachments->data));
	contents = get_attachment_data (attachments->data, &length);
	g_assert_cmpmem (contents, length, "xyz", 3);
	g_list_free_full (attachments, g_object_unref);

	/* The same, with a name that is not UTF-8 */
	serialized = g_variant_get_data (list);
	size = g_variant_get_size (list);
	name = memmem (serialized, size, "abc", 3);
	g_assert_nonnull (name);
	bytes = g_bytes_new (serialized, size);
	name = (gchar *) g_bytes_get_data (bytes, NULL) + (name - serialized);
	name[2] = '\xff';
	g_clear_pointer (&list, g_variant_unref);
	list = g_variant_ref_sink (g_variant_new_from_bytes (G_VARIANT_TYPE ("a" EV_SANDBOX_ATTACHMENT_TYPE),
							     bytes, FALSE));

	g_assert_true (_ev_sandbox_attachments_parse (list, fd, &attachments, &error));
	g_assert_no_error (error);
	g_assert_cmpstr (ev_attachment_get_name (attachments->data), ==, "");
	g_list_free_full (attachments, g_object_unref);
	close (fd);
}

typedef struct {
	guint32      depth;
	const gchar *title;
	gint32       handle;
} LayerItem;

static GVariant *
layers_value (const LayerItem *items,
	      guint            n_items)
{
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LAYER_ITEM_TYPE));
	for (i = 0; i < n_items; i++)
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE, items[i].depth,
				       items[i].title, items[i].handle, FALSE, 0);

	return g_variant_ref_sink (_ev_sandbox_optional_new ("a" EV_SANDBOX_LAYER_ITEM_TYPE,
							     g_variant_builder_end (&builder)));
}

static void
assert_layers_refused (const LayerItem *items,
		       guint            n_items)
{
	g_autoptr(GVariant) value = layers_value (items, n_items);
	g_autoptr(GError) error = NULL;

	g_assert_null (_ev_sandbox_layers_model_parse (value, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

/* A link of @type whose action toggles @n_layers layers of @handle */
static GVariant *
layers_link_value (EvLinkActionType type,
		   gint32           handle,
		   guint            n_layers)
{
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_LAYER_TYPE));
	for (i = 0; i < n_layers; i++)
		g_variant_builder_add (&builder, EV_SANDBOX_LINK_LAYER_TYPE, handle, FALSE, 0);

	return g_variant_ref_sink (g_variant_new_parsed ("(@as [], [(%u, @a" EV_SANDBOX_LINK_DEST_TYPE " [], "
							 "@as [], @as [], @as [], @as [], @as [], false, "
							 "@a" EV_SANDBOX_LINK_LAYER_TYPE " [], "
							 "@a" EV_SANDBOX_LINK_LAYER_TYPE " [], %@a"
							 EV_SANDBOX_LINK_LAYER_TYPE ")])",
							 (guint32) type, g_variant_builder_end (&builder)));
}

static void
assert_layers_link_refused (EvLinkActionType type,
			    gint32           handle,
			    guint            n_layers,
			    gboolean         with_layers)
{
	g_autoptr(GVariant) value = layers_link_value (type, handle, n_layers);
	g_autoptr(GError) error = NULL;

	g_assert_null (_ev_sandbox_link_parse (value, 1, with_layers, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

static void
assert_layer (EvLayer  *layer,
	      gint32    handle,
	      gboolean  is_parent,
	      gint      rb_group)
{
	g_assert_true (EV_IS_LAYER (layer));
	g_assert_cmpint (_ev_sandbox_layer_get_handle (layer), ==, handle);
	g_assert_cmpint (ev_layer_is_parent (layer), ==, is_parent);
	g_assert_cmpint (ev_layer_get_rb_group (layer), ==, rb_group);
}

static void
append_layer_item (GListStore  *store,
		   const gchar *title,
		   EvLayer     *layer,
		   GListStore  *children)
{
	g_autoptr(EvLayerItem) item = ev_layer_item_new (title, layer, G_LIST_MODEL (children));

	g_list_store_append (store, item);
}

/* The item at @position of @model, or of its children if @child >= 0 */
static EvLayerItem *
get_layer_item (GListModel *model,
		guint       position,
		gint        child)
{
	g_autoptr(EvLayerItem) item = g_list_model_get_item (model, position);

	g_assert_nonnull (item);
	if (child < 0)
		return g_steal_pointer (&item);

	return g_list_model_get_item (ev_layer_item_get_children (item), child);
}

/*
 * The layers keep their structure and the layers their handles, in the
 * order the helper sent them; titles are plain text, kept as they are.
 * Layers in links get handles of their own.
 */
static void
test_marshal_layers (void)
{
	static const LayerItem first_deep[] = { { 1, "a", 0 } };
	static const LayerItem jump[] = { { 0, "a", 0 }, { 2, "b", 1 } };
	static const LayerItem bad_handle[] = { { 0, "a", -2 } };
	static const LayerItem large_handle[] = { { 0, "a", EV_SANDBOX_MAX_LAYERS } };
	g_autoptr(GPtrArray) layers = g_ptr_array_new_with_free_func (g_object_unref);
	EvSandboxLayerTable table = { layers, 0, 0 };
	g_autoptr(GListStore) store = g_list_store_new (EV_TYPE_LAYER_ITEM);
	g_autoptr(GListStore) children = g_list_store_new (EV_TYPE_LAYER_ITEM);
	g_autoptr(GListStore) options = g_list_store_new (EV_TYPE_LAYER_ITEM);
	g_autoptr(GListModel) model = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) none = NULL;
	g_autoptr(GVariant) link_value = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(EvLayer) parent = ev_layer_new (TRUE, 0);
	g_autoptr(EvLayer) child = ev_layer_new (FALSE, 5);
	g_autoptr(EvLayer) option = ev_layer_new (FALSE, 5);
	g_autoptr(EvLayerItem) first = NULL;
	g_autoptr(EvLink) link = NULL;
	g_autofree gchar *long_title = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'a');
	g_autofree LayerItem *items = NULL;
	EvLinkAction *action;
	struct {
		const gchar *title;
		gint         rb_group;
		gint32       handle;
	} rows[4] = {
		{ "One &amp; two", 0, 0 },
		{ "<span size='900000'>Big</span>", 5, 1 },
		{ "Not <markup", 0, -1 },
		{ "Option", 5, 2 },
	};
	guint i;

	append_layer_item (children, rows[1].title, child, NULL);
	append_layer_item (store, rows[0].title, parent, children);
	append_layer_item (options, rows[3].title, option, NULL);
	append_layer_item (store, rows[2].title, NULL, options);

	value = g_variant_ref_sink (_ev_sandbox_layers_model_serialize (G_LIST_MODEL (store), &table));
	g_assert_cmpuint (layers->len, ==, 3);
	g_assert_true (layers->pdata[0] == parent);
	g_assert_true (layers->pdata[1] == child);
	g_assert_true (layers->pdata[2] == option);

	model = _ev_sandbox_layers_model_parse (value, &error);
	g_assert_no_error (error);
	g_assert_nonnull (model);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 2);

	for (i = 0; i < G_N_ELEMENTS (rows); i++) {
		g_autoptr(EvLayerItem) item = get_layer_item (model, i / 2, i % 2 == 0 ? -1 : 0);
		EvLayer *layer = ev_layer_item_get_layer (item);

		g_assert_cmpstr (ev_layer_item_get_title (item), ==, rows[i].title);
		if (rows[i].handle == -1)
			g_assert_null (layer);
		else
			assert_layer (layer, rows[i].handle, i == 0, rows[i].rb_group);
		/* Items without children have no list of them */
		if (i % 2 == 0)
			g_assert_cmpuint (g_list_model_get_n_items (ev_layer_item_get_children (item)), ==, 1);
		else
			g_assert_null (ev_layer_item_get_children (item));
	}

	/* No layers at all */
	none = g_variant_ref_sink (_ev_sandbox_layers_model_serialize (NULL, &table));
	g_assert_null (_ev_sandbox_layers_model_parse (none, &error));
	g_assert_no_error (error);

	/* The layers of a link get handles after those of the tree */
	link = link_new ("Layers", ev_link_action_new_layers_state (g_list_prepend (NULL, g_object_ref (parent)),
								     NULL,
								     g_list_prepend (NULL, g_object_ref (option))));
	link_value = g_variant_ref_sink (_ev_sandbox_link_serialize (link, &table));
	g_assert_cmpuint (layers->len, ==, 5);
	g_clear_object (&link);
	link = _ev_sandbox_link_parse (link_value, 1, TRUE, &error);
	g_assert_no_error (error);
	action = ev_link_get_action (link);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_LAYERS_STATE);
	g_assert_cmpuint (g_list_length (ev_link_action_get_show_list (action)), ==, 1);
	g_assert_null (ev_link_action_get_hide_list (action));
	g_assert_cmpuint (g_list_length (ev_link_action_get_toggle_list (action)), ==, 1);
	assert_layer (ev_link_action_get_show_list (action)->data, 3, TRUE, 0);
	assert_layer (ev_link_action_get_toggle_list (action)->data, 4, FALSE, 5);
	g_clear_object (&link);

	/* Sent again, layers get the handles to reuse, then new ones */
	table.reuse_next = 3;
	table.reuse_end = 5;
	g_assert_cmpint (_ev_sandbox_layers_add (&table, parent), ==, 3);
	g_assert_cmpint (_ev_sandbox_layers_add (&table, option), ==, 4);
	g_assert_cmpint (_ev_sandbox_layers_add (&table, option), ==, 5);
	g_assert_cmpuint (layers->len, ==, 6);

	/* Only in a document with layers */
	g_assert_null (_ev_sandbox_link_parse (link_value, 1, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);

	assert_layers_link_refused (EV_LINK_ACTION_TYPE_LAYERS_STATE, -1, 1, TRUE);
	assert_layers_link_refused (EV_LINK_ACTION_TYPE_LAYERS_STATE, EV_SANDBOX_MAX_LAYERS, 1, TRUE);
	assert_layers_link_refused (EV_LINK_ACTION_TYPE_LAYERS_STATE, 7,
				    EV_SANDBOX_MAX_LIST_LENGTH + 1, TRUE);
	/* Other links have no layers */
	assert_layers_link_refused (EV_LINK_ACTION_TYPE_NAMED, 7, 1, TRUE);
	g_clear_pointer (&link_value, g_variant_unref);
	link_value = layers_link_value (EV_LINK_ACTION_TYPE_LAYERS_STATE, 7, 1);
	link = _ev_sandbox_link_parse (link_value, 1, TRUE, &error);
	g_assert_no_error (error);
	assert_layer (ev_link_action_get_toggle_list (ev_link_get_action (link))->data, 7, FALSE, 0);
	g_clear_object (&link);

	/* Once the helper keeps too many layers, the items of the tree
	 * have no layer and those of links are left out */
	while (layers->len < EV_SANDBOX_MAX_LAYERS)
		g_ptr_array_add (layers, g_object_ref (parent));
	g_assert_cmpint (_ev_sandbox_layers_add (&table, parent), ==, -1);
	link = link_new ("Layers", ev_link_action_new_layers_state (g_list_prepend (NULL, g_object_ref (parent)),
								     NULL, NULL));
	g_clear_pointer (&link_value, g_variant_unref);
	link_value = g_variant_ref_sink (_ev_sandbox_link_serialize (link, &table));
	g_clear_object (&link);
	link = _ev_sandbox_link_parse (link_value, 1, TRUE, &error);
	g_assert_no_error (error);
	g_assert_null (ev_link_action_get_show_list (ev_link_get_action (link)));
	g_clear_pointer (&value, g_variant_unref);
	value = g_variant_ref_sink (_ev_sandbox_layers_model_serialize (G_LIST_MODEL (store), &table));
	g_clear_object (&model);
	model = _ev_sandbox_layers_model_parse (value, &error);
	g_assert_no_error (error);
	first = get_layer_item (model, 0, -1);
	g_assert_cmpstr (ev_layer_item_get_title (first), ==, rows[0].title);
	g_assert_null (ev_layer_item_get_layer (first));

	assert_layers_refused (first_deep, G_N_ELEMENTS (first_deep));
	assert_layers_refused (jump, G_N_ELEMENTS (jump));
	assert_layers_refused (bad_handle, G_N_ELEMENTS (bad_handle));
	assert_layers_refused (large_handle, G_N_ELEMENTS (large_handle));
	items = g_new0 (LayerItem, EV_SANDBOX_MAX_LIST_LENGTH + 1);
	for (i = 0; i <= EV_SANDBOX_MAX_OUTLINE_DEPTH + 1; i++) {
		items[i].depth = i;
		items[i].title = "deep";
	}
	assert_layers_refused (items, EV_SANDBOX_MAX_OUTLINE_DEPTH + 2);
	items[0].title = long_title;
	assert_layers_refused (items, 1);
	for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++) {
		items[i].depth = 0;
		items[i].title = "many";
		items[i].handle = -1;
	}
	assert_layers_refused (items, EV_SANDBOX_MAX_LIST_LENGTH + 1);
}

/* Pixbufs keep their pixels, and the rows of any rowstride */
static void
test_marshal_images (void)
{
	EvMappingList *mapping_list, *parsed;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) too_long = NULL;
	g_autoptr(GdkPixbuf) parent = NULL;
	g_autoptr(GError) error = NULL;
	GVariantBuilder builder;
	EvMapping *mappings;
	GList *list = NULL;
	guint i;

	mappings = g_new0 (EvMapping, 3);
	mappings[0].data = ev_image_new (2, 5);
	mappings[0].area = (EvRectangle) { 1.5, 2.5, 3.5, 4.5 };
	mappings[1].data = g_object_new (G_TYPE_OBJECT, NULL);
	mappings[2].data = ev_image_new (2, -1);
	mappings[2].area = (EvRectangle) { 0, 0, NAN, 1 };
	for (i = 0; i < 3; i++)
		list = g_list_append (list, g_memdup2 (&mappings[i], sizeof (EvMapping)));
	g_free (mappings);
	mapping_list = ev_mapping_list_new (2, list, g_object_unref);

	value = g_variant_ref_sink (_ev_sandbox_image_mapping_serialize (mapping_list));
	g_assert_cmpuint (g_variant_n_children (value), ==, 2);
	parsed = _ev_sandbox_image_mapping_parse (value, 2, &error);
	g_assert_no_error (error);
	g_assert_cmpuint (ev_mapping_list_length (parsed), ==, 1);
	g_assert_cmpint (ev_mapping_list_get_page (parsed), ==, 2);
	g_assert_cmpint (ev_image_get_page (ev_mapping_list_nth (parsed, 0)->data), ==, 2);
	g_assert_cmpint (ev_image_get_id (ev_mapping_list_nth (parsed, 0)->data), ==, 5);
	g_assert_cmpfloat (ev_mapping_list_nth (parsed, 0)->area.x1, ==, 1.5);
	g_assert_cmpfloat (ev_mapping_list_nth (parsed, 0)->area.y2, ==, 4.5);
	ev_mapping_list_unref (parsed);
	ev_mapping_list_unref (mapping_list);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_IMAGE_MAPPING_TYPE));
	for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++)
		g_variant_builder_add (&builder, EV_SANDBOX_IMAGE_MAPPING_TYPE, i, 0.0, 0.0, 1.0, 1.0);
	too_long = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_assert_null (_ev_sandbox_image_mapping_parse (too_long, 0, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);

	/* A 3x2 part of a larger pixbuf has its parent's rowstride */
	parent = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 7, 5);
	for (i = 0; i < gdk_pixbuf_get_byte_length (parent); i++)
		gdk_pixbuf_get_pixels (parent)[i] = i;
	for (i = 0; i < 2; i++) {
		g_autoptr(GdkPixbuf) pixbuf = NULL;
		g_autoptr(GdkPixbuf) received = NULL;
		gint fd, rowstride;

		if (i == 0) {
			pixbuf = gdk_pixbuf_new_subpixbuf (parent, 1, 1, 3, 2);
		} else {
			pixbuf = gdk_pixbuf_add_alpha (parent, FALSE, 0, 0, 0);
			gdk_pixbuf_get_pixels (pixbuf)[3] = 0;
			gdk_pixbuf_get_pixels (pixbuf)[7] = 128;
		}

		fd = _ev_sandbox_memfd_from_pixbuf (pixbuf, &rowstride, &error);
		g_assert_no_error (error);
		received = _ev_sandbox_pixbuf_from_memfd (fd, gdk_pixbuf_get_has_alpha (pixbuf),
							  gdk_pixbuf_get_width (pixbuf),
							  gdk_pixbuf_get_height (pixbuf),
							  rowstride, &error);
		g_assert_no_error (error);
		assert_pixbufs_equal (pixbuf, received);
		close (fd);
	}
}

static void
assert_font (GListModel  *fonts,
	     guint        index,
	     const gchar *name,
	     const gchar *details)
{
	g_autoptr(EvFont) font = g_list_model_get_item (fonts, index);

	g_assert_nonnull (font);
	g_assert_cmpstr (ev_font_get_name (font), ==, name);
	g_assert_cmpstr (ev_font_get_details (font), ==, details);
}

/* Font details keep their <b> and nothing else of the markup */
static void
test_marshal_fonts (void)
{
	static const struct {
		const gchar *details;
		const gchar *expected;
	} details[] = {
		{ "Type 1\nSubstituting with <b>A &amp; B</b>\n(/x/&lt;y&gt;)",
		  "Type 1\nSubstituting with <b>A &amp; B</b>\n(/x/&lt;y&gt;)" },
		{ "<b><b>x</b></b>", "<b><b>x</b></b>" },
		{ "<i>it</i> &#x41;", "it A" },
		{ "<b>x</b><span size='99999'>y</span>", "xy" },
		{ "<b a='1'>x</b>", "&lt;b a=&apos;1&apos;&gt;x&lt;/b&gt;" },
		{ "<b>x", "&lt;b&gt;x" },
		{ "a & b <", "a &amp; b &lt;" },
		{ "</markup><b>x</b>", "&lt;/markup&gt;&lt;b&gt;x&lt;/b&gt;" },
		{ "<markup>x</markup>", "x" },
	};
	const struct {
		const gchar *name;
		const gchar *details;
	} fonts[] = {
		{ "Ev&Font<Test>", details[0].details },
		{ NULL, NULL },
		{ "bad \xff", "" },
	};
	g_autoptr(GListStore) store = g_list_store_new (EV_TYPE_FONT);
	g_autoptr(GListModel) parsed = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) too_many = NULL;
	g_autoptr(GVariant) too_long = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *long_string = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
	GVariantBuilder builder;
	guint i;

	for (i = 0; i < G_N_ELEMENTS (fonts); i++) {
		g_autoptr(EvFont) font = ev_font_new (fonts[i].name, fonts[i].details);

		g_list_store_append (store, font);
	}

	/* Unset and invalid strings are sent as valid ones */
	value = g_variant_ref_sink (_ev_sandbox_fonts_serialize (G_LIST_MODEL (store)));
	parsed = _ev_sandbox_fonts_parse (value, &error);
	g_assert_no_error (error);
	g_assert_cmpuint (g_list_model_get_n_items (parsed), ==, 3);
	assert_font (parsed, 0, "Ev&Font<Test>", details[0].expected);
	assert_font (parsed, 1, "", "");
	assert_font (parsed, 2, "bad \xef\xbf\xbd", "");

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FONT_TYPE));
	for (i = 0; i < G_N_ELEMENTS (details); i++)
		g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "Font", details[i].details);
	g_clear_pointer (&value, g_variant_unref);
	value = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_clear_object (&parsed);
	parsed = _ev_sandbox_fonts_parse (value, &error);
	g_assert_no_error (error);
	for (i = 0; i < G_N_ELEMENTS (details); i++) {
		assert_font (parsed, i, "Font", details[i].expected);
		g_assert_true (pango_parse_markup (details[i].expected, -1, 0, NULL, NULL, NULL, NULL));
	}

	/* Too long: left out */
	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FONT_TYPE));
	g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, long_string, "");
	g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "Font", long_string);
	g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "Kept", "");
	too_long = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_clear_object (&parsed);
	parsed = _ev_sandbox_fonts_parse (too_long, &error);
	g_assert_no_error (error);
	g_assert_cmpuint (g_list_model_get_n_items (parsed), ==, 1);
	assert_font (parsed, 0, "Kept", "");

	/* Too many: none */
	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FONT_TYPE));
	for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++)
		g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "Font", "");
	too_many = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_assert_null (_ev_sandbox_fonts_parse (too_many, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

typedef struct {
	EvTransitionEffectType type;
	EvTransitionEffectAlignment alignment;
	EvTransitionEffectDirection direction;
	gint duration;
	gdouble duration_real;
	gint angle;
	gdouble scale;
	gboolean rectangular;
} EffectValues;

static void
get_effect_values (EvTransitionEffect *effect,
		   EffectValues       *values)
{
	g_assert_true (EV_IS_TRANSITION_EFFECT (effect));
	g_object_get (effect,
		      "type", &values->type,
		      "alignment", &values->alignment,
		      "direction", &values->direction,
		      "duration", &values->duration,
		      "duration-real", &values->duration_real,
		      "angle", &values->angle,
		      "scale", &values->scale,
		      "rectangular", &values->rectangular,
		      NULL);
}

static void
assert_effects_equal (EvTransitionEffect *expected,
		      EvTransitionEffect *actual)
{
	EffectValues e, a;

	get_effect_values (expected, &e);
	get_effect_values (actual, &a);
	g_assert_cmpint (a.type, ==, e.type);
	g_assert_cmpint (a.alignment, ==, e.alignment);
	g_assert_cmpint (a.direction, ==, e.direction);
	g_assert_cmpint (a.duration, ==, e.duration);
	g_assert_cmpfloat (a.duration_real, ==, e.duration_real);
	g_assert_cmpint (a.angle, ==, e.angle);
	g_assert_cmpfloat (a.scale, ==, e.scale);
	g_assert_cmpint (a.rectangular, ==, e.rectangular);
}

/* Effects keep every property; values out of their ranges are refused */
static void
test_marshal_transition (void)
{
	static const gchar *refused[] = {
		"{'type': <uint32 12>}",
		"{'type': <'fly'>}",
		"{'alignment': <uint32 2>}",
		"{'direction': <uint32 2>}",
		"{'duration': <-1>}",
		"{'duration-real': <-1.0>}",
		"{'duration-real': <86400.5>}",
		"{'angle': <-1>}",
		"{'angle': <361>}",
		"{'scale': <-0.5>}",
		"{'scale': <1.5>}",
		"{'rectangular': <uint32 1>}",
	};
	static const gdouble not_finite[] = { NAN, INFINITY, -INFINITY };
	g_autoptr(EvTransitionEffect) effect = NULL;
	g_autoptr(EvTransitionEffect) parsed = NULL;
	g_autoptr(EvTransitionEffect) replace = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GError) error = NULL;
	EffectValues values;
	guint i;

	effect = ev_transition_effect_new (EV_TRANSITION_EFFECT_FLY,
					   "alignment", EV_TRANSITION_ALIGNMENT_VERTICAL,
					   "direction", EV_TRANSITION_DIRECTION_OUTWARD,
					   "duration", 2,
					   "duration-real", 1.25,
					   "angle", 270,
					   "scale", 0.5,
					   "rectangular", TRUE,
					   NULL);
	value = g_variant_ref_sink (_ev_sandbox_transition_effect_serialize (effect));
	parsed = _ev_sandbox_transition_effect_parse (value, &error);
	g_assert_no_error (error);
	assert_effects_equal (effect, parsed);
	g_clear_pointer (&value, g_variant_unref);
	g_clear_object (&parsed);

	/* Missing properties keep their defaults; unknown ones are ignored */
	replace = ev_transition_effect_new (EV_TRANSITION_EFFECT_REPLACE, NULL);
	value = g_variant_ref_sink (g_variant_new_parsed ("@a{sv} {'colour': <'red'>}"));
	parsed = _ev_sandbox_transition_effect_parse (value, &error);
	g_assert_no_error (error);
	assert_effects_equal (replace, parsed);
	get_effect_values (parsed, &values);
	g_assert_cmpfloat (values.scale, ==, 1);
	g_clear_pointer (&value, g_variant_unref);
	g_clear_object (&parsed);

	for (i = 0; i < G_N_ELEMENTS (refused); i++) {
		value = g_variant_ref_sink (g_variant_new_parsed (refused[i]));
		g_assert_null (_ev_sandbox_transition_effect_parse (value, &error));
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
		g_clear_error (&error);
		g_clear_pointer (&value, g_variant_unref);
	}

	for (i = 0; i < G_N_ELEMENTS (not_finite); i++) {
		GVariantBuilder builder;

		g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
		g_variant_builder_add (&builder, "{sv}", i % 2 ? "scale" : "duration-real",
				       g_variant_new_double (not_finite[i]));
		value = g_variant_ref_sink (g_variant_builder_end (&builder));
		g_assert_null (_ev_sandbox_transition_effect_parse (value, &error));
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
		g_clear_error (&error);
		g_clear_pointer (&value, g_variant_unref);

		g_assert_cmpfloat (_ev_sandbox_page_duration_parse (not_finite[i], &error), ==, -1);
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
		g_clear_error (&error);
	}

	/* Negative durations mean none, as in-process */
	g_assert_cmpfloat (_ev_sandbox_page_duration_parse (-5, &error), ==, -1);
	g_assert_cmpfloat (_ev_sandbox_page_duration_parse (0, &error), ==, 0);
	g_assert_cmpfloat (_ev_sandbox_page_duration_parse (EV_SANDBOX_MAX_DURATION, &error), ==,
			   EV_SANDBOX_MAX_DURATION);
	g_assert_no_error (error);
	g_assert_cmpfloat (_ev_sandbox_page_duration_parse (EV_SANDBOX_MAX_DURATION + 0.5, &error), ==, -1);
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

static void
test_missing_file (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	if (!require_method (method))
		return;

	document = load_sandboxed (method, "does-not-exist.pdf", &error);
	g_assert_null (document);
	g_assert_error (error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
}

static guint
count_open_fds (void)
{
	g_autoptr(GDir) dir = g_dir_open ("/proc/self/fd", 0, NULL);
	guint count = 0;

	g_assert_nonnull (dir);
	while (g_dir_read_name (dir) != NULL)
		count++;

	return count;
}

/* The connection is released from an idle in the thread-default context */
static guint
wait_for_open_fds (guint expected)
{
	gint64 deadline = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
	guint count;

	while ((count = count_open_fds ()) != expected &&
	       g_get_monotonic_time () < deadline) {
		if (!g_main_context_iteration (NULL, FALSE))
			g_usleep (10 * 1000);
	}

	return count;
}

/* Closing documents releases the connection to the helper, its socket
 * and everything else it opened */
static void
test_close_releases (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint before, i;
	gint64 end;

	if (!require_method (method) || !require_backend ("shapes.pdf"))
		return;

	/* Once, for what GLib keeps for the life of the process */
	g_object_unref (load_sandboxed_or_fail (method, "shapes.pdf"));

	/* Let the first document's connection go too */
	end = g_get_monotonic_time () + 500 * 1000;
	while (g_get_monotonic_time () < end) {
		if (!g_main_context_iteration (NULL, FALSE))
			g_usleep (10 * 1000);
	}
	before = count_open_fds ();
	for (i = 0; i < 5; i++)
		g_object_unref (load_sandboxed_or_fail (method, "shapes.pdf"));
	g_assert_cmpuint (wait_for_open_fds (before), ==, before);
}

static void
test_invalid_document (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	EvDocument *document;
	int fd;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	fd = g_file_open_tmp ("ev-sandbox-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	g_assert_cmpint (write (fd, "%PDF-1.4\ngarbage\n", 17), ==, 17);
	close (fd);
	uri = g_filename_to_uri (path, NULL, NULL);

	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	g_assert_false (ev_document_load (document, uri, &error));
	g_assert_nonnull (error);
	g_object_unref (document);

	g_unlink (path);
}

/* The helper itself, not only the probe, must be restricted */
static void
test_restrictions (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	gboolean no_new_privs, landlock, writable;
	EvDocument *document;
	gint seccomp_mode;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "4-page.pdf");
	_ev_sandbox_document_get_restrictions (EV_SANDBOX_DOCUMENT (document),
					       &seccomp_mode, &no_new_privs, &landlock,
					       &writable);
	g_assert_false (writable);

	g_assert_cmpint (seccomp_mode, ==, 2);
	g_assert_true (no_new_privs);
	if (kernel_has_landlock ())
		g_assert_true (landlock);
	else
		g_test_message ("No Landlock here: the helper could write to the document");

	g_object_unref (document);
}

/* bwrap and flatpak-spawn are found where they are installed, also
 * when they are not in PATH */
static void
test_path_without_launcher (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	const gchar *launcher = method == EV_SANDBOX_METHOD_BWRAP ?
				"/usr/bin/bwrap" : "/usr/bin/flatpak-spawn";

	if (method == EV_SANDBOX_METHOD_NONE) {
		g_test_skip ("Only with bwrap or flatpak-spawn");
		return;
	}
	if (!g_file_test (launcher, G_FILE_TEST_IS_EXECUTABLE)) {
		g_test_skip ("The launcher is not in /usr/bin");
		return;
	}
	/* The check runs first in the subprocess, without the launcher in PATH */
	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		EvDocument *document;

		g_setenv ("PATH", "/nonexistent", TRUE);
		_ev_sandbox_check (method, &error);
		g_assert_no_error (error);
		document = load_sandboxed_or_fail (method, "4-page.pdf");
		g_assert_cmpint (ev_document_get_n_pages (document), ==, 4);
		g_object_unref (document);
		return;
	}

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
}

/* A writable fd is reopened read-only before it reaches the helper */
static void
test_load_fd_writable (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = get_data_path ("4-page.pdf");
	g_autofree gchar *contents = NULL;
	g_autofree gchar *path = NULL;
	gboolean no_new_privs, landlock, writable;
	EvDocument *document;
	gint seccomp_mode;
	gsize length;
	int fd;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	g_file_get_contents (source, &contents, &length, &error);
	g_assert_no_error (error);
	fd = g_file_open_tmp ("ev-sandbox-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	g_assert_cmpint (write (fd, contents, length), ==, (gssize) length);
	g_assert_cmpint (fcntl (fd, F_GETFL) & O_ACCMODE, ==, O_RDWR);

	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, NULL, NULL, fd, "application/pdf",
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_nonnull (document);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 4);

	_ev_sandbox_document_get_restrictions (EV_SANDBOX_DOCUMENT (document),
					       &seccomp_mode, &no_new_privs, &landlock,
					       &writable);
	g_assert_false (writable);

	g_object_unref (document);
	g_unlink (path);
}

/* The copy has the bytes of @filename and loads again */
static void
assert_saved_copy (EvDocument  *document,
		   const gchar *source)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *basename = g_path_get_basename (source);
	g_autofree gchar *template = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *saved = NULL;
	gsize expected_len, saved_len;
	EvDocument *copy;
	int fd;

	/* All the extensions, as type detection needs .pdf in .pdf.gz */
	template = g_strconcat ("ev-sandbox-save-XXXXXX", strchr (basename, '.'), NULL);
	fd = g_file_open_tmp (template, &path, &error);
	g_assert_no_error (error);
	close (fd);
	uri = g_filename_to_uri (path, NULL, NULL);

	g_assert_true (ev_document_save (document, uri, &error));
	g_assert_no_error (error);

	g_assert_true (g_file_get_contents (source, &expected, &expected_len, NULL));
	g_assert_true (g_file_get_contents (path, &saved, &saved_len, NULL));
	g_assert_cmpmem (saved, saved_len, expected, expected_len);

	copy = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (copy), ==, ev_document_get_n_pages (document));
	g_object_unref (copy);

	g_unlink (path);
}

/* Saving a copy, also of a document loaded from a descriptor, as the
 * viewer's "Save a Copy" does */
static void
test_save (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	EvDocument *document;
	guint i, n_tested = 0;
	int fd;

	if (!require_method (method))
		return;

	for (i = 0; i < G_N_ELEMENTS (backend_documents); i++) {
		const gchar *filename = backend_documents[i].filename;
		EvDocument *reference = load_reference (filename);

		if (reference == NULL)
			continue;
		g_object_unref (reference);

		g_autofree gchar *source = get_data_path (filename);

		g_test_message ("%s", filename);
		document = load_sandboxed_or_fail (method, filename);
		assert_saved_copy (document, source);
		g_object_unref (document);
		n_tested++;
	}
	g_assert_cmpuint (n_tested, >, 0);

	if (!backend_built ("4-page.pdf"))
		return;

	path = get_data_path ("4-page.pdf");
	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, NULL, NULL, fd, "application/pdf",
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	assert_saved_copy (document, path);

	g_assert_false (ev_document_save (document, "file:///nonexistent-evince-test-dir/a.pdf",
					  &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);

	g_object_unref (document);
}

static const struct {
	const gchar *command;
	const gchar *extension;
} compressors[] = {
	{ "gzip", ".gz" },
	{ "bzip2", ".bz2" },
	{ "xz", ".xz" },
};

/* Replaces the file with a compressed one, whose path it returns; %NULL
 * without the command */
static gchar *
compress_file (const gchar *path,
	       guint        compressor)
{
	g_autofree gchar *command = g_find_program_in_path (compressors[compressor].command);
	g_autoptr(GError) error = NULL;
	const gchar *argv[] = { command, "-f", path, NULL };
	gint status;

	if (command == NULL)
		return NULL;

	g_test_message ("%s", compressors[compressor].command);
	g_assert_true (g_spawn_sync (NULL, (gchar **) argv, NULL, G_SPAWN_DEFAULT,
				     NULL, NULL, NULL, NULL, &status, &error));
	g_assert_no_error (error);
	g_assert_true (g_spawn_check_wait_status (status, NULL));

	return g_strconcat (path, compressors[compressor].extension, NULL);
}

/*
 * The helper decompresses compressed documents itself, and a saved copy
 * is the compressed file, as in-process
 */
static void
test_compressed (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = get_data_path ("4-page.pdf");
	g_autofree gchar *contents = NULL;
	g_autofree gchar *tmp_dir = NULL;
	g_autofree gchar *path = NULL;
	gsize length;
	guint i, n_tested = 0;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	tmp_dir = g_dir_make_tmp ("ev-sandbox-compressed-XXXXXX", &error);
	g_assert_no_error (error);
	path = g_build_filename (tmp_dir, "4-page.pdf", NULL);
	g_assert_true (g_file_get_contents (source, &contents, &length, NULL));

	for (i = 0; i < G_N_ELEMENTS (compressors); i++) {
		g_autofree gchar *compressed = NULL;
		g_autofree gchar *uri = NULL;
		cairo_surface_t *surface;
		EvDocument *document;

		g_assert_true (g_file_set_contents (path, contents, length, NULL));
		compressed = compress_file (path, i);
		if (compressed == NULL)
			continue;

		uri = g_filename_to_uri (compressed, NULL, NULL);
		document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
		g_assert_no_error (error);
		document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
							    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
		g_assert_no_error (error);
		g_assert_cmpint (ev_document_get_n_pages (document), ==, 4);

		surface = render_page (document, 0, 0, 1.0);
		g_assert_nonnull (surface);
		cairo_surface_destroy (surface);

		assert_saved_copy (document, compressed);
		g_object_unref (document);
		g_unlink (compressed);
		n_tested++;
	}

	g_unlink (path);
	g_rmdir (tmp_dir);
	if (n_tested == 0)
		g_test_skip ("No gzip, bzip2 or xz");
}

/*
 * As a crash would.  With bwrap, the process killed is bwrap's: the
 * helper, in its PID namespace, goes a moment later, answering until
 * then.
 */
static void
kill_helper (EvDocument *document)
{
	EvSandboxDocument *sandbox = EV_SANDBOX_DOCUMENT (document);
	GDBusConnection *connection = _ev_sandbox_document_get_connection (sandbox);
	gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;

	g_subprocess_force_exit (_ev_sandbox_document_get_helper (sandbox));
	g_subprocess_wait (_ev_sandbox_document_get_helper (sandbox), NULL, NULL);
	while (!g_dbus_connection_is_closed (connection) && g_get_monotonic_time () < deadline)
		g_usleep (10 * 1000);
	g_assert_true (g_dbus_connection_is_closed (connection));
}

/*
 * The viewer must survive the helper going away, e.g. by a crash: one
 * warning, then every call fails at once, without a warning each.
 */
static void
test_helper_crash (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	GdkRGBA color = { 0., 0., 0., 1. };
	EvRectangle points = { 0, 0, 100, 100 };
	g_autofree EvRectangle *areas = NULL;
	EvDocument *document;
	cairo_surface_t *surface = NULL;
	EvRenderContext *rc;
	EvPage *page;
	gint64 start;
	guint n_areas;

	if (!require_method (method) || !require_backend ("links.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "links.pdf");
	kill_helper (document);

	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "The document helper stopped*");
	g_assert_null (render_page (document, 0, 0, 1.0));
	g_test_assert_expected_messages ();

	start = g_get_monotonic_time ();
	page = ev_document_get_page (document, 1);
	rc = ev_render_context_new (page, 0, 1.0);
	g_assert_null (ev_document_render (document, rc));
	g_assert_null (ev_document_get_thumbnail (document, rc));
	g_assert_null (ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page));
	g_assert_false (ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page,
							  &areas, &n_areas));
	g_assert_null (ev_document_text_get_text_mapping (EV_DOCUMENT_TEXT (document), page));
	g_assert_null (ev_document_find_find_text (EV_DOCUMENT_FIND (document), page,
						   "needle", 0));
	ev_mapping_list_unref (ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page));
	g_object_unref (ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document)));
	g_assert_cmpint (ev_document_links_find_link_page (EV_DOCUMENT_LINKS (document), "target"), ==, -1);
	g_assert_null (ev_selection_get_selected_text (EV_SELECTION (document), page,
						       EV_SELECTION_STYLE_GLYPH, &points));
	ev_selection_render_selection (EV_SELECTION (document), rc, &surface, &points, NULL,
				       EV_SELECTION_STYLE_GLYPH, &color, &color);
	/* An empty selection */
	g_assert_nonnull (surface);
	cairo_surface_destroy (surface);
	/* Not one timeout per call: the shortest is 10 seconds */
	g_assert_cmpint (g_get_monotonic_time () - start, <, 5 * G_TIME_SPAN_SECOND);
	g_object_unref (rc);
	g_object_unref (page);

	/* What was loaded stays */
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 3);

	g_object_unref (document);
}

/* Without cache, as for thumbnails, the helper does not walk every page
 * at load: the size and label of each page are fetched when first
 * needed, hence not once the helper is gone */
static void
test_no_cache (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *uri = get_data_uri ("test-page-labels.pdf");
	g_autoptr(GError) error = NULL;
	g_autofree gchar *label = NULL;
	gdouble width, height, expected_width, expected_height;
	cairo_surface_t *surface;
	EvDocument *document, *reference;

	if (!require_method (method) || !require_backend ("test-page-labels.pdf"))
		return;

	reference = load_in_process ("test-page-labels.pdf", &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NO_CACHE, NULL, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 5);

	surface = render_page (document, 0, 0, 1.0);
	g_assert_nonnull (surface);
	cairo_surface_destroy (surface);

	ev_document_get_page_size (reference, 1, &expected_width, &expected_height);
	ev_document_get_page_size (document, 1, &width, &height);
	g_assert_cmpfloat (width, ==, expected_width);
	g_assert_cmpfloat (height, ==, expected_height);
	label = ev_document_get_page_label (document, 1);
	g_assert_cmpstr (label, ==, "ii");

	kill_helper (document);

	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "The document helper stopped*");
	ev_document_get_page_size (document, 4, &width, &height);
	g_test_assert_expected_messages ();
	g_assert_cmpfloat (width, ==, 0);
	g_assert_cmpfloat (height, ==, 0);

	/* Fetched before, kept */
	ev_document_get_page_size (document, 1, &width, &height);
	g_assert_cmpfloat (width, ==, expected_width);

	g_object_unref (document);
	g_object_unref (reference);
}

/* Misbehaving helpers */

#define SHORT_TIMEOUT_MS 500

static gchar *
use_fake_helper (const gchar *mode)
{
	gchar *real = g_strdup (g_getenv ("EV_DOCUMENT_HELPER"));
	g_autofree gchar *fake = g_strconcat (g_getenv ("EV_TEST_FAKE_HELPER_PREFIX"), mode, NULL);

	g_assert_true (g_file_test (fake, G_FILE_TEST_IS_EXECUTABLE));
	g_setenv ("EV_DOCUMENT_HELPER", fake, TRUE);
	_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS);

	return real;
}

static void
restore_helper (gchar *real)
{
	g_setenv ("EV_DOCUMENT_HELPER", real, TRUE);
	g_free (real);
	_ev_sandbox_document_set_timeouts (0, 0, 0);
}

static gpointer
cancel_later (gpointer data)
{
	g_usleep (100 * G_TIME_SPAN_MILLISECOND);
	g_cancellable_cancel (G_CANCELLABLE (data));

	return NULL;
}

static void
wait_done (GObject      *source,
	   GAsyncResult *result,
	   gpointer      user_data)
{
	gboolean *exited = user_data;

	*exited = g_subprocess_wait_finish (G_SUBPROCESS (source), result, NULL);
}

static gboolean
set_true (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

/* Whether @process exits within a few seconds */
static gboolean
wait_briefly (GSubprocess *process)
{
	gboolean exited = FALSE, timed_out = FALSE;
	guint id;

	g_subprocess_wait_async (process, NULL, wait_done, &exited);
	id = g_timeout_add_seconds (5, set_true, &timed_out);
	while (!exited && !timed_out)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (id);

	return exited;
}

static void
test_hung_handshake (void)
{
	g_autoptr(GCancellable) cancellable = g_cancellable_new ();
	g_autoptr(GError) error = NULL;
	gchar *real = use_fake_helper ("hang-handshake");
	EvDocument *document;
	GThread *thread;
	gint64 start;

	start = g_get_monotonic_time ();
	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_null (document);
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
	g_assert_cmpint (g_get_monotonic_time () - start, <, 10 * G_TIME_SPAN_SECOND);
	g_clear_error (&error);

	/* The caller's cancellable stops the handshake too */
	_ev_sandbox_document_set_timeouts (60 * 1000, 0, 0);
	thread = g_thread_new ("cancel", cancel_later, cancellable);
	start = g_get_monotonic_time ();
	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     cancellable, &error);
	g_thread_join (thread);
	g_assert_null (document);
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
	g_assert_cmpint (g_get_monotonic_time () - start, <, 10 * G_TIME_SPAN_SECOND);

	restore_helper (real);
}

/* A helper that times out, or whose load is cancelled, is stopped, so
 * later calls do not wait again */
static void
test_hung_load (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GFile) file = g_file_new_for_uri (uri);
	gchar *real = use_fake_helper ("hang-load");
	guint i;

	for (i = 0; i < 2; i++) {
		g_autoptr(GCancellable) cancellable = g_cancellable_new ();
		g_autoptr(GError) error = NULL;
		GThread *thread = NULL;
		GSubprocess *helper;
		EvDocument *document;
		gint64 start;

		if (i == 1) {
			_ev_sandbox_document_set_timeouts (0, 60 * 1000, 0);
			thread = g_thread_new ("cancel", cancel_later, cancellable);
		}

		document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
						     NULL, &error);
		g_assert_no_error (error);
		helper = _ev_sandbox_document_get_helper (EV_SANDBOX_DOCUMENT (document));

		start = g_get_monotonic_time ();
		g_assert_false (ev_document_load_gfile (document, file, EV_DOCUMENT_LOAD_FLAG_NONE,
							cancellable, &error));
		g_assert_cmpint (g_get_monotonic_time () - start, <, 10 * G_TIME_SPAN_SECOND);
		if (thread != NULL) {
			g_thread_join (thread);
			g_assert_error (error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
		} else {
			g_assert_error (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
		}
		g_clear_error (&error);

		/* Stopped, not left waiting */
		g_assert_true (wait_briefly (helper));
		g_assert_true (g_subprocess_get_if_signaled (helper));

		/* Long timeouts: a call that waited for one would be far over the bound */
		_ev_sandbox_document_set_timeouts (60 * 1000, 60 * 1000, 60 * 1000);
		start = g_get_monotonic_time ();
		g_assert_false (ev_document_load_gfile (document, file, EV_DOCUMENT_LOAD_FLAG_NONE,
							NULL, &error));
		g_assert_nonnull (error);
		g_assert_cmpint (g_get_monotonic_time () - start, <, 10 * G_TIME_SPAN_SECOND);
		_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS);

		g_object_unref (document);
	}

	restore_helper (real);
}

/* The check runs the helper itself, says why it failed, and remembers
 * the failure: it is not run again for every document */
static void
test_check (void)
{
	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		g_autoptr(GError) again = NULL;
		gchar *real = use_fake_helper ("fail-check");

		g_assert_false (_ev_sandbox_check (EV_SANDBOX_METHOD_NONE, &error));
		g_test_message ("%s", error->message);
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_assert_nonnull (strstr (error->message, "exit status 1"));
		g_assert_nonnull (strstr (error->message, "Cannot restrict the helper: fake failure"));

		/* The working helper is not run */
		restore_helper (real);
		g_assert_false (_ev_sandbox_check (EV_SANDBOX_METHOD_NONE, &again));
		g_assert_error (again, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_assert_cmpstr (again->message, ==, error->message);
		return;
	}

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
}

/*
 * A helper that passes --check, but cannot use the socket or pass
 * descriptors through it, fails the check: otherwise every document
 * would fail to load, instead of loading in-process with EV_SANDBOX=auto
 */
static void
test_check_connection (gconstpointer data)
{
	const gchar *mode = data;

	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		gchar *real = use_fake_helper (mode);

		g_assert_false (_ev_sandbox_check (EV_SANDBOX_METHOD_NONE, &error));
		g_test_message ("%s", error->message);
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_assert_nonnull (strstr (error->message, "cannot talk to the viewer"));
		restore_helper (real);
		return;
	}

	g_test_trap_subprocess (NULL, 20 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
}

/* A check that does not finish fails after its timeout */
static void
test_check_timeout (void)
{
	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		gchar *real = use_fake_helper ("hang-check");
		gint64 start;

		_ev_sandbox_set_check_timeout (SHORT_TIMEOUT_MS);
		start = g_get_monotonic_time ();
		g_assert_false (_ev_sandbox_check (EV_SANDBOX_METHOD_NONE, &error));
		g_assert_cmpint (g_get_monotonic_time () - start, <, 10 * G_TIME_SPAN_SECOND);
		g_test_message ("%s", error->message);
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		g_assert_nonnull (strstr (error->message, "within"));

		_ev_sandbox_set_check_timeout (0);
		restore_helper (real);
		return;
	}

	g_test_trap_subprocess (NULL, 20 * G_USEC_PER_SEC, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
}

/* Only the errors the viewer acts on are taken from the helper */
static void
test_remote_errors (void)
{
	/* The fake helper sends G_IO_ERROR_CANCELLED, an unknown GError
	 * domain, an unknown D-Bus error, and EV_DOCUMENT_ERROR_ENCRYPTED */
	static const EvDocumentError expected[] = {
		EV_DOCUMENT_ERROR_INVALID,
		EV_DOCUMENT_ERROR_INVALID,
		EV_DOCUMENT_ERROR_INVALID,
		EV_DOCUMENT_ERROR_ENCRYPTED,
	};
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	gchar *real = use_fake_helper ("bad-errors");
	EvDocument *document;
	guint i;

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);

	for (i = 0; i < G_N_ELEMENTS (expected); i++) {
		g_assert_false (ev_document_load (document, uri, &error));
		g_test_message ("%s %d: %s", g_quark_to_string (error->domain),
				error->code, error->message);
		g_assert_error (error, EV_DOCUMENT_ERROR, expected[i]);
		g_assert_false (g_dbus_error_is_remote_error (error));
		g_clear_error (&error);
	}

	g_object_unref (document);
	restore_helper (real);
}

static void
expect_refused (const gchar *pattern)
{
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING, pattern);
}

/* A helper that answers with data the viewer must refuse */
static void
test_bad_replies (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autofree EvRectangle *areas = NULL;
	gchar *real = use_fake_helper ("bad-replies");
	EvSourceLink source = { (gchar *) "a.tex", 1, -1 };
	EvRectangle points = { 0, 0, 50, 50 };
	GdkRGBA color = { 0., 0., 0., 1. };
	cairo_surface_t *surface = NULL;
	EvDocumentInfo *info;
	EvMappingList *links;
	GListModel *model;
	EvRenderContext *rc;
	EvDocument *document;
	EvPage *page0, *page1;
	g_autofree gchar *export_path = NULL;
	gchar *text;
	guint n_areas = 0, i;
	gint fd;

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_LINKS (document));
	g_assert_true (EV_IS_SELECTION (document));
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);

	/* Only the valid fields of the info, only known options */
	info = ev_document_get_info (document);
	g_assert_cmpstr (info->title, ==, "Fake");
	g_assert_null (info->author);
	g_assert_false (info->fields_mask & (EV_DOCUMENT_INFO_AUTHOR | EV_DOCUMENT_INFO_CREATION_DATETIME |
					     EV_DOCUMENT_INFO_LAYOUT | EV_DOCUMENT_INFO_PERMISSIONS));
	g_assert_null (ev_document_info_get_created_datetime (info));
	g_assert_cmpint (ev_document_find_get_supported_options (EV_DOCUMENT_FIND (document)), ==, 0);
	g_assert_cmphex (ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (document)), ==,
			 (EV_FILE_EXPORTER_CAN_NUMBER_UP << 1) - 1);

	page0 = ev_document_get_page (document, 0);
	page1 = ev_document_get_page (document, 1);

	/* Three characters: four rectangles, none, and two */
	text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page0);
	g_assert_cmpstr (text, ==, "abc");
	g_free (text);
	expect_refused ("*text layout of page 0 refused: 4 rectangles for 3 characters");
	g_assert_false (ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page0,
							  &areas, &n_areas));
	g_test_assert_expected_messages ();
	g_assert_null (areas);
	g_assert_cmpuint (n_areas, ==, 0);
	expect_refused ("*text layout of page 0 refused: 0 rectangles for 3 characters");
	g_assert_false (ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page0,
							  &areas, &n_areas));
	g_test_assert_expected_messages ();
	g_assert_null (areas);
	g_assert_true (ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page0,
							 &areas, &n_areas));
	g_assert_nonnull (areas);
	g_assert_cmpuint (n_areas, ==, 2);
	g_clear_pointer (&areas, g_free);

	/* A text that changes */
	text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page1);
	g_free (text);
	expect_refused ("*text of page 1 refused: it changed");
	g_assert_null (ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page1));
	g_test_assert_expected_messages ();

	/* A failure with more rectangles than characters */
	g_assert_false (ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page1,
							  &areas, &n_areas));
	g_assert_null (areas);
	g_assert_cmpuint (n_areas, ==, 0);

	/* Attributes past the end of the text */
	expect_refused ("*text attributes of page 1 refused*");
	g_assert_null (ev_document_text_get_text_attrs (EV_DOCUMENT_TEXT (document), page1));
	g_test_assert_expected_messages ();

	expect_refused ("*text mapping of page 0 refused*");
	g_assert_null (ev_document_text_get_text_mapping (EV_DOCUMENT_TEXT (document), page0));
	g_test_assert_expected_messages ();

	expect_refused ("*text attributes of page 0 refused*");
	g_assert_null (ev_document_text_get_text_attrs (EV_DOCUMENT_TEXT (document), page0));
	g_test_assert_expected_messages ();

	/* Callers get an empty model rather than NULL */
	expect_refused ("*outline refused*");
	model = ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document));
	g_test_assert_expected_messages ();
	g_assert_nonnull (model);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 0);
	g_object_unref (model);

	links = ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page0);
	g_assert_cmpuint (ev_mapping_list_length (links), ==, 0);
	ev_mapping_list_unref (links);

	expect_refused ("*link page refused: 99");
	g_assert_cmpint (ev_document_links_find_link_page (EV_DOCUMENT_LINKS (document), "x"), ==, -1);
	g_test_assert_expected_messages ();

	expect_refused ("*link destination refused*");
	g_assert_null (ev_document_links_find_link_dest (EV_DOCUMENT_LINKS (document), "x"));
	g_test_assert_expected_messages ();

	expect_refused ("*search in page 0 refused*");
	g_assert_null (ev_document_find_find_text (EV_DOCUMENT_FIND (document), page0, "a", 0));
	g_test_assert_expected_messages ();

	/* The helper parses the SyncTeX file: its results are checked */
	g_assert_true (ev_document_has_synctex (document));
	expect_refused ("*SyncTeX backward search refused*");
	g_assert_null (ev_document_synctex_backward_search (document, 0, 1, 1));
	g_test_assert_expected_messages ();
	expect_refused ("*SyncTeX forward search refused*");
	g_assert_null (ev_document_synctex_forward_search (document, &source));
	g_test_assert_expected_messages ();

	/* Surfaces: too large, not sealed */
	expect_refused ("*rendering of page 0 failed: Unexpected surface size 1000x1000");
	g_assert_null (render_page (document, 0, 0, 1.0));
	g_test_assert_expected_messages ();

	rc = ev_render_context_new (page0, 0, 1.0);
	expect_refused ("*selection of page 0 failed: Surface is not a sealed memfd");
	ev_selection_render_selection (EV_SELECTION (document), rc, &surface, &points, NULL,
				       EV_SELECTION_STYLE_GLYPH, &color, &color);
	g_test_assert_expected_messages ();
	g_assert_nonnull (surface);
	cairo_surface_destroy (surface);
	g_object_unref (rc);

	/* Exported files: a directory, empty, too large, and none at all */
	fd = g_file_open_tmp ("ev-sandbox-export-XXXXXX", &export_path, &error);
	g_assert_no_error (error);
	close (fd);
	for (i = 0; i < 4; i++) {
		expect_refused (i < 3 ? "Sandboxed export failed: Invalid exported file" :
				"Sandboxed export failed: No file descriptor in the reply");
		export_document (document, EV_FILE_FORMAT_PDF, export_path);
		g_test_assert_expected_messages ();
		g_assert_cmpint (get_file_size (export_path), ==, 0);
	}
	/* ExportEnd() may convert the whole document: it can take longer than
	 * the render of a page */
	export_document (document, EV_FILE_FORMAT_PDF, export_path);
	g_assert_cmpint (get_file_size (export_path), >, 0);
	g_unlink (export_path);

	/* A render that never answers: the helper is stopped, once */
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "The document helper stopped*");
	g_assert_null (render_page (document, 1, 0, 1.0));
	g_test_assert_expected_messages ();
	g_assert_null (render_page (document, 0, 0, 1.0));

	g_object_unref (page0);
	g_object_unref (page1);
	g_object_unref (document);
	restore_helper (real);
}

/* A helper whose replies, taken as they come, would crash the viewer */
static void
test_odd_replies (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autofree EvRectangle *areas = NULL;
	gchar *real = use_fake_helper ("odd-replies");
	EvRectangle points = { 0, 0, 5, 5 };
	GdkRGBA color = { 0., 0., 0., 1. };
	cairo_surface_t *surface = NULL;
	cairo_region_t *region;
	EvRenderContext *rc;
	EvDocument *document;
	EvPage *page;
	gchar *label, *text;
	guint n_areas = 1;

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);

	/* No info in the reply: an empty one, as the backends give */
	g_assert_nonnull (ev_document_get_info (document));
	g_assert_null (ev_document_get_title (document));

	/* A label too long: the page number instead */
	label = ev_document_get_page_label (document, 0);
	g_assert_cmpstr (label, ==, "1");
	g_free (label);

	page = ev_document_get_page (document, 0);

	/* No text: no layout, as with poppler */
	text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page);
	g_assert_cmpstr (text, ==, "");
	g_free (text);
	g_assert_false (ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (document), page,
							  &areas, &n_areas));
	g_assert_null (areas);
	g_assert_cmpuint (n_areas, ==, 0);

	/* A match that continues past the last result */
	expect_refused ("*search in page 0 refused*");
	g_assert_null (ev_document_find_find_text (EV_DOCUMENT_FIND (document), page, "a", 0));
	g_test_assert_expected_messages ();

	/* Callers expect a region and a surface, even when the helper fails */
	rc = ev_render_context_new (page, 0, 1.0);
	expect_refused ("*selection region of page 0 refused*");
	region = ev_selection_get_selection_region (EV_SELECTION (document), rc,
						    EV_SELECTION_STYLE_GLYPH, &points);
	g_test_assert_expected_messages ();
	g_assert_nonnull (region);
	g_assert_cmpint (cairo_region_num_rectangles (region), ==, 0);
	cairo_region_destroy (region);

	expect_refused ("*selection of page 0 failed*");
	ev_selection_render_selection (EV_SELECTION (document), rc, &surface, &points, NULL,
				       EV_SELECTION_STYLE_GLYPH, &color, &color);
	g_test_assert_expected_messages ();
	g_assert_nonnull (surface);
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 10);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 1000);
	cairo_surface_destroy (surface);
	g_object_unref (rc);

	/* Each side of the surface is checked against its own */
	expect_refused ("*rendering of page 0 failed: Unexpected surface size 1000x1000");
	g_assert_null (render_page (document, 0, 0, 1.0));
	g_test_assert_expected_messages ();

	g_object_unref (page);
	g_object_unref (document);
	restore_helper (real);
}

/* Isolation */

typedef struct {
	gchar      *canary_dir;
	gchar      *canary;
	gchar      *document_copy;
	gchar      *tmp_file;
	gchar      *abstract;
	GSocket    *tcp;
	GSocket    *udp;
	GSocket    *unix_listener;
	GHashTable *results;
} Probe;

/* The environment running the tests may forbid some of these sockets;
 * the corresponding checks are then skipped */
static GSocket *
listen_on (GSocketFamily   family,
	   GSocketType     type,
	   GSocketAddress *address)
{
	g_autoptr(GError) error = NULL;
	GSocket *socket;

	socket = g_socket_new (family, type, G_SOCKET_PROTOCOL_DEFAULT, &error);
	if (socket != NULL && g_socket_bind (socket, address, TRUE, &error) &&
	    (type != G_SOCKET_TYPE_STREAM || g_socket_listen (socket, &error))) {
		g_socket_set_blocking (socket, FALSE);
		return socket;
	}

	g_test_message ("Cannot create test socket, check skipped: %s", error->message);
	g_clear_object (&socket);

	return NULL;
}

static GSocket *
listen_inet (GSocketType   type,
	     gint         *port)
{
	g_autoptr(GInetAddress) loopback = g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
	g_autoptr(GSocketAddress) address = g_inet_socket_address_new (loopback, 0);
	g_autoptr(GSocketAddress) bound = NULL;
	GSocket *socket;

	*port = 0;
	socket = listen_on (G_SOCKET_FAMILY_IPV4, type, address);
	if (socket == NULL)
		return NULL;

	bound = g_socket_get_local_address (socket, NULL);
	if (bound != NULL)
		*port = g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (bound));

	return socket;
}

static GSocket *
listen_abstract (const gchar *name)
{
	g_autoptr(GSocketAddress) address = NULL;

	address = g_unix_socket_address_new_with_type (name, -1, G_UNIX_SOCKET_ADDRESS_ABSTRACT);

	return listen_on (G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM, address);
}

/* Like the viewer sends a document: a read-only fd */
static void
send_read_only_fd (int          socket_fd,
		   const gchar *path)
{
	union {
		char buf[CMSG_SPACE (sizeof (int))];
		struct cmsghdr align;
	} control;
	struct msghdr msg = { 0, };
	struct cmsghdr *cmsg;
	struct iovec iov;
	char byte = 'd';
	int fd;

	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);

	iov.iov_base = &byte;
	iov.iov_len = 1;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = control.buf;
	msg.msg_controllen = sizeof (control.buf);
	cmsg = CMSG_FIRSTHDR (&msg);
	cmsg->cmsg_level = SOL_SOCKET;
	cmsg->cmsg_type = SCM_RIGHTS;
	cmsg->cmsg_len = CMSG_LEN (sizeof (int));
	memcpy (CMSG_DATA (cmsg), &fd, sizeof (int));

	g_assert_cmpint (sendmsg (socket_fd, &msg, 0), ==, 1);
	close (fd);
}

static void
probe_run (Probe          *probe,
	   EvSandboxMethod method,
	   const gchar    *extra_arg)
{
	g_autoptr(GSubprocess) proc = NULL;
	g_autoptr(GPtrArray) argv = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GString) output = g_string_new (NULL);
	g_autofree gchar *document = get_data_path ("4-page.pdf");
	g_autofree gchar *bus = NULL;
	g_auto(GStrv) lines = NULL;
	const gchar *build_root;
	const gchar *probe_path;
	gint tcp_port, udp_port;
	int fds[2];
	guint i;

	probe_path = g_getenv ("EV_SANDBOX_PROBE");
	g_assert_nonnull (probe_path);

	/* A private file in the build tree, which is under $HOME in a
	 * typical development setup, but is not exposed to the sandbox */
	build_root = g_getenv ("EV_TEST_BUILD_ROOT");
	g_assert_nonnull (build_root);
	probe->canary_dir = g_build_filename (build_root, "ev-sandbox-canary-XXXXXX", NULL);
	g_assert_nonnull (g_mkdtemp (probe->canary_dir));
	probe->canary = g_build_filename (probe->canary_dir, "secret", NULL);
	probe->document_copy = g_build_filename (probe->canary_dir, "document", NULL);
	g_file_set_contents (probe->document_copy, "original", -1, &error);
	g_assert_no_error (error);
	g_file_set_contents (probe->canary, "secret", -1, &error);
	g_assert_no_error (error);

	probe->tmp_file = g_strdup_printf ("/tmp/ev-sandbox-probe-%d-%u",
					   getpid (), g_random_int ());
	probe->abstract = g_strdup_printf ("ev-sandbox-test-%d-%u", getpid (), g_random_int ());
	probe->tcp = listen_inet (G_SOCKET_TYPE_STREAM, &tcp_port);
	probe->udp = listen_inet (G_SOCKET_TYPE_DATAGRAM, &udp_port);
	probe->unix_listener = listen_abstract (probe->abstract);

	bus = g_build_filename (g_get_user_runtime_dir (), "bus", NULL);

	argv = g_ptr_array_new_with_free_func (g_free);
	g_ptr_array_add (argv, g_strdup (probe_path));
	g_ptr_array_add (argv, g_strdup_printf ("--canary=%s", probe->canary));
	g_ptr_array_add (argv, g_strdup_printf ("--canary-dir=%s", probe->canary_dir));
	g_ptr_array_add (argv, g_strdup_printf ("--document=%s", document));
	g_ptr_array_add (argv, g_strdup_printf ("--document-copy=%s", probe->document_copy));
	g_ptr_array_add (argv, g_strdup_printf ("--home=%s", g_get_home_dir ()));
	if (g_file_test (bus, G_FILE_TEST_EXISTS))
		g_ptr_array_add (argv, g_strdup_printf ("--bus=%s", bus));
	if (probe->unix_listener != NULL)
		g_ptr_array_add (argv, g_strdup_printf ("--abstract=%s", probe->abstract));
	g_ptr_array_add (argv, g_strdup_printf ("--tmp-file=%s", probe->tmp_file));
	if (tcp_port > 0)
		g_ptr_array_add (argv, g_strdup_printf ("--tcp-port=%d", tcp_port));
	if (udp_port > 0)
		g_ptr_array_add (argv, g_strdup_printf ("--udp-port=%d", udp_port));
	if (extra_arg != NULL)
		g_ptr_array_add (argv, g_strdup (extra_arg));
	g_ptr_array_add (argv, NULL);

	g_assert_cmpint (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds), ==, 0);
	proc = _ev_sandbox_spawn (method, (const gchar * const *) argv->pdata, fds[1], &error);
	g_assert_no_error (error);
	send_read_only_fd (fds[0], probe->document_copy);

	for (;;) {
		gchar buffer[4096];
		ssize_t n = read (fds[0], buffer, sizeof (buffer));

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		g_string_append_len (output, buffer, n);
	}
	close (fds[0]);

	g_subprocess_wait_check (proc, NULL, &error);
	g_assert_no_error (error);

	probe->results = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
	lines = g_strsplit (output->str, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		gchar *equal = strchr (lines[i], '=');

		if (equal == NULL)
			continue;
		/* Unsandboxed, this would list the user's home directory */
		if (!g_str_has_prefix (lines[i], "home_entries="))
			g_test_message ("%s", lines[i]);
		g_hash_table_insert (probe->results,
				     g_strndup (lines[i], equal - lines[i]),
				     g_strdup (equal + 1));
	}
}

static void
probe_clear (Probe *probe)
{
	if (probe->canary != NULL)
		g_unlink (probe->canary);
	if (probe->document_copy != NULL)
		g_unlink (probe->document_copy);
	g_free (probe->document_copy);
	if (probe->canary_dir != NULL)
		g_rmdir (probe->canary_dir);
	if (probe->tmp_file != NULL)
		g_unlink (probe->tmp_file);
	g_free (probe->canary);
	g_free (probe->canary_dir);
	g_free (probe->tmp_file);
	g_free (probe->abstract);
	g_clear_object (&probe->tcp);
	g_clear_object (&probe->udp);
	g_clear_object (&probe->unix_listener);
	g_clear_pointer (&probe->results, g_hash_table_unref);
}

static const gchar *
probe_get (Probe       *probe,
	   const gchar *name)
{
	const gchar *value = g_hash_table_lookup (probe->results, name);

	if (value == NULL)
		g_error ("Probe did not report %s", name);

	return value;
}

static void
assert_denied (Probe       *probe,
	       const gchar *name)
{
	const gchar *value = probe_get (probe, name);

	if (!g_str_has_prefix (value, "denied:"))
		g_error ("Sandbox escape: %s=%s", name, value);
}

static void
assert_nothing_received (GSocket *socket)
{
	g_autoptr(GError) error = NULL;
	GSocket *client;
	gchar buffer[16];

	if (socket == NULL)
		return;

	if (g_socket_get_socket_type (socket) == G_SOCKET_TYPE_STREAM) {
		client = g_socket_accept (socket, NULL, &error);
		g_assert_null (client);
	} else {
		g_assert_cmpint (g_socket_receive (socket, buffer, sizeof (buffer), NULL, &error), ==, -1);
	}
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
}

static void
assert_errno (Probe       *probe,
	      const gchar *name,
	      int          errnum)
{
	g_autofree gchar *expected = g_strdup_printf ("denied:%s", g_strerror (errnum));
	const gchar *value = probe_get (probe, name);

	if (!g_str_equal (value, expected))
		g_error ("%s=%s, expected %s", name, value, expected);
}

/* Only the parent directories of read-only software mounts may show up
 * in $HOME, never the user's files */
static void
assert_home_hidden (Probe *probe)
{
	const gchar *home = g_get_home_dir ();
	const gchar *entries;
	g_autoptr(GPtrArray) mounts = g_ptr_array_new_with_free_func (g_free);
	g_auto(GStrv) names = NULL;
	const gchar *env;
	guint i, j;

	if (!g_hash_table_contains (probe->results, "home_entries"))
		return;
	entries = probe_get (probe, "home_entries");
	g_test_message ("$HOME in the sandbox: %s", entries);

	g_ptr_array_add (mounts, g_strdup (g_getenv ("EV_TEST_LIBDIR")));
	g_ptr_array_add (mounts, g_strdup (g_getenv ("EV_TEST_LIBEXECDIR")));
	g_ptr_array_add (mounts, g_strdup (g_getenv ("EV_TEST_DATADIR")));
	g_ptr_array_add (mounts, g_strdup (g_getenv ("EV_BACKENDS_DIR")));
	g_ptr_array_add (mounts, g_path_get_dirname (g_getenv ("EV_DOCUMENT_HELPER")));
	g_ptr_array_add (mounts, g_path_get_dirname (g_getenv ("EV_SANDBOX_PROBE")));
	env = g_getenv ("LD_LIBRARY_PATH");
	if (env != NULL) {
		g_auto(GStrv) dirs = g_strsplit (env, ":", -1);

		for (i = 0; dirs[i] != NULL; i++)
			g_ptr_array_add (mounts, g_strdup (dirs[i]));
	}

	names = g_strsplit (entries, "/", -1);
	for (i = 0; names[i] != NULL; i++) {
		g_autofree gchar *prefix = g_build_filename (home, names[i], NULL);
		gboolean found = FALSE;

		if (*names[i] == '\0')
			continue;
		for (j = 0; j < mounts->len && !found; j++) {
			const gchar *mount = g_ptr_array_index (mounts, j);

			found = mount != NULL && g_str_has_prefix (mount, prefix) &&
				(mount[strlen (prefix)] == '/' || mount[strlen (prefix)] == '\0');
		}
		if (!found)
			g_error ("Sandbox exposes %s", prefix);
	}
}

/*
 * When the call already failed differently before the filter, the
 * environment refuses it on its own (e.g. a seccomp filter of a
 * container or of the tool running the tests), and the result after
 * the filter proves nothing: the test is then incomplete, or fails
 * with EV_TEST_SANDBOX_REQUIRED.
 */
static void
assert_filtered (Probe       *probe,
		 const gchar *name,
		 const gchar *kernel_result,
		 int          filter_errnum)
{
	g_autofree gchar *kernel_name = g_strconcat ("kernel", name, NULL);
	g_autofree gchar *filter_name = g_strconcat ("seccomp", name, NULL);
	const gchar *before = probe_get (probe, kernel_name);

	if (!g_str_equal (before, kernel_result)) {
		g_autofree gchar *message = NULL;

		message = g_strdup_printf ("%s gives %s without the filter, not %s: "
					   "something else refuses it, so the filter "
					   "cannot be told apart",
					   kernel_name, before, kernel_result);
		if (sandbox_required ())
			g_error ("%s", message);
		g_test_incomplete (message);
		return;
	}

	assert_errno (probe, filter_name, filter_errnum);
}

/*
 * The seccomp filter, told apart from the kernel's own refusals: the
 * probe makes each call before and after applying the filter, and the
 * calls are chosen so that the answers differ.  A refusal by the
 * system (AppArmor's user namespace rule, user.max_user_namespaces)
 * gives EINVAL here, not EPERM.
 */
static void
assert_seccomp_filter (Probe *probe)
{
	g_autofree gchar *allowed_or_ok = NULL;
	g_autofree gchar *enotty = g_strdup_printf ("denied:%s", g_strerror (ENOTTY));
	g_autofree gchar *einval = g_strdup_printf ("denied:%s", g_strerror (EINVAL));

	g_assert_cmpstr (probe_get (probe, "restrict_self"), ==, "ok");

	assert_filtered (probe, "_inet_socket", "allowed", EAFNOSUPPORT);
	assert_filtered (probe, "_tiocsti", enotty, EPERM);
	assert_filtered (probe, "_unshare_user_invalid", einval, EPERM);
	assert_filtered (probe, "_clone_newuser_fs", einval, EPERM);

	/* Not proof on their own, see above */
	assert_errno (probe, "seccomp_unshare_user", EPERM);
	assert_errno (probe, "seccomp_clone_newuser", EPERM);
}

/*
 * Neither the contents nor the metadata of the document can be changed
 * through its read-only fd without opening it for writing: the seccomp
 * filter alone ensures it, with or without Landlock.
 */
static void
assert_document_filtered (Probe *probe)
{
	static const gchar *blocked[] = {
		"modify_fchmod", "modify_fchmodat", "modify_fchmodat2", "modify_chmod",
		"modify_fchown", "modify_fchownat", "modify_chown", "modify_lchown",
		"modify_chown32", "modify_fchown32", "modify_lchown32",
		"modify_fsetxattr", "modify_setxattr", "modify_lsetxattr",
		"modify_fremovexattr", "modify_removexattr", "modify_lremovexattr",
		"modify_setxattrat", "modify_removexattrat",
		"modify_ioctl_setflags", "modify_ioctl_fssetxattr", "modify_ioctl_setversion",
		"modify_file_setattr",
		"modify_futimens", "modify_utimensat", "modify_utimensat_time64",
		"modify_utimes", "modify_utime", "modify_futimesat",
		"modify_truncate", "modify_truncate64", "modify_fallocate",
		"modify_openat_trunc", "modify_open_trunc",
		"modify_openat_trunc_noaccess", "modify_open_trunc_noaccess",
		NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *contents = NULL;
	guint i;

	g_assert_cmpstr (probe_get (probe, "restrict_self"), ==, "ok");
	assert_errno (probe, "write_document_fd", EBADF);

	/* EPERM from the filter; without it, as the owner of the file,
	 * these succeed (or fail with ENOENT or EOPNOTSUPP) */
	for (i = 0; blocked[i] != NULL; i++) {
		/* Syscalls this architecture does not have */
		if (!g_hash_table_contains (probe->results, blocked[i]))
			continue;
		assert_errno (probe, blocked[i], EPERM);
	}

	/* ftruncate() needs an fd open for writing: the kernel refuses it,
	 * and it stays allowed for memfds */
	assert_errno (probe, "modify_ftruncate", EINVAL);
	/* openat2() hides its flags from the filter */
	if (g_hash_table_contains (probe->results, "modify_openat2_trunc"))
		assert_errno (probe, "modify_openat2_trunc", ENOSYS);

	g_file_get_contents (probe->document_copy, &contents, NULL, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (contents, ==, "original");
}

/*
 * A read-only fd stays read-only, and neither the contents nor the
 * metadata of the document can be changed through it.  The probe
 * applies the helper's restrictions in every run, so this holds with
 * and without bwrap.
 */
static void
assert_document_unchanged (Probe *probe)
{
	if (kernel_has_landlock ()) {
		g_assert_cmpstr (probe_get (probe, "landlock"), ==, "yes");
		assert_denied (probe, "reopen_document_write");
	} else {
		g_test_incomplete ("No Landlock: the document can be reopened for writing");
	}

	assert_document_filtered (probe);
}

static void
test_isolation (void)
{
	Probe probe = { NULL, };

	if (!require_method (sandbox_method))
		return;

	probe_run (&probe, sandbox_method, NULL);

	/* Files: only the document passed as a file descriptor is readable */
	assert_denied (&probe, "read_canary");
	assert_denied (&probe, "list_canary_dir");
	assert_denied (&probe, "read_document");
	assert_denied (&probe, "read_passwd");
	assert_home_hidden (&probe);

	/* Nothing is writable except a private /tmp */
	assert_denied (&probe, "write_usr");
	assert_denied (&probe, "write_exe_dir");
	g_assert_cmpstr (probe_get (&probe, "write_tmp"), ==, "allowed");
	g_assert_false (g_file_test (probe.tmp_file, G_FILE_TEST_EXISTS));

	/* Network: a loopback device of its own, no host sockets */
	if (probe.tcp != NULL)
		assert_denied (&probe, "tcp_connect");
	if (probe.unix_listener != NULL)
		assert_denied (&probe, "abstract_connect");
	if (g_hash_table_contains (probe.results, "bus_connect"))
		assert_denied (&probe, "bus_connect");
	assert_nothing_received (probe.tcp);
	assert_nothing_received (probe.udp);
	assert_nothing_received (probe.unix_listener);

	/* Process environment */
	g_assert_cmpstr (probe_get (&probe, "extra_fds"), ==, "");
	g_assert_cmpstr (probe_get (&probe, "env_leak"), ==, "");
	g_assert_cmpint (atoi (probe_get (&probe, "pids")), <=, 3);

	assert_seccomp_filter (&probe);
	assert_document_unchanged (&probe);

	probe_clear (&probe);
}

/* Without a sandbox the probe must see the files: proves it works */
static void
test_isolation_control (void)
{
	Probe probe = { NULL, };

	probe_run (&probe, EV_SANDBOX_METHOD_NONE, NULL);

	g_assert_cmpstr (probe_get (&probe, "read_canary"), ==, "allowed");
	g_assert_cmpstr (probe_get (&probe, "list_canary_dir"), ==, "allowed");
	g_assert_cmpstr (probe_get (&probe, "read_document"), ==, "allowed");
	g_assert_cmpstr (probe_get (&probe, "write_exe_dir"), ==, "allowed");
	g_assert_cmpstr (probe_get (&probe, "env_leak"), ==, "");
	g_assert_cmpstr (probe_get (&probe, "extra_fds"), ==, "");

	assert_seccomp_filter (&probe);
	assert_document_unchanged (&probe);

	probe_clear (&probe);
}

/* Without Landlock the helper warns, or fails when it is required */
static void
test_landlock_unavailable (void)
{
	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		Probe probe = { NULL, };
		scmp_filter_ctx ctx;

		/* Like a kernel without Landlock */
		ctx = seccomp_init (SCMP_ACT_ALLOW);
		g_assert_nonnull (ctx);
		g_assert_cmpint (seccomp_rule_add (ctx, SCMP_ACT_ERRNO (ENOSYS),
						   SCMP_SYS (landlock_create_ruleset), 0), ==, 0);
		g_assert_cmpint (seccomp_load (ctx), ==, 0);
		seccomp_release (ctx);

		g_assert_cmpint (_ev_sandbox_get_landlock_abi (&error), ==, -1);
		g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);

		probe_run (&probe, EV_SANDBOX_METHOD_NONE, NULL);
		g_assert_cmpstr (probe_get (&probe, "restrict_self"), ==, "ok");
		g_assert_cmpstr (probe_get (&probe, "landlock"), ==, "no");
		/* What Landlock does not cover, or only from ABI 3 */
		assert_document_filtered (&probe);
		probe_clear (&probe);

		probe_run (&probe, EV_SANDBOX_METHOD_NONE, "--require-landlock");
		g_assert_true (g_str_has_prefix (probe_get (&probe, "restrict_self"),
						 "Landlock is required: "));
		probe_clear (&probe);
		return;
	}

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
	g_test_trap_assert_stderr ("*Running without Landlock*not supported by this kernel*");
}

/* EV_SANDBOX, section 9 of the design */
static void
test_policy_parse (void)
{
	static const struct {
		const gchar     *value;
		EvSandboxPolicy  policy;
		gint             method; /* -1: the platform's */
		gboolean         warns;
	} cases[] = {
		{ NULL, EV_SANDBOX_POLICY_AUTO, -1, FALSE },
		{ "auto", EV_SANDBOX_POLICY_AUTO, -1, FALSE },
		{ "required", EV_SANDBOX_POLICY_REQUIRED, -1, FALSE },
		{ "bwrap", EV_SANDBOX_POLICY_REQUIRED, EV_SANDBOX_METHOD_BWRAP, FALSE },
		{ "flatpak", EV_SANDBOX_POLICY_REQUIRED, EV_SANDBOX_METHOD_FLATPAK_SPAWN, FALSE },
		{ "0", EV_SANDBOX_POLICY_OFF, -1, FALSE },
		{ "off", EV_SANDBOX_POLICY_OFF, -1, FALSE },
		{ "none", EV_SANDBOX_POLICY_NONE, EV_SANDBOX_METHOD_NONE, TRUE },
		/* Typos and unknown values never turn the sandbox off */
		{ "", EV_SANDBOX_POLICY_REQUIRED, -1, TRUE },
		{ "requried", EV_SANDBOX_POLICY_REQUIRED, -1, TRUE },
		{ "Off", EV_SANDBOX_POLICY_REQUIRED, -1, TRUE },
		{ "1", EV_SANDBOX_POLICY_REQUIRED, -1, TRUE },
		{ "no", EV_SANDBOX_POLICY_REQUIRED, -1, TRUE },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (cases); i++) {
		g_autofree gchar *warning = NULL;
		EvSandboxMethod method;
		EvSandboxPolicy policy;

		policy = _ev_sandbox_parse_policy (cases[i].value, &method, &warning);
		g_test_message ("EV_SANDBOX=%s: %s", cases[i].value != NULL ? cases[i].value : "(unset)",
				warning != NULL ? warning : "no warning");
		g_assert_cmpint (policy, ==, cases[i].policy);
		g_assert_cmpint (method, ==, cases[i].method == -1 ?
				 (gint) _ev_sandbox_get_platform_method () : cases[i].method);
		g_assert_cmpint (warning != NULL, ==, cases[i].warns);
	}
}

typedef struct {
	const gchar *name;
	const gchar *value;
} PolicyValue;

static const PolicyValue policy_values[] = {
	{ "unset", NULL },
	{ "auto", "auto" },
	{ "required", "required" },
	{ "off", "off" },
	{ "none", "none" },
	{ "typo", "of" },
};

/* Run in a subprocess: the policy is read once per process */
static void
test_policy_select (gconstpointer data)
{
	const PolicyValue *value = data;
	gboolean available, landlock;

	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		EvSandboxMethod method;
		EvSandboxFlags flags;
		gboolean use_helper;

		/* The warnings are expected */
		g_log_set_always_fatal (G_LOG_FATAL_MASK);

		if (value->value != NULL)
			g_setenv ("EV_SANDBOX", value->value, TRUE);
		else
			g_unsetenv ("EV_SANDBOX");

		use_helper = _ev_sandbox_select (&method, &flags, &error);
		g_printerr ("use_helper=%d method=%s flags=%d error=%s\n", use_helper,
			    _ev_sandbox_method_to_string (method), flags,
			    error != NULL ? error->message : "none");
		return;
	}

	available = _ev_sandbox_check (_ev_sandbox_get_platform_method (), NULL);
	landlock = kernel_has_landlock ();

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();

	if (value->value == NULL || g_str_equal (value->value, "auto")) {
		if (available) {
			g_test_trap_assert_stderr ("*use_helper=1 method=* flags=0 error=none*");
		} else {
			g_test_trap_assert_stderr ("*sandbox*is not available, documents are opened without it*");
			g_test_trap_assert_stderr ("*use_helper=0 method=* flags=0 error=none*");
		}
	} else if (g_str_equal (value->value, "off")) {
		g_test_trap_assert_stderr ("use_helper=0 method=* flags=0 error=none\n");
	} else if (g_str_equal (value->value, "none")) {
		g_test_trap_assert_stderr ("*EV_SANDBOX=none*without any isolation*");
		g_test_trap_assert_stderr ("*use_helper=1 method=none flags=0 error=none*");
	} else {
		if (!g_str_equal (value->value, "required"))
			g_test_trap_assert_stderr ("*Unknown value EV_SANDBOX=*the sandbox is required*");
		if (available && landlock)
			g_test_trap_assert_stderr ("*use_helper=1 method=* flags=1 error=none*");
		else
			g_test_trap_assert_stderr ("*use_helper=0 method=* flags=0 error=The document "
						   "sandbox * is required but not available*");
	}
}

/* The subprocess of a test uses the method of the test */
static void
test_policy_method_in_subprocess (void)
{
	g_autofree gchar *expected = NULL;

	if (g_test_subprocess ()) {
		g_print ("method=%s\n", _ev_sandbox_method_to_string (sandbox_method));
		return;
	}

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
	expected = g_strdup_printf ("method=%s\n", _ev_sandbox_method_to_string (sandbox_method));
	g_test_trap_assert_stdout (expected);
}

/* Number of pixels darker than mid-grey */
static guint
count_ink (cairo_surface_t *surface)
{
	cairo_surface_t *image;
	guchar *data;
	gint width, height, stride, x, y;
	guint ink = 0;

	image = cairo_image_surface_create (CAIRO_FORMAT_ARGB32,
					    cairo_image_surface_get_width (surface),
					    cairo_image_surface_get_height (surface));
	{
		cairo_t *cr = cairo_create (image);

		cairo_set_source_rgb (cr, 1, 1, 1);
		cairo_paint (cr);
		cairo_set_source_surface (cr, surface, 0, 0);
		cairo_paint (cr);
		cairo_destroy (cr);
	}
	cairo_surface_flush (image);

	data = cairo_image_surface_get_data (image);
	width = cairo_image_surface_get_width (image);
	height = cairo_image_surface_get_height (image);
	stride = cairo_image_surface_get_stride (image);
	for (y = 0; y < height; y++) {
		guint32 *row = (guint32 *) (data + y * stride);

		for (x = 0; x < width; x++) {
			guint32 p = row[x];

			if (((p >> 16) & 0xff) + ((p >> 8) & 0xff) + (p & 0xff) < 3 * 128)
				ink++;
		}
	}
	cairo_surface_destroy (image);

	return ink;
}

static void
remove_tree (GFile *file)
{
	g_autoptr(GFileEnumerator) children = NULL;

	children = g_file_enumerate_children (file, G_FILE_ATTRIBUTE_STANDARD_NAME,
					      G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (children != NULL) {
		GFileInfo *info;

		while ((info = g_file_enumerator_next_file (children, NULL, NULL)) != NULL) {
			g_autoptr(GFile) child = g_file_get_child (file, g_file_info_get_name (info));

			remove_tree (child);
			g_object_unref (info);
		}
	}
	g_file_delete (file, NULL, NULL);
}

/* The programs of TeX can be installed without its fonts, as in the CI */
static gboolean
have_tex_file (const gchar *filename)
{
	const gchar *argv[] = { "kpsewhich", filename, NULL };
	gint status;

	return g_spawn_sync (NULL, (gchar **) argv, NULL,
			     G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
			     NULL, NULL, NULL, NULL, &status, NULL) &&
	       g_spawn_check_wait_status (status, NULL);
}

/*
 * A DVI file with a font at an unusual size: kpathsea needs TeX Live's
 * files (some outside /usr) and runs mktexpk, which writes the font to
 * the persistent cache.  Rendered in the sandbox first, on an empty
 * cache, so the font is generated there.
 */
static void
test_dvi_fonts (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *mf = NULL;
	g_autofree gchar *mf_nowin = NULL;
	g_autofree gchar *cache = NULL;
	g_autoptr(GFile) cache_file = NULL;
	cairo_surface_t *expected, *actual;
	EvDocument *document;
	EvDocument *reference;

	if (!require_method (method) || !require_backend ("text-fonts.dvi"))
		return;

	if (!have_tex_file ("cmr10.mf") ||
	    ((mf = g_find_program_in_path ("mf")) == NULL &&
	     (mf_nowin = g_find_program_in_path ("mf-nowin")) == NULL)) {
		g_test_skip ("TeX Live with METAFONT not installed");
		return;
	}

	/* Only the cache of the tests, never the user's */
	g_assert_nonnull (g_getenv ("XDG_CACHE_HOME"));
	cache = g_build_filename (g_get_user_cache_dir (), "evince", "texfonts", NULL);
	cache_file = g_file_new_for_path (cache);
	remove_tree (cache_file);

	document = load_sandboxed (method, "text-fonts.dvi", &error);
	g_assert_no_error (error);
	actual = render_page (document, 0, 0, 1.0);
	/* Without the font, mdvi falls back to its metrics and draws nothing */
	g_assert_cmpuint (count_ink (actual), >, 100);

	reference = load_in_process ("text-fonts.dvi", &error);
	g_assert_no_error (error);
	expected = render_page (reference, 0, 0, 1.0);
	assert_surfaces_match (expected, actual);

	cairo_surface_destroy (expected);
	cairo_surface_destroy (actual);
	g_object_unref (reference);
	g_object_unref (document);
}

/* The window warns about a document marked as drawn with other fonts */
static void
test_dvi_missing_fonts (gconstpointer data)
{
	const struct {
		const gchar *filename;
		gboolean     missing;
	} tests[] = {
		{ "shapes.dvi", FALSE },
		{ "test-missing-font.dvi", TRUE },
	};
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint i;

	if (!require_method (method) || !require_backend ("shapes.dvi"))
		return;

	/* A document does not load without a font to use instead */
	if (!have_tex_file ("cmr10.tfm")) {
		g_test_skip ("TeX fonts not installed");
		return;
	}

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		EvDocument *document = load_sandboxed_or_fail (method, tests[i].filename);

		g_test_message ("%s", tests[i].filename);
		g_assert_cmpint (g_object_get_data (G_OBJECT (document),
						    EV_DOCUMENT_MISSING_FONTS_KEY) != NULL,
				 ==, tests[i].missing);
		g_object_unref (document);
	}
}

/* A helper whose attachments the viewer must refuse, until a valid reply */
static void
test_bad_attachments (void)
{
	static const gchar *refused[] = {
		"*Invalid number of attachments*",
		"*Invalid size of attachments*",
		"*Invalid size of attachments*",
		"*Data is too short",
		"*Data is too long",
		"*Data is not a sealed memfd",
		"*Invalid attachment name*",
		"*Invalid optional value*",
		"*No file descriptor in the reply",
	};
	static const gchar *names[] = {
		"x", "dir",
	};
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	gchar *real = use_fake_helper ("bad-attachments");
	EvDocumentAttachments *document_attachments;
	EvAttachment *last;
	EvDocument *document;
	GList *attachments, *l;
	guint i;

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_ATTACHMENTS (document));
	document_attachments = EV_DOCUMENT_ATTACHMENTS (document);
	g_assert_true (ev_document_attachments_has_attachments (document_attachments));

	for (i = 0; i < G_N_ELEMENTS (refused); i++) {
		expect_refused (refused[i]);
		g_assert_null (ev_document_attachments_get_attachments (document_attachments));
		g_test_assert_expected_messages ();
	}

	attachments = ev_document_attachments_get_attachments (document_attachments);
	g_assert_cmpuint (g_list_length (attachments), ==, G_N_ELEMENTS (names));
	for (l = attachments, i = 0; l != NULL; l = l->next, i++) {
		g_autofree gchar *contents = NULL;
		gsize length;

		g_assert_cmpstr (ev_attachment_get_name (l->data), ==, names[i]);
		contents = get_attachment_data (l->data, &length);
		g_assert_cmpuint (length, ==, i + 1 < G_N_ELEMENTS (names) ? 1 : 2);
		g_assert_cmpint (contents[0], ==, 'a' + i);
	}
	last = g_list_last (attachments)->data;
	g_assert_cmpstr (ev_attachment_get_description (last), ==, "d");
	g_assert_null (ev_attachment_get_modification_datetime (last));
	g_assert_nonnull (ev_attachment_get_creation_datetime (last));
	g_list_free_full (attachments, g_object_unref);

	g_object_unref (document);
	restore_helper (real);
}

/* A helper whose images the viewer must refuse */
static void
test_bad_images (void)
{
	static const gchar *refused[] = {
		"*Invalid image geometry 0x2*",
		"*Invalid image geometry 3x-2*",
		"*Invalid image geometry 32768x1*",
		"*Invalid image geometry 32767x32767*",
		"*Invalid image geometry 3x2, rowstride 9",
		"*Data is too short",
		"*Data is too long",
		"*Data is not a sealed memfd",
		"*No file descriptor in the reply",
	};
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autoptr(GdkPixbuf) pixbuf = NULL;
	gchar *real = use_fake_helper ("bad-images");
	EvMappingList *mapping_list;
	EvMapping *mapping;
	EvDocument *document;
	guint i;

	/* GDBus decodes the over-long list element by element, which
	 * takes longer than the short timeout under ASan */
	_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, 0);

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_IMAGES (document));

	expect_refused ("*Invalid image list*");
	mapping_list = get_image_mapping (document, 0);
	g_test_assert_expected_messages ();
	g_assert_cmpuint (ev_mapping_list_length (mapping_list), ==, 0);
	ev_mapping_list_unref (mapping_list);

	/* Images whose areas are not valid are left out */
	mapping_list = get_image_mapping (document, 0);
	g_assert_cmpuint (ev_mapping_list_length (mapping_list), ==, 1);
	mapping = ev_mapping_list_nth (mapping_list, 0);
	g_assert_cmpint (ev_image_get_id (mapping->data), ==, -7);
	g_assert_cmpfloat (mapping->area.x2, ==, 3.0);

	for (i = 0; i < G_N_ELEMENTS (refused); i++) {
		expect_refused (refused[i]);
		g_assert_null (ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), mapping->data));
		g_test_assert_expected_messages ();
	}

	pixbuf = ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), mapping->data);
	g_assert_nonnull (pixbuf);
	g_assert_false (gdk_pixbuf_get_has_alpha (pixbuf));
	g_assert_cmpint (gdk_pixbuf_get_width (pixbuf), ==, 3);
	g_assert_cmpint (gdk_pixbuf_get_height (pixbuf), ==, 2);
	g_assert_cmpmem (gdk_pixbuf_read_pixels (pixbuf), 9, "abcdefghi", 9);
	g_assert_cmpmem (gdk_pixbuf_read_pixels (pixbuf) + gdk_pixbuf_get_rowstride (pixbuf), 9,
			 "jklmnopqr", 9);
	g_clear_object (&pixbuf);

	pixbuf = ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), mapping->data);
	g_assert_nonnull (pixbuf);
	g_assert_true (gdk_pixbuf_get_has_alpha (pixbuf));
	g_assert_cmpmem (gdk_pixbuf_read_pixels (pixbuf), 4, "1234", 4);

	ev_mapping_list_unref (mapping_list);
	g_object_unref (document);
	restore_helper (real);
}

/* A helper whose layers trees the viewer must refuse, and whose links
 * have layers it must refuse, but one */
static void
test_bad_layers (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autoptr(GListModel) model = NULL;
	g_autoptr(EvLayerItem) item = NULL;
	gchar *real = use_fake_helper ("bad-layers");
	EvDocumentLayers *document_layers;
	EvMappingList *links;
	EvLinkAction *action;
	EvDocument *document;
	EvLayer *layer;
	EvPage *page;
	guint i;

	/* As for images: the over-long tree takes long to decode under ASan */
	_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, 0);

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_LAYERS (document));
	document_layers = EV_DOCUMENT_LAYERS (document);
	g_assert_true (ev_document_layers_has_layers (document_layers));

	/* Too many rows, too deep, first row not at the top, a level
	 * skipped, a title too long, handles out of range */
	for (i = 0; i < 7; i++) {
		expect_refused ("*layers refused: Invalid layers*");
		g_assert_null (ev_document_layers_get_layers (document_layers));
		g_test_assert_expected_messages ();
	}

	model = ev_document_layers_get_layers (document_layers);
	g_assert_nonnull (model);
	item = g_list_model_get_item (model, 0);
	g_assert_nonnull (item);
	g_assert_cmpstr (ev_layer_item_get_title (item), ==, "Fake");
	layer = ev_layer_item_get_layer (item);
	g_assert_true (ev_layer_is_parent (layer));
	g_assert_cmpint (ev_layer_get_rb_group (layer), ==, 1);
	g_assert_false (ev_document_layers_layer_is_visible (document_layers, layer));
	ev_document_layers_show_layer (document_layers, layer);
	g_assert_true (ev_document_layers_layer_is_visible (document_layers, layer));
	ev_document_layers_hide_layer (document_layers, layer);
	g_assert_false (ev_document_layers_layer_is_visible (document_layers, layer));

	/* Handles out of range, too many layers, layers in another kind
	 * of link */
	page = ev_document_get_page (document, 0);
	links = ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page);
	g_object_unref (page);
	g_assert_cmpuint (ev_mapping_list_length (links), ==, 1);
	action = ev_link_get_action (ev_mapping_list_nth (links, 0)->data);
	g_assert_cmpuint (g_list_length (ev_link_action_get_toggle_list (action)), ==, 1);
	follow_layers_link (document, action);
	g_assert_true (ev_document_layers_layer_is_visible (document_layers,
							    ev_link_action_get_toggle_list (action)->data));
	g_assert_false (ev_document_layers_layer_is_visible (document_layers, layer));
	ev_mapping_list_unref (links);

	g_object_unref (document);
	restore_helper (real);
}

/* A helper whose fonts the viewer must refuse */
static void
test_bad_fonts (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autoptr(GListModel) fonts = NULL;
	const gchar *summaries[17];
	gchar *real = use_fake_helper ("bad-fonts");
	EvDocumentFonts *document_fonts;
	EvDocument *document;
	guint i;

	/* As for images: the over-long list takes long to decode under ASan */
	_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, 0);

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_FONTS (document));
	document_fonts = EV_DOCUMENT_FONTS (document);
	ev_document_fonts_scan (document_fonts);

	expect_refused ("*Sandboxed fonts refused*Invalid fonts*");
	g_assert_null (ev_document_fonts_get_fonts (document_fonts));
	g_test_assert_expected_messages ();

	/* Fonts with names or details too long are left out, and the
	 * details keep only their bold text */
	fonts = ev_document_fonts_get_fonts (document_fonts);
	g_assert_nonnull (fonts);
	g_assert_cmpuint (g_list_model_get_n_items (fonts), ==, 1);
	assert_font (fonts, 0, "<i>Font</i>", "Sub big");

	expect_refused ("*Sandboxed fonts summary refused: too long*");
	g_assert_null (ev_document_fonts_get_fonts_summary (document_fonts));
	g_test_assert_expected_messages ();
	expect_refused ("*Sandboxed fonts summary refused*Invalid optional value*");
	g_assert_null (ev_document_fonts_get_fonts_summary (document_fonts));
	g_test_assert_expected_messages ();
	g_assert_null (ev_document_fonts_get_fonts_summary (document_fonts));

	/* Each summary stays valid for the document's life, up to 16 */
	for (i = 0; i < G_N_ELEMENTS (summaries); i++) {
		g_autofree gchar *expected = g_strdup_printf ("Summary %u", i);

		if (i == 16)
			expect_refused ("*Sandboxed fonts summary refused: too many summaries*");
		summaries[i] = ev_document_fonts_get_fonts_summary (document_fonts);
		g_test_assert_expected_messages ();
		if (i < 16)
			g_assert_cmpstr (summaries[i], ==, expected);
		else
			g_assert_null (summaries[i]);
	}
	g_assert_true (ev_document_fonts_get_fonts_summary (document_fonts) == summaries[0]);
	g_assert_cmpstr (summaries[0], ==, "Summary 0");

	g_object_unref (document);
	restore_helper (real);
}

/* A helper whose page transitions the viewer must refuse */
static void
test_bad_transitions (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autoptr(EvTransitionEffect) replace = ev_transition_effect_new (EV_TRANSITION_EFFECT_REPLACE, NULL);
	gchar *real = use_fake_helper ("bad-transitions");
	EvDocumentTransition *document_transition;
	EvTransitionEffect *effect;
	EvDocument *document;
	EffectValues values;
	gint page;

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_TRANSITION (document));
	document_transition = EV_DOCUMENT_TRANSITION (document);

	/* Refused once per page, then remembered */
	for (page = 0; page < 2; page++) {
		expect_refused ("*Sandboxed duration of page*refused*Invalid page duration*");
		if (page == 1)
			expect_refused ("*Sandboxed transition of page 1 refused*Invalid transition effect*");
		g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, page), ==, -1);
		g_test_assert_expected_messages ();
		g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, page), ==, -1);
	}

	/* A negative duration is none */
	expect_refused ("*Sandboxed transition of page 2 refused*");
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 2), ==, -1);
	g_test_assert_expected_messages ();

	/* Refused effects give the default one */
	for (page = 1; page < 5; page++) {
		if (page > 2)
			expect_refused ("*Sandboxed transition of page*refused*Invalid transition effect*");
		effect = ev_document_transition_get_effect (document_transition, page);
		g_test_assert_expected_messages ();
		assert_effects_equal (replace, effect);
		g_object_unref (effect);
	}
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 3), ==, 1);

	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 5), ==, 2.5);
	effect = ev_document_transition_get_effect (document_transition, 5);
	get_effect_values (effect, &values);
	g_assert_cmpint (values.type, ==, EV_TRANSITION_EFFECT_WIPE);
	g_assert_cmpint (values.angle, ==, 90);
	g_object_unref (effect);

	/* A failed call is not remembered */
	expect_refused ("*Sandboxed transition of page 6 failed*fake*");
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 6), ==, -1);
	g_test_assert_expected_messages ();
	expect_refused ("*Sandboxed transition of page 6 failed*fake*");
	effect = ev_document_transition_get_effect (document_transition, 6);
	g_test_assert_expected_messages ();
	assert_effects_equal (replace, effect);
	g_object_unref (effect);

	/* Pages out of range are not asked for */
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 7), ==, -1);
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, -1), ==, -1);

	g_object_unref (document);
	restore_helper (real);
}

/* Pages larger than a surface may be, as in-process */
static void
test_large_page (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	static const EvDocumentLoadFlags flags[] = {
		EV_DOCUMENT_LOAD_FLAG_NONE, EV_DOCUMENT_LOAD_FLAG_NO_CACHE
	};
	gchar *real = use_fake_helper ("large-page");
	guint i;

	for (i = 0; i < G_N_ELEMENTS (flags); i++) {
		g_autoptr(GError) error = NULL;
		EvDocument *document;
		gdouble width = 0, height = 0;

		document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
						     NULL, &error);
		g_assert_no_error (error);
		document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
							    flags[i], NULL, &error);
		g_assert_no_error (error);
		g_assert_nonnull (document);

		ev_document_get_page_size (document, 0, &width, &height);
		g_assert_cmpfloat (width, ==, 40000.0);
		g_assert_cmpfloat (height, ==, 50000.0);

		g_object_unref (document);
	}

	restore_helper (real);
}

/* The helper cannot move the offset of the caller's descriptors */
static void
test_fd_offset (void)
{
	g_autofree gchar *path = get_data_path ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	gchar *real = use_fake_helper ("seek-document");
	EvDocument *document;
	int fd, copy;

	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	copy = fcntl (fd, F_DUPFD_CLOEXEC, 3);
	g_assert_cmpint (copy, !=, -1);

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, NULL, NULL, fd, "application/pdf",
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_nonnull (document);
	g_assert_cmpint (lseek (copy, 0, SEEK_CUR), ==, 0);

	close (copy);
	g_object_unref (document);
	restore_helper (real);
}

/* The failure of GetBackend() after an encrypted document is reported
 * alone, not over the first error */
static void
test_encrypted_no_backend (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	gchar *real = use_fake_helper ("no-backend");
	EvDocument *document;

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_null (document);
	g_assert_nonnull (error);
	g_assert_false (g_error_matches (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED));

	restore_helper (real);
}

/* Walks two layer models, which must be equal, and collects their
 * layers in depth-first order */
static void
assert_layer_models_equal (GListModel *expected,
			   GListModel *actual,
			   GPtrArray  *expected_layers,
			   GPtrArray  *actual_layers,
			   guint      *n_items)
{
	guint i, n = expected != NULL ? g_list_model_get_n_items (expected) : 0;

	g_assert_cmpuint (actual != NULL ? g_list_model_get_n_items (actual) : 0, ==, n);
	for (i = 0; i < n; i++) {
		g_autoptr(EvLayerItem) a = g_list_model_get_item (expected, i);
		g_autoptr(EvLayerItem) b = g_list_model_get_item (actual, i);
		EvLayer *layer_a = ev_layer_item_get_layer (a);
		EvLayer *layer_b = ev_layer_item_get_layer (b);

		g_assert_cmpstr (ev_layer_item_get_title (b), ==, ev_layer_item_get_title (a));
		if (layer_a == NULL) {
			g_assert_null (layer_b);
		} else {
			assert_layers_equal (layer_a, layer_b);
			g_ptr_array_add (expected_layers, g_object_ref (layer_a));
			g_ptr_array_add (actual_layers, g_object_ref (layer_b));
		}
		(*n_items)++;

		assert_layer_models_equal (ev_layer_item_get_children (a),
					   ev_layer_item_get_children (b),
					   expected_layers, actual_layers, n_items);
	}
}

static guint32
get_pixel (cairo_surface_t *surface,
	   gint             x,
	   gint             y)
{
	const guint8 *data = cairo_image_surface_get_data (surface);

	return *(const guint32 *) (data + y * cairo_image_surface_get_stride (surface) + x * 4) & 0xffffff;
}

/* The colours of the squares of test-layers.pdf, white if hidden */
static void
assert_layer_squares (EvDocument  *document,
		      const gchar *expected)
{
	static const struct {
		gint     x, y;
		guint32  colour;
	} squares[] = {
		{ 35, 45, 0x808080 }, { 75, 45, 0xff0000 }, { 115, 45, 0x00ff00 },
		{ 155, 45, 0x0000ff }, { 35, 105, 0xffff00 },
	};
	cairo_surface_t *surface = render_page (document, 0, 0, 1.0);
	gchar shown[G_N_ELEMENTS (squares) + 1] = { 0 };
	guint i;

	for (i = 0; i < G_N_ELEMENTS (squares); i++) {
		guint32 pixel = get_pixel (surface, squares[i].x, squares[i].y);

		g_assert_true (pixel == squares[i].colour || pixel == 0xffffff);
		shown[i] = pixel == squares[i].colour ? '1' : '0';
	}
	cairo_surface_destroy (surface);
	g_assert_cmpstr (shown, ==, expected);
}

static void
assert_layers_visible (EvDocument  *document,
		       GPtrArray   *layers,
		       const gchar *expected)
{
	g_autofree gchar *visible = g_strnfill (layers->len, '0');
	guint i;

	for (i = 0; i < layers->len; i++)
		if (ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (document), layers->pdata[i]))
			visible[i] = '1';
	g_assert_cmpstr (visible, ==, expected);
}

/*
 * The layers tree is that of the in-process backend, and showing or
 * hiding a layer, from the tree or by a link, changes the pages
 * rendered afterwards and the visibility the tree reports, as
 * in-process.
 */
static void
test_layers (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GPtrArray) layers_a = g_ptr_array_new_with_free_func (g_object_unref);
	g_autoptr(GPtrArray) layers_b = g_ptr_array_new_with_free_func (g_object_unref);
	g_autoptr(GListModel) model_a = NULL;
	g_autoptr(GListModel) model_b = NULL;
	g_autoptr(EvLayer) foreign = ev_layer_new (FALSE, 0);
	EvDocument *documents[2];
	EvMappingList *links[2];
	EvPage *page;
	guint i, j, n_items = 0;

	if (!require_method (method) || !require_backend ("test-layers.pdf"))
		return;

	documents[0] = load_in_process ("test-layers.pdf", NULL);
	documents[1] = load_sandboxed_or_fail (method, "test-layers.pdf");
	g_assert_nonnull (documents[0]);
	g_assert_true (EV_IS_DOCUMENT_LAYERS (documents[1]));
	g_assert_true (ev_document_layers_has_layers (EV_DOCUMENT_LAYERS (documents[1])));

	model_a = ev_document_layers_get_layers (EV_DOCUMENT_LAYERS (documents[0]));
	model_b = ev_document_layers_get_layers (EV_DOCUMENT_LAYERS (documents[1]));
	g_assert_nonnull (model_b);
	assert_layer_models_equal (model_a, model_b, layers_a, layers_b, &n_items);
	/* "Options" is a title */
	g_assert_cmpuint (n_items, ==, 6);
	g_assert_cmpuint (layers_b->len, ==, 5);

	/* Parent, Child <one> & co, Child two, Option A, Option B */
	for (i = 0; i < 2; i++) {
		GPtrArray *layers = i == 0 ? layers_a : layers_b;

		assert_layers_visible (documents[i], layers, "11010");
		assert_layer_squares (documents[i], "11010");

		/* As the layers sidebar does */
		ev_document_layers_hide_layer (EV_DOCUMENT_LAYERS (documents[i]), layers->pdata[1]);
		ev_document_layers_show_layer (EV_DOCUMENT_LAYERS (documents[i]), layers->pdata[2]);
		assert_layers_visible (documents[i], layers, "10110");
		assert_layer_squares (documents[i], "10110");

		page = ev_document_get_page (documents[i], 0);
		links[i] = ev_document_links_get_links (EV_DOCUMENT_LINKS (documents[i]), page);
		g_object_unref (page);
		g_assert_cmpuint (ev_mapping_list_length (links[i]), ==, 2);
	}

	for (j = 0; j < 2; j++)
		assert_links_equal (ev_mapping_list_nth (links[0], j)->data,
				    ev_mapping_list_nth (links[1], j)->data);

	for (i = 0; i < 2; i++) {
		GPtrArray *layers = i == 0 ? layers_a : layers_b;

		/* Shows Option B, which hides Option A, of its radio group */
		follow_layers_link (documents[i],
				    ev_link_get_action (ev_mapping_list_get_data (links[i], 40, 270)));
		assert_layers_visible (documents[i], layers, "10101");
		assert_layer_squares (documents[i], "10101");

		/* Hides Child <one> & co, toggles Parent and Child two */
		follow_layers_link (documents[i],
				    ev_link_get_action (ev_mapping_list_get_data (links[i], 90, 270)));
		assert_layers_visible (documents[i], layers, "00001");
		assert_layer_squares (documents[i], "00001");

		ev_mapping_list_unref (links[i]);
	}

	/* A layer that did not come from the helper */
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING, "*not from the document helper*");
	g_assert_false (ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (documents[1]),
							     foreign));
	g_test_assert_expected_messages ();

	g_object_unref (documents[0]);
	g_object_unref (documents[1]);

	documents[1] = load_sandboxed_or_fail (method, "shapes.pdf");
	g_assert_false (ev_document_layers_has_layers (EV_DOCUMENT_LAYERS (documents[1])));
	g_assert_null (ev_document_layers_get_layers (EV_DOCUMENT_LAYERS (documents[1])));
	g_object_unref (documents[1]);
}

/*
 * The substitute of a font that is not embedded is the one fontconfig
 * finds for the helper, which does not see the user's fonts
 * (docs/backend-sandbox.md): compare the details up to it.
 */
static gchar *
dup_details_without_substitute (EvFont *font)
{
	gchar *details = g_strdup (ev_font_get_details (font));
	gchar *substitute = details != NULL ? strstr (details, "\nSubstituting with <b>") : NULL;

	if (substitute != NULL)
		*substitute = '\0';

	return details;
}

static void
assert_fonts_equal (GListModel *expected,
		    GListModel *actual)
{
	guint i, n = g_list_model_get_n_items (expected);

	g_assert_cmpuint (g_list_model_get_n_items (actual), ==, n);

	for (i = 0; i < n; i++) {
		g_autoptr(EvFont) expected_font = g_list_model_get_item (expected, i);
		g_autoptr(EvFont) font = g_list_model_get_item (actual, i);
		g_autofree gchar *expected_details = dup_details_without_substitute (expected_font);
		g_autofree gchar *details = dup_details_without_substitute (font);

		g_assert_cmpstr (ev_font_get_name (font), ==, ev_font_get_name (expected_font));
		g_assert_true (pango_parse_markup (ev_font_get_details (font), -1, 0,
						   NULL, NULL, NULL, NULL));
		g_assert_cmpstr (details, ==, expected_details);
	}
}

/*
 * The fonts and the summary are those of the in-process backend: no
 * list before the scan, and the summary changes once the scan finds a
 * font that is missing.
 */
static void
test_fonts (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GListModel) expected = NULL;
	g_autoptr(GListModel) actual = NULL;
	g_autoptr(EvFont) font = NULL;
	EvDocumentFonts *reference_fonts, *document_fonts;
	EvDocument *reference, *document;
	const gchar *summary;

	if (!require_method (method) || !require_backend ("test-fonts.pdf"))
		return;

	reference = load_reference ("test-fonts.pdf");
	document = load_sandboxed_or_fail (method, "test-fonts.pdf");
	g_assert_true (EV_IS_DOCUMENT_FONTS (document));
	reference_fonts = EV_DOCUMENT_FONTS (reference);
	document_fonts = EV_DOCUMENT_FONTS (document);

	g_assert_null (ev_document_fonts_get_fonts (reference_fonts));
	g_assert_null (ev_document_fonts_get_fonts (document_fonts));

	summary = ev_document_fonts_get_fonts_summary (reference_fonts);
	g_assert_nonnull (summary);
	g_assert_cmpstr (ev_document_fonts_get_fonts_summary (document_fonts), ==, summary);

	ev_document_fonts_scan (reference_fonts);
	ev_document_fonts_scan (document_fonts);
	expected = ev_document_fonts_get_fonts (reference_fonts);
	actual = ev_document_fonts_get_fonts (document_fonts);
	g_assert_nonnull (actual);
	g_assert_cmpuint (g_list_model_get_n_items (actual), ==, 2);
	assert_fonts_equal (expected, actual);

	font = g_list_model_get_item (actual, 1);
	g_assert_cmpstr (ev_font_get_name (font), ==, "Ev&Font<Test>");
	g_assert_nonnull (strstr (ev_font_get_details (font), "Not one of the Standard 14"));

	g_assert_cmpstr (ev_document_fonts_get_fonts_summary (reference_fonts), !=, summary);
	g_assert_cmpstr (ev_document_fonts_get_fonts_summary (document_fonts), ==,
			 ev_document_fonts_get_fonts_summary (reference_fonts));

	g_object_unref (reference);
	g_object_unref (document);
}

/*
 * The durations and effects of the pages are those of the in-process
 * backend, but for durations longer than a day, which are refused;
 * each call gives an effect of its own, as in-process.
 */
static void
test_transitions (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocumentTransition *reference_transition, *document_transition;
	EvDocument *reference, *document;
	EffectValues values;
	gint page;

	if (!require_method (method) || !require_backend ("test-transition-timing.pdf"))
		return;

	reference = load_reference ("test-transition-timing.pdf");
	document = load_sandboxed_or_fail (method, "test-transition-timing.pdf");
	g_assert_true (EV_IS_DOCUMENT_TRANSITION (document));
	reference_transition = EV_DOCUMENT_TRANSITION (reference);
	document_transition = EV_DOCUMENT_TRANSITION (document);

	for (page = 0; page < 4; page++) {
		g_autoptr(EvTransitionEffect) expected = NULL;
		g_autoptr(EvTransitionEffect) effect = NULL;
		g_autoptr(EvTransitionEffect) again = NULL;
		gdouble expected_duration;

		expected_duration = ev_document_transition_get_page_duration (reference_transition, page);
		if (page == 3) {
			g_assert_cmpfloat (expected_duration, ==, 100000);
			expected_duration = -1;
			expect_refused ("*Sandboxed duration of page 3 refused*");
		}
		g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, page), ==,
				   expected_duration);
		g_test_assert_expected_messages ();

		expected = ev_document_transition_get_effect (reference_transition, page);
		effect = ev_document_transition_get_effect (document_transition, page);
		again = ev_document_transition_get_effect (document_transition, page);
		assert_effects_equal (expected, effect);
		assert_effects_equal (expected, again);
		g_assert_true (effect != again);
	}

	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 0), ==, 0.5);
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 1), ==, 0);
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 2), ==, -1);
	/* Out of range: no duration, without a warning (in-process,
	 * poppler logs a critical warning) */
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, 4), ==, -1);
	g_assert_cmpfloat (ev_document_transition_get_page_duration (document_transition, -1), ==, -1);

	{
		g_autoptr(EvTransitionEffect) effect = ev_document_transition_get_effect (document_transition, 0);

		get_effect_values (effect, &values);
		g_assert_cmpint (values.type, ==, EV_TRANSITION_EFFECT_FLY);
		g_assert_cmpfloat (values.duration_real, ==, 0.25);
		g_assert_cmpint (values.angle, ==, 270);
		g_assert_cmpfloat (values.scale, ==, 0.5);
		g_assert_true (values.rectangular);
	}

	g_object_unref (reference);
	g_object_unref (document);
}

/* Layers-state links keep their layers, which act on the document's */
static void
test_layer_links (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *document;
	EvDocument *reference;
	EvPage *page_a, *page_b;
	EvMappingList *list_a, *list_b;
	guint i, n_layers = 0;

	if (!require_method (method) || !require_backend ("test-more.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "test-more.pdf");
	reference = load_in_process ("test-more.pdf", NULL);
	g_assert_nonnull (reference);

	page_a = ev_document_get_page (reference, 0);
	page_b = ev_document_get_page (document, 0);
	list_a = ev_document_links_get_links (EV_DOCUMENT_LINKS (reference), page_a);
	list_b = ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page_b);
	g_assert_nonnull (list_a);
	g_assert_nonnull (list_b);
	g_assert_cmpuint (ev_mapping_list_length (list_b), ==, ev_mapping_list_length (list_a));

	for (i = 0; i < ev_mapping_list_length (list_a); i++) {
		EvLink *link_a = ev_mapping_list_nth (list_a, i)->data;
		EvLink *link_b = ev_mapping_list_nth (list_b, i)->data;
		EvLinkAction *action = ev_link_get_action (link_b);
		EvLayer *layer;

		assert_links_equal (link_a, link_b);
		if (action == NULL ||
		    ev_link_action_get_action_type (action) != EV_LINK_ACTION_TYPE_LAYERS_STATE)
			continue;

		/* The toggled layer, "Hidden layer", is off by default */
		n_layers++;
		layer = ev_link_action_get_toggle_list (action)->data;
		g_assert_false (ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (document), layer));
		ev_document_layers_show_layer (EV_DOCUMENT_LAYERS (document), layer);
		g_assert_true (ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (document), layer));
	}
	g_assert_cmpuint (n_layers, ==, 1);

	ev_mapping_list_unref (list_a);
	ev_mapping_list_unref (list_b);
	g_object_unref (page_a);
	g_object_unref (page_b);
	g_object_unref (reference);
	g_object_unref (document);
}

static void
append_layer_handles (GString *handles,
		      GList   *list)
{
	for (; list != NULL; list = list->next)
		g_string_append_printf (handles, "%d ", _ev_sandbox_layer_get_handle (list->data));
}

static void
append_link_layer_handles (GString *handles,
			   EvLink  *link)
{
	EvLinkAction *action = ev_link_get_action (link);

	if (action == NULL ||
	    ev_link_action_get_action_type (action) != EV_LINK_ACTION_TYPE_LAYERS_STATE)
		return;
	append_layer_handles (handles, ev_link_action_get_show_list (action));
	append_layer_handles (handles, ev_link_action_get_hide_list (action));
	append_layer_handles (handles, ev_link_action_get_toggle_list (action));
}

/* The handles of the layers in the links of @page */
static gchar *
get_link_layer_handles (EvDocument *document,
			gint        page_index)
{
	GString *handles = g_string_new (NULL);
	EvPage *page = ev_document_get_page (document, page_index);
	EvMappingList *mapping_list = ev_document_links_get_links (EV_DOCUMENT_LINKS (document), page);
	GList *l;

	for (l = ev_mapping_list_get_list (mapping_list); l != NULL; l = l->next)
		append_link_layer_handles (handles, ((EvMapping *) l->data)->data);
	ev_mapping_list_unref (mapping_list);
	g_object_unref (page);

	return g_string_free (handles, FALSE);
}

static void
append_outline_layer_handles (GString    *handles,
			      GListModel *model)
{
	guint i, n = model != NULL ? g_list_model_get_n_items (model) : 0;

	for (i = 0; i < n; i++) {
		g_autoptr(EvOutlineItem) item = g_list_model_get_item (model, i);

		if (ev_outline_item_get_link (item) != NULL)
			append_link_layer_handles (handles, ev_outline_item_get_link (item));
		append_outline_layer_handles (handles, ev_outline_item_get_children (item));
	}
}

/* The handles of the layers in the links of the outline */
static gchar *
get_outline_layer_handles (EvDocument *document)
{
	g_autoptr(GListModel) model = ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document));
	GString *handles = g_string_new (NULL);

	append_outline_layer_handles (handles, model);

	return g_string_free (handles, FALSE);
}

static void
append_tree_layer_handles (GString    *handles,
			   GListModel *model)
{
	guint i, n = model != NULL ? g_list_model_get_n_items (model) : 0;

	for (i = 0; i < n; i++) {
		g_autoptr(EvLayerItem) item = g_list_model_get_item (model, i);
		EvLayer *layer = ev_layer_item_get_layer (item);

		if (layer != NULL)
			g_string_append_printf (handles, "%d ", _ev_sandbox_layer_get_handle (layer));
		append_tree_layer_handles (handles, ev_layer_item_get_children (item));
	}
}

/* The handles of the layers of the layers tree */
static gchar *
get_tree_layer_handles (EvDocument *document)
{
	g_autoptr(GListModel) model = ev_document_layers_get_layers (EV_DOCUMENT_LAYERS (document));
	GString *handles = g_string_new (NULL);

	append_tree_layer_handles (handles, model);

	return g_string_free (handles, FALSE);
}

/*
 * Asking again for the links of a page, the outline or the layers tree
 * gives their layers the handles they had: the helper does not keep new
 * layers every time, up to its limit, after which layers-state links
 * would stop working.
 */
static void
test_layer_handles (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *links = NULL;
	g_autofree gchar *outline = NULL;
	g_autofree gchar *tree = NULL;
	EvDocument *document;
	guint i;

	if (!require_method (method) || !require_backend ("test-layers.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "test-layers.pdf");
	links = get_link_layer_handles (document, 0);
	outline = get_outline_layer_handles (document);
	tree = get_tree_layer_handles (document);
	g_assert_cmpstr (links, !=, "");
	g_assert_cmpstr (outline, !=, "");
	g_assert_cmpstr (tree, !=, "");

	for (i = 0; i < 3; i++) {
		g_autofree gchar *links_again = get_link_layer_handles (document, 0);
		g_autofree gchar *outline_again = get_outline_layer_handles (document);
		g_autofree gchar *tree_again = get_tree_layer_handles (document);

		g_assert_cmpstr (links_again, ==, links);
		g_assert_cmpstr (outline_again, ==, outline);
		g_assert_cmpstr (tree_again, ==, tree);
	}

	g_object_unref (document);
}

/* File names need not be UTF-8: the helper still gets the extension */
static void
test_non_utf8_name (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *source = get_data_path ("4-page.pdf");
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *contents = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument *document;
	gsize length;

	if (!require_method (method) || !require_backend ("4-page.pdf"))
		return;

	dir = g_dir_make_tmp ("ev-sandbox-name-XXXXXX", &error);
	g_assert_no_error (error);
	path = g_build_filename (dir, "\xff\xfe page.pdf", NULL);
	g_assert_true (g_file_get_contents (source, &contents, &length, &error));
	g_assert_true (g_file_set_contents (path, contents, length, &error));
	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);

	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_nonnull (document);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 4);

	g_object_unref (document);
	g_unlink (path);
	g_rmdir (dir);
}

static cairo_status_t
write_to_array (gpointer       closure,
		const guchar  *data,
		guint          length)
{
	g_byte_array_append (closure, data, length);

	return CAIRO_STATUS_SUCCESS;
}

/* Appends a ustar member with a PNG of the given size */
static void
add_tar_png (GByteArray  *tar,
	     const gchar *name,
	     gint         width,
	     gint         height)
{
	g_autoptr(GByteArray) png = g_byte_array_new ();
	cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, width, height);
	guint8 header[512] = { 0, };
	guint sum = 0, i;
	gchar buffer[16];

	g_assert_cmpint (cairo_surface_write_to_png_stream (surface, write_to_array, png), ==,
			 CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy (surface);

	g_strlcpy ((gchar *) header, name, 100);
	g_strlcpy ((gchar *) header + 100, "0000644", 8);
	g_strlcpy ((gchar *) header + 108, "0000000", 8);
	g_strlcpy ((gchar *) header + 116, "0000000", 8);
	g_snprintf (buffer, sizeof (buffer), "%011o", png->len);
	memcpy (header + 124, buffer, 12);
	g_strlcpy ((gchar *) header + 136, "00000000000", 12);
	memset (header + 148, ' ', 8);
	header[156] = '0';
	memcpy (header + 257, "ustar\0" "00", 8);
	for (i = 0; i < sizeof (header); i++)
		sum += header[i];
	g_snprintf (buffer, sizeof (buffer), "%06o", sum);
	memcpy (header + 148, buffer, 7);
	header[155] = ' ';

	g_byte_array_append (tar, header, sizeof (header));
	g_byte_array_append (tar, png->data, png->len);
	g_byte_array_set_size (tar, (tar->len + 511) / 512 * 512);
}

/*
 * The helper uses the locale of the viewer: the pages of a comic book
 * are sorted by name with the collation of that locale, so "a.png"
 * comes before "B.png" (it does not in the C locale).  The locale is
 * set with @variable, and LANG is C.
 */
static void
check_helper_locale (EvSandboxMethod  method,
		     const gchar     *variable)
{
	static const gchar *variables[] = { "LC_ALL", "LC_COLLATE", "LANG" };
	g_autoptr(GError) error = NULL;
	g_autoptr(GByteArray) tar = g_byte_array_new ();
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	gchar *old_values[G_N_ELEMENTS (variables)];
	const gchar *locale = "en_GB.utf8";
	gdouble width, height;
	EvDocument *document;
	g_autofree gchar *saved = NULL;
	guint i;
	int fd;

	if (!require_method (method) || !require_backend ("shapes.cbz"))
		return;

	saved = g_strdup (setlocale (LC_ALL, NULL));
	if (setlocale (LC_ALL, locale) == NULL) {
		g_test_skip ("Locale en_GB.utf8 not installed");
		return;
	}
	setlocale (LC_ALL, saved);

	/* 40x60 is "a.png", 20x30 is "B.png" */
	add_tar_png (tar, "B.png", 20, 30);
	add_tar_png (tar, "a.png", 40, 60);
	g_byte_array_set_size (tar, tar->len + 1024);

	fd = g_file_open_tmp ("ev-sandbox-locale-XXXXXX.cbt", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_assert_true (g_file_set_contents (path, (const gchar *) tar->data, tar->len, &error));
	uri = g_filename_to_uri (path, NULL, NULL);

	for (i = 0; i < G_N_ELEMENTS (variables); i++) {
		old_values[i] = g_strdup (g_getenv (variables[i]));
		g_unsetenv (variables[i]);
	}
	g_setenv ("LANG", "C", TRUE);
	g_setenv (variable, locale, TRUE);
	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	for (i = 0; i < G_N_ELEMENTS (variables); i++) {
		if (old_values[i] != NULL)
			g_setenv (variables[i], old_values[i], TRUE);
		else
			g_unsetenv (variables[i]);
		g_free (old_values[i]);
	}
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);

	ev_document_get_page_size (document, 0, &width, &height);
	g_assert_cmpfloat (width, ==, 40);
	g_assert_cmpfloat (height, ==, 60);

	g_object_unref (document);
	g_unlink (path);
}

static void
test_helper_locale (gconstpointer data)
{
	check_helper_locale (GPOINTER_TO_INT (data), "LC_ALL");
}

static void
test_helper_collate (gconstpointer data)
{
	check_helper_locale (GPOINTER_TO_INT (data), "LC_COLLATE");
}

/* Lines of synctex.tex with a paragraph each, and their pages */
static const struct {
	gint line;
	gint page;
} synctex_lines[] = {
	{ 10, 0 },
	{ 12, 0 },
	{ 14, 1 },
};

/* Forward and backward searches give the same results as in-process */
static void
assert_synctex_equal (EvDocument *reference,
		      EvDocument *document)
{
	guint i;

	g_assert_true (ev_document_has_synctex (reference));
	g_assert_true (ev_document_has_synctex (document));

	for (i = 0; i < G_N_ELEMENTS (synctex_lines); i++) {
		EvSourceLink source = { (gchar *) "synctex.tex", synctex_lines[i].line, -1 };
		g_autofree EvMapping *expected = NULL;
		g_autofree EvMapping *mapping = NULL;
		EvSourceLink *expected_link, *link;
		gdouble x, y;

		expected = ev_document_synctex_forward_search (reference, &source);
		mapping = ev_document_synctex_forward_search (document, &source);
		g_assert_nonnull (expected);
		g_assert_nonnull (mapping);
		g_assert_cmpint (GPOINTER_TO_INT (expected->data), ==, synctex_lines[i].page);
		g_assert_cmpint (GPOINTER_TO_INT (mapping->data), ==, GPOINTER_TO_INT (expected->data));
		g_assert_cmpint (ev_rect_cmp (&mapping->area, &expected->area), ==, 0);

		x = (expected->area.x1 + expected->area.x2) / 2;
		y = (expected->area.y1 + expected->area.y2) / 2;
		expected_link = ev_document_synctex_backward_search (reference, synctex_lines[i].page, x, y);
		link = ev_document_synctex_backward_search (document, synctex_lines[i].page, x, y);
		g_assert_nonnull (expected_link);
		g_assert_nonnull (link);
		g_assert_cmpstr (link->filename, ==, expected_link->filename);
		g_assert_cmpint (expected_link->line, ==, synctex_lines[i].line);
		g_assert_cmpint (link->line, ==, expected_link->line);
		g_assert_cmpint (link->col, ==, expected_link->col);
		ev_source_link_free (expected_link);
		ev_source_link_free (link);
	}
}

static void
test_synctex (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *reference, *document;

	if (!require_method (method) || !require_backend ("synctex.pdf"))
		return;

	reference = load_reference ("synctex.pdf");
	document = load_sandboxed_or_fail (method, "synctex.pdf");
	assert_synctex_equal (reference, document);
	g_object_unref (reference);
	g_object_unref (document);

	/* No SyncTeX file */
	document = load_sandboxed_or_fail (method, "links.pdf");
	g_assert_false (ev_document_has_synctex (document));
	g_object_unref (document);
}

/*
 * The SyncTeX file is untrusted input: the helper parses it, not the
 * viewer.  The parser renames "name with spaces".synctex.gz, made by
 * pdfTeX in TeX Live 2008, to name with spaces.synctex.gz: it must not
 * happen with the sandbox.
 */
static void
test_synctex_not_in_viewer (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *source = get_data_path ("synctex.pdf");
	g_autofree gchar *synctex_source = get_data_path ("synctex.synctex.gz");
	g_autofree gchar *tmp_dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *quoted = NULL;
	g_autofree gchar *unquoted = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *contents = NULL;
	EvDocument *reference, *document;
	gsize length;

	if (!require_method (method) || !require_backend ("synctex.pdf"))
		return;

	tmp_dir = g_dir_make_tmp ("ev-sandbox-synctex-XXXXXX", &error);
	g_assert_no_error (error);
	path = g_build_filename (tmp_dir, "with space.pdf", NULL);
	quoted = g_build_filename (tmp_dir, "\"with space\".synctex.gz", NULL);
	unquoted = g_build_filename (tmp_dir, "with space.synctex.gz", NULL);
	g_assert_true (g_file_get_contents (source, &contents, &length, NULL));
	g_assert_true (g_file_set_contents (path, contents, length, NULL));
	g_clear_pointer (&contents, g_free);
	g_assert_true (g_file_get_contents (synctex_source, &contents, &length, NULL));
	g_assert_true (g_file_set_contents (quoted, contents, length, NULL));
	uri = g_filename_to_uri (path, NULL, NULL);

	document = _ev_sandbox_document_new (method, get_test_flags (), NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (g_file_test (quoted, G_FILE_TEST_EXISTS));
	g_assert_false (g_file_test (unquoted, G_FILE_TEST_EXISTS));

	/* The control: in-process, the parser renames it */
	reference = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_false (g_file_test (quoted, G_FILE_TEST_EXISTS));
	g_assert_true (g_file_test (unquoted, G_FILE_TEST_EXISTS));

	assert_synctex_equal (reference, document);
	g_object_unref (reference);
	g_object_unref (document);

	g_unlink (path);
	g_unlink (unquoted);
	g_rmdir (tmp_dir);
}

/* As load_sandboxed(), with the helper started for the document's path */
static EvDocument *
load_sandboxed_path (EvSandboxMethod method,
		     const gchar    *path,
		     GError        **error)
{
	g_autofree gchar *uri = g_filename_to_uri (path, NULL, NULL);
	EvDocument *document;

	document = _ev_sandbox_document_new_full (method, get_test_flags (), path, NULL, error);
	if (document == NULL)
		return NULL;

	return _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						EV_DOCUMENT_LOAD_FLAG_NONE, NULL, error);
}

static gboolean
run_in_dir (const gchar  *dir,
	    const gchar **argv)
{
	g_autoptr(GError) error = NULL;
	gint status;

	if (!g_spawn_sync (dir, (gchar **) argv, NULL,
			   G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL,
			   NULL, NULL, NULL, NULL, &status, &error) ||
	    !g_spawn_check_wait_status (status, &error)) {
		g_test_message ("%s: %s", argv[0], error->message);
		return FALSE;
	}

	return TRUE;
}

/*
 * An indirect DjVu document in @dir, made from shapes.djvu: index.djvu,
 * and a file for each page.  Returns its path, or %NULL if the DjVu
 * tools are not installed.
 */
static gchar *
make_indirect_djvu (const gchar *dir)
{
	g_autofree gchar *djvmcvt = g_find_program_in_path ("djvmcvt");
	g_autofree gchar *bundled = get_data_path ("shapes.djvu");
	const gchar *argv[] = { "djvmcvt", "-i", bundled, dir, "index.djvu", NULL };

	if (djvmcvt == NULL)
		return NULL;

	g_assert_true (run_in_dir (dir, argv));

	return g_build_filename (dir, "index.djvu", NULL);
}

static gchar *
make_temp_dir (const gchar *template)
{
	g_autoptr(GError) error = NULL;
	gchar *dir = g_dir_make_tmp (template, &error);

	g_assert_no_error (error);

	return dir;
}

static void
remove_dir (const gchar *path)
{
	g_autoptr(GFile) dir = g_file_new_for_path (path);

	remove_tree (dir);
}

/* Renders the first page of @path in the sandbox and in-process */
static void
assert_renders_as_in_process (EvSandboxMethod method,
			      const gchar    *path)
{
	g_autofree gchar *uri = g_filename_to_uri (path, NULL, NULL);
	g_autoptr(GError) error = NULL;
	cairo_surface_t *expected, *actual;
	EvDocument *document, *reference;

	document = load_sandboxed_path (method, path, &error);
	g_assert_no_error (error);
	actual = render_page (document, 0, 0, 1.0);

	reference = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	expected = render_page (reference, 0, 0, 1.0);
	assert_surfaces_match (expected, actual);

	cairo_surface_destroy (expected);
	cairo_surface_destroy (actual);
	g_object_unref (reference);
	g_object_unref (document);
}

/* The pages of an indirect DjVu document are files next to it */
static void
test_document_dir_djvu (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;

	if (!require_method (method) || !require_backend ("shapes.djvu"))
		return;

	dir = make_temp_dir ("ev-sandbox-djvu-XXXXXX");
	path = make_indirect_djvu (dir);
	if (path == NULL) {
		g_test_skip ("djvmcvt not installed");
		remove_dir (dir);
		return;
	}

	assert_renders_as_in_process (method, path);
	remove_dir (dir);
}

#define DVI_FIGURE_TEX \
	"\\nopagenumbers\n" \
	"\\hsize=200pt \\vsize=300pt \\parindent=0pt \\topskip=0pt\n" \
	"\\shipout\\vbox to 300pt{\\hbox to 200pt{\\kern20pt\\lower120pt\\hbox{%\n" \
	"  \\special{psfile=figure.eps llx=0 lly=0 urx=100 ury=100}}\\hfil}\\vfil}\n" \
	"\\end\n"

/* A red square: without the figure, mdvi draws a black box */
#define DVI_FIGURE_EPS \
	"%!PS-Adobe-3.0 EPSF-3.0\n" \
	"%%BoundingBox: 0 0 100 100\n" \
	"1 0 0 setrgbcolor 0 0 100 100 rectfill\n" \
	"showpage\n"

/* Number of pixels that are mostly red */
static guint
count_red (cairo_surface_t *surface)
{
	guchar *data = cairo_image_surface_get_data (surface);
	gint stride = cairo_image_surface_get_stride (surface);
	gint x, y;
	guint red = 0;

	for (y = 0; y < cairo_image_surface_get_height (surface); y++) {
		guint32 *row = (guint32 *) (data + y * stride);

		for (x = 0; x < cairo_image_surface_get_width (surface); x++) {
			guint32 p = row[x];

			if (((p >> 16) & 0xff) > 200 && ((p >> 8) & 0xff) < 80 && (p & 0xff) < 80)
				red++;
		}
	}

	return red;
}

static void
assert_red_area (EvDocument *document,
		 gint        page,
		 gint        x1,
		 gint        y1,
		 gint        x2,
		 gint        y2)
{
	cairo_surface_t *surface = render_page (document, page, 0, 1.0);
	guchar *data = cairo_image_surface_get_data (surface);
	gint stride = cairo_image_surface_get_stride (surface);
	gint left = G_MAXINT, top = G_MAXINT, right = 0, bottom = 0;
	gint x, y;

	for (y = 0; y < cairo_image_surface_get_height (surface); y++) {
		guint32 *row = (guint32 *) (data + y * stride);

		for (x = 0; x < cairo_image_surface_get_width (surface); x++) {
			if ((row[x] & 0xffffff) != 0xff0000)
				continue;
			left = MIN (left, x);
			top = MIN (top, y);
			right = MAX (right, x + 1);
			bottom = MAX (bottom, y + 1);
		}
	}
	cairo_surface_destroy (surface);

	g_test_message ("page %d: %d,%d %d,%d", page, left, top, right, bottom);
	g_assert_cmpint (ABS (left - x1), <=, 1);
	g_assert_cmpint (ABS (top - y1), <=, 1);
	g_assert_cmpint (ABS (right - x2), <=, 1);
	g_assert_cmpint (ABS (bottom - y2), <=, 1);
}

/*
 * XPS pages are printed as large as the paper, which is how they are
 * scaled, centered and rotated as the paper needs.  In layout.xps, the
 * first page is red, and the left half of the second one, in landscape.
 */
static void
test_export_xps (gconstpointer data)
{
	static const struct {
		EvFileExporterFormat format;
		gdouble              scale;
	} tests[] = {
		{ EV_FILE_FORMAT_PDF, 1.0 },
		{ EV_FILE_FORMAT_PDF, 1.5 },
		{ EV_FILE_FORMAT_PDF, 0.9 },
#if EV_TEST_HAVE_PS
		{ EV_FILE_FORMAT_PS, 1.0 },
#endif
	};
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	EvDocument *document;
	guint n;

	if (!require_method (method) ||
	    !require_backend ("shapes.xps") || !require_backend ("shapes.pdf"))
		return;

	dir = make_temp_dir ("ev-sandbox-xps-XXXXXX");
	path = g_build_filename (dir, "exported", NULL);
	uri = g_filename_to_uri (path, NULL, NULL);
	document = load_sandboxed_or_fail (method, "layout.xps");

	for (n = 0; n < G_N_ELEMENTS (tests); n++) {
		gdouble scale = tests[n].scale;
		EvFileExporterContext fc = { 0, };
		EvDocument *exported;
		gdouble width, height;
		gint i;

		fc.format = tests[n].format;
		fc.filename = path;
		fc.last_page = 1;
		/* Letter, in landscape; the print operation scales the paper */
		fc.paper_width = 792 * scale;
		fc.paper_height = 612 * scale;
		/* Both pages in a sheet: they must not be drawn one over the other */
		fc.pages_per_sheet = 2;

		ev_file_exporter_begin (EV_FILE_EXPORTER (document), &fc);
		ev_file_exporter_begin_page (EV_FILE_EXPORTER (document));
		for (i = 0; i < 2; i++) {
			EvPage *page = ev_document_get_page (document, i);
			EvRenderContext *rc = ev_render_context_new (page, 0, 1.0);

			ev_file_exporter_do_page (EV_FILE_EXPORTER (document), rc);
			g_object_unref (rc);
			g_object_unref (page);
		}
		ev_file_exporter_end_page (EV_FILE_EXPORTER (document));
		ev_file_exporter_end (EV_FILE_EXPORTER (document));

		exported = ev_document_factory_get_document (uri, &error);
		g_assert_no_error (error);
		g_assert_cmpint (ev_document_get_n_pages (exported), ==, 2);
		ev_document_get_page_size (exported, 0, &width, &height);
		g_test_message ("format %d, scale %g: %gx%g", fc.format, scale, width, height);
		g_assert_cmpfloat_with_epsilon (width, 612 * scale, 1);
		g_assert_cmpfloat_with_epsilon (height, 792 * scale, 1);
		assert_red_area (exported, 0, 42 * scale, 0, 570 * scale, 792 * scale);
		assert_red_area (exported, 1, 153 * scale, 0, 459 * scale, 396 * scale);
		g_object_unref (exported);
	}

	g_object_unref (document);
	remove_dir (dir);
}

/*
 * A DVI document in @dir with a PostScript figure, figure.eps.  Returns
 * its path, or %NULL if TeX is not installed.
 */
static gchar *
make_figure_dvi (const gchar *dir)
{
	const gchar *argv[] = { "tex", "-interaction=nonstopmode", "figure.tex", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *tex = g_find_program_in_path ("tex");
	g_autofree gchar *source = g_build_filename (dir, "figure.tex", NULL);
	g_autofree gchar *figure = g_build_filename (dir, "figure.eps", NULL);

	if (tex == NULL || !have_tex_file ("plain.tex"))
		return NULL;

	g_file_set_contents (source, DVI_FIGURE_TEX, -1, &error);
	g_assert_no_error (error);
	g_file_set_contents (figure, DVI_FIGURE_EPS, -1, &error);
	g_assert_no_error (error);
	g_assert_true (run_in_dir (dir, argv));

	return g_build_filename (dir, "figure.dvi", NULL);
}

/* Figures included with \special{psfile=...} are files next to the DVI */
static void
test_document_dir_dvi (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	cairo_surface_t *surface;
	EvDocument *reference;

	if (!require_method (method) || !require_backend ("shapes.dvi"))
		return;

	dir = make_temp_dir ("ev-sandbox-dvi-XXXXXX");
	path = make_figure_dvi (dir);
	if (path == NULL) {
		g_test_skip ("TeX not installed");
		remove_dir (dir);
		return;
	}
	uri = g_filename_to_uri (path, NULL, NULL);

	/* The control: without libspectre the figure is never drawn */
	reference = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	surface = render_page (reference, 0, 0, 1.0);
	g_object_unref (reference);
	if (count_red (surface) < 1000)
		g_test_skip ("The DVI backend does not draw PostScript figures");
	else
		assert_renders_as_in_process (method, path);
	cairo_surface_destroy (surface);
	remove_dir (dir);
}

/* Exports @path to @filename in-process and in the sandbox */
static void
assert_exports_figure (EvSandboxMethod method,
		       const gchar    *path,
		       const gchar    *filename)
{
	g_autofree gchar *uri = g_filename_to_uri (path, NULL, NULL);
	g_autofree gchar *exported_path = g_canonicalize_filename (filename, NULL);
	g_autofree gchar *exported_uri = g_filename_to_uri (exported_path, NULL, NULL);
	guint i;

	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		cairo_surface_t *surface;
		EvDocument *document, *exported;

		g_test_message ("%s to %s, %s", path, filename, i == 0 ? "in-process" : "in the helper");
		document = i == 0 ? ev_document_factory_get_document (uri, &error) :
			load_sandboxed_path (method, path, &error);
		g_assert_no_error (error);
		export_document (document, EV_FILE_FORMAT_PDF, filename);
		g_object_unref (document);

		exported = ev_document_factory_get_document (exported_uri, &error);
		g_assert_no_error (error);
		surface = render_page (exported, 0, 0, 1.0);
		g_assert_cmpuint (count_red (surface), >, 1000);
		cairo_surface_destroy (surface);
		g_object_unref (exported);
		g_unlink (exported_path);
	}
}

/*
 * dvipdfm finds the figures from the directory of the document too, also
 * if the document is compressed.  It needs no libspectre for them.
 */
static void
test_document_dir_dvi_export (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	const gchar *gzip_argv[] = { "gzip", "figure.dvi", NULL };
	g_autofree gchar *dvipdfm = g_find_program_in_path ("dvipdfm");
	g_autofree gchar *gs = g_find_program_in_path ("gs");
	g_autofree gchar *gzip = g_find_program_in_path ("gzip");
	g_autofree gchar *cwd = g_get_current_dir ();
	g_autofree gchar *dir = NULL;
	g_autofree gchar *output_dir = NULL;
	g_autofree gchar *output = NULL;
	g_autofree gchar *path = NULL;

	if (!require_method (method) || !require_backend ("shapes.dvi") ||
	    !require_backend ("shapes.pdf"))
		return;
	if (dvipdfm == NULL || gs == NULL) {
		g_test_skip ("dvipdfm or Ghostscript not installed");
		return;
	}

	dir = make_temp_dir ("ev-sandbox-dvi-XXXXXX");
	path = make_figure_dvi (dir);
	if (path == NULL) {
		g_test_skip ("TeX not installed");
		remove_dir (dir);
		return;
	}

	output_dir = make_temp_dir ("ev-sandbox-dvi-output-XXXXXX");
	output = g_build_filename (output_dir, "exported.pdf", NULL);
	assert_exports_figure (method, path, output);

	/* A relative name is from the working directory of the caller */
	g_assert_cmpint (g_chdir (output_dir), ==, 0);
	assert_exports_figure (method, path, "exported.pdf");
	g_assert_cmpint (g_chdir (cwd), ==, 0);

	if (gzip != NULL) {
		g_autofree gchar *compressed = g_strconcat (path, ".gz", NULL);

		g_assert_true (run_in_dir (dir, gzip_argv));
		assert_exports_figure (method, compressed, output);
	}

	remove_dir (output_dir);
	remove_dir (dir);
}

/*
 * A document directly in $HOME is loaded without its directory, which
 * would be all of $HOME, as is one in a hidden directory of $HOME; one
 * in a directory of its own, with it.  Run
 * with a temporary $HOME, as GLib reads it once per process.
 */
static void
test_document_dir_home (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *djvmcvt = g_find_program_in_path ("djvmcvt");
	g_autofree gchar *tmp = NULL;
	g_autofree gchar *home = NULL;
	g_autofree gchar *old_home = NULL;
	EvDocument *document;

	if (!require_method (method) || !require_backend ("shapes.djvu"))
		return;
	if (djvmcvt == NULL) {
		g_test_skip ("djvmcvt not installed");
		return;
	}

	if (g_test_subprocess ()) {
		g_autofree gchar *path = NULL;
		g_autofree gchar *papers = NULL;
		g_autofree gchar *real_papers = NULL;
		g_autofree gchar *dir = NULL;
		const gchar *refused[] = {
			"/", g_get_home_dir (), g_get_tmp_dir (), "/tmp",
			g_get_user_runtime_dir (), g_get_user_cache_dir ()
		};
		const gchar *hidden[] = { ".ssh", ".mozilla/firefox", "notes/.git" };
		guint i;

		for (i = 0; i < G_N_ELEMENTS (refused); i++) {
			g_autofree gchar *file = g_build_filename (refused[i], "x.pdf", NULL);

			dir = _ev_sandbox_get_document_dir (file);
			g_assert_cmpstr (dir, ==, NULL);
		}

		/* Hidden directories in the home, at any depth */
		for (i = 0; i < G_N_ELEMENTS (hidden); i++) {
			g_autofree gchar *subdir = g_build_filename (g_get_home_dir (), hidden[i], NULL);
			g_autofree gchar *file = g_build_filename (subdir, "x.pdf", NULL);

			g_assert_cmpint (g_mkdir_with_parents (subdir, 0700), ==, 0);
			dir = _ev_sandbox_get_document_dir (file);
			g_assert_cmpstr (dir, ==, NULL);
		}

		/* The pages are not found */
		path = make_indirect_djvu (g_get_home_dir ());
		document = load_sandboxed_path (method, path, &error);
		g_assert_nonnull (error);
		g_assert_null (document);
		g_test_message ("Directly in $HOME: %s", error->message);
		g_clear_error (&error);

		papers = g_build_filename (g_get_home_dir (), "papers", NULL);
		g_assert_cmpint (g_mkdir (papers, 0700), ==, 0);
		g_free (path);
		path = make_indirect_djvu (papers);
		real_papers = realpath (papers, NULL);
		dir = _ev_sandbox_get_document_dir (path);
		g_assert_cmpstr (dir, ==, real_papers);
		assert_renders_as_in_process (method, path);
		return;
	}

	tmp = make_temp_dir ("ev-sandbox-home-XXXXXX");
	home = g_build_filename (tmp, "home", NULL);
	g_assert_cmpint (g_mkdir (home, 0700), ==, 0);
	old_home = g_strdup (g_getenv ("HOME"));
	g_setenv ("HOME", home, TRUE);
	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_INHERIT_STDERR);
	if (old_home != NULL)
		g_setenv ("HOME", old_home, TRUE);
	else
		g_unsetenv ("HOME");
	remove_dir (tmp);
	g_test_trap_assert_passed ();
}

/*
 * The private directories are refused by their real paths too: $HOME
 * may go through a symbolic link (/home to /var/home on Fedora
 * Silverblue), and the documents' directories are real paths.
 */
static void
test_document_dir_home_link (void)
{
	static const gchar *vars[] = { "HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME" };
	g_autofree gchar *tmp = NULL;
	g_autofree gchar *home = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *data = NULL;
	g_autofree gchar *cache = NULL;
	gchar *old_values[G_N_ELEMENTS (vars)];
	guint i;

	if (g_test_subprocess ()) {
		g_autofree gchar *data_sub = g_build_filename (g_get_user_data_dir (), "sub", NULL);
		g_autofree gchar *cache_parent = g_path_get_dirname (g_get_user_cache_dir ());
		const gchar *refused[] = { g_get_home_dir (), data_sub, cache_parent };

		/* The cache directory does not exist */
		g_assert_cmpint (g_mkdir_with_parents (data_sub, 0700), ==, 0);
		g_assert_cmpint (g_mkdir (cache_parent, 0700), ==, 0);

		for (i = 0; i < G_N_ELEMENTS (refused); i++) {
			g_autofree gchar *file = g_build_filename (refused[i], "x.pdf", NULL);
			g_autofree gchar *dir = _ev_sandbox_get_document_dir (file);

			g_assert_cmpstr (dir, ==, NULL);
		}
		return;
	}

	tmp = make_temp_dir ("ev-sandbox-home-XXXXXX");
	home = g_build_filename (tmp, "home", NULL);
	link = g_build_filename (tmp, "link", NULL);
	g_assert_cmpint (g_mkdir (home, 0700), ==, 0);
	g_assert_cmpint (symlink (home, link), ==, 0);
	data = g_build_filename (link, "data", NULL);
	cache = g_build_filename (link, "stuff", "cache", NULL);

	for (i = 0; i < G_N_ELEMENTS (vars); i++)
		old_values[i] = g_strdup (g_getenv (vars[i]));
	g_setenv ("HOME", link, TRUE);
	g_setenv ("XDG_DATA_HOME", data, TRUE);
	g_setenv ("XDG_CACHE_HOME", cache, TRUE);
	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_INHERIT_STDERR);
	for (i = 0; i < G_N_ELEMENTS (vars); i++) {
		if (old_values[i] != NULL)
			g_setenv (vars[i], old_values[i], TRUE);
		else
			g_unsetenv (vars[i]);
		g_free (old_values[i]);
	}
	remove_dir (tmp);
	g_test_trap_assert_passed ();
}

/* The directory is read-only in the sandbox, and only it is exposed */
static void
test_document_dir_read_only (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *document = NULL;
	g_autofree gchar *real = NULL;
	g_autofree gchar *created = NULL;
	const gchar *cat[] = { "/usr/bin/cat", NULL, NULL };
	const gchar *touch[] = { "/usr/bin/touch", NULL, NULL };
	const struct {
		const gchar **argv;
		gboolean      exposed;
		gboolean      success;
	} runs[] = {
		{ cat, FALSE, FALSE },
		{ cat, TRUE, TRUE },
		{ touch, TRUE, FALSE },
	};
	guint i;

	if (method == EV_SANDBOX_METHOD_NONE) {
		g_test_skip ("No isolation without a sandbox");
		return;
	}
	if (!require_method (method))
		return;

	dir = make_temp_dir ("ev-sandbox-dir-XXXXXX");
	document = g_build_filename (dir, "document.pdf", NULL);
	g_file_set_contents (document, "%PDF-1.4\n", -1, &error);
	g_assert_no_error (error);
	real = _ev_sandbox_get_document_dir (document);
	g_assert_nonnull (real);
	created = g_build_filename (dir, "created", NULL);
	cat[1] = document;
	touch[1] = created;

	for (i = 0; i < G_N_ELEMENTS (runs); i++) {
		g_autoptr(GSubprocess) proc = NULL;

		proc = _ev_sandbox_spawn_full (method, runs[i].argv, -1,
					       runs[i].exposed ? real : NULL, &error);
		g_assert_no_error (error);
		g_assert_true (g_subprocess_wait (proc, NULL, &error));
		g_assert_no_error (error);
		g_assert_cmpint (g_subprocess_get_successful (proc), ==, runs[i].success);
	}
	g_assert_false (g_file_test (created, G_FILE_TEST_EXISTS));

	remove_dir (dir);
}

/*
 * The helper's stderr reaches the viewer's, which may be a terminal,
 * with control characters and invalid UTF-8 escaped, and long lines
 * split.  A shell stands in for a compromised helper.
 */
static void
test_helper_stderr (void)
{
	g_autofree gchar *line = g_strnfill (1024, 'x');
	g_autofree gchar *rest = g_strnfill (3000 - 2 * 1024, 'x');
	g_autofree gchar *expected = NULL;

	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		g_autoptr(GSubprocess) proc = NULL;
		const gchar *argv[] = {
			"/bin/sh", "-c",
			"exec >&2; printf 'title \\033]0;owned\\007, csi \\302\\233, byte \\377, tab\\tend\\n'; "
			"head -c 3000 /dev/zero | tr '\\0' x; printf '\\nlast'",
			NULL
		};

		proc = _ev_sandbox_spawn_full (EV_SANDBOX_METHOD_NONE, argv, -1, NULL, &error);
		g_assert_no_error (error);
		g_assert_true (g_subprocess_wait_check (proc, NULL, &error));
		g_assert_no_error (error);
		return;
	}

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
	g_test_trap_assert_passed ();
	expected = g_strdup_printf ("title \\u001b]0;owned\\u0007, csi \\u009b, byte \\xff, tab\tend\n"
				    "%s\n%s\n%s\nlast\n", line, line, rest);
	g_test_trap_assert_stderr (expected);
}

/*
 * Without bwrap's private /tmp, the helper's temporary directory is in
 * the viewer's: it must not be left there.  Run with a temporary
 * TMPDIR, as GLib reads it once per process.
 */
static void
test_helper_temp_dir (void)
{
	g_autoptr(GDir) dir = NULL;
	g_autofree gchar *tmp = NULL;
	g_autofree gchar *old_tmp = NULL;
	g_autofree gchar *left = NULL;

	if (g_test_subprocess ()) {
		g_object_unref (load_sandboxed_or_fail (EV_SANDBOX_METHOD_NONE, "shapes.pdf"));
		return;
	}

	if (!require_method (EV_SANDBOX_METHOD_NONE) || !require_backend ("shapes.pdf"))
		return;

	tmp = make_temp_dir ("ev-sandbox-tmp-XXXXXX");
	old_tmp = g_strdup (g_getenv ("TMPDIR"));
	g_setenv ("TMPDIR", tmp, TRUE);
	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_INHERIT_STDERR);
	if (old_tmp != NULL)
		g_setenv ("TMPDIR", old_tmp, TRUE);
	else
		g_unsetenv ("TMPDIR");
	g_test_trap_assert_passed ();

	dir = g_dir_open (tmp, 0, NULL);
	g_assert_nonnull (dir);
	left = g_strdup (g_dir_read_name (dir));
	remove_dir (tmp);
	g_assert_cmpstr (left, ==, NULL);
}

/* Annotations */

static void
assert_rectangles_equal (const EvRectangle *expected,
			 const EvRectangle *actual)
{
	g_assert_cmpfloat (actual->x1, ==, expected->x1);
	g_assert_cmpfloat (actual->y1, ==, expected->y1);
	g_assert_cmpfloat (actual->x2, ==, expected->x2);
	g_assert_cmpfloat (actual->y2, ==, expected->y2);
}

/* Names and dates are only compared if @dates: the backend names new
 * annotations after the time, and poppler dates every change */
static void
assert_annotations_equal (EvAnnotation *expected,
			  EvAnnotation *actual,
			  gboolean      dates)
{
	EvRectangle expected_area, actual_area;
	GdkRGBA expected_rgba, actual_rgba;

	g_assert_cmpint (ev_annotation_get_annotation_type (actual), ==,
			 ev_annotation_get_annotation_type (expected));
	g_assert_cmpuint (ev_annotation_get_page_index (actual), ==,
			  ev_annotation_get_page_index (expected));
	g_assert_cmpstr (ev_annotation_get_contents (actual), ==, ev_annotation_get_contents (expected));
	if (dates) {
		g_assert_cmpstr (ev_annotation_get_name (actual), ==, ev_annotation_get_name (expected));
		g_assert_cmpstr (ev_annotation_get_modified (actual), ==,
				 ev_annotation_get_modified (expected));
	}
	ev_annotation_get_area (expected, &expected_area);
	ev_annotation_get_area (actual, &actual_area);
	assert_rectangles_equal (&expected_area, &actual_area);
	ev_annotation_get_rgba (expected, &expected_rgba);
	ev_annotation_get_rgba (actual, &actual_rgba);
	g_assert_true (gdk_rgba_equal (&actual_rgba, &expected_rgba));

	if (EV_IS_ANNOTATION_MARKUP (expected)) {
		EvAnnotationMarkup *expected_markup = EV_ANNOTATION_MARKUP (expected);
		EvAnnotationMarkup *actual_markup = EV_ANNOTATION_MARKUP (actual);

		g_assert_cmpstr (ev_annotation_markup_get_label (actual_markup), ==,
				 ev_annotation_markup_get_label (expected_markup));
		g_assert_cmpfloat (ev_annotation_markup_get_opacity (actual_markup), ==,
				   ev_annotation_markup_get_opacity (expected_markup));
		g_assert_cmpint (ev_annotation_markup_can_have_popup (actual_markup), ==,
				 ev_annotation_markup_can_have_popup (expected_markup));
		g_assert_cmpint (ev_annotation_markup_has_popup (actual_markup), ==,
				 ev_annotation_markup_has_popup (expected_markup));
		g_assert_cmpint (ev_annotation_markup_get_popup_is_open (actual_markup), ==,
				 ev_annotation_markup_get_popup_is_open (expected_markup));
		ev_annotation_markup_get_rectangle (expected_markup, &expected_area);
		ev_annotation_markup_get_rectangle (actual_markup, &actual_area);
		assert_rectangles_equal (&expected_area, &actual_area);
	}

	if (EV_IS_ANNOTATION_TEXT (expected)) {
		g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (actual)), ==,
				 ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (expected)));
		g_assert_cmpint (ev_annotation_text_get_is_open (EV_ANNOTATION_TEXT (actual)), ==,
				 ev_annotation_text_get_is_open (EV_ANNOTATION_TEXT (expected)));
	}

	if (EV_IS_ANNOTATION_TEXT_MARKUP (expected))
		g_assert_cmpint (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (actual)), ==,
				 ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (expected)));

	if (EV_IS_ANNOTATION_ATTACHMENT (expected)) {
		EvAttachment *expected_attachment = ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (expected));
		EvAttachment *actual_attachment = ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (actual));
		g_autofree gchar *expected_data = NULL;
		g_autofree gchar *actual_data = NULL;
		gsize expected_length, actual_length;

		g_assert_cmpstr (ev_attachment_get_name (actual_attachment), ==,
				 ev_attachment_get_name (expected_attachment));
		g_assert_cmpstr (ev_attachment_get_description (actual_attachment), ==,
				 ev_attachment_get_description (expected_attachment));
		expected_data = get_attachment_data (expected_attachment, &expected_length);
		actual_data = get_attachment_data (actual_attachment, &actual_length);
		g_assert_cmpmem (actual_data, actual_length, expected_data, expected_length);
	}
}

static void
assert_annotation_lists_equal (EvMappingList *expected,
			       EvMappingList *actual,
			       gboolean       dates)
{
	guint i;

	g_assert_nonnull (actual);
	g_assert_cmpuint (ev_mapping_list_length (actual), ==, ev_mapping_list_length (expected));
	for (i = 0; i < ev_mapping_list_length (expected); i++) {
		EvMapping *expected_mapping = ev_mapping_list_nth (expected, i);
		EvMapping *actual_mapping = ev_mapping_list_nth (actual, i);

		assert_rectangles_equal (&expected_mapping->area, &actual_mapping->area);
		assert_annotations_equal (expected_mapping->data, actual_mapping->data, dates);
	}
}

static EvMappingList *
get_page_annotations (EvDocument *document,
		      gint        index)
{
	EvPage *page = ev_document_get_page (document, index);
	EvMappingList *list;

	list = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	g_object_unref (page);

	return list;
}

/* The proxy gives the annotations of the backend, every time the same */
static void
test_annotations (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *documents[2];
	EvMappingList *lists[2];
	EvMappingList *again;
	guint i;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	documents[0] = load_in_process ("test-annots.pdf", NULL);
	documents[1] = load_sandboxed_or_fail (method, "test-annots.pdf");
	g_assert_true (EV_IS_DOCUMENT_ANNOTATIONS (documents[1]));

	for (i = 0; i < 2; i++) {
		EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (documents[i]);
		EvAnnotation *highlight, *note;
		EvRectangle area;

		g_assert_true (ev_document_annotations_can_add_annotation (annots));
		g_assert_true (ev_document_annotations_can_remove_annotation (annots));
		g_assert_false (ev_document_annotations_document_is_modified (annots));
		g_assert_false (ev_document_get_modified (documents[i]));

		lists[i] = get_page_annotations (documents[i], 0);
		g_assert_nonnull (lists[i]);
		g_assert_cmpuint (ev_mapping_list_length (lists[i]), ==, 3);
		g_assert_true (EV_IS_ANNOTATION_ATTACHMENT (ev_mapping_list_nth (lists[i], 0)->data));

		highlight = ev_mapping_list_nth (lists[i], 1)->data;
		note = ev_mapping_list_nth (lists[i], 2)->data;
		ev_annotation_get_area (highlight, &area);
		g_assert_cmpint (ev_document_annotations_over_markup (annots, highlight,
								      (area.x1 + area.x2) / 2,
								      (area.y1 + area.y2) / 2),
				 ==, EV_ANNOTATION_OVER_MARKUP_YES);
		g_assert_cmpint (ev_document_annotations_over_markup (annots, highlight, 190, 290),
				 ==, EV_ANNOTATION_OVER_MARKUP_NOT);
		g_assert_cmpint (ev_document_annotations_over_markup (annots, note, 155, 35),
				 ==, EV_ANNOTATION_OVER_MARKUP_UNKNOWN);

		again = get_page_annotations (documents[i], 0);
		g_assert_true (again == lists[i]);
		ev_mapping_list_unref (again);
	}
	assert_annotation_lists_equal (lists[0], lists[1], TRUE);

	for (i = 0; i < 2; i++) {
		ev_mapping_list_unref (lists[i]);
		g_object_unref (documents[i]);
	}
}

static gchar *
copy_to_temp (const gchar *filename)
{
	g_autofree gchar *source = get_data_path (filename);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *contents = NULL;
	gchar *path = NULL;
	gsize length;
	gint fd;

	g_assert_true (g_file_get_contents (source, &contents, &length, &error));
	fd = g_file_open_tmp ("ev-sandbox-annots-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_assert_true (g_file_set_contents (path, contents, length, &error));
	g_assert_no_error (error);

	return path;
}

#define assert_modified(document, expected) \
	G_STMT_START { \
		g_assert_cmpint (ev_document_annotations_document_is_modified (EV_DOCUMENT_ANNOTATIONS (document)), ==, expected); \
		g_assert_cmpint (ev_document_get_modified (document), ==, expected); \
	} G_STMT_END

static void
save_document (EvDocument  *document,
	       const gchar *path)
{
	g_autofree gchar *uri = g_filename_to_uri (path, NULL, NULL);
	g_autoptr(GError) error = NULL;

	g_assert_true (ev_document_save (document, uri, &error));
	g_assert_no_error (error);
}

/*
 * What EvView and the annotations sidebar do, on a document in process
 * and in the sandbox: both end with the same document, also after a
 * save.  Returns the area that the backend gave to a new highlight.
 */
static void
change_annotations (EvDocument  *document,
		    const gchar *saved,
		    EvRectangle *highlight_area)
{
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (document);
	EvRectangle area = { 20, 100, 44, 124 };
	/* Around "Evince page one", at the baseline y = 150 */
	EvRectangle text_area = { 15, 135, 120, 155 };
	GdkRGBA red = { 1, 0, 0, 1 };
	g_autoptr(GError) error = NULL;
	EvMappingList *list;
	EvAnnotation *note, *added, *highlight;
	EvPage *page;

	list = get_page_annotations (document, 0);
	note = ev_mapping_list_nth (list, 2)->data;
	ev_annotation_set_contents (note, "Changed");
	ev_annotation_set_rgba (note, &red);
	ev_annotation_markup_set_popup_is_open (EV_ANNOTATION_MARKUP (note), FALSE);
	ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (note), FALSE);
	ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (note), EV_ANNOTATION_TEXT_ICON_HELP);
	ev_document_annotations_save_annotation (annots, note,
						 EV_ANNOTATIONS_SAVE_CONTENTS |
						 EV_ANNOTATIONS_SAVE_COLOR |
						 EV_ANNOTATIONS_SAVE_POPUP_IS_OPEN |
						 EV_ANNOTATIONS_SAVE_TEXT_IS_OPEN |
						 EV_ANNOTATIONS_SAVE_TEXT_ICON);
	assert_modified (document, TRUE);

	page = ev_document_get_page (document, 0);
	added = ev_annotation_text_new (page);
	ev_annotation_set_area (added, &area);
	ev_annotation_set_rgba (added, &red);
	g_object_set (added, "label", "Tester", "has-popup", TRUE, "rectangle", &area, NULL);
	/* The document takes the reference */
	ev_document_annotations_add_annotation (annots, added, &area);
	g_assert_nonnull (ev_annotation_get_name (added));
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 4);
	g_assert_true (ev_mapping_list_get_data (list, 30, 110) == added);
	ev_annotation_set_contents (added, "Added");
	ev_document_annotations_save_annotation (annots, added, EV_ANNOTATIONS_SAVE_CONTENTS);

	highlight = ev_annotation_text_markup_highlight_new (page);
	g_object_unref (page);
	ev_annotation_set_area (highlight, &text_area);
	ev_document_annotations_add_annotation (annots, highlight, &text_area);
	ev_annotation_get_area (highlight, highlight_area);
	g_assert_cmpfloat (highlight_area->x1, >=, text_area.x1);
	g_assert_cmpfloat (highlight_area->x2, <=, text_area.x2);
	g_assert_cmpint (ev_document_annotations_over_markup (annots, highlight,
							      (highlight_area->x1 + highlight_area->x2) / 2,
							      (highlight_area->y1 + highlight_area->y2) / 2),
			 ==, EV_ANNOTATION_OVER_MARKUP_YES);
	ev_annotation_text_markup_set_markup_type (EV_ANNOTATION_TEXT_MARKUP (highlight),
						   EV_ANNOTATION_TEXT_MARKUP_UNDERLINE);
	ev_document_annotations_save_annotation (annots, highlight,
						 EV_ANNOTATIONS_SAVE_TEXT_MARKUP_TYPE);

	/* The attachment */
	ev_document_annotations_remove_annotation (annots, ev_mapping_list_nth (list, 0)->data);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 4);

	/* The mapping follows the area */
	area.x1 += 100;
	area.x2 += 100;
	ev_annotation_set_area (added, &area);
	g_assert_true (ev_mapping_list_get_data (list, 130, 110) == added);
	g_assert_null (ev_mapping_list_get_data (list, 30, 110));
	ev_document_annotations_save_annotation (annots, added, EV_ANNOTATIONS_SAVE_AREA);
	assert_modified (document, TRUE);

	/* A failed save changes nothing */
	g_assert_false (ev_document_save (document, "file:///nonexistent-evince-test-dir/a.pdf",
					  &error));
	g_assert_nonnull (error);
	assert_modified (document, TRUE);

	save_document (document, saved);
	assert_modified (document, FALSE);
	ev_document_discard_save (document);
	assert_modified (document, TRUE);
	save_document (document, saved);
	assert_modified (document, FALSE);

	ev_mapping_list_unref (list);
}

/* Changes of annotations reach the document saved from the sandbox */
static void
test_annotation_changes (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	gchar *paths[2];
	gchar *saved[2];
	EvRectangle highlight_areas[2];
	EvMappingList *lists[2];
	guint i;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *uri = NULL;
		EvDocument *document;
		gint fd;

		paths[i] = copy_to_temp ("test-annots.pdf");
		fd = g_file_open_tmp ("ev-sandbox-saved-XXXXXX.pdf", &saved[i], &error);
		g_assert_no_error (error);
		close (fd);

		uri = g_filename_to_uri (paths[i], NULL, NULL);
		if (i == 0)
			document = ev_document_factory_get_document (uri, &error);
		else
			document = load_sandboxed_path (method, paths[i], &error);
		g_assert_no_error (error);

		change_annotations (document, saved[i], &highlight_areas[i]);
		g_object_unref (document);
	}
	assert_rectangles_equal (&highlight_areas[0], &highlight_areas[1]);

	for (i = 0; i < 2; i++) {
		g_autofree gchar *uri = g_filename_to_uri (saved[i], NULL, NULL);
		g_autoptr(GError) error = NULL;
		EvDocument *document = ev_document_factory_get_document (uri, &error);

		g_assert_no_error (error);
		lists[i] = get_page_annotations (document, 0);
		g_assert_cmpuint (ev_mapping_list_length (lists[i]), ==, 4);
		g_object_unref (document);
	}
	assert_annotation_lists_equal (lists[0], lists[1], FALSE);

	for (i = 0; i < 2; i++) {
		ev_mapping_list_unref (lists[i]);
		g_unlink (paths[i]);
		g_unlink (saved[i]);
		g_free (paths[i]);
		g_free (saved[i]);
	}
}

/* A compressed document that was changed is saved compressed */
static void
test_compressed_changes (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint i, n_tested = 0;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	for (i = 0; i < G_N_ELEMENTS (compressors); i++) {
		g_autofree gchar *path = copy_to_temp ("test-annots.pdf");
		g_autofree gchar *compressed = compress_file (path, i);
		g_autofree gchar *original = NULL;
		g_autofree gchar *saved = NULL;
		g_autofree gchar *uri = NULL;
		g_autoptr(GError) error = NULL;
		EvMappingList *list;
		EvAnnotation *note;
		EvDocument *document;

		if (compressed == NULL) {
			g_unlink (path);
			continue;
		}

		document = load_sandboxed_path (method, compressed, &error);
		g_assert_no_error (error);
		list = get_page_annotations (document, 0);
		note = ev_mapping_list_nth (list, 2)->data;
		ev_annotation_set_contents (note, "Changed");
		ev_document_annotations_save_annotation (EV_DOCUMENT_ANNOTATIONS (document), note,
							 EV_ANNOTATIONS_SAVE_CONTENTS);
		ev_mapping_list_unref (list);

		g_assert_true (g_file_get_contents (compressed, &original, NULL, NULL));
		save_document (document, compressed);
		assert_modified (document, FALSE);
		g_object_unref (document);

		/* The magic number */
		g_assert_true (g_file_get_contents (compressed, &saved, NULL, NULL));
		g_assert_cmpmem (saved, 2, original, 2);

		uri = g_filename_to_uri (compressed, NULL, NULL);
		document = ev_document_factory_get_document (uri, &error);
		g_assert_no_error (error);
		list = get_page_annotations (document, 0);
		g_assert_cmpstr (ev_annotation_get_contents (ev_mapping_list_nth (list, 2)->data), ==,
				 "Changed");
		ev_mapping_list_unref (list);
		g_object_unref (document);
		g_unlink (compressed);
		n_tested++;
	}

	if (n_tested == 0)
		g_test_skip ("No gzip, bzip2 or xz");
}

/* The user can write more than the viewer takes from a document: the
 * text is saved, and only that annotation is missing in the sandbox */
static void
test_annotation_long_contents (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *contents = g_strnfill (EV_SANDBOX_MAX_CONTENTS_LENGTH + 1, 'x');
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *list;
	EvAnnotation *note;
	EvDocument *document;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	path = copy_to_temp ("test-annots.pdf");
	document = load_sandboxed_path (method, path, &error);
	g_assert_no_error (error);
	list = get_page_annotations (document, 0);
	note = ev_mapping_list_nth (list, 2)->data;
	ev_annotation_set_contents (note, contents);
	ev_document_annotations_save_annotation (EV_DOCUMENT_ANNOTATIONS (document), note,
						 EV_ANNOTATIONS_SAVE_CONTENTS);
	assert_modified (document, TRUE);
	save_document (document, path);
	ev_mapping_list_unref (list);
	g_object_unref (document);

	uri = g_filename_to_uri (path, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	list = get_page_annotations (document, 0);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 3);
	g_assert_true (g_str_equal (ev_annotation_get_contents (ev_mapping_list_nth (list, 2)->data),
				    contents));
	ev_mapping_list_unref (list);
	g_object_unref (document);

	document = load_sandboxed_path (method, path, &error);
	g_assert_no_error (error);
	list = get_page_annotations (document, 0);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	ev_mapping_list_unref (list);
	g_object_unref (document);
	g_unlink (path);
}

/* A document loaded again starts anew, also in the helper */
static void
test_annotations_reload (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *uri = NULL;
	g_autoptr(GError) error = NULL;
	EvDocument *document;
	guint i;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	uri = get_data_uri ("test-annots.pdf");
	document = load_sandboxed_or_fail (method, "test-annots.pdf");

	for (i = 0; i < 2; i++) {
		EvMappingList *list;

		/* Not ev_document_load(), which leaks what it cached */
		g_assert_true (EV_DOCUMENT_GET_CLASS (document)->load (document, uri, &error));
		g_assert_no_error (error);
		list = get_page_annotations (document, 0);
		g_assert_cmpuint (ev_mapping_list_length (list), ==, 3);
		g_assert_cmpint (_ev_sandbox_annotation_get_handle (ev_mapping_list_nth (list, 0)->data), ==, 0);
		ev_mapping_list_unref (list);
	}
	g_object_unref (document);
}

/* An unchanged document is saved as it was loaded, also with
 * annotations */
static void
test_annotations_unchanged_save (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *source = NULL;
	EvMappingList *list;
	EvDocument *document;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	source = get_data_path ("test-annots.pdf");
	document = load_sandboxed_or_fail (method, "test-annots.pdf");
	list = get_page_annotations (document, 0);
	ev_mapping_list_unref (list);
	assert_saved_copy (document, source);
	g_object_unref (document);
}

/* Saved from the helper, a document is unmodified but no longer the
 * file that was loaded: a later save, as Save a Copy, still has the
 * changes, as in process */
static void
test_annotations_save_twice (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *path = NULL;
	g_autofree gchar *saved = NULL;
	g_autofree gchar *copy = NULL;
	g_autofree gchar *uri = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *list;
	EvAnnotation *note;
	EvDocument *document;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	path = copy_to_temp ("test-annots.pdf");
	saved = copy_to_temp ("test-annots.pdf");
	copy = copy_to_temp ("test-annots.pdf");
	document = load_sandboxed_path (method, path, &error);
	g_assert_no_error (error);
	list = get_page_annotations (document, 0);
	note = ev_mapping_list_nth (list, 2)->data;
	ev_annotation_set_contents (note, "Changed");
	ev_document_annotations_save_annotation (EV_DOCUMENT_ANNOTATIONS (document), note,
						 EV_ANNOTATIONS_SAVE_CONTENTS);
	ev_mapping_list_unref (list);
	save_document (document, saved);
	assert_modified (document, FALSE);
	save_document (document, copy);
	g_object_unref (document);

	uri = g_filename_to_uri (copy, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	list = get_page_annotations (document, 0);
	g_assert_cmpstr (ev_annotation_get_contents (ev_mapping_list_nth (list, 2)->data), ==,
			 "Changed");
	ev_mapping_list_unref (list);
	g_object_unref (document);
	g_unlink (path);
	g_unlink (saved);
	g_unlink (copy);
}

/* No backend adds attachment annotations, and the PDF backend aborts:
 * the proxy refuses them, and a save does not lose them silently */
static void
test_annotation_add_attachment (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(EvAttachment) attachment = NULL;
	g_autoptr(GError) error = NULL;
	EvRectangle area = { 20, 100, 44, 124 };
	EvMappingList *list;
	EvAnnotation *annot;
	EvDocument *document;
	EvPage *page;

	if (!require_method (method) || !require_backend ("test-annots.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "test-annots.pdf");
	list = get_page_annotations (document, 0);
	page = ev_document_get_page (document, 0);
	attachment = ev_attachment_new ("a.txt", NULL, NULL, NULL, 3, g_strdup ("abc"));
	annot = ev_annotation_attachment_new (page, attachment);
	g_object_unref (page);
	ev_annotation_set_area (annot, &area);

	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "Sandboxed attachment annotations cannot be added");
	/* The document takes the reference */
	ev_document_annotations_add_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot, &area);
	g_test_assert_expected_messages ();
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 4);
	assert_modified (document, TRUE);
	g_assert_false (ev_document_save (document, "file:///nonexistent-evince-test-dir/a.pdf",
					  &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
	g_clear_error (&error);

	/* The helper goes on */
	g_assert_cmpint (ev_document_annotations_over_markup (EV_DOCUMENT_ANNOTATIONS (document),
							      ev_mapping_list_nth (list, 1)->data, 190, 290),
			 ==, EV_ANNOTATION_OVER_MARKUP_NOT);
	ev_mapping_list_unref (list);
	g_object_unref (document);
}

static GVariant *
maybe_string (const gchar *string)
{
	return g_variant_new_strv (&string, string != NULL ? 1 : 0);
}

static GVariant *
annotation_value (gint32       handle,
		  guint32      type,
		  gdouble      x1,
		  const gchar *contents,
		  const gchar *label,
		  gdouble      red,
		  gdouble      opacity,
		  guint32      icon,
		  guint32      markup_type,
		  gint32       attachment)
{
	return g_variant_ref_sink (g_variant_new ("(iu(dddd)@as@as@as(dddd)@asdbb(dddd)bubui)",
						  handle, type, x1, 0., 10., 10.,
						  maybe_string (contents), maybe_string (NULL),
						  maybe_string (NULL), red, 0., 0., 1.,
						  maybe_string (label), opacity, TRUE, FALSE,
						  0., 0., 0., 0., FALSE, icon, FALSE,
						  markup_type, attachment));
}

static void
assert_annotation_refused (GVariant    *value,
			   const gchar *what)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(EvPage) page = ev_page_new (0);
	g_autofree gchar *message = g_strdup_printf ("Invalid %s from the document helper", what);

	g_assert_null (_ev_sandbox_annotation_new (value, page, NULL, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_assert_cmpstr (error->message, ==, message);
	g_variant_unref (value);
}

/* Annotations keep their values and handle; the viewer refuses values
 * out of range */
static void
test_marshal_annotations (void)
{
	g_autoptr(EvPage) page = ev_page_new (0);
	EvAnnotation *text = ev_annotation_text_new (page);
	EvAnnotation *markup = ev_annotation_text_markup_squiggly_new (page);
	EvAnnotation *parsed;
	g_autoptr(EvAttachment) attachment = ev_attachment_new ("a.txt", NULL, NULL, NULL, 3,
								g_strdup ("abc"));
	g_autoptr(GPtrArray) attachments = g_ptr_array_new ();
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) list = NULL;
	g_autoptr(GVariant) no_attachments = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *long_contents = g_strnfill (EV_SANDBOX_MAX_CONTENTS_LENGTH + 1, 'x');
	g_autofree gchar *long_label = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
	EvRectangle area = { 1, 2, 30, 40 };
	EvRectangle rectangle = { 30, 40, 130, 140 };
	GdkRGBA rgba = { 0.5, 0.25, 1, 1 };
	GVariantBuilder builder;
	gint fd;
	guint i;

	ev_annotation_set_area (text, &area);
	ev_annotation_set_rgba (text, &rgba);
	ev_annotation_set_contents (text, "Contents");
	ev_annotation_set_name (text, "name-1");
	ev_annotation_set_modified (text, "D:20260101000000Z");
	ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (text), EV_ANNOTATION_TEXT_ICON_CROSS);
	ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (text), TRUE);
	g_object_set (text, "label", "Label", "opacity", 0.75, "can-have-popup", TRUE,
		      "has-popup", TRUE, "rectangle", &rectangle, "popup-is-open", TRUE, NULL);

	value = g_variant_ref_sink (_ev_sandbox_annotation_serialize (text, 5, -1));
	parsed = _ev_sandbox_annotation_new (value, page, NULL, FALSE, &error);
	g_assert_no_error (error);
	assert_annotations_equal (text, parsed, TRUE);
	g_assert_cmpint (_ev_sandbox_annotation_get_handle (parsed), ==, 5);
	g_clear_object (&parsed);
	g_clear_pointer (&value, g_variant_unref);

	/* The type of text markups, and updates of the same type only */
	value = g_variant_ref_sink (_ev_sandbox_annotation_serialize (markup, 0, -1));
	parsed = _ev_sandbox_annotation_new (value, page, NULL, FALSE, &error);
	g_assert_no_error (error);
	assert_annotations_equal (markup, parsed, TRUE);
	g_assert_true (_ev_sandbox_annotation_update (parsed, value, &error));
	g_assert_no_error (error);
	g_assert_false (_ev_sandbox_annotation_update (text, value, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_clear_object (&parsed);
	g_clear_pointer (&value, g_variant_unref);

	/* Attachments by index in the reply */
	g_ptr_array_add (attachments, attachment);
	value = annotation_value (0, EV_ANNOTATION_TYPE_ATTACHMENT, 0, NULL, NULL, 0, 1, 0, 0, 0);
	parsed = _ev_sandbox_annotation_new (value, page, attachments, FALSE, &error);
	g_assert_no_error (error);
	g_assert_true (ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (parsed)) ==
		       attachment);
	g_clear_object (&parsed);
	g_assert_null (_ev_sandbox_annotation_new (value, page, NULL, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_clear_pointer (&value, g_variant_unref);
	value = annotation_value (0, EV_ANNOTATION_TYPE_ATTACHMENT, 0, NULL, NULL, 0, 1, 0, 0, 1);
	g_assert_null (_ev_sandbox_annotation_new (value, page, attachments, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_clear_pointer (&value, g_variant_unref);

	assert_annotation_refused (annotation_value (-2, EV_ANNOTATION_TYPE_TEXT, 0, NULL, NULL, 0, 1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (EV_SANDBOX_MAX_ANNOTATIONS, EV_ANNOTATION_TYPE_TEXT, 0,
						     NULL, NULL, 0, 1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_UNKNOWN, 0, NULL, NULL, 0, 1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT_MARKUP + 1, 0, NULL, NULL,
						     0, 1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, NULL, NULL, NAN, 1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, NULL, NULL, 2, 1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, NULL, NULL, 0, -1, 0, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, NULL, NULL, 0, 1,
						     EV_ANNOTATION_TEXT_ICON_UNKNOWN + 1, 0, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT_MARKUP, 0, NULL, NULL, 0, 1, 0,
						     EV_ANNOTATION_TEXT_MARKUP_SQUIGGLY + 1, -1),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, NULL, NULL, 0, 1, 0, 0, -2),
				   "annotation");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, INFINITY, NULL, NULL,
						     0, 1, 0, 0, -1),
				   "rectangle");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, long_contents, NULL,
						     0, 1, 0, 0, -1),
				   "string");
	assert_annotation_refused (annotation_value (0, EV_ANNOTATION_TYPE_TEXT, 0, NULL, long_label,
						     0, 1, 0, 0, -1),
				   "string");

	/* Lists: too long, or with an annotation without a handle */
	no_attachments = g_variant_ref_sink (g_variant_new_array (G_VARIANT_TYPE (EV_SANDBOX_ATTACHMENT_TYPE),
								  NULL, 0));
	fd = _ev_sandbox_memfd_new ("test", NULL);
	g_assert_true (_ev_sandbox_memfd_seal (fd, NULL));

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_ANNOTATION_TYPE));
	for (i = 0; i <= EV_SANDBOX_MAX_PAGE_ANNOTATIONS; i++)
		g_variant_builder_add_value (&builder, _ev_sandbox_annotation_serialize (text, i, -1));
	list = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_assert_null (_ev_sandbox_annotations_parse (list, no_attachments, fd, page, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_clear_pointer (&list, g_variant_unref);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_ANNOTATION_TYPE));
	g_variant_builder_add_value (&builder, _ev_sandbox_annotation_serialize (text, -1, -1));
	list = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_assert_null (_ev_sandbox_annotations_parse (list, no_attachments, fd, page, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_clear_pointer (&list, g_variant_unref);

	close (fd);
	g_object_unref (text);
	g_object_unref (markup);
}

static void
count_notify_cb (GObject    *object,
		 GParamSpec *pspec,
		 guint      *count)
{
	(*count)++;
}

/* A helper whose annotations the viewer must refuse */
static void
test_bad_annotations (void)
{
	static const gchar *refused[] = {
		"*Invalid annotation list*",
		"*Invalid annotation handle*",
		"*Invalid annotation from*",
		"*Invalid annotation attachment*",
		"*No file descriptor in the reply",
	};
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	g_autofree gchar *saved = NULL;
	g_autofree gchar *saved_uri = NULL;
	g_autofree gchar *contents = NULL;
	gchar *real = use_fake_helper ("bad-annotations");
	EvDocumentAnnotations *annots;
	EvMappingList *list;
	EvAnnotation *added, *note;
	EvDocument *document;
	EvPage *page;
	EvRectangle area = { 1, 1, 10, 10 };
	guint i, n_notify = 0;
	gint fd;

	/* The over-long list takes longer than the short timeout under ASan */
	_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, 0);

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_ANNOTATIONS (document));
	annots = EV_DOCUMENT_ANNOTATIONS (document);

	for (i = 0; i < G_N_ELEMENTS (refused); i++) {
		expect_refused (refused[i]);
		g_assert_null (get_page_annotations (document, 0));
		g_test_assert_expected_messages ();
	}

	list = get_page_annotations (document, 0);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	note = ev_mapping_list_nth (list, 0)->data;
	g_assert_cmpstr (ev_annotation_get_contents (note), ==, "Fake");
	g_assert_true (EV_IS_ANNOTATION_ATTACHMENT (ev_mapping_list_nth (list, 1)->data));

	/* An answer out of range */
	expect_refused ("*markup refused: 99");
	g_assert_cmpint (ev_document_annotations_over_markup (annots, note, 0, 0), ==,
			 EV_ANNOTATION_OVER_MARKUP_UNKNOWN);
	g_test_assert_expected_messages ();

	/* Valid for the page, but too much for the document */
	_ev_sandbox_document_set_max_annotations_size (1);
	expect_refused ("*page 1 refused: too many in the document");
	g_assert_null (get_page_annotations (document, 1));
	g_test_assert_expected_messages ();
	_ev_sandbox_document_set_max_annotations_size (0);

	page = ev_document_get_page (document, 0);
	added = ev_annotation_text_new (page);
	ev_annotation_set_area (added, &area);
	ev_document_annotations_add_annotation (annots, added, &area);
	g_assert_cmpint (_ev_sandbox_annotation_get_handle (added), ==, 9);
	g_assert_cmpstr (ev_annotation_get_name (added), ==, "fake");

	/* Only what the backend sets is changed */
	g_signal_connect (note, "notify::contents", G_CALLBACK (count_notify_cb), &n_notify);
	ev_document_annotations_save_annotation (annots, note, EV_ANNOTATIONS_SAVE_COLOR);
	g_assert_cmpuint (n_notify, ==, 0);
	g_assert_cmpstr (ev_annotation_get_name (note), ==, "saved");
	g_assert_cmpstr (ev_annotation_get_contents (note), ==, "Fake");

	/* An empty saved file is refused, and the save discarded */
	fd = g_file_open_tmp ("ev-sandbox-saved-XXXXXX.pdf", &saved, &error);
	g_assert_no_error (error);
	close (fd);
	saved_uri = g_filename_to_uri (saved, NULL, NULL);
	g_assert_false (ev_document_save (document, saved_uri, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_clear_error (&error);
	g_assert_true (ev_document_get_modified (document));

	/* The helper does not say whether there are changes */
	expect_refused ("*AnnotationsIsModified failed*");
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	g_test_assert_expected_messages ();

	g_assert_true (ev_document_save (document, saved_uri, &error));
	g_assert_no_error (error);
	g_assert_false (ev_document_get_modified (document));
	g_assert_true (g_file_get_contents (saved, &contents, NULL, NULL));
	g_assert_cmpstr (contents, ==, "%PDF-fake");

	expect_refused ("*AnnotationsIsModified failed*");
	g_assert_false (ev_document_annotations_document_is_modified (annots));
	g_test_assert_expected_messages ();

	/* A saved annotation must keep its handle */
	expect_refused ("*Invalid annotation handle*");
	ev_document_annotations_save_annotation (annots, note, EV_ANNOTATIONS_SAVE_CONTENTS);
	g_test_assert_expected_messages ();
	g_assert_cmpstr (ev_annotation_get_contents (note), ==, "Fake");
	g_assert_cmpint (_ev_sandbox_annotation_get_handle (note), ==, 3);

	/* An added annotation stays in the document, without a handle if
	 * the helper gives none */
	added = ev_annotation_text_new (page);
	g_object_unref (page);
	ev_annotation_set_area (added, &area);
	expect_refused ("*Invalid annotation handle*");
	ev_document_annotations_add_annotation (annots, added, &area);
	g_test_assert_expected_messages ();
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 4);
	g_assert_cmpint (_ev_sandbox_annotation_get_handle (added), ==, -1);
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "Annotation not from the document helper");
	ev_document_annotations_save_annotation (annots, added, EV_ANNOTATIONS_SAVE_CONTENTS);
	g_test_assert_expected_messages ();
	ev_document_annotations_remove_annotation (annots, added);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 3);

	/* Saving would lose those changes */
	g_assert_true (ev_document_get_modified (document));
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	g_assert_false (ev_document_save (document, saved_uri, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);
	g_assert_true (ev_document_get_modified (document));
	g_unlink (saved);

	ev_mapping_list_unref (list);
	g_object_unref (document);
	restore_helper (real);
}

static EvMappingList *
get_page_form_fields (EvDocument *document,
		      gint        index)
{
	g_autoptr(EvPage) page = ev_document_get_page (document, index);

	return ev_document_forms_get_form_fields (EV_DOCUMENT_FORMS (document), page);
}

/* ev_link_action_equal() does not compare resets */
static void
assert_reset_actions_equal (EvLinkAction *actual,
			    EvLinkAction *expected)
{
	GList *a = ev_link_action_get_reset_fields (actual);
	GList *e = ev_link_action_get_reset_fields (expected);

	g_assert_cmpint (ev_link_action_get_action_type (actual), ==,
			 ev_link_action_get_action_type (expected));
	g_assert_cmpint (ev_link_action_get_exclude_reset_fields (actual), ==,
			 ev_link_action_get_exclude_reset_fields (expected));
	g_assert_cmpuint (g_list_length (a), ==, g_list_length (e));
	for (; a != NULL; a = a->next, e = e->next)
		g_assert_cmpstr (a->data, ==, e->data);
}

static EvFormField *
nth_field (EvMappingList *list,
	   guint          n)
{
	return ev_mapping_list_nth (list, n)->data;
}

/* The fields of @lists, and what the documents say about them, are the
 * same */
static void
assert_form_fields_equal (EvDocument    *documents[2],
			  EvMappingList *lists[2])
{
	EvDocumentForms *forms[2] = { EV_DOCUMENT_FORMS (documents[0]),
				      EV_DOCUMENT_FORMS (documents[1]) };
	guint i, n = ev_mapping_list_length (lists[0]);

	g_assert_cmpuint (ev_mapping_list_length (lists[1]), ==, n);
	for (i = 0; i < n; i++) {
		EvMapping *mappings[2] = { ev_mapping_list_nth (lists[0], i),
					   ev_mapping_list_nth (lists[1], i) };
		EvFormField *expected = mappings[0]->data;
		EvFormField *actual = mappings[1]->data;
		g_autofree gchar *expected_text = NULL;
		g_autofree gchar *actual_text = NULL;

		assert_rectangles_equal (&mappings[0]->area, &mappings[1]->area);
		g_assert_true (G_OBJECT_TYPE (actual) == G_OBJECT_TYPE (expected));
		g_assert_cmpint (actual->id, ==, expected->id);
		g_assert_cmpint (actual->is_read_only, ==, expected->is_read_only);
		g_assert_cmpfloat (actual->font_size, ==, expected->font_size);
		g_assert_cmpint (actual->page->index, ==, expected->page->index);
		g_assert_cmpstr (ev_form_field_get_alternate_name (actual), ==,
				 ev_form_field_get_alternate_name (expected));
		g_assert_cmpint (actual->activation_link != NULL, ==, expected->activation_link != NULL);
		if (expected->activation_link != NULL) {
			EvLinkAction *expected_action = ev_link_get_action (expected->activation_link);
			EvLinkAction *actual_action = ev_link_get_action (actual->activation_link);

			if (ev_link_action_get_action_type (expected_action) == EV_LINK_ACTION_TYPE_RESET_FORM)
				assert_reset_actions_equal (actual_action, expected_action);
			else
				g_assert_true (ev_link_action_equal (actual_action, expected_action));
		}

		if (EV_IS_FORM_FIELD_TEXT (expected)) {
			EvFormFieldText *e = EV_FORM_FIELD_TEXT (expected);
			EvFormFieldText *a = EV_FORM_FIELD_TEXT (actual);

			g_assert_cmpint (a->type, ==, e->type);
			g_assert_cmpint (a->do_spell_check, ==, e->do_spell_check);
			g_assert_cmpint (a->do_scroll, ==, e->do_scroll);
			g_assert_cmpint (a->comb, ==, e->comb);
			g_assert_cmpint (a->is_rich_text, ==, e->is_rich_text);
			g_assert_cmpint (a->is_password, ==, e->is_password);
			g_assert_cmpint (a->max_len, ==, e->max_len);
			g_assert_cmpstr (a->text, ==, e->text);
			expected_text = ev_document_forms_form_field_text_get_text (forms[0], expected);
			actual_text = ev_document_forms_form_field_text_get_text (forms[1], actual);
		} else if (EV_IS_FORM_FIELD_BUTTON (expected)) {
			g_assert_cmpint (EV_FORM_FIELD_BUTTON (actual)->type, ==,
					 EV_FORM_FIELD_BUTTON (expected)->type);
			g_assert_cmpint (EV_FORM_FIELD_BUTTON (actual)->state, ==,
					 EV_FORM_FIELD_BUTTON (expected)->state);
			g_assert_cmpint (ev_document_forms_form_field_button_get_state (forms[1], actual), ==,
					 ev_document_forms_form_field_button_get_state (forms[0], expected));
		} else if (EV_IS_FORM_FIELD_CHOICE (expected)) {
			EvFormFieldChoice *e = EV_FORM_FIELD_CHOICE (expected);
			EvFormFieldChoice *a = EV_FORM_FIELD_CHOICE (actual);
			gint j, n_items;

			g_assert_cmpint (a->type, ==, e->type);
			g_assert_cmpint (a->multi_select, ==, e->multi_select);
			g_assert_cmpint (a->is_editable, ==, e->is_editable);
			g_assert_cmpint (a->do_spell_check, ==, e->do_spell_check);
			g_assert_cmpint (a->commit_on_sel_change, ==, e->commit_on_sel_change);
			g_assert_cmpstr (a->text, ==, e->text);

			n_items = ev_document_forms_form_field_choice_get_n_items (forms[0], expected);
			g_assert_cmpint (ev_document_forms_form_field_choice_get_n_items (forms[1], actual), ==,
					 n_items);
			for (j = 0; j < n_items; j++) {
				g_autofree gchar *expected_item = ev_document_forms_form_field_choice_get_item (forms[0], expected, j);
				g_autofree gchar *actual_item = ev_document_forms_form_field_choice_get_item (forms[1], actual, j);

				g_assert_cmpstr (actual_item, ==, expected_item);
				g_assert_cmpint (ev_document_forms_form_field_choice_is_item_selected (forms[1], actual, j), ==,
						 ev_document_forms_form_field_choice_is_item_selected (forms[0], expected, j));
			}
			expected_text = ev_document_forms_form_field_choice_get_text (forms[0], expected);
			actual_text = ev_document_forms_form_field_choice_get_text (forms[1], actual);
		} else {
			g_assert_true (EV_IS_FORM_FIELD_SIGNATURE (expected));
		}
		g_assert_cmpstr (actual_text, ==, expected_text);
	}
}

#define assert_forms_modified(document, expected) \
	G_STMT_START { \
		g_assert_cmpint (ev_document_forms_document_is_modified (EV_DOCUMENT_FORMS (document)), ==, expected); \
		g_assert_cmpint (ev_document_get_modified (document), ==, expected); \
	} G_STMT_END

/* The sandboxed document gives the fields of the backend, and a button
 * changes as in process */
static void
test_forms (gconstpointer data)
{
	static const gchar *filenames[] = { "test-more.pdf", "test-features.pdf" };
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	guint f, i;

	if (!require_method (method) || !require_backend ("test-more.pdf"))
		return;

	for (f = 0; f < G_N_ELEMENTS (filenames); f++) {
		EvDocument *documents[2];
		EvMappingList *lists[2];

		documents[0] = load_in_process (filenames[f], NULL);
		documents[1] = load_sandboxed_or_fail (method, filenames[f]);
		g_assert_true (EV_IS_DOCUMENT_FORMS (documents[1]));

		for (i = 0; i < 2; i++) {
			lists[i] = get_page_form_fields (documents[i], 0);
			g_assert_nonnull (lists[i]);
			assert_forms_modified (documents[i], FALSE);
		}
		assert_form_fields_equal (documents, lists);

		/* The check box of test-features.pdf */
		for (i = 0; i < 2; i++) {
			EvDocumentForms *forms = EV_DOCUMENT_FORMS (documents[i]);
			GList *l;

			for (l = ev_mapping_list_get_list (lists[i]); l != NULL; l = l->next) {
				EvFormField *button = ((EvMapping *) l->data)->data;

				if (!EV_IS_FORM_FIELD_BUTTON (button) ||
				    EV_FORM_FIELD_BUTTON (button)->type != EV_FORM_FIELD_BUTTON_CHECK)
					continue;
				g_assert_true (ev_document_forms_form_field_button_get_state (forms, button));
				ev_document_forms_form_field_button_set_state (forms, button, FALSE);
				g_assert_false (ev_document_forms_form_field_button_get_state (forms, button));
				assert_forms_modified (documents[i], TRUE);
			}
		}

		for (i = 0; i < 2; i++) {
			ev_mapping_list_unref (lists[i]);
			if (ev_document_get_n_pages (documents[i]) > 1)
				g_assert_null (get_page_form_fields (documents[i], 1));
			g_object_unref (documents[i]);
		}
	}
}

/* Fields of test-more.pdf */
typedef enum {
	FIELD_COLOUR,
	FIELD_FRUITS,
	FIELD_COMMENT,
	FIELD_SECRET,
	FIELD_RESET
} MoreField;

static EvFormField *
find_field (EvMappingList *list,
	    MoreField      which)
{
	GList *l;

	for (l = ev_mapping_list_get_list (list); l != NULL; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;
		gboolean found;

		switch (which) {
		case FIELD_COLOUR:
			found = EV_IS_FORM_FIELD_CHOICE (field) && EV_FORM_FIELD_CHOICE (field)->is_editable;
			break;
		case FIELD_FRUITS:
			found = EV_IS_FORM_FIELD_CHOICE (field) && EV_FORM_FIELD_CHOICE (field)->multi_select;
			break;
		case FIELD_COMMENT:
			found = EV_IS_FORM_FIELD_TEXT (field) && EV_FORM_FIELD_TEXT (field)->max_len == 40;
			break;
		case FIELD_SECRET:
			found = EV_IS_FORM_FIELD_TEXT (field) && EV_FORM_FIELD_TEXT (field)->is_password;
			break;
		default:
			found = EV_IS_FORM_FIELD_BUTTON (field) && field->activation_link != NULL;
			break;
		}
		if (found)
			return field;
	}
	g_assert_not_reached ();
}

/* What EvView does, on a document in process and in the sandbox */
static void
change_forms (EvDocument  *document,
	      const gchar *saved)
{
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList *list = get_page_form_fields (document, 0);
	EvMappingList *again;
	EvFormField *field;
	EvLink *link;
	gchar *text;

	g_assert_cmpuint (ev_mapping_list_length (list), ==, 6);
	assert_forms_modified (document, FALSE);

	ev_document_forms_form_field_text_set_text (forms, find_field (list, FIELD_COMMENT), "Changed");
	assert_forms_modified (document, TRUE);
	text = ev_document_forms_form_field_text_get_text (forms, find_field (list, FIELD_COMMENT));
	g_assert_cmpstr (text, ==, "Changed");
	g_free (text);
	ev_document_forms_form_field_text_set_text (forms, find_field (list, FIELD_SECRET), "Password");

	ev_document_forms_form_field_choice_set_text (forms, find_field (list, FIELD_COLOUR), "Purple");
	text = ev_document_forms_form_field_choice_get_text (forms, find_field (list, FIELD_COLOUR));
	g_assert_cmpstr (text, ==, "Purple");
	g_free (text);

	/* What the document selected */
	field = find_field (list, FIELD_FRUITS);
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, field, 0));
	g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, field, 1));
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, field, 2));
	ev_document_forms_form_field_choice_unselect_all (forms, field);
	g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, field, 0));
	ev_document_forms_form_field_choice_toggle_item (forms, field, 1);
	ev_document_forms_form_field_choice_select_item (forms, field, 2);
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, field, 2));

	/* Fields fetched again are the same fields */
	again = get_page_form_fields (document, 0);
	text = ev_document_forms_form_field_text_get_text (forms, find_field (again, FIELD_COMMENT));
	g_assert_cmpstr (text, ==, "Changed");
	g_free (text);
	ev_mapping_list_unref (again);

	/* The reset button resets the comment */
	link = find_field (list, FIELD_RESET)->activation_link;
	g_assert_nonnull (link);
	ev_document_forms_reset_form (forms, ev_link_get_action (link));
	text = ev_document_forms_form_field_text_get_text (forms, find_field (list, FIELD_COMMENT));
	g_assert_cmpstr (text, !=, "Changed");
	g_free (text);

	save_document (document, saved);
	assert_forms_modified (document, FALSE);
	ev_mapping_list_unref (list);
}

static void
test_form_changes (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	EvDocument *documents[2];
	EvMappingList *lists[2];
	gchar *paths[2];
	gchar *saved[2];
	guint i;

	if (!require_method (method) || !require_backend ("test-more.pdf"))
		return;

	for (i = 0; i < 2; i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *uri = NULL;
		EvDocument *document;
		gint fd;

		paths[i] = copy_to_temp ("test-more.pdf");
		fd = g_file_open_tmp ("ev-sandbox-saved-XXXXXX.pdf", &saved[i], &error);
		g_assert_no_error (error);
		close (fd);

		uri = g_filename_to_uri (paths[i], NULL, NULL);
		if (i == 0)
			document = ev_document_factory_get_document (uri, &error);
		else
			document = load_sandboxed_path (method, paths[i], &error);
		g_assert_no_error (error);

		change_forms (document, saved[i]);
		g_object_unref (document);
	}

	for (i = 0; i < 2; i++) {
		g_autofree gchar *uri = g_filename_to_uri (saved[i], NULL, NULL);
		g_autoptr(GError) error = NULL;

		documents[i] = ev_document_factory_get_document (uri, &error);
		g_assert_no_error (error);
		lists[i] = get_page_form_fields (documents[i], 0);
	}
	assert_form_fields_equal (documents, lists);

	for (i = 0; i < 2; i++) {
		ev_mapping_list_unref (lists[i]);
		g_object_unref (documents[i]);
		g_unlink (paths[i]);
		g_unlink (saved[i]);
		g_free (paths[i]);
		g_free (saved[i]);
	}
}

static EvFormField *
find_text_field (EvMappingList *list)
{
	guint i;

	for (i = 0; i < ev_mapping_list_length (list); i++) {
		if (EV_IS_FORM_FIELD_TEXT (nth_field (list, i)))
			return nth_field (list, i);
	}
	g_assert_not_reached ();
}

/* As test_annotation_long_contents() */
static void
test_form_long_text (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autofree gchar *long_text = g_strnfill (EV_SANDBOX_MAX_CONTENTS_LENGTH + 1, 'x');
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *text = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *list;
	EvDocument *document;

	if (!require_method (method) || !require_backend ("test-features.pdf"))
		return;

	path = copy_to_temp ("test-features.pdf");
	document = load_sandboxed_path (method, path, &error);
	g_assert_no_error (error);
	list = get_page_form_fields (document, 0);
	ev_document_forms_form_field_text_set_text (EV_DOCUMENT_FORMS (document),
						    find_text_field (list), long_text);
	ev_mapping_list_unref (list);
	list = get_page_form_fields (document, 0);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 1);
	ev_mapping_list_unref (list);
	assert_forms_modified (document, TRUE);
	save_document (document, path);
	g_object_unref (document);

	uri = g_filename_to_uri (path, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	list = get_page_form_fields (document, 0);
	text = ev_document_forms_form_field_text_get_text (EV_DOCUMENT_FORMS (document),
							   find_text_field (list));
	g_assert_true (g_str_equal (text, long_text));
	ev_mapping_list_unref (list);
	g_object_unref (document);
	g_unlink (path);
}

/* The changes made before the helper went are still unsaved, and those
 * made later are not lost without an error */
static void
test_form_changes_crash (gconstpointer data)
{
	EvSandboxMethod method = GPOINTER_TO_INT (data);
	g_autoptr(GError) error = NULL;
	EvDocumentForms *forms;
	EvMappingList *list;
	EvFormField *field;
	EvDocument *document;

	if (!require_method (method) || !require_backend ("test-more.pdf"))
		return;

	document = load_sandboxed_or_fail (method, "test-more.pdf");
	forms = EV_DOCUMENT_FORMS (document);
	list = get_page_form_fields (document, 0);
	field = find_field (list, FIELD_COMMENT);
	ev_document_forms_form_field_text_set_text (forms, field, "Changed");
	kill_helper (document);

	expect_refused ("The document helper stopped*");
	assert_forms_modified (document, TRUE);
	g_test_assert_expected_messages ();

	ev_document_forms_form_field_text_set_text (forms, field, "Lost");
	assert_forms_modified (document, TRUE);
	g_assert_false (ev_document_save (document, "file:///nonexistent-evince-test-dir/a.pdf",
					  &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_FAILED);

	ev_mapping_list_unref (list);
	g_object_unref (document);
}

static GVariant *
form_field_value_with_id (gint32       handle,
			  gint32       id,
			  guint32      kind,
			  gdouble      font_size,
			  guint32      text_type,
			  const gchar *text,
			  GVariant    *link)
{
	return g_variant_new ("((dddd)(iiubd@as@a" EV_SANDBOX_LINK_TYPE "ubbbbbi@asububbbb@as))",
			      1., 2., 30., 40., handle, id, kind, TRUE, font_size,
			      maybe_string ("Alt"),
			      _ev_sandbox_optional_new (EV_SANDBOX_LINK_TYPE, link),
			      text_type, TRUE, FALSE, TRUE, FALSE, TRUE, 5, maybe_string (text),
			      (guint32) EV_FORM_FIELD_BUTTON_CHECK, TRUE,
			      (guint32) EV_FORM_FIELD_CHOICE_LIST, TRUE, FALSE, TRUE, FALSE,
			      maybe_string ("Choice"));
}

static GVariant *
form_field_value (gint32       handle,
		  guint32      kind,
		  gdouble      font_size,
		  guint32      text_type,
		  const gchar *text,
		  GVariant    *link)
{
	return form_field_value_with_id (handle, 7, kind, font_size, text_type, text, link);
}

/* A field of form_field_value() with @child in place of its child @index */
static GVariant *
form_field_value_with_child (gsize     index,
			     GVariant *child)
{
	g_autoptr(GVariant) mapping = form_field_value (0, EV_SANDBOX_FORM_FIELD_TEXT, 10, 0, NULL, NULL);
	g_autoptr(GVariant) area = NULL;
	g_autoptr(GVariant) field = NULL;
	GVariant *children[23];
	GVariant *value;
	gsize j;

	g_variant_ref_sink (mapping);
	g_variant_get (mapping, "(@(dddd)@" EV_SANDBOX_FORM_FIELD_TYPE ")", &area, &field);
	for (j = 0; j < G_N_ELEMENTS (children); j++)
		children[j] = g_variant_get_child_value (field, j);
	g_variant_unref (children[index]);
	children[index] = g_variant_ref_sink (child);
	value = g_variant_new ("(@(dddd)@" EV_SANDBOX_FORM_FIELD_TYPE ")", area,
			       g_variant_new_tuple (children, G_N_ELEMENTS (children)));
	for (j = 0; j < G_N_ELEMENTS (children); j++)
		g_variant_unref (children[j]);

	return value;
}

static void
assert_form_field_refused (GVariant    *value,
			   const gchar *message)
{
	g_autoptr(EvPage) page = ev_page_new (0);
	g_autoptr(GVariant) list = g_variant_ref_sink (g_variant_new_array (NULL, &value, 1));
	g_autoptr(GError) error = NULL;

	g_assert_null (_ev_sandbox_form_fields_parse (list, page, 1, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_assert_nonnull (strstr (error->message, message));
}

/* Every kind of field goes through, and fields the viewer must not
 * take are refused */
static void
test_marshal_form_fields (void)
{
	g_autoptr(EvPage) page = ev_page_new (0);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *long_text = g_strnfill (EV_SANDBOX_MAX_CONTENTS_LENGTH + 1, 'x');
	g_autofree gchar *long_name = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
	EvSandboxLayerTable layers = { g_ptr_array_new_with_free_func (g_object_unref), 0, 0 };
	GList *reset_fields = g_list_prepend (NULL, g_strdup ("comment"));
	g_autoptr(EvLink) reset = link_new ("Reset", ev_link_action_new_reset_form (reset_fields, TRUE));
	g_autoptr(EvLink) bad_page = link_new (NULL, action_new_dest (ev_link_dest_new_page (5)));
	EvFormField *fields[4] = {
		ev_form_field_text_new (1, EV_FORM_FIELD_TEXT_MULTILINE),
		ev_form_field_button_new (2, EV_FORM_FIELD_BUTTON_RADIO),
		ev_form_field_choice_new (3, EV_FORM_FIELD_CHOICE_COMBO),
		ev_form_field_signature_new (4),
	};
	/* Of the document, and as sent */
	static const gint max_lens[][2] = {
		{ -3, 0 }, { 0, 0 }, { EV_SANDBOX_MAX_FIELD_LENGTH, EV_SANDBOX_MAX_FIELD_LENGTH },
		{ G_MAXINT, EV_SANDBOX_MAX_FIELD_LENGTH },
	};
	/* Not a constant: the flags are bit fields of gboolean */
	gboolean yes = TRUE;
	GVariantBuilder builder;
	EvMappingList *list;
	GVariant *value;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE));
	EV_FORM_FIELD_TEXT (fields[0])->text = g_strdup ("Text");
	EV_FORM_FIELD_TEXT (fields[0])->max_len = 40;
	EV_FORM_FIELD_TEXT (fields[0])->is_password = TRUE;
	EV_FORM_FIELD_TEXT (fields[0])->comb = yes;
	EV_FORM_FIELD_BUTTON (fields[1])->state = TRUE;
	EV_FORM_FIELD_CHOICE (fields[2])->is_editable = yes;
	EV_FORM_FIELD_CHOICE (fields[2])->commit_on_sel_change = yes;
	EV_FORM_FIELD_CHOICE (fields[2])->text = g_strdup ("Choice");
	fields[0]->font_size = 12;
	fields[1]->is_read_only = TRUE;
	fields[2]->activation_link = g_object_ref (reset);
	ev_form_field_set_alternate_name (fields[3], g_strdup ("Signature"));
	for (i = 0; i < G_N_ELEMENTS (fields); i++) {
		EvMapping mapping = { { i, i, i + 10, i + 10 }, fields[i] };

		g_variant_builder_add_value (&builder,
					     _ev_sandbox_form_field_mapping_serialize (&mapping, i * 2, &layers));
	}
	value = g_variant_ref_sink (g_variant_builder_end (&builder));
	list = _ev_sandbox_form_fields_parse (value, page, 1, FALSE, &error);
	g_assert_no_error (error);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, G_N_ELEMENTS (fields));
	for (i = 0; i < G_N_ELEMENTS (fields); i++) {
		EvMapping *mapping = ev_mapping_list_nth (list, i);
		EvFormField *field = mapping->data;

		g_assert_cmpfloat (mapping->area.x2, ==, i + 10);
		g_assert_true (G_OBJECT_TYPE (field) == G_OBJECT_TYPE (fields[i]));
		g_assert_cmpint (field->id, ==, fields[i]->id);
		g_assert_true (field->page == page);
		g_assert_cmpint (_ev_sandbox_form_field_get_handle (field), ==, i * 2);
		g_assert_cmpint (field->is_read_only, ==, fields[i]->is_read_only);
		g_assert_cmpfloat (field->font_size, ==, fields[i]->font_size);
		g_assert_cmpstr (ev_form_field_get_alternate_name (field), ==,
				 ev_form_field_get_alternate_name (fields[i]));
	}
	g_assert_cmpstr (EV_FORM_FIELD_TEXT (nth_field (list, 0))->text, ==, "Text");
	g_assert_cmpint (EV_FORM_FIELD_TEXT (nth_field (list, 0))->type, ==, EV_FORM_FIELD_TEXT_MULTILINE);
	g_assert_cmpint (EV_FORM_FIELD_TEXT (nth_field (list, 0))->max_len, ==, 40);
	g_assert_true (EV_FORM_FIELD_TEXT (nth_field (list, 0))->is_password);
	g_assert_true (EV_FORM_FIELD_TEXT (nth_field (list, 0))->comb);
	g_assert_false (EV_FORM_FIELD_TEXT (nth_field (list, 0))->do_scroll);
	g_assert_cmpint (EV_FORM_FIELD_BUTTON (nth_field (list, 1))->type, ==, EV_FORM_FIELD_BUTTON_RADIO);
	g_assert_true (EV_FORM_FIELD_BUTTON (nth_field (list, 1))->state);
	g_assert_true (EV_FORM_FIELD_CHOICE (nth_field (list, 2))->is_editable);
	g_assert_true (EV_FORM_FIELD_CHOICE (nth_field (list, 2))->commit_on_sel_change);
	g_assert_false (EV_FORM_FIELD_CHOICE (nth_field (list, 2))->multi_select);
	g_assert_cmpstr (EV_FORM_FIELD_CHOICE (nth_field (list, 2))->text, ==, "Choice");
	assert_reset_actions_equal (ev_link_get_action (nth_field (list, 2)->activation_link),
				    ev_link_get_action (reset));
	g_assert_null (nth_field (list, 0)->activation_link);
	ev_mapping_list_unref (list);
	g_variant_unref (value);

	/* A link that is not valid is left out, not the field */
	value = g_variant_ref_sink (form_field_value (0, EV_SANDBOX_FORM_FIELD_TEXT, 10, 0, "a",
						      _ev_sandbox_link_serialize (bad_page, &layers)));
	{
		g_autoptr(GVariant) array = g_variant_ref_sink (g_variant_new_array (NULL, &value, 1));

		list = _ev_sandbox_form_fields_parse (array, page, 1, FALSE, &error);
	}
	g_assert_no_error (error);
	g_assert_null (nth_field (list, 0)->activation_link);
	ev_mapping_list_unref (list);
	g_variant_unref (value);

	/* The maximum length is sent as GTK clamps it */
	for (i = 0; i < G_N_ELEMENTS (max_lens); i++) {
		EvMapping mapping = { { 0, 0, 10, 10 }, fields[0] };
		g_autoptr(GVariant) array = NULL;

		EV_FORM_FIELD_TEXT (fields[0])->max_len = max_lens[i][0];
		value = _ev_sandbox_form_field_mapping_serialize (&mapping, 0, &layers);
		array = g_variant_ref_sink (g_variant_new_array (NULL, &value, 1));
		list = _ev_sandbox_form_fields_parse (array, page, 1, FALSE, &error);
		g_assert_no_error (error);
		g_assert_cmpint (EV_FORM_FIELD_TEXT (nth_field (list, 0))->max_len, ==, max_lens[i][1]);
		ev_mapping_list_unref (list);
	}

	assert_form_field_refused (form_field_value (-1, EV_SANDBOX_FORM_FIELD_TEXT, 10, 0, NULL, NULL),
				   "form field");
	/* The constructors of fields refuse it */
	assert_form_field_refused (form_field_value_with_id (0, -1, EV_SANDBOX_FORM_FIELD_TEXT, 10, 0, NULL, NULL),
				   "form field");
	assert_form_field_refused (form_field_value (EV_SANDBOX_MAX_FORM_FIELDS, EV_SANDBOX_FORM_FIELD_TEXT,
						     10, 0, NULL, NULL),
				   "form field");
	assert_form_field_refused (form_field_value (0, EV_SANDBOX_FORM_FIELD_SIGNATURE + 1, 10, 0, NULL, NULL),
				   "form field");
	assert_form_field_refused (form_field_value (0, EV_SANDBOX_FORM_FIELD_TEXT, NAN, 0, NULL, NULL),
				   "form field");
	assert_form_field_refused (form_field_value (0, EV_SANDBOX_FORM_FIELD_TEXT, -1, 0, NULL, NULL),
				   "form field");
	assert_form_field_refused (form_field_value (0, EV_SANDBOX_FORM_FIELD_TEXT, 10,
						     EV_FORM_FIELD_TEXT_FILE_SELECT + 1, NULL, NULL),
				   "form field");
	assert_form_field_refused (form_field_value (0, EV_SANDBOX_FORM_FIELD_TEXT, 10, 0, long_text, NULL),
				   "string");
	assert_form_field_refused (form_field_value_with_child (5, maybe_string (long_name)), "string");
	assert_form_field_refused (form_field_value_with_child (13, g_variant_new_int32 (-1)), "form field");
	assert_form_field_refused (form_field_value_with_child (13, g_variant_new_int32 (EV_SANDBOX_MAX_FIELD_LENGTH + 1)),
				   "form field");

	/* Too many */
	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE));
	for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++)
		g_variant_builder_add_value (&builder,
					     form_field_value (i, EV_SANDBOX_FORM_FIELD_SIGNATURE, 10, 0, NULL, NULL));
	value = g_variant_ref_sink (g_variant_builder_end (&builder));
	g_assert_null (_ev_sandbox_form_fields_parse (value, page, 1, FALSE, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
	g_variant_unref (value);

	for (i = 0; i < G_N_ELEMENTS (fields); i++)
		g_object_unref (fields[i]);
	g_ptr_array_unref (layers.layers);
}

/* A helper that answers the methods of forms with data the viewer must
 * refuse */
static void
test_bad_forms (void)
{
	g_autofree gchar *uri = get_data_uri ("4-page.pdf");
	g_autoptr(GError) error = NULL;
	EvFormField *foreign = ev_form_field_text_new (1, EV_FORM_FIELD_TEXT_NORMAL);
	gchar *real = use_fake_helper ("bad-forms");
	EvDocumentForms *forms;
	EvMappingList *list;
	EvDocument *document;
	gchar *text;

	/* The over-long text takes longer than the short timeout under ASan */
	_ev_sandbox_document_set_timeouts (SHORT_TIMEOUT_MS, SHORT_TIMEOUT_MS, 0);

	document = _ev_sandbox_document_new (EV_SANDBOX_METHOD_NONE, EV_SANDBOX_FLAGS_NONE,
					     NULL, &error);
	g_assert_no_error (error);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT_FORMS (document));
	forms = EV_DOCUMENT_FORMS (document);

	expect_refused ("*Invalid form field*");
	g_assert_null (get_page_form_fields (document, 0));
	g_test_assert_expected_messages ();

	list = get_page_form_fields (document, 0);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	g_assert_true (EV_IS_FORM_FIELD_TEXT (nth_field (list, 0)));
	g_assert_true (EV_IS_FORM_FIELD_CHOICE (nth_field (list, 1)));

	/* Text that is too long */
	expect_refused ("*FormFieldTextGetText refused*");
	g_assert_null (ev_document_forms_form_field_text_get_text (forms, nth_field (list, 0)));
	g_test_assert_expected_messages ();

	expect_refused ("*number of items refused: -1");
	g_assert_cmpint (ev_document_forms_form_field_choice_get_n_items (forms, nth_field (list, 1)), ==, 0);
	g_test_assert_expected_messages ();

	/* An error */
	expect_refused ("*FormFieldChoiceGetItem failed*");
	g_assert_null (ev_document_forms_form_field_choice_get_item (forms, nth_field (list, 1), 0));
	g_test_assert_expected_messages ();

	/* The helper says whether the document is modified */
	ev_document_forms_form_field_text_set_text (forms, nth_field (list, 0), "Changed");
	g_assert_true (ev_document_get_modified (document));

	/* A field that is not from the helper */
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "Form field not from the document helper");
	ev_document_forms_form_field_text_set_text (forms, foreign, "Changed");
	g_test_assert_expected_messages ();
	g_test_expect_message ("EvinceDocument", G_LOG_LEVEL_WARNING,
			       "Form field not from the document helper");
	text = ev_document_forms_form_field_text_get_text (forms, foreign);
	g_test_assert_expected_messages ();
	g_assert_null (text);
	g_object_unref (foreign);

	ev_mapping_list_unref (list);
	g_object_unref (document);
	restore_helper (real);
}

static void
add_tests (const gchar    *prefix,
	   EvSandboxMethod method)
{
	static const struct {
		const gchar       *name;
		GTestDataFunc      func;
	} tests[] = {
		{ "load", test_load },
		{ "page-text", test_page_text },
		{ "page-labels", test_page_labels },
		{ "page-labels-unlabeled", test_page_labels_unlabeled },
		{ "password", test_password },
		{ "render", test_render },
		{ "backends", test_backends },
		{ "interfaces", test_interfaces },
		{ "export", test_export },
		{ "export-cancelled", test_export_cancelled },
		{ "export-xps", test_export_xps },
		{ "links", test_links },
		{ "backend-links", test_backend_links },
		{ "find", test_find },
		{ "text", test_text },
		{ "selection", test_selection },
		{ "backend-info", test_backend_info },
		{ "load-fd-writable", test_load_fd_writable },
		{ "save", test_save },
		{ "compressed", test_compressed },
		{ "missing-file", test_missing_file },
		{ "close-releases", test_close_releases },
		{ "invalid-document", test_invalid_document },
		{ "helper-crash", test_helper_crash },
		{ "no-cache", test_no_cache },
		{ "restrictions", test_restrictions },
		{ "path-without-launcher", test_path_without_launcher },
		{ "dvi-fonts", test_dvi_fonts },
		{ "dvi-missing-fonts", test_dvi_missing_fonts },
		{ "layer-links", test_layer_links },
		{ "layer-handles", test_layer_handles },
		{ "non-utf8-name", test_non_utf8_name },
		{ "locale", test_helper_locale },
		{ "locale-collate", test_helper_collate },
		{ "synctex", test_synctex },
		{ "synctex-not-in-viewer", test_synctex_not_in_viewer },
		{ "attachments", test_attachments },
		{ "images", test_images },
		{ "layers", test_layers },
		{ "fonts", test_fonts },
		{ "transitions", test_transitions },
		{ "document-dir-djvu", test_document_dir_djvu },
		{ "document-dir-dvi", test_document_dir_dvi },
		{ "document-dir-dvi-export", test_document_dir_dvi_export },
		{ "document-dir-home", test_document_dir_home },
		{ "document-dir-read-only", test_document_dir_read_only },
		{ "annotations", test_annotations },
		{ "annotation-changes", test_annotation_changes },
		{ "annotation-long-contents", test_annotation_long_contents },
		{ "annotations-reload", test_annotations_reload },
		{ "compressed-changes", test_compressed_changes },
		{ "forms", test_forms },
		{ "form-changes", test_form_changes },
		{ "form-long-text", test_form_long_text },
		{ "form-changes-crash", test_form_changes_crash },
		{ "annotations-unchanged-save", test_annotations_unchanged_save },
		{ "annotations-save-twice", test_annotations_save_twice },
		{ "annotation-add-attachment", test_annotation_add_attachment },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		g_autofree gchar *path = g_strdup_printf ("/sandbox/%s/%s", prefix, tests[i].name);

		g_test_add_data_func (path, GINT_TO_POINTER (method), tests[i].func);
	}
}

int
main (int argc, char *argv[])
{
	g_autofree gchar *warning = NULL;
	g_autofree gchar *policy = NULL;
	guint i;
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	/* The factory would load the references through the sandbox too.
	 * The subprocesses of the tests find the policy in EV_TEST_SANDBOX */
	policy = g_strdup (g_getenv (g_test_subprocess () ? "EV_TEST_SANDBOX" : "EV_SANDBOX"));
	g_unsetenv ("EV_SANDBOX");
	if (policy != NULL)
		g_setenv ("EV_TEST_SANDBOX", policy, TRUE);
	else
		g_unsetenv ("EV_TEST_SANDBOX");

	_ev_sandbox_parse_policy (policy, &sandbox_method, &warning);
	if (sandbox_method == EV_SANDBOX_METHOD_NONE)
		sandbox_method = _ev_sandbox_get_platform_method ();

	add_tests ("unsandboxed", EV_SANDBOX_METHOD_NONE);
	add_tests ("sandboxed", sandbox_method);
	g_test_add_func ("/sandbox/isolation/probe", test_isolation);
	g_test_add_func ("/sandbox/isolation/control", test_isolation_control);
	g_test_add_func ("/sandbox/landlock/unavailable", test_landlock_unavailable);
	g_test_add_func ("/sandbox/policy/parse", test_policy_parse);
	g_test_add_func ("/sandbox/policy/method-in-subprocess", test_policy_method_in_subprocess);
	g_test_add_func ("/sandbox/marshal/dest", test_marshal_dest);
	g_test_add_func ("/sandbox/marshal/links", test_marshal_links);
	g_test_add_func ("/sandbox/marshal/outline", test_marshal_outline);
	g_test_add_func ("/sandbox/marshal/text-attrs", test_marshal_text_attrs);
	g_test_add_func ("/sandbox/marshal/region", test_marshal_region);
	g_test_add_func ("/sandbox/marshal/synctex", test_marshal_synctex);
	g_test_add_func ("/sandbox/marshal/attachments", test_marshal_attachments);
	g_test_add_func ("/sandbox/marshal/images", test_marshal_images);
	g_test_add_func ("/sandbox/marshal/layers", test_marshal_layers);
	g_test_add_func ("/sandbox/marshal/fonts", test_marshal_fonts);
	g_test_add_func ("/sandbox/marshal/transition", test_marshal_transition);
	g_test_add_func ("/sandbox/marshal/annotations", test_marshal_annotations);
	g_test_add_func ("/sandbox/marshal/form-fields", test_marshal_form_fields);
	g_test_add_func ("/sandbox/helper/hung-handshake", test_hung_handshake);
	g_test_add_func ("/sandbox/helper/hung-load", test_hung_load);
	g_test_add_func ("/sandbox/helper/remote-errors", test_remote_errors);
	g_test_add_func ("/sandbox/helper/bad-replies", test_bad_replies);
	g_test_add_func ("/sandbox/helper/odd-replies", test_odd_replies);
	g_test_add_func ("/sandbox/helper/bad-attachments", test_bad_attachments);
	g_test_add_func ("/sandbox/helper/bad-images", test_bad_images);
	g_test_add_func ("/sandbox/helper/bad-layers", test_bad_layers);
	g_test_add_func ("/sandbox/helper/bad-fonts", test_bad_fonts);
	g_test_add_func ("/sandbox/helper/bad-transitions", test_bad_transitions);
	g_test_add_func ("/sandbox/helper/bad-annotations", test_bad_annotations);
	g_test_add_func ("/sandbox/helper/bad-forms", test_bad_forms);
	g_test_add_func ("/sandbox/helper/large-page", test_large_page);
	g_test_add_func ("/sandbox/helper/fd-offset", test_fd_offset);
	g_test_add_func ("/sandbox/helper/encrypted-no-backend", test_encrypted_no_backend);
	g_test_add_func ("/sandbox/helper/check", test_check);
	g_test_add_func ("/sandbox/helper/check-timeout", test_check_timeout);
	g_test_add_data_func ("/sandbox/helper/check-no-socket", "hang-handshake",
			      test_check_connection);
	g_test_add_data_func ("/sandbox/helper/check-no-fds", "no-fds",
			      test_check_connection);
	g_test_add_func ("/sandbox/helper/temp-dir", test_helper_temp_dir);
	g_test_add_func ("/sandbox/helper/stderr", test_helper_stderr);
	g_test_add_func ("/sandbox/document-dir/home-link", test_document_dir_home_link);
	for (i = 0; i < G_N_ELEMENTS (policy_values); i++) {
		g_autofree gchar *path = g_strdup_printf ("/sandbox/policy/select/%s",
							  policy_values[i].name);

		g_test_add_data_func (path, &policy_values[i], test_policy_select);
	}

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
