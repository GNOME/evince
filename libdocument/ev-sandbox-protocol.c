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

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ev-document.h"
#include "ev-document-annotations.h"
#include "ev-document-attachments.h"
#include "ev-document-find.h"
#include "ev-document-fonts.h"
#include "ev-document-forms.h"
#include "ev-document-images.h"
#include "ev-document-layers.h"
#include "ev-document-links.h"
#include "ev-document-security.h"
#include "ev-document-text.h"
#include "ev-document-transition.h"
#include "ev-file-exporter.h"
#include "ev-selection.h"
#include "ev-sandbox-protocol.h"

/* Surfaces are always sent as CAIRO_FORMAT_ARGB32 */
#define EV_SANDBOX_SURFACE_FORMAT CAIRO_FORMAT_ARGB32

/* The helper can neither change nor truncate a surface once sent */
#define EV_SANDBOX_REQUIRED_SEALS (F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE)

/* EvDocumentError travels with its code, so EV_DOCUMENT_ERROR_ENCRYPTED
 * still triggers the password dialog */
void
_ev_sandbox_register_error_domain (void)
{
	static const GDBusErrorEntry entries[] = {
		{ EV_DOCUMENT_ERROR_INVALID, EV_SANDBOX_INTERFACE ".Error.Invalid" },
		{ EV_DOCUMENT_ERROR_UNSUPPORTED_CONTENT, EV_SANDBOX_INTERFACE ".Error.UnsupportedContent" },
		{ EV_DOCUMENT_ERROR_ENCRYPTED, EV_SANDBOX_INTERFACE ".Error.Encrypted" },
	};
	static gsize registered = 0;

	g_dbus_error_register_error_domain (g_quark_to_string (EV_DOCUMENT_ERROR),
					    &registered, entries, G_N_ELEMENTS (entries));
}

/* An interface (vfunc_offset 0), or an optional method of one */
typedef struct {
	const gchar   *name;
	EvSandboxCaps  cap;
	EvSandboxCaps  iface_cap;
	GType        (*get_type) (void);
	gsize          vfunc_offset;
} CapEntry;

#define IFACE(name, cap, get_type) \
	{ name, cap, cap, get_type, 0 }
#define VFUNC(name, cap, iface_cap, get_type, iface_struct, member) \
	{ name, cap, iface_cap, get_type, G_STRUCT_OFFSET (iface_struct, member) }

static const CapEntry cap_entries[] = {
	IFACE ("EvDocumentSecurity", EV_SANDBOX_CAP_SECURITY, ev_document_security_get_type),
	IFACE ("EvDocumentText", EV_SANDBOX_CAP_TEXT, ev_document_text_get_type),
	VFUNC ("EvDocumentText.get_text", EV_SANDBOX_CAP_TEXT_GET_TEXT, EV_SANDBOX_CAP_TEXT,
	       ev_document_text_get_type, EvDocumentTextInterface, get_text),
	VFUNC ("EvDocumentText.get_text_mapping", EV_SANDBOX_CAP_TEXT_MAPPING, EV_SANDBOX_CAP_TEXT,
	       ev_document_text_get_type, EvDocumentTextInterface, get_text_mapping),
	VFUNC ("EvDocumentText.get_text_layout", EV_SANDBOX_CAP_TEXT_LAYOUT, EV_SANDBOX_CAP_TEXT,
	       ev_document_text_get_type, EvDocumentTextInterface, get_text_layout),
	VFUNC ("EvDocumentText.get_text_attrs", EV_SANDBOX_CAP_TEXT_ATTRS, EV_SANDBOX_CAP_TEXT,
	       ev_document_text_get_type, EvDocumentTextInterface, get_text_attrs),
	IFACE ("EvDocumentLinks", EV_SANDBOX_CAP_LINKS, ev_document_links_get_type),
	IFACE ("EvDocumentFind", EV_SANDBOX_CAP_FIND, ev_document_find_get_type),
	/* The only find method here takes options and returns
	 * EvFindRectangles: find_text_extended() of the GTK 3 API, whose
	 * name the protocol keeps.  There is no find_text_with_options(). */
	VFUNC ("EvDocumentFind.find_text_extended", EV_SANDBOX_CAP_FIND_EXTENDED,
	       EV_SANDBOX_CAP_FIND, ev_document_find_get_type, EvDocumentFindInterface,
	       find_text),
	VFUNC ("EvDocumentFind.get_supported_options", EV_SANDBOX_CAP_FIND_SUPPORTED_OPTIONS,
	       EV_SANDBOX_CAP_FIND, ev_document_find_get_type, EvDocumentFindInterface,
	       get_supported_options),
	IFACE ("EvSelection", EV_SANDBOX_CAP_SELECTION, ev_selection_get_type),
	VFUNC ("EvSelection.render_selection", EV_SANDBOX_CAP_SELECTION_RENDER,
	       EV_SANDBOX_CAP_SELECTION, ev_selection_get_type, EvSelectionInterface,
	       render_selection),
	VFUNC ("EvSelection.get_selection_region", EV_SANDBOX_CAP_SELECTION_REGION,
	       EV_SANDBOX_CAP_SELECTION, ev_selection_get_type, EvSelectionInterface,
	       get_selection_region),
	IFACE ("EvDocumentAttachments", EV_SANDBOX_CAP_ATTACHMENTS, ev_document_attachments_get_type),
	IFACE ("EvDocumentImages", EV_SANDBOX_CAP_IMAGES, ev_document_images_get_type),
	IFACE ("EvDocumentLayers", EV_SANDBOX_CAP_LAYERS, ev_document_layers_get_type),
	IFACE ("EvDocumentFonts", EV_SANDBOX_CAP_FONTS, ev_document_fonts_get_type),
	IFACE ("EvDocumentTransition", EV_SANDBOX_CAP_TRANSITION, ev_document_transition_get_type),
	IFACE ("EvFileExporter", EV_SANDBOX_CAP_FILE_EXPORTER, ev_file_exporter_get_type),
	IFACE ("EvDocumentAnnotations", EV_SANDBOX_CAP_ANNOTATIONS, ev_document_annotations_get_type),
	VFUNC ("EvDocumentAnnotations.add_annotation", EV_SANDBOX_CAP_ANNOTATIONS_ADD,
	       EV_SANDBOX_CAP_ANNOTATIONS, ev_document_annotations_get_type,
	       EvDocumentAnnotationsInterface, add_annotation),
	VFUNC ("EvDocumentAnnotations.remove_annotation", EV_SANDBOX_CAP_ANNOTATIONS_REMOVE,
	       EV_SANDBOX_CAP_ANNOTATIONS, ev_document_annotations_get_type,
	       EvDocumentAnnotationsInterface, remove_annotation),
	VFUNC ("EvDocumentAnnotations.over_markup", EV_SANDBOX_CAP_ANNOTATIONS_OVER_MARKUP,
	       EV_SANDBOX_CAP_ANNOTATIONS, ev_document_annotations_get_type,
	       EvDocumentAnnotationsInterface, over_markup),
	IFACE ("EvDocumentForms", EV_SANDBOX_CAP_FORMS, ev_document_forms_get_type),
	VFUNC ("EvDocumentForms.reset_form", EV_SANDBOX_CAP_FORMS_RESET, EV_SANDBOX_CAP_FORMS,
	       ev_document_forms_get_type, EvDocumentFormsInterface, reset_form),
};

/**
 * _ev_sandbox_caps_for_type:
 *
 * Helper side: what the proxy must implement for a backend of @type.
 */
EvSandboxCaps
_ev_sandbox_caps_for_type (GType type)
{
	EvSandboxCaps caps = 0;
	gpointer klass;
	guint i;

	klass = g_type_class_ref (type);
	for (i = 0; i < G_N_ELEMENTS (cap_entries); i++) {
		const CapEntry *entry = &cap_entries[i];
		gpointer vtable;

		vtable = g_type_interface_peek (klass, entry->get_type ());
		if (vtable == NULL)
			continue;
		if (entry->vfunc_offset == 0 ||
		    G_STRUCT_MEMBER (gpointer, vtable, entry->vfunc_offset) != NULL)
			caps |= entry->cap;
	}
	g_type_class_unref (klass);

	return caps;
}

GVariant *
_ev_sandbox_caps_to_variant (EvSandboxCaps caps)
{
	GVariantBuilder builder;
	guint i;

	g_variant_builder_init (&builder, G_VARIANT_TYPE_STRING_ARRAY);
	for (i = 0; i < G_N_ELEMENTS (cap_entries); i++) {
		if (caps & cap_entries[i].cap)
			g_variant_builder_add (&builder, "s", cap_entries[i].name);
	}

	return g_variant_builder_end (&builder);
}

/**
 * _ev_sandbox_caps_from_variant:
 * @names: an array of strings
 *
 * Viewer side: unknown names are ignored, and so are methods of
 * interfaces that are not in @names.
 */
EvSandboxCaps
_ev_sandbox_caps_from_variant (GVariant *names)
{
	EvSandboxCaps caps = 0;
	GVariantIter iter;
	const gchar *name;
	guint i;

	g_return_val_if_fail (g_variant_is_of_type (names, G_VARIANT_TYPE_STRING_ARRAY), 0);

	g_variant_iter_init (&iter, names);
	while (g_variant_iter_next (&iter, "&s", &name)) {
		for (i = 0; i < G_N_ELEMENTS (cap_entries); i++) {
			if (g_str_equal (name, cap_entries[i].name))
				caps |= cap_entries[i].cap;
		}
	}

	for (i = 0; i < G_N_ELEMENTS (cap_entries); i++) {
		if (!(caps & cap_entries[i].iface_cap))
			caps &= ~cap_entries[i].cap;
	}

	return caps;
}

static gboolean
set_error_from_errno (GError     **error,
		      const gchar *what)
{
	int errsv = errno;

	g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
		     "%s: %s", what, g_strerror (errsv));
	return FALSE;
}

/**
 * _ev_sandbox_memfd_new:
 *
 * A memfd to fill, and to send after _ev_sandbox_memfd_seal(): the
 * helper's replies, and the documents that the viewer reads for it.
 *
 * Returns: the memfd, or -1 on error
 */
gint
_ev_sandbox_memfd_new (const gchar *name,
		       GError     **error)
{
	gint fd = memfd_create (name, MFD_CLOEXEC | MFD_ALLOW_SEALING);

	if (fd == -1)
		set_error_from_errno (error, "memfd_create");

	return fd;
}

gboolean
_ev_sandbox_memfd_write (gint          fd,
			 gconstpointer data,
			 gsize         size,
			 GError      **error)
{
	gsize written = 0;

	while (written < size) {
		ssize_t n = write (fd, (const guchar *) data + written, size - written);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return set_error_from_errno (error, "Cannot write memfd");
		written += n;
	}

	return TRUE;
}

/* The helper can neither change nor resize the memfd afterwards */
gboolean
_ev_sandbox_memfd_seal (gint     fd,
			GError **error)
{
	if (fcntl (fd, F_ADD_SEALS, EV_SANDBOX_REQUIRED_SEALS | F_SEAL_SEAL) == -1)
		return set_error_from_errno (error, "Cannot seal memfd");

	return TRUE;
}

/* Viewer side: @fd must be a sealed regular file of at least @size
 * bytes, or of exactly @size bytes if @exact */
static gboolean
check_memfd (gint         fd,
	     guint64      size,
	     gboolean     exact,
	     const gchar *what,
	     GError     **error)
{
	struct stat statbuf;
	int seals;

	seals = fcntl (fd, F_GET_SEALS);
	if (seals == -1 ||
	    (seals & EV_SANDBOX_REQUIRED_SEALS) != EV_SANDBOX_REQUIRED_SEALS) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "%s is not a sealed memfd", what);
		return FALSE;
	}

	if (size > G_MAXSIZE) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "%s too large", what);
		return FALSE;
	}

	if (fstat (fd, &statbuf) == -1)
		return set_error_from_errno (error, "Cannot stat memfd");

	if (!S_ISREG (statbuf.st_mode) || (guint64) statbuf.st_size < size) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "%s is too short", what);
		return FALSE;
	}

	if (exact && (guint64) statbuf.st_size != size) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "%s is too long", what);
		return FALSE;
	}

	return TRUE;
}

typedef struct {
	gpointer data;
	gsize    size;
} Mapping;

static void
mapping_free (gpointer user_data)
{
	Mapping *mapping = user_data;

	munmap (mapping->data, mapping->size);
	g_free (mapping);
}

/**
 * _ev_sandbox_memfd_map:
 *
 * Viewer side: checks that @fd is a sealed memfd of exactly @size
 * bytes, and maps it read-only.  @fd is not consumed.
 *
 * Returns: (transfer full): the data, or %NULL on error
 */
GBytes *
_ev_sandbox_memfd_map (gint     fd,
		       gsize    size,
		       GError **error)
{
	Mapping *mapping;
	gpointer data;

	if (!check_memfd (fd, size, TRUE, "Data", error))
		return NULL;

	if (size == 0)
		return g_bytes_new (NULL, 0);

	data = mmap (NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED) {
		set_error_from_errno (error, "Cannot map memfd");
		return NULL;
	}

	mapping = g_new (Mapping, 1);
	mapping->data = data;
	mapping->size = size;

	return g_bytes_new_with_free_func (data, size, mapping_free, mapping);
}

/**
 * _ev_sandbox_memfd_from_surface:
 *
 * Helper side: copies @surface into a sealed memfd.
 *
 * Returns: the memfd, or -1 on error
 */
gint
_ev_sandbox_memfd_from_surface (cairo_surface_t *surface,
				gint            *width,
				gint            *height,
				gint            *stride,
				GError         **error)
{
	cairo_surface_t *image;
	gint fd;

	g_return_val_if_fail (surface != NULL, -1);

	if (cairo_surface_get_type (surface) == CAIRO_SURFACE_TYPE_IMAGE &&
	    cairo_image_surface_get_format (surface) == EV_SANDBOX_SURFACE_FORMAT) {
		image = cairo_surface_reference (surface);
	} else {
		double x1, y1, x2, y2;
		cairo_t *cr;

		cr = cairo_create (surface);
		cairo_clip_extents (cr, &x1, &y1, &x2, &y2);
		cairo_destroy (cr);

		image = cairo_image_surface_create (EV_SANDBOX_SURFACE_FORMAT,
						    (gint) (x2 - x1), (gint) (y2 - y1));
		cr = cairo_create (image);
		cairo_set_source_surface (cr, surface, -x1, -y1);
		cairo_paint (cr);
		cairo_destroy (cr);
	}

	cairo_surface_flush (image);
	if (cairo_surface_status (image) != CAIRO_STATUS_SUCCESS) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
				     cairo_status_to_string (cairo_surface_status (image)));
		cairo_surface_destroy (image);
		return -1;
	}

	*width = cairo_image_surface_get_width (image);
	*height = cairo_image_surface_get_height (image);
	*stride = cairo_image_surface_get_stride (image);

	fd = _ev_sandbox_memfd_new ("evince-page", error);
	if (fd != -1 &&
	    (!_ev_sandbox_memfd_write (fd, cairo_image_surface_get_data (image),
				       (gsize) *stride * *height, error) ||
	     !_ev_sandbox_memfd_seal (fd, error))) {
		close (fd);
		fd = -1;
	}
	cairo_surface_destroy (image);

	return fd;
}

static const cairo_user_data_key_t mapped_surface_key;

/**
 * _ev_sandbox_surface_from_memfd:
 *
 * Viewer side: validates a surface received from the helper and maps
 * it.  The mapping is private, so the viewer may modify the surface
 * (e.g. to invert colors) and the helper cannot change it afterwards.
 * @fd is not consumed.
 *
 * Returns: (transfer full): an image surface, or %NULL on error
 */
cairo_surface_t *
_ev_sandbox_surface_from_memfd (gint     fd,
				gint     width,
				gint     height,
				gint     stride,
				GError **error)
{
	cairo_surface_t *surface;
	Mapping *mapped;
	guint64 size;
	gpointer data;

	if (width <= 0 || width > EV_SANDBOX_MAX_SURFACE_SIZE ||
	    height <= 0 || height > EV_SANDBOX_MAX_SURFACE_SIZE ||
	    stride != cairo_format_stride_for_width (EV_SANDBOX_SURFACE_FORMAT, width)) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "Invalid surface geometry %dx%d, stride %d",
			     width, height, stride);
		return NULL;
	}

	size = (guint64) stride * height;
	if (!check_memfd (fd, size, FALSE, "Surface", error))
		return NULL;

	data = mmap (NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED) {
		set_error_from_errno (error, "Cannot map surface");
		return NULL;
	}

	surface = cairo_image_surface_create_for_data (data, EV_SANDBOX_SURFACE_FORMAT,
						       width, height, stride);
	if (cairo_surface_status (surface) != CAIRO_STATUS_SUCCESS) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
				     cairo_status_to_string (cairo_surface_status (surface)));
		cairo_surface_destroy (surface);
		munmap (data, size);
		return NULL;
	}

	mapped = g_new (Mapping, 1);
	mapped->data = data;
	mapped->size = size;
	cairo_surface_set_user_data (surface, &mapped_surface_key,
				     mapped, mapping_free);

	return surface;
}

static guint64
get_pixbuf_size (gboolean has_alpha,
		 gint     width,
		 gint     height,
		 gint     rowstride)
{
	return (guint64) rowstride * (height - 1) + (guint64) width * (has_alpha ? 4 : 3);
}

/**
 * _ev_sandbox_memfd_from_pixbuf:
 *
 * Helper side: a sealed memfd with the pixels of @pixbuf, in rows of
 * @rowstride bytes as the viewer expects them.
 *
 * Returns: the memfd, or -1 on error
 */
gint
_ev_sandbox_memfd_from_pixbuf (GdkPixbuf *pixbuf,
			       gint      *rowstride,
			       GError   **error)
{
	g_autoptr(GdkPixbuf) copy = NULL;
	gboolean has_alpha = gdk_pixbuf_get_has_alpha (pixbuf);
	gint width = gdk_pixbuf_get_width (pixbuf);
	gint height = gdk_pixbuf_get_height (pixbuf);
	gint fd;

	*rowstride = gdk_pixbuf_calculate_rowstride (GDK_COLORSPACE_RGB, has_alpha, 8, width, height);
	if (gdk_pixbuf_get_colorspace (pixbuf) != GDK_COLORSPACE_RGB ||
	    gdk_pixbuf_get_bits_per_sample (pixbuf) != 8 ||
	    get_pixbuf_size (has_alpha, width, height, *rowstride) > EV_SANDBOX_MAX_IMAGE_SIZE) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
				     "Unsupported image");
		return -1;
	}

	if (gdk_pixbuf_get_rowstride (pixbuf) != *rowstride) {
		copy = gdk_pixbuf_new (GDK_COLORSPACE_RGB, has_alpha, 8, width, height);
		if (copy == NULL) {
			g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
					     "Cannot copy image");
			return -1;
		}
		gdk_pixbuf_copy_area (pixbuf, 0, 0, width, height, copy, 0, 0);
		pixbuf = copy;
	}

	fd = _ev_sandbox_memfd_new ("evince-image", error);
	if (fd != -1 &&
	    (!_ev_sandbox_memfd_write (fd, gdk_pixbuf_read_pixels (pixbuf),
				       gdk_pixbuf_get_byte_length (pixbuf), error) ||
	     !_ev_sandbox_memfd_seal (fd, error))) {
		close (fd);
		fd = -1;
	}

	return fd;
}

/**
 * _ev_sandbox_pixbuf_from_memfd:
 *
 * Viewer side: validates an image received from the helper and maps
 * it, read-only, as the data of a #GdkPixbuf.  @fd is not consumed.
 *
 * Returns: (transfer full): a #GdkPixbuf, or %NULL on error
 */
GdkPixbuf *
_ev_sandbox_pixbuf_from_memfd (gint      fd,
			       gboolean  has_alpha,
			       gint      width,
			       gint      height,
			       gint      rowstride,
			       GError  **error)
{
	g_autoptr(GBytes) bytes = NULL;
	guint64 size;

	if (width <= 0 || width > EV_SANDBOX_MAX_SURFACE_SIZE ||
	    height <= 0 || height > EV_SANDBOX_MAX_SURFACE_SIZE ||
	    rowstride != gdk_pixbuf_calculate_rowstride (GDK_COLORSPACE_RGB, has_alpha, 8,
							 width, height) ||
	    (size = get_pixbuf_size (has_alpha, width, height, rowstride)) > EV_SANDBOX_MAX_IMAGE_SIZE) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "Invalid image geometry %dx%d, rowstride %d",
			     width, height, rowstride);
		return NULL;
	}

	bytes = _ev_sandbox_memfd_map (fd, size, error);
	if (bytes == NULL)
		return NULL;

	return gdk_pixbuf_new_from_bytes (bytes, GDK_COLORSPACE_RGB, has_alpha, 8,
					  width, height, rowstride);
}
