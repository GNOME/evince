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

/* Private API: not installed, not part of libevdocument's ABI. */

#pragma once

#include <cairo.h>
#include <gio/gio.h>

#include "ev-sandbox-marshal.h"

G_BEGIN_DECLS

/*
 * Peer-to-peer D-Bus between the viewer and the helper, over a
 * socketpair.  There is no bus and no name; the helper exports one
 * object.  The protocol is private and versioned together with the
 * helper binary, which is always the one installed with libevdocument.
 *
 * Everything the helper sends is untrusted: the viewer validates every
 * value before use (see _ev_sandbox_surface_from_memfd()).
 */
#define EV_SANDBOX_OBJECT_PATH    "/org/gnome/Evince/DocumentHelper"
#define EV_SANDBOX_INTERFACE      "org.gnome.Evince.DocumentHelper1"

/*
 * Load() takes the document as a file descriptor, its file name (a
 * byte string, as names need not be UTF-8; only used for type
 * detection, may be empty), a password (may be empty)
 * and options: "mime-type" picks the backend, which must load from a
 * file descriptor, instead of type detection; "flags" are
 * EvDocumentLoadFlags; "synctex-fd" (a handle) and "synctex-name" (a
 * byte string) are the SyncTeX file next to the document, opened by
 * the viewer, which the helper parses; "directory" (a byte string) is
 * the document's directory, exposed read-only by the launcher, where
 * the backend finds the files that the document refers to.  It
 * returns everything EvDocument caches at load time (n-pages, page-sizes, page-labels,
 * title, has-synctex, ...) in a single reply, together with what
 * GetBackend() returns and "missing-fonts", whether the backend set
 * EV_DOCUMENT_MISSING_FONTS_KEY.  With
 * EV_DOCUMENT_LOAD_FLAG_NO_CACHE there are no page-sizes and
 * page-labels: GetPageInfo() gives those of one page.
 *
 * GetAttachments() returns the attachments (name, description,
 * modification and creation dates, data size) and one sealed memfd with
 * their data, one after the other.  The helper leaves out those that
 * would go over EV_SANDBOX_MAX_ATTACHMENTS or
 * EV_SANDBOX_MAX_ATTACHMENTS_SIZE.
 *
 * GetImageMapping() returns the images of a page, by the id that the
 * backend gives them in the page, with their areas.  GetImage() returns
 * one of them by page and id as a sealed memfd with its pixels as
 * GdkPixbuf keeps them (8-bit RGB or RGBA, not premultiplied, rows of
 * gdk_pixbuf_calculate_rowstride() bytes, the last one unpadded), with
 * whether it has alpha, its width, height and rowstride.
 *
 * GetLayers() returns the layers tree, if the document has one.
 * ShowLayer(), HideLayer() and IsLayerVisible() take the handle of a
 * layer that the helper sent, in that tree or in a layers-state link:
 * the helper keeps every layer it sends, for the life of the document
 * (see _ev_sandbox_layers_add()).  The same layer of the backend can
 * thus have several handles, as it has several EvLayer objects
 * in-process.
 *
 * ScanFonts(), GetFonts() and GetFontsSummary() call the backend's
 * scan(), get_fonts() and get_fonts_summary() each time the viewer
 * calls them, as the last two depend on the scan.  GetFonts() returns
 * an optional value (see _ev_sandbox_optional_new()): nothing before
 * the scan, and then up to EV_SANDBOX_MAX_LIST_LENGTH fonts.
 *
 * GetPageTransition() returns the duration of a page and its effect,
 * with the properties of EvTransitionEffect by name.
 *
 * GetBackend() describes the backend that took the document: "backend"
 * (its type name), "module" (its module name) and "capabilities" (see
 * EvSandboxCaps).  It also works after Load() failed with
 * EV_DOCUMENT_ERROR_ENCRYPTED, when the document is returned to ask for
 * the password.
 *
 * ExportBegin(), ExportBeginPage(), ExportPage(), ExportEndPage() and
 * ExportEnd() are the methods of EvFileExporter, used to print.  The
 * helper writes the PDF or PostScript file in its own temporary
 * directory, and ExportEnd() returns it as a read-only file descriptor
 * that the viewer copies: the helper never gets one it can write to.
 *
 * GetAnnotations() returns the annotations of a page, and the
 * attachments of those that have one with their data in a sealed
 * memfd, as GetAttachments().  The helper keeps every annotation it
 * sends or adds, by handle, until it is removed: the backend gives the
 * same objects every time, so an annotation keeps its handle.
 * AddAnnotation() and SaveAnnotation() send the annotation as the
 * viewer has it; the helper sets its own to the same values and calls
 * the backend, which can change the area (of a text markup) and the
 * name, and replies only with those: setting other properties could
 * make the viewer save the annotation again.  The methods that change
 * the document return whether it is modified, as
 * ev_document_get_modified().
 *
 * GetFormFields() returns the form fields of a page.  The backend makes
 * new fields every time, so the helper gives a field the handle that
 * the field with the same page and id got the first time, and keeps
 * the latest one; the other methods of EvDocumentForms take that
 * handle.  Those that change a field return whether the document is
 * modified.
 *
 * Save() saves the document, with its changes, in the helper's own
 * temporary directory, and returns it as a read-only file descriptor
 * that the viewer copies, as ExportEnd(); DiscardSave() undoes the
 * effects of the last Save() on the modified state, as
 * ev_document_discard_save().  A document that was compressed is saved
 * compressed.  The viewer copies the file it loaded instead while
 * nothing was changed.
 *
 * Check() takes a sealed memfd of at most EV_SANDBOX_MAX_CHECK_SIZE
 * bytes, and returns another one with the same bytes, without a
 * document: _ev_sandbox_check() calls it to know that the sandbox lets
 * the helper use the socket and pass descriptors both ways.
 */

/*
 * The interfaces, and the optional methods of interfaces, that the
 * proxy implements for a backend that has them.  The proxy's type must
 * have exactly the interfaces of the backend's type, and callers test
 * some methods for NULL (e.g. EvDocumentText::get_text_layout for caret
 * navigation), so both are part of the proxy's type.  Interfaces that
 * the proxy does not implement yet are left out.
 */
typedef enum {
	EV_SANDBOX_CAP_SECURITY                = 1 << 0,
	EV_SANDBOX_CAP_TEXT                    = 1 << 1,
	EV_SANDBOX_CAP_TEXT_GET_TEXT           = 1 << 2,
	EV_SANDBOX_CAP_TEXT_MAPPING            = 1 << 3,
	EV_SANDBOX_CAP_TEXT_LAYOUT             = 1 << 4,
	EV_SANDBOX_CAP_TEXT_ATTRS              = 1 << 5,
	EV_SANDBOX_CAP_LINKS                   = 1 << 6,
	EV_SANDBOX_CAP_FIND                    = 1 << 7,
	EV_SANDBOX_CAP_FIND_WITH_OPTIONS       = 1 << 8,
	EV_SANDBOX_CAP_FIND_EXTENDED           = 1 << 9,
	EV_SANDBOX_CAP_FIND_SUPPORTED_OPTIONS  = 1 << 10,
	EV_SANDBOX_CAP_SELECTION               = 1 << 11,
	EV_SANDBOX_CAP_SELECTION_RENDER        = 1 << 12,
	EV_SANDBOX_CAP_SELECTION_REGION        = 1 << 13,
	EV_SANDBOX_CAP_ATTACHMENTS             = 1 << 14,
	EV_SANDBOX_CAP_IMAGES                  = 1 << 15,
	EV_SANDBOX_CAP_LAYERS                  = 1 << 16,
	EV_SANDBOX_CAP_FONTS                   = 1 << 17,
	EV_SANDBOX_CAP_TRANSITION              = 1 << 18,
	EV_SANDBOX_CAP_FILE_EXPORTER           = 1 << 19,
	EV_SANDBOX_CAP_ANNOTATIONS             = 1 << 20,
	EV_SANDBOX_CAP_ANNOTATIONS_ADD         = 1 << 21,
	EV_SANDBOX_CAP_ANNOTATIONS_REMOVE      = 1 << 22,
	EV_SANDBOX_CAP_ANNOTATIONS_OVER_MARKUP = 1 << 23,
	EV_SANDBOX_CAP_FORMS                   = 1 << 24,
	EV_SANDBOX_CAP_FORMS_RESET             = 1 << 25
} EvSandboxCaps;

/* FindText() calls one of these; only EV_SANDBOX_FIND_TEXT_EXTENDED
 * exists in the GTK 4 API, as ev_document_find_find_text() */
typedef enum {
	EV_SANDBOX_FIND_TEXT,
	EV_SANDBOX_FIND_TEXT_WITH_OPTIONS,
	EV_SANDBOX_FIND_TEXT_EXTENDED
} EvSandboxFindMethod;

/* Upper bounds the viewer accepts from the helper */
#define EV_SANDBOX_MAX_PAGES        (1 << 20)
#define EV_SANDBOX_MAX_SURFACE_SIZE 32767
#define EV_SANDBOX_MAX_TEXT_LENGTH  (64 * 1024 * 1024)
#define EV_SANDBOX_MAX_ERROR_LENGTH 1024
#define EV_SANDBOX_MAX_NAME_LENGTH  256
/* EvAttachment keeps its data in the viewer's memory, and
 * get_attachments() returns every attachment at once: the total bounds
 * what a helper can make the viewer allocate in one call.  1 GiB is
 * more than documents attach in practice, and fits the guint in which
 * EvAttachment keeps the size. */
#define EV_SANDBOX_MAX_ATTACHMENTS      4096
#define EV_SANDBOX_MAX_ATTACHMENTS_SIZE ((guint64) 1 << 30)
/* Backends make images from cairo surfaces, of at most
 * EV_SANDBOX_MAX_SURFACE_SIZE a side; GdkPixbuf keeps sizes in gints.
 * 1 GiB, as for attachments, holds a page scanned at 1200 dpi. */
#define EV_SANDBOX_MAX_IMAGE_SIZE       ((guint64) 1 << 30)
#define EV_SANDBOX_MAX_CHECK_SIZE       64
#define EV_SANDBOX_MAX_EXPORT_SIZE      (G_GINT64_CONSTANT (4) * 1024 * 1024 * 1024)
/* Annotations the helper keeps, by handle, for the life of a document,
 * and per page */
#define EV_SANDBOX_MAX_ANNOTATIONS      (1 << 20)
#define EV_SANDBOX_MAX_PAGE_ANNOTATIONS 4096
/* The annotations of a document that the viewer keeps, with their
 * attachments */
#define EV_SANDBOX_MAX_ANNOTATIONS_SIZE ((guint64) 1 << 30)
/* Form fields the helper keeps, by handle, for the life of a document */
#define EV_SANDBOX_MAX_FORM_FIELDS      (1 << 20)
/* The contents of an annotation, the text of a form field */
#define EV_SANDBOX_MAX_CONTENTS_LENGTH  (1024 * 1024)
/* The maximum length of a text field: GTK clamps it to this
 * (GTK_ENTRY_BUFFER_MAX_SIZE), 0 for no maximum */
#define EV_SANDBOX_MAX_FIELD_LENGTH     G_MAXUINT16

#define EV_SANDBOX_INTROSPECTION_XML \
	"<node>" \
	"  <interface name='" EV_SANDBOX_INTERFACE "'>" \
	"    <method name='Check'>" \
	"      <arg type='h' name='data' direction='in'/>" \
	"      <arg type='t' name='size' direction='in'/>" \
	"      <arg type='h' name='copy' direction='out'/>" \
	"    </method>" \
	"    <method name='Load'>" \
	"      <arg type='h' name='fd' direction='in'/>" \
	"      <arg type='ay' name='filename' direction='in'/>" \
	"      <arg type='s' name='password' direction='in'/>" \
	"      <arg type='a{sv}' name='options' direction='in'/>" \
	"      <arg type='a{sv}' name='info' direction='out'/>" \
	"    </method>" \
	"    <method name='GetPageInfo'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='d' name='width' direction='out'/>" \
	"      <arg type='d' name='height' direction='out'/>" \
	"      <arg type='s' name='label' direction='out'/>" \
	"    </method>" \
	"    <method name='GetBackend'>" \
	"      <arg type='a{sv}' name='backend' direction='out'/>" \
	"    </method>" \
	"    <method name='RenderPage'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='i' name='rotation' direction='in'/>" \
	"      <arg type='d' name='scale' direction='in'/>" \
	"      <arg type='i' name='target_width' direction='in'/>" \
	"      <arg type='i' name='target_height' direction='in'/>" \
	"      <arg type='h' name='surface' direction='out'/>" \
	"      <arg type='i' name='width' direction='out'/>" \
	"      <arg type='i' name='height' direction='out'/>" \
	"      <arg type='i' name='stride' direction='out'/>" \
	"    </method>" \
	"    <method name='RenderThumbnail'>" \
	"      <arg type='(iidii)' name='render_context' direction='in'/>" \
	"      <arg type='b' name='pixbuf' direction='in'/>" \
	"      <arg type='h' name='surface' direction='out'/>" \
	"      <arg type='i' name='width' direction='out'/>" \
	"      <arg type='i' name='height' direction='out'/>" \
	"      <arg type='i' name='stride' direction='out'/>" \
	"    </method>" \
	"    <method name='GetPageText'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='s' name='text' direction='out'/>" \
	"    </method>" \
	"    <method name='GetTextMapping'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_REGION_TYPE "' name='region' direction='out'/>" \
	"    </method>" \
	"    <method name='GetTextLayout'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='b' name='result' direction='out'/>" \
	"      <arg type='" EV_SANDBOX_RECTANGLES_TYPE "' name='areas' direction='out'/>" \
	"    </method>" \
	"    <method name='GetTextAttrs'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='aa" EV_SANDBOX_TEXT_ATTR_TYPE "' name='attrs' direction='out'/>" \
	"    </method>" \
	"    <method name='GetSelectedText'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='u' name='style' direction='in'/>" \
	"      <arg type='" EV_SANDBOX_RECTANGLE_TYPE "' name='points' direction='in'/>" \
	"      <arg type='s' name='text' direction='out'/>" \
	"    </method>" \
	"    <method name='GetSelectionRegion'>" \
	"      <arg type='(iidii)' name='render_context' direction='in'/>" \
	"      <arg type='u' name='style' direction='in'/>" \
	"      <arg type='" EV_SANDBOX_RECTANGLE_TYPE "' name='points' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_REGION_TYPE "' name='region' direction='out'/>" \
	"    </method>" \
	"    <method name='RenderSelection'>" \
	"      <arg type='(iidii)' name='render_context' direction='in'/>" \
	"      <arg type='" EV_SANDBOX_RECTANGLE_TYPE "' name='points' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_RECTANGLE_TYPE "' name='old_points' direction='in'/>" \
	"      <arg type='u' name='style' direction='in'/>" \
	"      <arg type='(qqq)' name='text' direction='in'/>" \
	"      <arg type='(qqq)' name='base' direction='in'/>" \
	"      <arg type='h' name='surface' direction='out'/>" \
	"      <arg type='i' name='width' direction='out'/>" \
	"      <arg type='i' name='height' direction='out'/>" \
	"      <arg type='i' name='stride' direction='out'/>" \
	"    </method>" \
	"    <method name='FindText'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='s' name='text' direction='in'/>" \
	"      <arg type='u' name='options' direction='in'/>" \
	"      <arg type='u' name='method' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_FIND_RESULT_TYPE "' name='results' direction='out'/>" \
	"    </method>" \
	"    <method name='GetLinksModel'>" \
	"      <arg type='aa" EV_SANDBOX_OUTLINE_ITEM_TYPE "' name='outline' direction='out'/>" \
	"    </method>" \
	"    <method name='GetLinks'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_LINK_MAPPING_TYPE "' name='links' direction='out'/>" \
	"    </method>" \
	"    <method name='FindLinkDest'>" \
	"      <arg type='ay' name='name' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_LINK_DEST_TYPE "' name='dest' direction='out'/>" \
	"    </method>" \
	"    <method name='FindLinkPage'>" \
	"      <arg type='ay' name='name' direction='in'/>" \
	"      <arg type='i' name='page' direction='out'/>" \
	"    </method>" \
	"    <method name='SynctexBackwardSearch'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='d' name='x' direction='in'/>" \
	"      <arg type='d' name='y' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_SOURCE_LINK_TYPE "' name='source' direction='out'/>" \
	"    </method>" \
	"    <method name='GetAttachments'>" \
	"      <arg type='a" EV_SANDBOX_ATTACHMENT_TYPE "' name='attachments' direction='out'/>" \
	"      <arg type='h' name='data' direction='out'/>" \
	"    </method>" \
	"    <method name='GetImageMapping'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_IMAGE_MAPPING_TYPE "' name='images' direction='out'/>" \
	"    </method>" \
	"    <method name='GetImage'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='i' name='id' direction='in'/>" \
	"      <arg type='h' name='pixels' direction='out'/>" \
	"      <arg type='b' name='has_alpha' direction='out'/>" \
	"      <arg type='i' name='width' direction='out'/>" \
	"      <arg type='i' name='height' direction='out'/>" \
	"      <arg type='i' name='rowstride' direction='out'/>" \
	"    </method>" \
	"    <method name='GetLayers'>" \
	"      <arg type='aa" EV_SANDBOX_LAYER_ITEM_TYPE "' name='layers' direction='out'/>" \
	"    </method>" \
	"    <method name='ShowLayer'>" \
	"      <arg type='i' name='layer' direction='in'/>" \
	"    </method>" \
	"    <method name='HideLayer'>" \
	"      <arg type='i' name='layer' direction='in'/>" \
	"    </method>" \
	"    <method name='IsLayerVisible'>" \
	"      <arg type='i' name='layer' direction='in'/>" \
	"      <arg type='b' name='visible' direction='out'/>" \
	"    </method>" \
	"    <method name='ScanFonts'/>" \
	"    <method name='GetFonts'>" \
	"      <arg type='aa" EV_SANDBOX_FONT_TYPE "' name='fonts' direction='out'/>" \
	"    </method>" \
	"    <method name='GetFontsSummary'>" \
	"      <arg type='as' name='summary' direction='out'/>" \
	"    </method>" \
	"    <method name='GetPageTransition'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='d' name='duration' direction='out'/>" \
	"      <arg type='a{sv}' name='effect' direction='out'/>" \
	"    </method>" \
	"    <method name='SynctexForwardSearch'>" \
	"      <arg type='ay' name='filename' direction='in'/>" \
	"      <arg type='i' name='line' direction='in'/>" \
	"      <arg type='i' name='column' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_SYNCTEX_MAPPING_TYPE "' name='mapping' direction='out'/>" \
	"    </method>" \
	"    <method name='GetAnnotations'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_ANNOTATION_TYPE "' name='annotations' direction='out'/>" \
	"      <arg type='a" EV_SANDBOX_ATTACHMENT_TYPE "' name='attachments' direction='out'/>" \
	"      <arg type='h' name='data' direction='out'/>" \
	"    </method>" \
	"    <method name='AnnotationsIsModified'>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='AddAnnotation'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='" EV_SANDBOX_ANNOTATION_TYPE "' name='annotation' direction='in'/>" \
	"      <arg type='" EV_SANDBOX_ANNOTATION_RESULT_TYPE "' name='added' direction='out'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='SaveAnnotation'>" \
	"      <arg type='" EV_SANDBOX_ANNOTATION_TYPE "' name='annotation' direction='in'/>" \
	"      <arg type='u' name='mask' direction='in'/>" \
	"      <arg type='" EV_SANDBOX_ANNOTATION_RESULT_TYPE "' name='saved' direction='out'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='RemoveAnnotation'>" \
	"      <arg type='i' name='annotation' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='OverMarkup'>" \
	"      <arg type='i' name='annotation' direction='in'/>" \
	"      <arg type='d' name='x' direction='in'/>" \
	"      <arg type='d' name='y' direction='in'/>" \
	"      <arg type='u' name='result' direction='out'/>" \
	"    </method>" \
	"    <method name='GetFormFields'>" \
	"      <arg type='i' name='page' direction='in'/>" \
	"      <arg type='a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE "' name='fields' direction='out'/>" \
	"    </method>" \
	"    <method name='FormsIsModified'>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldTextGetText'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='as' name='text' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldTextSetText'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='s' name='text' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldButtonGetState'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='b' name='state' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldButtonSetState'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='b' name='state' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceGetItem'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='i' name='index' direction='in'/>" \
	"      <arg type='as' name='item' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceGetNItems'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='i' name='n_items' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceIsItemSelected'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='i' name='index' direction='in'/>" \
	"      <arg type='b' name='selected' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceSelectItem'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='i' name='index' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceToggleItem'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='i' name='index' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceUnselectAll'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceSetText'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='s' name='text' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='FormFieldChoiceGetText'>" \
	"      <arg type='i' name='field' direction='in'/>" \
	"      <arg type='as' name='text' direction='out'/>" \
	"    </method>" \
	"    <method name='ResetForm'>" \
	"      <arg type='as' name='fields' direction='in'/>" \
	"      <arg type='b' name='exclude' direction='in'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='Save'>" \
	"      <arg type='h' name='file' direction='out'/>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='DiscardSave'>" \
	"      <arg type='b' name='modified' direction='out'/>" \
	"    </method>" \
	"    <method name='ExportBegin'>" \
	"      <arg type='u' name='format' direction='in'/>" \
	"      <arg type='i' name='first_page' direction='in'/>" \
	"      <arg type='i' name='last_page' direction='in'/>" \
	"      <arg type='d' name='paper_width' direction='in'/>" \
	"      <arg type='d' name='paper_height' direction='in'/>" \
	"      <arg type='b' name='duplex' direction='in'/>" \
	"      <arg type='i' name='pages_per_sheet' direction='in'/>" \
	"    </method>" \
	"    <method name='ExportBeginPage'/>" \
	"    <method name='ExportPage'>" \
	"      <arg type='(iidii)' name='render_context' direction='in'/>" \
	"    </method>" \
	"    <method name='ExportEndPage'/>" \
	"    <method name='ExportEnd'>" \
	"      <arg type='h' name='file' direction='out'/>" \
	"    </method>" \
	"  </interface>" \
	"</node>"

void             _ev_sandbox_register_error_domain (void);

EvSandboxCaps    _ev_sandbox_caps_for_type      (GType            type);
GVariant        *_ev_sandbox_caps_to_variant    (EvSandboxCaps    caps);
EvSandboxCaps    _ev_sandbox_caps_from_variant  (GVariant        *names);

gint             _ev_sandbox_memfd_new          (const gchar     *name,
						 GError         **error);
gboolean         _ev_sandbox_memfd_write        (gint             fd,
						 gconstpointer    data,
						 gsize            size,
						 GError         **error);
gboolean         _ev_sandbox_memfd_seal         (gint             fd,
						 GError         **error);
GBytes          *_ev_sandbox_memfd_map          (gint             fd,
						 gsize            size,
						 GError         **error);
gint             _ev_sandbox_memfd_from_surface (cairo_surface_t *surface,
						 gint            *width,
						 gint            *height,
						 gint            *stride,
						 GError         **error);
cairo_surface_t *_ev_sandbox_surface_from_memfd (gint             fd,
						 gint             width,
						 gint             height,
						 gint             stride,
						 GError         **error);
gint             _ev_sandbox_memfd_from_pixbuf  (GdkPixbuf       *pixbuf,
						 gint            *rowstride,
						 GError         **error);
GdkPixbuf       *_ev_sandbox_pixbuf_from_memfd  (gint             fd,
						 gboolean         has_alpha,
						 gint             width,
						 gint             height,
						 gint             rowstride,
						 GError         **error);

G_END_DECLS
