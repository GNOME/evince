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
 * A document helper that misbehaves, to test how the viewer copes.
 * The behaviour is chosen at build time (FAKE_HELPER_MODE), because the
 * viewer runs the helper with fixed arguments and a cleared environment:
 *
 *   FAKE_HANG_HANDSHAKE  never answers the D-Bus handshake
 *   FAKE_HANG_LOAD       completes the handshake, never answers Load()
 *   FAKE_BAD_ERRORS      answers Load() with errors the viewer must not
 *                        take as they come
 *   FAKE_FAIL_CHECK      fails the availability check (--check)
 *   FAKE_HANG_CHECK      never finishes the availability check
 *   FAKE_BAD_REPLIES     loads any document as a 2-page PDF of 100x100
 *                        points, then answers every method with data
 *                        that the viewer must refuse; rendering page 1
 *                        never answers
 *   FAKE_ODD_REPLIES     loads any document as a 1-page PDF of 10x1000
 *                        points, without document info, then answers
 *                        with replies that would crash the viewer if
 *                        taken as they come
 *   FAKE_LARGE_PAGE      loads any document as a 1-page PDF of 40000x50000
 *                        points
 *   FAKE_NO_BACKEND      answers Load() with an encrypted document error
 *                        and GetBackend() with a failure
 *   FAKE_BAD_ATTACHMENTS loads any document as a 1-page PDF with
 *                        attachments, then answers each GetAttachments()
 *                        with another reply that the viewer must refuse,
 *                        and finally with a valid one
 *   FAKE_BAD_IMAGES      loads any document as a 1-page PDF with images,
 *                        then answers each GetImageMapping() and
 *                        GetImage() with another reply that the viewer
 *                        must refuse, and finally with valid ones
 *   FAKE_BAD_LAYERS      loads any document as a 1-page PDF with layers,
 *                        then answers each GetLayers() with another
 *                        tree that the viewer must refuse, and finally
 *                        with a valid one; its links have layers that
 *                        the viewer must refuse, but one
 *   FAKE_BAD_FONTS       loads any document as a 1-page PDF with fonts,
 *                        then answers each GetFonts() and
 *                        GetFontsSummary() with another reply that the
 *                        viewer must refuse, and finally with valid ones
 *   FAKE_BAD_TRANSITIONS loads any document as a 7-page PDF with page
 *                        transitions, and answers GetPageTransition()
 *                        with another reply for each page, most of
 *                        which the viewer must refuse
 *   FAKE_SEEK_DOCUMENT   as FAKE_LARGE_PAGE, after moving the offset of
 *                        the document's descriptor to its end
 *   FAKE_BAD_ANNOTATIONS loads any document as a 1-page PDF with
 *                        annotations, then answers each GetAnnotations()
 *                        with another reply that the viewer must refuse,
 *                        and finally with a valid one; the replies to the
 *                        other methods of annotations, and the first to
 *                        Save(), must be refused too
 *   FAKE_BAD_FORMS       loads any document as a 1-page PDF with forms,
 *                        whose first GetFormFields() reply, and some
 *                        replies to the methods of fields, the viewer
 *                        must refuse
 */

#include "config.h"

#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <gio/gunixfdlist.h>

#include <gio/gio.h>

#include <evince-document.h>

#include "ev-sandbox.h"
#include "ev-sandbox-protocol.h"

#define FAKE_HANG_HANDSHAKE 1
#define FAKE_HANG_LOAD      2
#define FAKE_BAD_ERRORS     3
#define FAKE_FAIL_CHECK     4
#define FAKE_BAD_REPLIES    5
#define FAKE_ODD_REPLIES    6
#define FAKE_HANG_CHECK     7
#define FAKE_LARGE_PAGE     8
#define FAKE_NO_BACKEND     9
#define FAKE_BAD_ATTACHMENTS 10
#define FAKE_BAD_IMAGES     11
#define FAKE_BAD_LAYERS     12
#define FAKE_BAD_FONTS      13
#define FAKE_BAD_TRANSITIONS 14
#define FAKE_SEEK_DOCUMENT  15
#define FAKE_NO_FDS         16
#define FAKE_BAD_ANNOTATIONS 17
#define FAKE_BAD_FORMS       18

#if FAKE_HELPER_MODE == FAKE_BAD_ERRORS
static guint n_calls;
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_REPLIES || FAKE_HELPER_MODE == FAKE_ODD_REPLIES
/* A sealed surface, larger than the viewer asked for */
static void
return_large_surface (GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 1000, 1000);
	gint width, height, stride, fd;

	fd = _ev_sandbox_memfd_from_surface (surface, &width, &height, &stride, NULL);
	cairo_surface_destroy (surface);
	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(hiii)", 0, width,
										height, stride),
								 fd_list);
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_REPLIES || FAKE_HELPER_MODE == FAKE_BAD_LAYERS
/* A link of @type whose action toggles @n_layers layers of @handle */
static GVariant *
layers_link (EvLinkActionType type,
	     gint32           handle,
	     guint            n_layers)
{
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_LAYER_TYPE));
	for (i = 0; i < n_layers; i++)
		g_variant_builder_add (&builder, EV_SANDBOX_LINK_LAYER_TYPE, handle, FALSE, 0);

	return g_variant_new_parsed ("(@as [], [(%u, @a" EV_SANDBOX_LINK_DEST_TYPE " [], "
				     "@as [], @as [], @as [], @as [], @as [], false, "
				     "@a" EV_SANDBOX_LINK_LAYER_TYPE " [], "
				     "@a" EV_SANDBOX_LINK_LAYER_TYPE " [], %@a"
				     EV_SANDBOX_LINK_LAYER_TYPE ")])",
				     (guint32) type, g_variant_builder_end (&builder));
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_REPLIES
static GVariant *
bad_document_info (void)
{
	static const gchar *capabilities[] = {
		"EvDocumentSecurity", "EvDocumentText", "EvDocumentText.get_text",
		"EvDocumentText.get_text_mapping", "EvDocumentText.get_text_layout",
		"EvDocumentText.get_text_attrs", "EvDocumentLinks", "EvDocumentFind",
		"EvDocumentFind.find_text_with_options", "EvDocumentFind.find_text_extended",
		"EvSelection", "EvSelection.render_selection", "EvSelection.get_selection_region",
		"EvFileExporter",
		NULL
	};
	GVariantBuilder builder;

	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&builder, "{sv}", "n-pages", g_variant_new_int32 (2));
	g_variant_builder_add (&builder, "{sv}", "page-sizes",
			       g_variant_new_parsed ("[(100.0, 100.0), (100.0, 100.0)]"));
	g_variant_builder_add (&builder, "{sv}", "backend", g_variant_new_string ("PdfDocument"));
	g_variant_builder_add (&builder, "{sv}", "module", g_variant_new_string ("pdfdocument"));
	g_variant_builder_add (&builder, "{sv}", "capabilities",
			       g_variant_new_strv (capabilities, -1));
	g_variant_builder_add (&builder, "{sv}", "has-links", g_variant_new_boolean (TRUE));
	g_variant_builder_add (&builder, "{sv}", "has-synctex", g_variant_new_boolean (TRUE));
	/* Unknown options, dates that do not parse, out of range enums */
	g_variant_builder_add (&builder, "{sv}", "find-options", g_variant_new_uint32 (0xff));
	g_variant_builder_add (&builder, "{sv}", "export-capabilities",
			       g_variant_new_uint32 (G_MAXUINT32));
	g_variant_builder_add (&builder, "{sv}", "info",
			       g_variant_new_parsed ("{'fields-mask': <uint32 0xffffffff>, "
						     "'title': <'Fake'>, 'author': <42>, "
						     "'created': <'yesterday'>, "
						     "'layout': <uint32 99>, 'permissions': <uint32 0x100>}"));

	return g_variant_builder_end (&builder);
}

/* A memfd that the helper can still change: the viewer must refuse it */
static void
return_unsealed_surface (GDBusMethodInvocation *invocation,
			 gint                   width,
			 gint                   height)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	gint stride = cairo_format_stride_for_width (CAIRO_FORMAT_ARGB32, width);
	gint fd = memfd_create ("fake", MFD_CLOEXEC | MFD_ALLOW_SEALING);

	g_assert_cmpint (ftruncate (fd, (off_t) stride * height), ==, 0);
	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(hiii)", 0, width,
										height, stride),
								 fd_list);
}

static guint n_text_calls;
static guint n_layout_calls;
static guint n_exports;

/* What the viewer must not copy, a different one each time, and then a
 * valid file that takes longer than the timeout of a render */
static void
return_export (GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	gint fd;

	switch (n_exports++) {
	case 0:
		fd = open ("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		break;
	case 1:
		fd = memfd_create ("fake", MFD_CLOEXEC);
		break;
	case 2:
		/* Sparse */
		fd = memfd_create ("fake", MFD_CLOEXEC);
		g_assert_cmpint (ftruncate (fd, EV_SANDBOX_MAX_EXPORT_SIZE + 1), ==, 0);
		break;
	case 4:
		g_usleep (G_USEC_PER_SEC);
		fd = memfd_create ("fake", MFD_CLOEXEC);
		g_assert_cmpint (write (fd, "%PDF", 4), ==, 4);
		break;
	default:
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(h)", 5));
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(h)", 0),
								 fd_list);
}

static void
bad_reply (const gchar           *method_name,
	   GVariant              *parameters,
	   GDBusMethodInvocation *invocation)
{
	gint32 page = -1;

	if (g_variant_n_children (parameters) > 0 &&
	    g_variant_is_of_type (g_variant_get_child_value (parameters, 0), G_VARIANT_TYPE_INT32))
		g_variant_get_child (parameters, 0, "i", &page);

	if (g_str_equal (method_name, "Load")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(@a{sv})", bad_document_info ()));
	} else if (g_str_equal (method_name, "GetPageText")) {
		/* The text of page 1 changes after the first call */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(s)", page == 1 && n_text_calls++ > 0 ?
								      "abcdef" : "abc"));
	} else if (g_str_equal (method_name, "GetTextLayout")) {
		/* For three characters, in each call for page 0: four
		 * rectangles, none, and two; for page 1, four with a failure */
		static const gint n_rectangles[] = { 4, 0, 2 };
		static const gdouble rectangles[] = {
			0, 0, 1, 1,  1, 0, 2, 1,  2, 0, 3, 1,  3, 0, 4, 1
		};
		gint n = page == 0 ? n_rectangles[n_layout_calls++ % G_N_ELEMENTS (n_rectangles)] : 4;

		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(b@ad)", page == 0,
								      g_variant_new_fixed_array (G_VARIANT_TYPE_DOUBLE,
												 rectangles, 4 * n,
												 sizeof (gdouble))));
	} else if (g_str_equal (method_name, "GetTextMapping")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([[(0, 0, -5, 10)]],)"));
	} else if (g_str_equal (method_name, "GetTextAttrs")) {
		/* Backwards; past the end of the text */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed (page == 0 ?
									     "([[(uint32 5, uint32 1, 'size', <1000>)]],)" :
									     "([[(uint32 0, uint32 4, 'size', <1000>)]],)"));
	} else if (g_str_equal (method_name, "GetLinksModel")) {
		/* The first item is not at depth 0 */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([[(uint32 1, ['A'], false, "
									     "@a" EV_SANDBOX_LINK_TYPE " [], -2)]],)"));
	} else if (g_str_equal (method_name, "GetLinks")) {
		/* A NaN area, and layers in a document without layers: the
		 * links are left out */
		g_autoptr(EvLinkDest) dest = ev_link_dest_new_page (0);
		g_autoptr(EvLinkAction) action = ev_link_action_new_dest (dest);
		g_autoptr(EvLink) link = ev_link_new ("x", action);
		GVariantBuilder builder;

		g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_MAPPING_TYPE));
		g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", NAN, 0.0, 1.0, 1.0,
				       _ev_sandbox_link_serialize (link, NULL));
		g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")", 0.0, 0.0, 1.0, 1.0,
				       layers_link (EV_LINK_ACTION_TYPE_LAYERS_STATE, 0, 1));
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a" EV_SANDBOX_LINK_MAPPING_TYPE ")",
										  &builder));
	} else if (g_str_equal (method_name, "FindLinkPage")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(i)", 99));
	} else if (g_str_equal (method_name, "FindLinkDest")) {
		g_autoptr(EvLinkDest) dest = ev_link_dest_new_page (0);
		GVariant *two[2];

		two[0] = _ev_sandbox_link_dest_serialize (dest);
		two[1] = _ev_sandbox_link_dest_serialize (dest);
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(@a" EV_SANDBOX_LINK_DEST_TYPE ")",
								      g_variant_new_array (NULL, two, 2)));
	} else if (g_str_equal (method_name, "FindText")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([((nan, 0.0, 1.0, 1.0), false, false)],)"));
	} else if (g_str_equal (method_name, "SynctexBackwardSearch")) {
		/* A negative line */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([(b'a.tex', -5, -1)],)"));
	} else if (g_str_equal (method_name, "SynctexForwardSearch")) {
		/* A page past the end */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([(99, (0.0, 0.0, 1.0, 1.0))],)"));
	} else if (g_str_equal (method_name, "ExportEnd")) {
		return_export (invocation);
	} else if (g_str_has_prefix (method_name, "Export")) {
		g_dbus_method_invocation_return_value (invocation, NULL);
	} else if (g_str_equal (method_name, "RenderSelection")) {
		return_unsealed_surface (invocation, 100, 100);
	} else if (g_str_equal (method_name, "RenderPage") && page == 0) {
		return_large_surface (invocation);
	} else {
		/* RenderPage of page 1: never answered */
		g_object_ref (invocation);
	}
}
#endif

#if FAKE_HELPER_MODE == FAKE_ODD_REPLIES
static GVariant *
odd_document_info (void)
{
	static const gchar *capabilities[] = {
		"EvDocumentText", "EvDocumentText.get_text", "EvDocumentText.get_text_layout",
		"EvDocumentFind", "EvDocumentFind.find_text_extended",
		"EvSelection", "EvSelection.render_selection", "EvSelection.get_selection_region",
		NULL
	};
	g_autofree gchar *label = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
	const gchar *labels[] = { label, NULL };
	GVariantBuilder builder;

	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&builder, "{sv}", "n-pages", g_variant_new_int32 (1));
	g_variant_builder_add (&builder, "{sv}", "page-sizes",
			       g_variant_new_parsed ("[(10.0, 1000.0)]"));
	g_variant_builder_add (&builder, "{sv}", "page-labels", g_variant_new_strv (labels, -1));
	g_variant_builder_add (&builder, "{sv}", "backend", g_variant_new_string ("PdfDocument"));
	g_variant_builder_add (&builder, "{sv}", "module", g_variant_new_string ("pdfdocument"));
	g_variant_builder_add (&builder, "{sv}", "capabilities",
			       g_variant_new_strv (capabilities, -1));

	return g_variant_builder_end (&builder);
}

static void
odd_reply (const gchar           *method_name,
	   GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(@a{sv})", odd_document_info ()));
	} else if (g_str_equal (method_name, "GetPageText")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(s)", ""));
	} else if (g_str_equal (method_name, "GetTextLayout")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new_parsed ("(true, @ad [])"));
	} else if (g_str_equal (method_name, "FindText")) {
		/* The first half of a match that spans two lines */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([((0.0, 0.0, 1.0, 1.0), true, false)],)"));
	} else if (g_str_equal (method_name, "GetSelectionRegion")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([[(-2147483648, 0, 1, 1)]],)"));
	} else if (g_str_equal (method_name, "RenderPage")) {
		/* As wide as the page is tall */
		return_large_surface (invocation);
	} else {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
	}
}
#endif

#if FAKE_HELPER_MODE == FAKE_LARGE_PAGE || FAKE_HELPER_MODE == FAKE_SEEK_DOCUMENT
#define LARGE_PAGE_WIDTH  40000.0
#define LARGE_PAGE_HEIGHT 50000.0

static void
large_page_reply (const gchar           *method_name,
		  GVariant              *parameters,
		  GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load")) {
		g_autoptr(GVariant) options = g_variant_get_child_value (parameters, 3);
		guint32 flags = 0;
		GVariantBuilder builder;

		g_variant_lookup (options, "flags", "u", &flags);

		g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
		g_variant_builder_add (&builder, "{sv}", "n-pages", g_variant_new_int32 (1));
		if (!(flags & EV_DOCUMENT_LOAD_FLAG_NO_CACHE)) {
			g_variant_builder_add (&builder, "{sv}", "page-sizes",
					       g_variant_new_parsed ("[(40000.0, 50000.0)]"));
			g_variant_builder_add (&builder, "{sv}", "page-labels",
					       g_variant_new_parsed ("['1']"));
		}
		g_variant_builder_add (&builder, "{sv}", "backend", g_variant_new_string ("PdfDocument"));
		g_variant_builder_add (&builder, "{sv}", "module", g_variant_new_string ("pdfdocument"));
		g_variant_builder_add (&builder, "{sv}", "capabilities",
				       g_variant_new_strv (NULL, 0));
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(@a{sv})",
								      g_variant_builder_end (&builder)));
	} else if (g_str_equal (method_name, "GetPageInfo")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(dds)", LARGE_PAGE_WIDTH,
								      LARGE_PAGE_HEIGHT, "1"));
	} else {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
	}
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_ATTACHMENTS
static guint n_attachment_calls;

static void
add_attachment (GVariantBuilder *builder,
		const gchar     *name,
		guint64          size)
{
	g_variant_builder_add (builder, "(s@as@as@ast)", name,
			       g_variant_new_strv (NULL, 0), g_variant_new_strv (NULL, 0),
			       g_variant_new_strv (NULL, 0), size);
}

/* Replies "(a(sasasast)h)" with @data in a memfd, sealed if @sealed */
static void
return_attachments (GDBusMethodInvocation *invocation,
		    GVariantBuilder       *builder,
		    const gchar           *data,
		    gboolean               sealed)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	gint fd = _ev_sandbox_memfd_new ("fake", NULL);

	g_assert_true (_ev_sandbox_memfd_write (fd, data, strlen (data), NULL));
	if (sealed)
		g_assert_true (_ev_sandbox_memfd_seal (fd, NULL));
	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(a(sasasast)h)", builder, 0),
								 fd_list);
}

static void
bad_attachments_reply (const gchar           *method_name,
		       GDBusMethodInvocation *invocation)
{
	g_autofree gchar *long_name = NULL;
	GVariantBuilder builder;
	guint i;

	if (g_str_equal (method_name, "Load")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <1>, "
									     "'page-sizes': <[(100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentAttachments']>, "
									     "'has-attachments': <true>},)"));
		return;
	}

	if (!g_str_equal (method_name, "GetAttachments")) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
		return;
	}

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a(sasasast)"));
	switch (n_attachment_calls++) {
	case 0:
		for (i = 0; i <= EV_SANDBOX_MAX_ATTACHMENTS; i++)
			add_attachment (&builder, "a", 0);
		return_attachments (invocation, &builder, "", TRUE);
		break;
	case 1:
		add_attachment (&builder, "a", EV_SANDBOX_MAX_ATTACHMENTS_SIZE + 1);
		return_attachments (invocation, &builder, "", TRUE);
		break;
	case 2:
		/* Each within the limit, not together; would overflow */
		add_attachment (&builder, "a", EV_SANDBOX_MAX_ATTACHMENTS_SIZE);
		add_attachment (&builder, "b", G_MAXUINT64);
		return_attachments (invocation, &builder, "", TRUE);
		break;
	case 3:
		add_attachment (&builder, "a", 10);
		return_attachments (invocation, &builder, "12345", TRUE);
		break;
	case 4:
		add_attachment (&builder, "a", 5);
		return_attachments (invocation, &builder, "1234567890", TRUE);
		break;
	case 5:
		add_attachment (&builder, "a", 5);
		return_attachments (invocation, &builder, "12345", FALSE);
		break;
	case 6:
		long_name = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
		add_attachment (&builder, long_name, 0);
		return_attachments (invocation, &builder, "", TRUE);
		break;
	case 7:
		g_variant_builder_add_parsed (&builder, "('a', ['1', '2'], @as [], @as [], uint64 0)");
		return_attachments (invocation, &builder, "", TRUE);
		break;
	case 8:
		/* No memfd */
		add_attachment (&builder, "a", 0);
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(a(sasasast)h)", &builder, 0));
		break;
	default:
		/* Accepted, with dates that do not parse left out */
		add_attachment (&builder, "x", 1);
		g_variant_builder_add_parsed (&builder, "('dir', ['d'], ['yesterday'], "
					      "['2026-01-02T03:04:05+01:00'], uint64 2)");
		return_attachments (invocation, &builder, "abc", TRUE);
		break;
	}
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_IMAGES
static guint n_mapping_calls;
static guint n_image_calls;

/* Replies "(hbiii)" with @size bytes of @data in a memfd, sealed if
 * @sealed */
static void
return_image (GDBusMethodInvocation *invocation,
	      gboolean               has_alpha,
	      gint                   width,
	      gint                   height,
	      gint                   rowstride,
	      const gchar           *data,
	      gsize                  size,
	      gboolean               sealed)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	gint fd = _ev_sandbox_memfd_new ("fake", NULL);

	g_assert_true (_ev_sandbox_memfd_write (fd, data, size, NULL));
	if (sealed)
		g_assert_true (_ev_sandbox_memfd_seal (fd, NULL));
	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(hbiii)", 0, has_alpha,
										width, height, rowstride),
								 fd_list);
}

static void
bad_image_mapping_reply (GDBusMethodInvocation *invocation)
{
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a(i(dddd))"));
	if (n_mapping_calls++ == 0) {
		for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++)
			g_variant_builder_add (&builder, "(i(dddd))", i, 0.0, 0.0, 1.0, 1.0);
	} else {
		/* Only the last one is kept */
		g_variant_builder_add (&builder, "(i(dddd))", 0, NAN, 0.0, 1.0, 1.0);
		g_variant_builder_add (&builder, "(i(dddd))", 1, 0.0, INFINITY, 1.0, 1.0);
		g_variant_builder_add (&builder, "(i(dddd))", 2, 0.0, 0.0,
				       EV_SANDBOX_MAX_COORDINATE * 2, 1.0);
		g_variant_builder_add (&builder, "(i(dddd))", -7, 1.0, 2.0, 3.0, 4.0);
	}
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a(i(dddd)))", &builder));
}

static void
bad_image_reply (GDBusMethodInvocation *invocation)
{
	/* A 3x2 RGB image: rows of 12 bytes, the last one of 9 */
	static const gchar rgb[] = "abcdefghi...jklmnopqr";
	static const gchar rgba[] = "1234";

	switch (n_image_calls++) {
	case 0:
		return_image (invocation, FALSE, 0, 2, 0, rgb, 21, TRUE);
		break;
	case 1:
		return_image (invocation, FALSE, 3, -2, 12, rgb, 21, TRUE);
		break;
	case 2:
		return_image (invocation, FALSE, EV_SANDBOX_MAX_SURFACE_SIZE + 1, 1,
			      gdk_pixbuf_calculate_rowstride (GDK_COLORSPACE_RGB, FALSE, 8,
							      EV_SANDBOX_MAX_SURFACE_SIZE + 1, 1),
			      rgb, 21, TRUE);
		break;
	case 3:
		/* Within the side limits, too large together */
		return_image (invocation, TRUE, EV_SANDBOX_MAX_SURFACE_SIZE, EV_SANDBOX_MAX_SURFACE_SIZE,
			      EV_SANDBOX_MAX_SURFACE_SIZE * 4, rgb, 21, TRUE);
		break;
	case 4:
		return_image (invocation, FALSE, 3, 2, 9, rgb, 18, TRUE);
		break;
	case 5:
		return_image (invocation, FALSE, 3, 2, 12, rgb, 20, TRUE);
		break;
	case 6:
		return_image (invocation, FALSE, 3, 2, 12, rgb, 22, TRUE);
		break;
	case 7:
		return_image (invocation, FALSE, 3, 2, 12, rgb, 21, FALSE);
		break;
	case 8:
		/* No memfd */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(hbiii)", 0, FALSE, 3, 2, 12));
		break;
	case 9:
		return_image (invocation, FALSE, 3, 2, 12, rgb, 21, TRUE);
		break;
	default:
		return_image (invocation, TRUE, 1, 1, 4, rgba, 4, TRUE);
		break;
	}
}

static void
bad_images_reply (const gchar           *method_name,
		  GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load"))
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <1>, "
									     "'page-sizes': <[(100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentImages']>},)"));
	else if (g_str_equal (method_name, "GetImageMapping"))
		bad_image_mapping_reply (invocation);
	else if (g_str_equal (method_name, "GetImage"))
		bad_image_reply (invocation);
	else
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_LAYERS
static guint n_layers_calls;
/* Of handles 3 (in the tree) and 7 (in a link) */
static gboolean layer_visible[8];

static void
bad_layers_tree_reply (GDBusMethodInvocation *invocation)
{
	g_autofree gchar *long_title = NULL;
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LAYER_ITEM_TYPE));
	switch (n_layers_calls++) {
	case 0:
		for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++)
			g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
					       0, "many", -1, FALSE, 0);
		break;
	case 1:
		for (i = 0; i <= EV_SANDBOX_MAX_OUTLINE_DEPTH + 1; i++)
			g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
					       i, "deep", -1, FALSE, 0);
		break;
	case 2:
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       1, "first", -1, FALSE, 0);
		break;
	case 3:
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       0, "a", -1, FALSE, 0);
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       2, "b", -1, FALSE, 0);
		break;
	case 4:
		long_title = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'a');
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       0, long_title, 3, FALSE, 0);
		break;
	case 5:
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       0, "a", -2, FALSE, 0);
		break;
	case 6:
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       0, "a", EV_SANDBOX_MAX_LAYERS, FALSE, 0);
		break;
	default:
		g_variant_builder_add (&builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       0, "Fake", 3, TRUE, 1);
		break;
	}
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(@aa" EV_SANDBOX_LAYER_ITEM_TYPE ")",
							      _ev_sandbox_optional_new ("a" EV_SANDBOX_LAYER_ITEM_TYPE,
											g_variant_builder_end (&builder))));
}

static void
bad_layer_links_reply (GDBusMethodInvocation *invocation)
{
	GVariant *links[] = {
		layers_link (EV_LINK_ACTION_TYPE_LAYERS_STATE, -1, 1),
		layers_link (EV_LINK_ACTION_TYPE_LAYERS_STATE, EV_SANDBOX_MAX_LAYERS, 1),
		layers_link (EV_LINK_ACTION_TYPE_LAYERS_STATE, 7, EV_SANDBOX_MAX_LIST_LENGTH + 1),
		layers_link (EV_LINK_ACTION_TYPE_NAMED, 7, 1),
		/* Kept */
		layers_link (EV_LINK_ACTION_TYPE_LAYERS_STATE, 7, 1),
	};
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_MAPPING_TYPE));
	for (i = 0; i < G_N_ELEMENTS (links); i++)
		g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")",
				       0.0, 0.0, 1.0, 1.0, links[i]);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(a" EV_SANDBOX_LINK_MAPPING_TYPE ")", &builder));
}

static void
bad_layers_reply (const gchar           *method_name,
		  GVariant              *parameters,
		  GDBusMethodInvocation *invocation)
{
	gint32 handle;

	if (g_str_equal (method_name, "Load")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <1>, "
									     "'page-sizes': <[(100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentLinks', "
									     "'EvDocumentLayers']>, "
									     "'has-layers': <true>},)"));
	} else if (g_str_equal (method_name, "GetLayers")) {
		bad_layers_tree_reply (invocation);
	} else if (g_str_equal (method_name, "GetLinks")) {
		bad_layer_links_reply (invocation);
	} else if (g_str_equal (method_name, "ShowLayer") || g_str_equal (method_name, "HideLayer") ||
		   g_str_equal (method_name, "IsLayerVisible")) {
		/* As the helper, refuses the handles it did not send */
		g_variant_get (parameters, "(i)", &handle);
		if (handle != 3 && handle != 7) {
			g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Invalid layer %d", handle);
		} else if (g_str_equal (method_name, "IsLayerVisible")) {
			g_dbus_method_invocation_return_value (invocation,
							       g_variant_new ("(b)", layer_visible[handle]));
		} else {
			layer_visible[handle] = g_str_equal (method_name, "ShowLayer");
			g_dbus_method_invocation_return_value (invocation, NULL);
		}
	} else {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
	}
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_FONTS
static guint n_fonts_calls;
static guint n_summary_calls;

static void
bad_fonts_list_reply (GDBusMethodInvocation *invocation)
{
	g_autofree gchar *long_string = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
	GVariantBuilder builder;
	GVariant *fonts;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FONT_TYPE));
	if (n_fonts_calls++ == 0) {
		for (i = 0; i <= EV_SANDBOX_MAX_LIST_LENGTH; i++)
			g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "Font", "Details");
	} else {
		/* Only the last one is kept, as text and bold */
		g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, long_string, "Details");
		g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "Font", long_string);
		g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, "<i>Font</i>",
				       "<b>Sub</b> <span size='99999'>big</span>");
	}
	fonts = g_variant_builder_end (&builder);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(@aa" EV_SANDBOX_FONT_TYPE ")",
							      g_variant_new_array (NULL, &fonts, 1)));
}

static void
bad_fonts_summary_reply (GDBusMethodInvocation *invocation)
{
	g_autofree gchar *long_string = NULL;
	g_autofree gchar *summary = NULL;
	guint n = n_summary_calls++;

	switch (n) {
	case 0:
		long_string = g_strnfill (EV_SANDBOX_MAX_STRING_LENGTH + 1, 'x');
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([%s],)", long_string));
		break;
	case 1:
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("(['one', 'two'],)"));
		break;
	case 2:
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("(@as [],)"));
		break;
	default:
		/* Summaries 0 to 16, then 0 again */
		summary = g_strdup_printf ("Summary %u", n - 3 <= 16 ? n - 3 : 0);
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("([%s],)", summary));
		break;
	}
}

static void
bad_fonts_reply (const gchar           *method_name,
		 GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load"))
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <1>, "
									     "'page-sizes': <[(100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentFonts']>},)"));
	else if (g_str_equal (method_name, "ScanFonts"))
		g_dbus_method_invocation_return_value (invocation, NULL);
	else if (g_str_equal (method_name, "GetFonts"))
		bad_fonts_list_reply (invocation);
	else if (g_str_equal (method_name, "GetFontsSummary"))
		bad_fonts_summary_reply (invocation);
	else
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_TRANSITIONS
static void
bad_transition_reply (GVariant              *parameters,
		      GDBusMethodInvocation *invocation)
{
	GVariantBuilder builder;
	gdouble duration = 1;
	gint32 page;

	g_variant_get (parameters, "(i)", &page);
	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);

	switch (page) {
	case 0:
		duration = NAN;
		break;
	case 1:
		duration = 1e10;
		g_variant_builder_add (&builder, "{sv}", "type", g_variant_new_uint32 (99));
		break;
	case 2:
		duration = -5;
		g_variant_builder_add (&builder, "{sv}", "angle", g_variant_new_int32 (400));
		break;
	case 3:
		g_variant_builder_add (&builder, "{sv}", "scale", g_variant_new_double (NAN));
		break;
	case 4:
		g_variant_builder_add (&builder, "{sv}", "type", g_variant_new_string ("wipe"));
		break;
	case 5:
		/* Valid, with a key the viewer does not know */
		duration = 2.5;
		g_variant_builder_add (&builder, "{sv}", "type",
				       g_variant_new_uint32 (EV_TRANSITION_EFFECT_WIPE));
		g_variant_builder_add (&builder, "{sv}", "angle", g_variant_new_int32 (90));
		g_variant_builder_add (&builder, "{sv}", "colour", g_variant_new_string ("red"));
		break;
	default:
		g_variant_builder_clear (&builder);
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
		return;
	}

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(da{sv})", duration, &builder));
}

static void
bad_transitions_reply (const gchar           *method_name,
		       GVariant              *parameters,
		       GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load"))
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <7>, "
									     "'page-sizes': <[(100.0, 100.0), (100.0, 100.0), "
									     "(100.0, 100.0), (100.0, 100.0), (100.0, 100.0), "
									     "(100.0, 100.0), (100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentTransition']>},)"));
	else if (g_str_equal (method_name, "GetPageTransition"))
		bad_transition_reply (parameters, invocation);
	else
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_ANNOTATIONS
static guint n_annotations_calls;
static guint n_add_calls;
static guint n_save_annotation_calls;
static guint n_save_calls;

static GVariant *
maybe_string (const gchar *string)
{
	return g_variant_new_strv (&string, string != NULL ? 1 : 0);
}

static GVariant *
fake_annotation (gint32       handle,
		 guint32      type,
		 gdouble      red,
		 const gchar *contents,
		 const gchar *name,
		 gint32       attachment)
{
	return g_variant_new ("(iu(dddd)@as@as@as(dddd)@asdbb(dddd)bubui)",
			      handle, type, 10., 10., 34., 34.,
			      maybe_string (contents), maybe_string (name), maybe_string (NULL),
			      red, 1., 0., 1., maybe_string ("Fake"), 1., TRUE, FALSE,
			      0., 0., 0., 0., FALSE, (guint32) EV_ANNOTATION_TEXT_ICON_NOTE, FALSE,
			      (guint32) EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT, attachment);
}

/* Replies with a sealed memfd of @data */
static void
return_with_memfd (GDBusMethodInvocation *invocation,
		   GVariant              *value,
		   const gchar           *data)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	gint fd = _ev_sandbox_memfd_new ("fake", NULL);

	g_assert_true (_ev_sandbox_memfd_write (fd, data, strlen (data), NULL));
	g_assert_true (_ev_sandbox_memfd_seal (fd, NULL));
	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation, value, fd_list);
}

/* What the backend sets in an annotation added or saved */
static void
return_annotation_result (GDBusMethodInvocation *invocation,
			  gint32                 handle,
			  const gchar           *name)
{
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("((i(dddd)@as)b)", handle,
							      20., 20., 44., 44.,
							      maybe_string (name), TRUE));
}

static void
bad_annotations_list_reply (GDBusMethodInvocation *invocation)
{
	GVariantBuilder annots, attachments;
	guint i;

	g_variant_builder_init (&annots, G_VARIANT_TYPE ("a" EV_SANDBOX_ANNOTATION_TYPE));
	g_variant_builder_init (&attachments, G_VARIANT_TYPE ("a" EV_SANDBOX_ATTACHMENT_TYPE));
	switch (n_annotations_calls++) {
	case 0:
		for (i = 0; i <= EV_SANDBOX_MAX_PAGE_ANNOTATIONS; i++)
			g_variant_builder_add_value (&annots, fake_annotation (i, EV_ANNOTATION_TYPE_TEXT,
									       1, NULL, NULL, -1));
		break;
	case 1:
		g_variant_builder_add_value (&annots, fake_annotation (-1, EV_ANNOTATION_TYPE_TEXT,
								       1, NULL, NULL, -1));
		break;
	case 2:
		g_variant_builder_add_value (&annots, fake_annotation (0, EV_ANNOTATION_TYPE_TEXT,
								       NAN, NULL, NULL, -1));
		break;
	case 3:
		g_variant_builder_add_value (&annots, fake_annotation (0, EV_ANNOTATION_TYPE_ATTACHMENT,
								       1, NULL, NULL, 0));
		break;
	case 4:
		/* No memfd */
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(a" EV_SANDBOX_ANNOTATION_TYPE
								      "a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
								      &annots, &attachments, 0));
		return;
	default:
		g_variant_builder_add_value (&annots, fake_annotation (3, EV_ANNOTATION_TYPE_TEXT,
								       1, "Fake", NULL, -1));
		g_variant_builder_add_value (&annots, fake_annotation (4, EV_ANNOTATION_TYPE_ATTACHMENT,
								       1, NULL, NULL, 0));
		g_variant_builder_add (&attachments, "(s@as@as@ast)", "a.txt",
				       maybe_string (NULL), maybe_string (NULL), maybe_string (NULL),
				       (guint64) 3);
		return_with_memfd (invocation,
				   g_variant_new ("(a" EV_SANDBOX_ANNOTATION_TYPE
						  "a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
						  &annots, &attachments, 0),
				   "abc");
		return;
	}

	return_with_memfd (invocation,
			   g_variant_new ("(a" EV_SANDBOX_ANNOTATION_TYPE
					  "a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
					  &annots, &attachments, 0),
			   "");
}

static void
bad_annotations_reply (const gchar           *method_name,
		       GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <2>, "
									     "'page-sizes': <[(100.0, 100.0), (100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentAnnotations', "
									     "'EvDocumentAnnotations.add_annotation', "
									     "'EvDocumentAnnotations.remove_annotation', "
									     "'EvDocumentAnnotations.over_markup']>},)"));
	} else if (g_str_equal (method_name, "GetAnnotations")) {
		bad_annotations_list_reply (invocation);
	} else if (g_str_equal (method_name, "AddAnnotation")) {
		/* With a handle, then without one */
		return_annotation_result (invocation, n_add_calls++ == 0 ? 9 : -1, "fake");
	} else if (g_str_equal (method_name, "SaveAnnotation")) {
		/* The annotation, then another one */
		return_annotation_result (invocation, n_save_annotation_calls++ == 0 ? 3 : 4, "saved");
	} else if (g_str_equal (method_name, "OverMarkup")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(u)", 99));
	} else if (g_str_equal (method_name, "Save")) {
		/* An empty file, then a valid one */
		if (n_save_calls++ == 0)
			return_with_memfd (invocation, g_variant_new ("(hb)", 0, FALSE), "");
		else
			return_with_memfd (invocation, g_variant_new ("(hb)", 0, FALSE), "%PDF-fake");
	} else if (g_str_equal (method_name, "DiscardSave")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", TRUE));
	} else {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
	}
}
#endif

#if FAKE_HELPER_MODE == FAKE_BAD_FORMS
static guint n_fields_calls;

static GVariant *
maybe_string (const gchar *string)
{
	return g_variant_new_strv (&string, string != NULL ? 1 : 0);
}

static GVariant *
fake_form_field (gint32  handle,
		 guint32 kind)
{
	return g_variant_new ("((dddd)(iiubd@as@a" EV_SANDBOX_LINK_TYPE "ubbbbbi@asububbbb@as))",
			      10., 10., 50., 20., handle, handle, kind, FALSE, 10.,
			      maybe_string (NULL), g_variant_new_array (G_VARIANT_TYPE (EV_SANDBOX_LINK_TYPE), NULL, 0),
			      (guint32) EV_FORM_FIELD_TEXT_NORMAL, FALSE, FALSE, FALSE, FALSE, FALSE, 0,
			      maybe_string ("Fake"),
			      (guint32) EV_FORM_FIELD_BUTTON_CHECK, FALSE,
			      (guint32) EV_FORM_FIELD_CHOICE_COMBO, FALSE, FALSE, FALSE, FALSE,
			      maybe_string (NULL));
}

static void
bad_forms_reply (const gchar           *method_name,
		 GDBusMethodInvocation *invocation)
{
	if (g_str_equal (method_name, "Load")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new_parsed ("({'n-pages': <1>, "
									     "'page-sizes': <[(100.0, 100.0)]>, "
									     "'backend': <'PdfDocument'>, "
									     "'module': <'pdfdocument'>, "
									     "'capabilities': <['EvDocumentForms', "
									     "'EvDocumentForms.reset_form']>},)"));
	} else if (g_str_equal (method_name, "GetFormFields")) {
		GVariantBuilder builder;

		g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE));
		if (n_fields_calls++ == 0) {
			/* Without a handle */
			g_variant_builder_add_value (&builder, fake_form_field (-1, EV_SANDBOX_FORM_FIELD_TEXT));
		} else {
			g_variant_builder_add_value (&builder, fake_form_field (5, EV_SANDBOX_FORM_FIELD_TEXT));
			g_variant_builder_add_value (&builder, fake_form_field (6, EV_SANDBOX_FORM_FIELD_CHOICE));
		}
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE ")",
								      &builder));
	} else if (g_str_equal (method_name, "FormFieldTextGetText")) {
		g_autofree gchar *text = g_strnfill (EV_SANDBOX_MAX_CONTENTS_LENGTH + 1, 'x');

		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(@as)", maybe_string (text)));
	} else if (g_str_equal (method_name, "FormFieldChoiceGetNItems")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(i)", -1));
	} else if (g_str_equal (method_name, "FormFieldTextSetText")) {
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", TRUE));
	} else {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
	}
}
#endif

static void
method_call (GDBusConnection       *connection,
	     const gchar           *sender,
	     const gchar           *object_path,
	     const gchar           *interface_name,
	     const gchar           *method_name,
	     GVariant              *parameters,
	     GDBusMethodInvocation *invocation,
	     gpointer               user_data)
{
#if FAKE_HELPER_MODE == FAKE_NO_FDS
	/* As if the sandbox dropped the descriptor */
	if (g_str_equal (method_name, "Check"))
		g_dbus_method_invocation_return_value (invocation, g_variant_new ("(h)", 0));
#elif FAKE_HELPER_MODE == FAKE_BAD_REPLIES
	bad_reply (method_name, parameters, invocation);
#elif FAKE_HELPER_MODE == FAKE_LARGE_PAGE
	large_page_reply (method_name, parameters, invocation);
#elif FAKE_HELPER_MODE == FAKE_SEEK_DOCUMENT
	if (g_str_equal (method_name, "Load")) {
		GDBusMessage *message = g_dbus_method_invocation_get_message (invocation);
		GUnixFDList *fd_list = g_dbus_message_get_unix_fd_list (message);
		const gint *fds = fd_list != NULL ? g_unix_fd_list_peek_fds (fd_list, NULL) : NULL;

		if (fds != NULL)
			lseek (fds[0], 0, SEEK_END);
	}
	large_page_reply (method_name, parameters, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_ATTACHMENTS
	bad_attachments_reply (method_name, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_IMAGES
	bad_images_reply (method_name, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_LAYERS
	bad_layers_reply (method_name, parameters, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_FONTS
	bad_fonts_reply (method_name, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_TRANSITIONS
	bad_transitions_reply (method_name, parameters, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_ANNOTATIONS
	bad_annotations_reply (method_name, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_FORMS
	bad_forms_reply (method_name, invocation);
#elif FAKE_HELPER_MODE == FAKE_NO_BACKEND
	if (g_str_equal (method_name, "Load"))
		g_dbus_method_invocation_return_error_literal (invocation, EV_DOCUMENT_ERROR,
							       EV_DOCUMENT_ERROR_ENCRYPTED,
							       "encrypted");
	else
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_FAILED, "fake");
#elif FAKE_HELPER_MODE == FAKE_ODD_REPLIES
	odd_reply (method_name, invocation);
#elif FAKE_HELPER_MODE == FAKE_BAD_ERRORS
	switch (n_calls++) {
	case 0:
		/* Would look like a cancellation by the caller */
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_CANCELLED,
							       "cancelled");
		break;
	case 1:
		/* An unknown error domain */
		g_dbus_method_invocation_return_dbus_error (invocation,
							    "org.gtk.GDBus.UnmappedGError.Quark._ev_2dfake_2derror.Code7",
							    "fake");
		break;
	case 2:
		g_dbus_method_invocation_return_dbus_error (invocation,
							    "org.example.Fake.Error",
							    "fake");
		break;
	default:
		/* Allowed: the password dialog depends on it */
		g_dbus_method_invocation_return_error_literal (invocation, EV_DOCUMENT_ERROR,
							       EV_DOCUMENT_ERROR_ENCRYPTED,
							       "encrypted");
		break;
	}
#else
	/* Never answered */
	g_object_ref (invocation);
#endif
}

static const GDBusInterfaceVTable vtable = {
	method_call, NULL, NULL
};

int
main (int argc, char **argv)
{
	g_autoptr(GDBusNodeInfo) node = NULL;
	g_autoptr(GDBusConnection) connection = NULL;
	g_autoptr(GSocketConnection) stream = NULL;
	g_autoptr(GSocket) socket = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GMainLoop) loop = NULL;

	if (argc > 1 && g_str_equal (argv[1], EV_SANDBOX_CHECK_ARG)) {
#if FAKE_HELPER_MODE == FAKE_FAIL_CHECK
		g_printerr ("Cannot restrict the helper: fake failure\n");
		return EXIT_FAILURE;
#elif FAKE_HELPER_MODE == FAKE_HANG_CHECK
		for (;;)
			pause ();
#else
		return EXIT_SUCCESS;
#endif
	}

#if FAKE_HELPER_MODE == FAKE_HANG_HANDSHAKE
	for (;;)
		pause ();
#endif

	_ev_sandbox_register_error_domain ();

	socket = g_socket_new_from_fd (EV_SANDBOX_SOCKET_FD, &error);
	g_assert_no_error (error);
	stream = g_socket_connection_factory_create_connection (socket);
	connection = g_dbus_connection_new_sync (G_IO_STREAM (stream), NULL,
						 G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
						 G_DBUS_CONNECTION_FLAGS_DELAY_MESSAGE_PROCESSING,
						 NULL, NULL, &error);
	if (connection == NULL)
		return EXIT_FAILURE;

	node = g_dbus_node_info_new_for_xml (EV_SANDBOX_INTROSPECTION_XML, &error);
	g_assert_no_error (error);
	g_dbus_connection_register_object (connection, EV_SANDBOX_OBJECT_PATH,
					   node->interfaces[0], &vtable,
					   NULL, NULL, &error);
	g_assert_no_error (error);

	loop = g_main_loop_new (NULL, FALSE);
	g_signal_connect_swapped (connection, "closed", G_CALLBACK (g_main_loop_quit), loop);
	g_dbus_connection_set_exit_on_close (connection, FALSE);
	g_dbus_connection_start_message_processing (connection);
	g_main_loop_run (loop);

	return EXIT_SUCCESS;
}
