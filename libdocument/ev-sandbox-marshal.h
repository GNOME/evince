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

#include <gtk/gtk.h>

#include "ev-attachment.h"
#include "ev-document.h"
#include "ev-document-info.h"
#include "ev-link.h"
#include "ev-link-action.h"
#include "ev-link-dest.h"
#include "ev-mapping-list.h"

G_BEGIN_DECLS

/*
 * Values that cross between the helper and the viewer.  Each type has a
 * serializer, used by the helper, and a parser, used by the viewer,
 * which checks everything: the helper is not trusted.  Parsers take
 * values of the right GVariant type (the caller asked GDBus for it) and
 * fail with G_IO_ERROR_INVALID_DATA.
 *
 * D-Bus has no maybe types: an optional value is an array of at most
 * one element (see _ev_sandbox_optional_new()).  Nullable strings are
 * thus "as", named destinations "aay" (they are byte strings in PDF).
 * Layers in EV_LINK_ACTION_TYPE_LAYERS_STATE actions are not sent yet
 * (layers are objects of the backend).
 */
#define EV_SANDBOX_LINK_DEST_TYPE   "(uidddddu" "aay" "as)"
#define EV_SANDBOX_LINK_ACTION_TYPE "(ua" EV_SANDBOX_LINK_DEST_TYPE "asasasasasb)"
#define EV_SANDBOX_LINK_TYPE        "(asa" EV_SANDBOX_LINK_ACTION_TYPE ")"
#define EV_SANDBOX_RECTANGLE_TYPE   "(dddd)"
#define EV_SANDBOX_LINK_MAPPING_TYPE "(" EV_SANDBOX_RECTANGLE_TYPE EV_SANDBOX_LINK_TYPE ")"
/* Rectangles of a text layout, x1 y1 x2 y2 each: GDBus decodes arrays
 * of a basic type much faster than arrays of tuples */
#define EV_SANDBOX_RECTANGLES_TYPE  "ad"
/* A cairo_region_t, in integer coordinates */
#define EV_SANDBOX_REGION_TYPE      "a(iiii)"
/* A PangoAttribute: start and end index, type name and value */
#define EV_SANDBOX_TEXT_ATTR_TYPE   "(uusv)"
/* An EvFindRectangle: rectangle, next_line, after_hyphen */
#define EV_SANDBOX_FIND_RESULT_TYPE "(" EV_SANDBOX_RECTANGLE_TYPE "bb)"
/* depth, title, expand, link, page of the link's named
 * destination (-2 if it has none, -1 if not found) */
#define EV_SANDBOX_OUTLINE_ITEM_TYPE "(uasba" EV_SANDBOX_LINK_TYPE "i)"
/* SyncTeX results: an EvSourceLink (file name, line, column) and the
 * EvMapping of a forward search (page, area) */
#define EV_SANDBOX_SOURCE_LINK_TYPE "(ayii)"
#define EV_SANDBOX_SYNCTEX_MAPPING_TYPE "(i" EV_SANDBOX_RECTANGLE_TYPE ")"
/* An EvAttachment: name, description, modification and creation dates
 * (ISO 8601), size of its data */
#define EV_SANDBOX_ATTACHMENT_TYPE "(sasasast)"
/* An EvMapping of an EvImage: the backend's id of the image, area */
#define EV_SANDBOX_IMAGE_MAPPING_TYPE "(i" EV_SANDBOX_RECTANGLE_TYPE ")"

/* Upper bounds the viewer accepts from the helper */
#define EV_SANDBOX_MAX_STRING_LENGTH   (64 * 1024)
#define EV_SANDBOX_MAX_COORDINATE      1.0e7
#define EV_SANDBOX_MAX_LIST_LENGTH     (64 * 1024)
#define EV_SANDBOX_MAX_OUTLINE_ITEMS   (1 << 20)
#define EV_SANDBOX_MAX_OUTLINE_DEPTH   64
/* Glyphs of a page (text layout), rectangles of a region */
#define EV_SANDBOX_MAX_RECTANGLES      (1 << 22)
#define EV_SANDBOX_MAX_REGION_COORDINATE (1 << 24)

GVariant      *_ev_sandbox_optional_new             (const gchar    *type,
						     GVariant       *value);
gboolean       _ev_sandbox_optional_get             (GVariant       *array,
						     GVariant      **value,
						     GError        **error);

GVariant      *_ev_sandbox_link_dest_serialize      (EvLinkDest     *dest);
EvLinkDest    *_ev_sandbox_link_dest_parse          (GVariant       *value,
						     gint            n_pages,
						     GError        **error);
GVariant      *_ev_sandbox_link_serialize           (EvLink         *link);
EvLink        *_ev_sandbox_link_parse               (GVariant       *value,
						     gint            n_pages,
						     GError        **error);
gboolean       _ev_sandbox_rectangle_parse          (GVariant       *value,
						     EvRectangle    *rectangle,
						     GError        **error);

GVariant      *_ev_sandbox_link_mapping_serialize   (EvMappingList  *mapping_list);
EvMappingList *_ev_sandbox_link_mapping_parse       (GVariant       *value,
						     guint           page,
						     gint            n_pages,
						     GError        **error);

GVariant      *_ev_sandbox_source_link_serialize    (EvSourceLink   *link);
gboolean       _ev_sandbox_source_link_parse        (GVariant       *value,
						     EvSourceLink  **link,
						     GError        **error);
GVariant      *_ev_sandbox_synctex_mapping_serialize (EvMapping     *mapping);
gboolean       _ev_sandbox_synctex_mapping_parse    (GVariant       *value,
						     gint            n_pages,
						     EvMapping     **mapping,
						     GError        **error);

GVariant      *_ev_sandbox_attachment_serialize     (EvAttachment   *attachment,
						     gsize           size);
gboolean       _ev_sandbox_attachments_parse        (GVariant       *value,
						     gint            fd,
						     GList         **attachments,
						     GError        **error);

GVariant      *_ev_sandbox_image_mapping_serialize  (EvMappingList  *mapping_list);
EvMappingList *_ev_sandbox_image_mapping_parse      (GVariant       *value,
						     guint           page,
						     GError        **error);

GVariant      *_ev_sandbox_document_info_serialize  (EvDocumentInfo *info);
EvDocumentInfo *_ev_sandbox_document_info_parse     (GVariant       *value);

GVariant      *_ev_sandbox_region_serialize         (cairo_region_t *region);
cairo_region_t *_ev_sandbox_region_parse            (GVariant       *value,
						     GError        **error);
gboolean       _ev_sandbox_rectangles_parse         (GVariant       *value,
						     EvRectangle   **areas,
						     guint          *n_areas,
						     GError        **error);
GVariant      *_ev_sandbox_text_attrs_serialize     (PangoAttrList  *attrs);
PangoAttrList *_ev_sandbox_text_attrs_parse         (GVariant       *value,
						     guint           n_bytes,
						     GError        **error);

typedef gint (* EvSandboxFindLinkPage) (const gchar *name,
					gpointer     user_data);
GVariant      *_ev_sandbox_links_model_serialize    (GListModel            *model,
						     EvSandboxFindLinkPage  find_link_page,
						     gpointer               user_data);
typedef void (* EvSandboxNamedPage) (const gchar *name,
				     gint         page,
				     gpointer     user_data);
GListModel    *_ev_sandbox_links_model_parse        (GVariant              *value,
						     gint                   n_pages,
						     EvSandboxNamedPage     named_page,
						     gpointer               user_data,
						     GError               **error);

G_END_DECLS
