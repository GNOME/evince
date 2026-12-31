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

#include <math.h>
#include <string.h>

#include <pango/pango.h>

#include "ev-annotation.h"
#include "ev-document-fonts.h"
#include "ev-document-layers.h"
#include "ev-document-links.h"
#include "ev-font.h"
#include "ev-form-field-private.h"
#include "ev-image.h"
#include "ev-sandbox-marshal.h"
#include "ev-sandbox-protocol.h"

/* EvLinkDest's "change" flags (EvDestChange, private to ev-link-dest.c) */
#define LINK_DEST_CHANGE_MASK 0x7

static gboolean
set_invalid (GError     **error,
	     const gchar *what)
{
	g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
		     "Invalid %s from the document helper", what);
	return FALSE;
}

/**
 * _ev_sandbox_optional_new:
 * @type: the type of @value
 * @value: (nullable) (transfer floating): a value
 *
 * Returns: (transfer floating): an array with @value, or empty
 */
GVariant *
_ev_sandbox_optional_new (const gchar *type,
			  GVariant    *value)
{
	return g_variant_new_array (G_VARIANT_TYPE (type), &value, value != NULL ? 1 : 0);
}

/**
 * _ev_sandbox_optional_get:
 * @array: an array from _ev_sandbox_optional_new()
 * @value: (out) (transfer full) (nullable): its value, or %NULL
 *
 * Returns: %FALSE if @array has more than one element
 */
gboolean
_ev_sandbox_optional_get (GVariant  *array,
			  GVariant **value,
			  GError   **error)
{
	gsize n = g_variant_n_children (array);

	*value = NULL;
	if (n > 1)
		return set_invalid (error, "optional value");
	if (n == 1)
		*value = g_variant_get_child_value (array, 0);

	return TRUE;
}

/* Helper side: GVariant strings must be UTF-8 */

static GVariant *
new_maybe_string (const gchar *string)
{
	g_autofree gchar *valid = NULL;

	if (string == NULL)
		return _ev_sandbox_optional_new ("s", NULL);

	valid = g_utf8_make_valid (string, -1);

	return _ev_sandbox_optional_new ("s", g_variant_new_string (valid));
}

/* Named destinations are byte strings in PDF */
static GVariant *
new_maybe_bytestring (const gchar *string)
{
	return _ev_sandbox_optional_new ("ay", string != NULL ? g_variant_new_bytestring (string) : NULL);
}

/* Viewer side */

static gboolean
is_valid_coordinate (gdouble value)
{
	return isfinite (value) && fabs (value) <= EV_SANDBOX_MAX_COORDINATE;
}

static gboolean
parse_maybe_text (GVariant  *maybe,
		  gsize      max_length,
		  gchar    **string,
		  GError   **error)
{
	g_autoptr(GVariant) child = NULL;
	const gchar *value;
	gsize length;

	*string = NULL;
	if (!_ev_sandbox_optional_get (maybe, &child, error))
		return FALSE;
	if (child == NULL)
		return TRUE;

	value = g_variant_get_string (child, &length);
	if (length > max_length)
		return set_invalid (error, "string");

	*string = g_strndup (value, length);
	return TRUE;
}

static gboolean
parse_maybe_string (GVariant  *maybe,
		    gchar    **string,
		    GError   **error)
{
	return parse_maybe_text (maybe, EV_SANDBOX_MAX_STRING_LENGTH, string, error);
}

/* A NUL-terminated byte string without other NULs */
static gboolean
parse_bytestring (GVariant  *bytes,
		  gchar    **string,
		  GError   **error)
{
	const gchar *value;
	gsize size;

	value = g_variant_get_fixed_array (bytes, &size, 1);
	if (size == 0 || size > EV_SANDBOX_MAX_STRING_LENGTH + 1 ||
	    value[size - 1] != '\0' || strlen (value) != size - 1)
		return set_invalid (error, "byte string");

	*string = g_strdup (value);
	return TRUE;
}

static gboolean
parse_maybe_bytestring (GVariant  *maybe,
			gchar    **string,
			GError   **error)
{
	g_autoptr(GVariant) child = NULL;

	*string = NULL;
	if (!_ev_sandbox_optional_get (maybe, &child, error))
		return FALSE;
	if (child == NULL)
		return TRUE;

	return parse_bytestring (child, string, error);
}

GVariant *
_ev_sandbox_link_dest_serialize (EvLinkDest *dest)
{
	guint change = 0;

	g_object_get (dest, "change", &change, NULL);

	return g_variant_new ("(uidddddu@aay@as)",
			      (guint32) ev_link_dest_get_dest_type (dest),
			      (gint32) ev_link_dest_get_page (dest),
			      ev_link_dest_get_left (dest, NULL),
			      ev_link_dest_get_top (dest, NULL),
			      ev_link_dest_get_bottom (dest),
			      ev_link_dest_get_right (dest),
			      ev_link_dest_get_zoom (dest, NULL),
			      (guint32) change,
			      new_maybe_bytestring (ev_link_dest_get_named_dest (dest)),
			      new_maybe_string (ev_link_dest_get_page_label (dest)));
}

/**
 * _ev_sandbox_link_dest_parse:
 * @value: an %EV_SANDBOX_LINK_DEST_TYPE
 * @n_pages: pages are -1 (none) up to @n_pages - 1
 */
EvLinkDest *
_ev_sandbox_link_dest_parse (GVariant  *value,
			     gint       n_pages,
			     GError   **error)
{
	g_autoptr(GVariant) named_value = NULL;
	g_autoptr(GVariant) label_value = NULL;
	g_autofree gchar *named = NULL;
	g_autofree gchar *label = NULL;
	gdouble left, top, bottom, right, zoom;
	guint32 type, change;
	gint32 page;

	g_variant_get (value, "(uidddddu@aay@as)", &type, &page, &left, &top, &bottom,
		       &right, &zoom, &change, &named_value, &label_value);

	if (type > EV_LINK_DEST_TYPE_UNKNOWN || page < -1 || page >= n_pages ||
	    (change & ~LINK_DEST_CHANGE_MASK) != 0 ||
	    !is_valid_coordinate (left) || !is_valid_coordinate (top) ||
	    !is_valid_coordinate (bottom) || !is_valid_coordinate (right) ||
	    !is_valid_coordinate (zoom) || zoom < 0) {
		set_invalid (error, "link destination");
		return NULL;
	}

	if (!parse_maybe_bytestring (named_value, &named, error) ||
	    !parse_maybe_string (label_value, &label, error))
		return NULL;

	return g_object_new (EV_TYPE_LINK_DEST,
			     "type", type,
			     "page", page,
			     "left", left,
			     "top", top,
			     "bottom", bottom,
			     "right", right,
			     "zoom", zoom,
			     "change", change,
			     "named", named,
			     "page-label", label,
			     NULL);
}

#define LAYER_HANDLE_KEY "ev-sandbox-layer-handle"

/**
 * _ev_sandbox_layers_add:
 * @layers: the layers that the helper sent, by handle
 *
 * Helper side: gives @layer the next handle to reuse, if any, or keeps
 * @layer for the life of the document.
 *
 * Returns: the handle of @layer, or -1 if there are too many layers
 */
gint32
_ev_sandbox_layers_add (EvSandboxLayerTable *layers,
			EvLayer             *layer)
{
	if (layers->reuse_next < layers->reuse_end)
		return layers->reuse_next++;

	if (layers->layers->len >= EV_SANDBOX_MAX_LAYERS)
		return -1;

	g_ptr_array_add (layers->layers, g_object_ref (layer));

	return layers->layers->len - 1;
}

/**
 * _ev_sandbox_layer_get_handle:
 *
 * Viewer side: the handle of a layer that came from the helper.
 *
 * Returns: the handle, or -1 if @layer did not come from the helper
 */
gint32
_ev_sandbox_layer_get_handle (EvLayer *layer)
{
	return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (layer), LAYER_HANDLE_KEY)) - 1;
}

static EvLayer *
new_layer (gint32   handle,
	   gboolean is_parent,
	   gint32   rb_group)
{
	EvLayer *layer = ev_layer_new (is_parent, rb_group);

	g_object_set_data (G_OBJECT (layer), LAYER_HANDLE_KEY, GINT_TO_POINTER (handle + 1));

	return layer;
}

static gboolean
is_valid_layer_handle (gint32 handle)
{
	return handle >= 0 && handle < EV_SANDBOX_MAX_LAYERS;
}

/* A layer that does not fit in @layers is left out of the link */
static GVariant *
link_layers_serialize (GList               *list,
		       EvSandboxLayerTable *layers)
{
	GVariantBuilder builder;
	GList *l;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_LAYER_TYPE));
	for (l = layers != NULL ? list : NULL; l != NULL; l = l->next) {
		gint32 handle = _ev_sandbox_layers_add (layers, l->data);

		if (handle != -1)
			g_variant_builder_add (&builder, EV_SANDBOX_LINK_LAYER_TYPE, handle,
					       ev_layer_is_parent (l->data),
					       ev_layer_get_rb_group (l->data));
	}

	return g_variant_builder_end (&builder);
}

static gboolean
link_layers_parse (GVariant  *value,
		   GList    **list,
		   GError   **error)
{
	gsize i, n;

	*list = NULL;
	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_LIST_LENGTH)
		return set_invalid (error, "layers state link");

	for (i = 0; i < n; i++) {
		gboolean is_parent;
		gint32 handle, rb_group;

		g_variant_get_child (value, i, EV_SANDBOX_LINK_LAYER_TYPE, &handle, &is_parent, &rb_group);
		if (!is_valid_layer_handle (handle)) {
			g_list_free_full (*list, g_object_unref);
			*list = NULL;
			return set_invalid (error, "layers state link");
		}
		*list = g_list_prepend (*list, new_layer (handle, is_parent, rb_group));
	}
	*list = g_list_reverse (*list);

	return TRUE;
}

static GVariant *
link_action_serialize (EvLinkAction        *action,
		       EvSandboxLayerTable *layers)
{
	GVariantBuilder fields;
	EvLinkDest *dest = ev_link_action_get_dest (action);
	GVariant *show, *hide, *toggle;
	GList *l;

	g_variant_builder_init (&fields, G_VARIANT_TYPE_STRING_ARRAY);
	for (l = ev_link_action_get_reset_fields (action); l != NULL; l = l->next) {
		g_autofree gchar *field = g_utf8_make_valid (l->data, -1);

		g_variant_builder_add (&fields, "s", field);
	}

	/* Not as arguments below, as C does not set their order, and the
	 * layers get their handles in the order they are added */
	show = link_layers_serialize (ev_link_action_get_show_list (action), layers);
	hide = link_layers_serialize (ev_link_action_get_hide_list (action), layers);
	toggle = link_layers_serialize (ev_link_action_get_toggle_list (action), layers);

	return g_variant_new ("(u@a" EV_SANDBOX_LINK_DEST_TYPE "@as@as@as@asasb@a"
			      EV_SANDBOX_LINK_LAYER_TYPE "@a" EV_SANDBOX_LINK_LAYER_TYPE
			      "@a" EV_SANDBOX_LINK_LAYER_TYPE ")",
			      (guint32) ev_link_action_get_action_type (action),
			      _ev_sandbox_optional_new (EV_SANDBOX_LINK_DEST_TYPE,
							dest != NULL ? _ev_sandbox_link_dest_serialize (dest) : NULL),
			      new_maybe_string (ev_link_action_get_uri (action)),
			      new_maybe_string (ev_link_action_get_filename (action)),
			      new_maybe_string (ev_link_action_get_params (action)),
			      new_maybe_string (ev_link_action_get_name (action)),
			      &fields,
			      ev_link_action_get_exclude_reset_fields (action),
			      show, hide, toggle);
}

/*
 * A layers-state link is valid only in a document with layers
 * (@with_layers): libview calls EvDocumentLayers on it without
 * checking that the document implements it.
 */
static EvLinkAction *
link_action_parse (GVariant  *value,
		   gint       n_pages,
		   gboolean   with_layers,
		   GError   **error)
{
	g_autoptr(GVariant) dest_value = NULL;
	g_autoptr(GVariant) uri_value = NULL;
	g_autoptr(GVariant) filename_value = NULL;
	g_autoptr(GVariant) params_value = NULL;
	g_autoptr(GVariant) name_value = NULL;
	g_autoptr(GVariant) fields_value = NULL;
	g_autoptr(GVariant) show_value = NULL;
	g_autoptr(GVariant) hide_value = NULL;
	g_autoptr(GVariant) toggle_value = NULL;
	g_autoptr(GVariant) dest_child = NULL;
	g_autoptr(EvLinkDest) dest = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *filename = NULL;
	g_autofree gchar *params = NULL;
	g_autofree gchar *name = NULL;
	GList *fields = NULL;
	GList *show = NULL, *hide = NULL, *toggle = NULL;
	gboolean exclude;
	guint32 type;
	gsize i, n_fields;

	g_variant_get (value, "(u@a" EV_SANDBOX_LINK_DEST_TYPE "@as@as@as@as@asb@a"
		       EV_SANDBOX_LINK_LAYER_TYPE "@a" EV_SANDBOX_LINK_LAYER_TYPE
		       "@a" EV_SANDBOX_LINK_LAYER_TYPE ")",
		       &type, &dest_value, &uri_value, &filename_value, &params_value,
		       &name_value, &fields_value, &exclude, &show_value, &hide_value,
		       &toggle_value);

	if (type > EV_LINK_ACTION_TYPE_RESET_FORM) {
		set_invalid (error, "link action");
		return NULL;
	}

	if (type == EV_LINK_ACTION_TYPE_LAYERS_STATE ? !with_layers :
	    g_variant_n_children (show_value) > 0 || g_variant_n_children (hide_value) > 0 ||
	    g_variant_n_children (toggle_value) > 0) {
		set_invalid (error, "layers state link");
		return NULL;
	}

	if (!_ev_sandbox_optional_get (dest_value, &dest_child, error))
		return NULL;
	if (dest_child != NULL) {
		/* A destination in another document has its own pages */
		dest = _ev_sandbox_link_dest_parse (dest_child,
						    type == EV_LINK_ACTION_TYPE_GOTO_REMOTE ?
						    EV_SANDBOX_MAX_PAGES : n_pages,
						    error);
		if (dest == NULL)
			return NULL;
	}

	if (!parse_maybe_string (uri_value, &uri, error) ||
	    !parse_maybe_string (filename_value, &filename, error) ||
	    !parse_maybe_string (params_value, &params, error) ||
	    !parse_maybe_string (name_value, &name, error))
		return NULL;

	n_fields = g_variant_n_children (fields_value);
	if (n_fields > EV_SANDBOX_MAX_LIST_LENGTH) {
		set_invalid (error, "link action");
		return NULL;
	}
	for (i = 0; i < n_fields; i++) {
		const gchar *field;
		gsize length;

		g_variant_get_child (fields_value, i, "&s", &field);
		length = strlen (field);
		if (length > EV_SANDBOX_MAX_STRING_LENGTH) {
			g_list_free_full (fields, g_free);
			set_invalid (error, "string");
			return NULL;
		}
		fields = g_list_prepend (fields, g_strndup (field, length));
	}
	fields = g_list_reverse (fields);

	if (!link_layers_parse (show_value, &show, error) ||
	    !link_layers_parse (hide_value, &hide, error) ||
	    !link_layers_parse (toggle_value, &toggle, error)) {
		g_list_free_full (fields, g_free);
		g_list_free_full (show, g_object_unref);
		g_list_free_full (hide, g_object_unref);
		return NULL;
	}

	/* Takes the lists of fields and layers */
	return g_object_new (EV_TYPE_LINK_ACTION,
			     "type", type,
			     "dest", dest,
			     "uri", uri,
			     "filename", filename,
			     "params", params,
			     "name", name,
			     "reset-fields", fields,
			     "exclude-reset-fields", exclude,
			     "show-list", show,
			     "hide-list", hide,
			     "toggle-list", toggle,
			     NULL);
}

/**
 * _ev_sandbox_link_serialize:
 * @layers: (nullable): where the layers of a layers-state link are
 *   kept, see _ev_sandbox_layers_add(); without it, they are left out
 */
GVariant *
_ev_sandbox_link_serialize (EvLink              *link,
			    EvSandboxLayerTable *layers)
{
	EvLinkAction *action = ev_link_get_action (link);

	return g_variant_new ("(@as@a" EV_SANDBOX_LINK_ACTION_TYPE ")",
			      new_maybe_string (ev_link_get_title (link)),
			      _ev_sandbox_optional_new (EV_SANDBOX_LINK_ACTION_TYPE,
							action != NULL ? link_action_serialize (action, layers) : NULL));
}

/**
 * _ev_sandbox_link_parse:
 * @with_layers: whether the document has layers, which layers-state
 *   links need
 */
EvLink *
_ev_sandbox_link_parse (GVariant  *value,
			gint       n_pages,
			gboolean   with_layers,
			GError   **error)
{
	g_autoptr(GVariant) title_value = NULL;
	g_autoptr(GVariant) action_value = NULL;
	g_autoptr(GVariant) action_child = NULL;
	g_autoptr(EvLinkAction) action = NULL;
	g_autofree gchar *title = NULL;

	g_variant_get (value, "(@as@a" EV_SANDBOX_LINK_ACTION_TYPE ")",
		       &title_value, &action_value);

	if (!parse_maybe_string (title_value, &title, error))
		return NULL;

	if (!_ev_sandbox_optional_get (action_value, &action_child, error))
		return NULL;
	if (action_child != NULL) {
		action = link_action_parse (action_child, n_pages, with_layers, error);
		if (action == NULL)
			return NULL;
	}

	return ev_link_new (title, action);
}

gboolean
_ev_sandbox_rectangle_parse (GVariant     *value,
			     EvRectangle  *rectangle,
			     GError      **error)
{
	g_variant_get (value, EV_SANDBOX_RECTANGLE_TYPE,
		       &rectangle->x1, &rectangle->y1, &rectangle->x2, &rectangle->y2);

	if (!is_valid_coordinate (rectangle->x1) || !is_valid_coordinate (rectangle->y1) ||
	    !is_valid_coordinate (rectangle->x2) || !is_valid_coordinate (rectangle->y2))
		return set_invalid (error, "rectangle");

	return TRUE;
}

/**
 * _ev_sandbox_source_link_serialize:
 * @link: (nullable): the result of a SyncTeX backward search
 *
 * Returns: an optional %EV_SANDBOX_SOURCE_LINK_TYPE
 */
GVariant *
_ev_sandbox_source_link_serialize (EvSourceLink *link)
{
	return _ev_sandbox_optional_new (EV_SANDBOX_SOURCE_LINK_TYPE,
					 link != NULL ?
					 g_variant_new ("(^ayii)", link->filename, link->line, link->col) :
					 NULL);
}

/* The file name is a byte string, as in the SyncTeX file */
gboolean
_ev_sandbox_source_link_parse (GVariant      *value,
			       EvSourceLink **link,
			       GError       **error)
{
	g_autoptr(GVariant) child = NULL;
	g_autoptr(GVariant) bytes = NULL;
	g_autofree gchar *filename = NULL;
	gint32 line, column;

	*link = NULL;
	if (!_ev_sandbox_optional_get (value, &child, error))
		return FALSE;
	if (child == NULL)
		return TRUE;

	g_variant_get (child, "(@ayii)", &bytes, &line, &column);
	if (!parse_bytestring (bytes, &filename, error))
		return FALSE;
	if (*filename == '\0' || line < 0 || column < -1)
		return set_invalid (error, "source link");

	*link = ev_source_link_new (filename, line, column);
	return TRUE;
}

/**
 * _ev_sandbox_synctex_mapping_serialize:
 * @mapping: (nullable): the result of a SyncTeX forward search
 *
 * Returns: an optional %EV_SANDBOX_SYNCTEX_MAPPING_TYPE
 */
GVariant *
_ev_sandbox_synctex_mapping_serialize (EvMapping *mapping)
{
	return _ev_sandbox_optional_new (EV_SANDBOX_SYNCTEX_MAPPING_TYPE,
					 mapping != NULL ?
					 g_variant_new ("(i(dddd))", GPOINTER_TO_INT (mapping->data),
							mapping->area.x1, mapping->area.y1,
							mapping->area.x2, mapping->area.y2) :
					 NULL);
}

/* The page index is in mapping->data, as ev_document_synctex_forward_search() */
gboolean
_ev_sandbox_synctex_mapping_parse (GVariant   *value,
				   gint        n_pages,
				   EvMapping **mapping,
				   GError    **error)
{
	g_autoptr(GVariant) child = NULL;
	g_autoptr(GVariant) area = NULL;
	EvRectangle rectangle;
	gint32 page;

	*mapping = NULL;
	if (!_ev_sandbox_optional_get (value, &child, error))
		return FALSE;
	if (child == NULL)
		return TRUE;

	g_variant_get (child, "(i@" EV_SANDBOX_RECTANGLE_TYPE ")", &page, &area);
	if (page < 0 || page >= n_pages)
		return set_invalid (error, "page");
	if (!_ev_sandbox_rectangle_parse (area, &rectangle, error))
		return FALSE;

	*mapping = g_new (EvMapping, 1);
	(*mapping)->area = rectangle;
	(*mapping)->data = GINT_TO_POINTER (page);
	return TRUE;
}

static GVariant *
new_maybe_datetime (GDateTime *datetime)
{
	g_autofree gchar *iso = datetime != NULL ? g_date_time_format_iso8601 (datetime) : NULL;

	return _ev_sandbox_optional_new ("s", iso != NULL ? g_variant_new_string (iso) : NULL);
}

/* A date that does not parse is left out, as in the document info */
static gboolean
parse_maybe_datetime (GVariant   *maybe,
		      GDateTime **datetime,
		      GError    **error)
{
	g_autofree gchar *iso = NULL;

	*datetime = NULL;
	if (!parse_maybe_string (maybe, &iso, error))
		return FALSE;
	if (iso != NULL && strlen (iso) <= 64)
		*datetime = g_date_time_new_from_iso8601 (iso, NULL);

	return TRUE;
}

/**
 * _ev_sandbox_attachment_serialize:
 * @attachment: an attachment
 * @size: the size of its data
 *
 * Returns: an %EV_SANDBOX_ATTACHMENT_TYPE
 */
GVariant *
_ev_sandbox_attachment_serialize (EvAttachment *attachment,
				  gsize         size)
{
	const gchar *name = ev_attachment_get_name (attachment);
	g_autofree gchar *valid = g_utf8_make_valid (name != NULL ? name : "", -1);

	return g_variant_new ("(s@as@as@ast)", valid,
			      new_maybe_string (ev_attachment_get_description (attachment)),
			      new_maybe_datetime (ev_attachment_get_modification_datetime (attachment)),
			      new_maybe_datetime (ev_attachment_get_creation_datetime (attachment)),
			      (guint64) size);
}

/* The data of the attachment starts at @offset of @data, the size of
 * every attachment was checked */
static EvAttachment *
attachment_parse (GVariant      *value,
		  const guint8  *data,
		  gsize         *offset,
		  GError       **error)
{
	EvAttachment *attachment;
	g_autoptr(GVariant) description_value = NULL;
	g_autoptr(GVariant) mtime_value = NULL;
	g_autoptr(GVariant) ctime_value = NULL;
	g_autoptr(GDateTime) mtime = NULL;
	g_autoptr(GDateTime) ctime = NULL;
	g_autofree gchar *description = NULL;
	const gchar *name;
	guint64 size;

	g_variant_get (value, "(&s@as@as@ast)", &name, &description_value,
		       &mtime_value, &ctime_value, &size);
	if (strlen (name) > EV_SANDBOX_MAX_STRING_LENGTH) {
		set_invalid (error, "attachment name");
		return NULL;
	}
	if (!parse_maybe_string (description_value, &description, error) ||
	    !parse_maybe_datetime (mtime_value, &mtime, error) ||
	    !parse_maybe_datetime (ctime_value, &ctime, error))
		return NULL;

	attachment = ev_attachment_new (name, description, mtime, ctime, size,
					size > 0 ? g_memdup2 (data + *offset, size) : NULL);
	*offset += size;

	return attachment;
}

/**
 * _ev_sandbox_attachments_parse:
 * @value: an array of %EV_SANDBOX_ATTACHMENT_TYPE
 * @fd: a sealed memfd with the data of the attachments, one after the
 *   other
 * @attachments: (out) (transfer full): a list of #EvAttachment
 *
 * Viewer side: the sizes must add up to the size of @fd, within
 * %EV_SANDBOX_MAX_ATTACHMENTS_SIZE.  @fd is not consumed.
 */
gboolean
_ev_sandbox_attachments_parse (GVariant  *value,
			       gint       fd,
			       GList    **attachments,
			       GError   **error)
{
	g_autoptr(GBytes) bytes = NULL;
	const guint8 *data;
	guint64 total = 0;
	gsize n, i, offset = 0;

	*attachments = NULL;

	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_ATTACHMENTS)
		return set_invalid (error, "number of attachments");

	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (value, i);
		guint64 size;

		g_variant_get_child (child, 4, "t", &size);
		if (size > EV_SANDBOX_MAX_ATTACHMENTS_SIZE - total)
			return set_invalid (error, "size of attachments");
		total += size;
	}

	bytes = _ev_sandbox_memfd_map (fd, total, error);
	if (bytes == NULL)
		return FALSE;

	data = g_bytes_get_data (bytes, NULL);
	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (value, i);
		EvAttachment *attachment;

		attachment = attachment_parse (child, data, &offset, error);
		if (attachment == NULL) {
			g_list_free_full (g_steal_pointer (attachments), g_object_unref);
			return FALSE;
		}

		*attachments = g_list_prepend (*attachments, attachment);
	}
	*attachments = g_list_reverse (*attachments);

	return TRUE;
}

/**
 * _ev_sandbox_region_serialize:
 * @region: (nullable): a region
 *
 * Returns: an %EV_SANDBOX_REGION_TYPE, empty for %NULL
 */
GVariant *
_ev_sandbox_region_serialize (cairo_region_t *region)
{
	g_autofree cairo_rectangle_int_t *rectangles = NULL;
	gint i, n;

	n = region != NULL ? MIN (cairo_region_num_rectangles (region), EV_SANDBOX_MAX_RECTANGLES) : 0;
	rectangles = g_new (cairo_rectangle_int_t, MAX (n, 1));
	for (i = 0; i < n; i++)
		cairo_region_get_rectangle (region, i, &rectangles[i]);

	return g_variant_new_fixed_array (G_VARIANT_TYPE ("(iiii)"), rectangles, n,
					  sizeof (cairo_rectangle_int_t));
}

cairo_region_t *
_ev_sandbox_region_parse (GVariant  *value,
			  GError   **error)
{
	const cairo_rectangle_int_t *rectangles;
	gsize i, n;

	/* (iiii) has the layout of cairo_rectangle_int_t */
	G_STATIC_ASSERT (sizeof (cairo_rectangle_int_t) == 4 * sizeof (gint32));

	rectangles = g_variant_get_fixed_array (value, &n, sizeof (cairo_rectangle_int_t));
	if (n > EV_SANDBOX_MAX_RECTANGLES) {
		set_invalid (error, "region");
		return NULL;
	}

	for (i = 0; i < n; i++) {
		const cairo_rectangle_int_t *r = &rectangles[i];

		if (r->x < -EV_SANDBOX_MAX_REGION_COORDINATE || r->x > EV_SANDBOX_MAX_REGION_COORDINATE ||
		    r->y < -EV_SANDBOX_MAX_REGION_COORDINATE || r->y > EV_SANDBOX_MAX_REGION_COORDINATE ||
		    r->width < 0 || r->width > EV_SANDBOX_MAX_REGION_COORDINATE ||
		    r->height < 0 || r->height > EV_SANDBOX_MAX_REGION_COORDINATE) {
			set_invalid (error, "region");
			return NULL;
		}
	}

	return cairo_region_create_rectangles (rectangles, n);
}

/**
 * _ev_sandbox_rectangles_parse:
 * @value: an %EV_SANDBOX_RECTANGLES_TYPE
 * @areas: (out) (transfer full): the rectangles, allocated with g_new()
 *   as the backends do, or %NULL if there are none
 */
gboolean
_ev_sandbox_rectangles_parse (GVariant     *value,
			      EvRectangle **areas,
			      guint        *n_areas,
			      GError      **error)
{
	const EvRectangle *rectangles;
	gsize i, n;

	G_STATIC_ASSERT (sizeof (EvRectangle) == 4 * sizeof (gdouble));

	*areas = NULL;
	*n_areas = 0;

	rectangles = g_variant_get_fixed_array (value, &n, sizeof (gdouble));
	if (n % 4 != 0 || n / 4 > EV_SANDBOX_MAX_RECTANGLES)
		return set_invalid (error, "rectangles");
	n /= 4;
	if (n == 0)
		return TRUE;

	for (i = 0; i < n; i++) {
		const EvRectangle *r = &rectangles[i];

		if (!is_valid_coordinate (r->x1) || !is_valid_coordinate (r->y1) ||
		    !is_valid_coordinate (r->x2) || !is_valid_coordinate (r->y2))
			return set_invalid (error, "rectangle");
	}

	*areas = g_memdup2 (rectangles, n * sizeof (EvRectangle));
	*n_areas = n;

	return TRUE;
}

/*
 * The attributes that backends set (the PDF backend: family, size,
 * underline, foreground), and a few more; others are left out.
 */
GVariant *
_ev_sandbox_text_attrs_serialize (PangoAttrList *attrs)
{
	GVariantBuilder builder;
	GSList *list, *l;
	guint n = 0;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_TEXT_ATTR_TYPE));
	list = attrs != NULL ? pango_attr_list_get_attributes (attrs) : NULL;
	for (l = list; l != NULL; l = l->next) {
		PangoAttribute *attr = l->data;
		const gchar *type = NULL;
		GVariant *value = NULL;

		switch (attr->klass->type) {
		case PANGO_ATTR_FAMILY: {
			g_autofree gchar *family = g_utf8_make_valid (((PangoAttrString *) attr)->value, -1);

			type = "family";
			value = g_variant_new_string (family);
			break;
		}
		case PANGO_ATTR_SIZE:
			type = "size";
			value = g_variant_new_int32 (((PangoAttrSize *) attr)->size);
			break;
		case PANGO_ATTR_UNDERLINE:
			type = "underline";
			value = g_variant_new_int32 (((PangoAttrInt *) attr)->value);
			break;
		case PANGO_ATTR_WEIGHT:
			type = "weight";
			value = g_variant_new_int32 (((PangoAttrInt *) attr)->value);
			break;
		case PANGO_ATTR_STYLE:
			type = "style";
			value = g_variant_new_int32 (((PangoAttrInt *) attr)->value);
			break;
		case PANGO_ATTR_FOREGROUND: {
			PangoColor *color = &((PangoAttrColor *) attr)->color;

			type = "foreground";
			value = g_variant_new ("(qqq)", color->red, color->green, color->blue);
			break;
		}
		default:
			break;
		}

		if (type != NULL && n++ < EV_SANDBOX_MAX_RECTANGLES)
			g_variant_builder_add (&builder, EV_SANDBOX_TEXT_ATTR_TYPE,
					       attr->start_index, attr->end_index, type, value);
		else if (value != NULL)
			g_variant_unref (g_variant_ref_sink (value));
	}
	g_slist_free_full (list, (GDestroyNotify) pango_attribute_destroy);

	return g_variant_builder_end (&builder);
}

static PangoAttribute *
text_attr_parse (const gchar *type,
		 GVariant    *value)
{
	gint32 i;

	if (g_str_equal (type, "family") && g_variant_is_of_type (value, G_VARIANT_TYPE_STRING)) {
		gsize length;
		const gchar *family = g_variant_get_string (value, &length);

		return length <= EV_SANDBOX_MAX_NAME_LENGTH ? pango_attr_family_new (family) : NULL;
	}

	if (g_str_equal (type, "foreground") && g_variant_is_of_type (value, G_VARIANT_TYPE ("(qqq)"))) {
		guint16 red, green, blue;

		g_variant_get (value, "(qqq)", &red, &green, &blue);
		return pango_attr_foreground_new (red, green, blue);
	}

	if (!g_variant_is_of_type (value, G_VARIANT_TYPE_INT32))
		return NULL;

	i = g_variant_get_int32 (value);
	if (g_str_equal (type, "size") && i >= 0)
		return pango_attr_size_new (i);
	if (g_str_equal (type, "underline") && i >= PANGO_UNDERLINE_NONE && i <= PANGO_UNDERLINE_ERROR_LINE)
		return pango_attr_underline_new (i);
	if (g_str_equal (type, "weight") && i >= PANGO_WEIGHT_THIN && i <= PANGO_WEIGHT_ULTRAHEAVY)
		return pango_attr_weight_new (i);
	if (g_str_equal (type, "style") && i >= PANGO_STYLE_NORMAL && i <= PANGO_STYLE_ITALIC)
		return pango_attr_style_new (i);

	return NULL;
}

/* Refused as a whole if any attribute fails the checks, or ends past
 * @n_bytes, the length of the page's text */
PangoAttrList *
_ev_sandbox_text_attrs_parse (GVariant  *value,
			      guint      n_bytes,
			      GError   **error)
{
	PangoAttrList *attrs;
	gsize i, n;

	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_RECTANGLES) {
		set_invalid (error, "text attributes");
		return NULL;
	}

	attrs = pango_attr_list_new ();
	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) attr_value = NULL;
		PangoAttribute *attr;
		const gchar *type;
		guint32 start, end;

		g_variant_get_child (value, i, "(uu&sv)", &start, &end, &type, &attr_value);
		attr = start <= end && end <= n_bytes ? text_attr_parse (type, attr_value) : NULL;
		if (attr == NULL) {
			pango_attr_list_unref (attrs);
			set_invalid (error, "text attribute");
			return NULL;
		}

		attr->start_index = start;
		attr->end_index = end;
		pango_attr_list_insert (attrs, attr);
	}

	return attrs;
}

#define INFO_FIELDS_MASK ((EV_DOCUMENT_INFO_CONTAINS_JS << 1) - 1)

static void
add_info_string (GVariantBuilder *builder,
		 const gchar     *key,
		 const gchar     *value)
{
	g_autofree gchar *valid = NULL;

	if (value == NULL)
		return;

	valid = g_utf8_make_valid (value, -1);
	g_variant_builder_add (builder, "{sv}", key, g_variant_new_string (valid));
}

static void
add_info_datetime (GVariantBuilder *builder,
		   const gchar     *key,
		   GDateTime       *datetime)
{
	g_autofree gchar *iso = NULL;

	if (datetime == NULL)
		return;

	iso = g_date_time_format_iso8601 (datetime);
	if (iso != NULL)
		g_variant_builder_add (builder, "{sv}", key, g_variant_new_string (iso));
}

/* Helper side: only the fields in fields_mask */
GVariant *
_ev_sandbox_document_info_serialize (EvDocumentInfo *info)
{
	GVariantBuilder builder;
	guint mask = info->fields_mask;

	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&builder, "{sv}", "fields-mask",
			       g_variant_new_uint32 (mask & INFO_FIELDS_MASK));
	if (mask & EV_DOCUMENT_INFO_TITLE)
		add_info_string (&builder, "title", info->title);
	if (mask & EV_DOCUMENT_INFO_FORMAT)
		add_info_string (&builder, "format", info->format);
	if (mask & EV_DOCUMENT_INFO_AUTHOR)
		add_info_string (&builder, "author", info->author);
	if (mask & EV_DOCUMENT_INFO_SUBJECT)
		add_info_string (&builder, "subject", info->subject);
	if (mask & EV_DOCUMENT_INFO_KEYWORDS)
		add_info_string (&builder, "keywords", info->keywords);
	if (mask & EV_DOCUMENT_INFO_CREATOR)
		add_info_string (&builder, "creator", info->creator);
	if (mask & EV_DOCUMENT_INFO_PRODUCER)
		add_info_string (&builder, "producer", info->producer);
	if (mask & EV_DOCUMENT_INFO_LINEARIZED)
		add_info_string (&builder, "linearized", info->linearized);
	if (mask & EV_DOCUMENT_INFO_SECURITY)
		add_info_string (&builder, "security", info->security);
	if (mask & EV_DOCUMENT_INFO_CREATION_DATETIME)
		add_info_datetime (&builder, "created", ev_document_info_get_created_datetime (info));
	if (mask & EV_DOCUMENT_INFO_MOD_DATETIME)
		add_info_datetime (&builder, "modified", ev_document_info_get_modified_datetime (info));
	if (mask & EV_DOCUMENT_INFO_N_PAGES)
		g_variant_builder_add (&builder, "{sv}", "n-pages", g_variant_new_int32 (info->n_pages));
	if (mask & EV_DOCUMENT_INFO_LAYOUT)
		g_variant_builder_add (&builder, "{sv}", "layout", g_variant_new_uint32 (info->layout));
	if (mask & EV_DOCUMENT_INFO_START_MODE)
		g_variant_builder_add (&builder, "{sv}", "mode", g_variant_new_uint32 (info->mode));
	if (mask & EV_DOCUMENT_INFO_UI_HINTS)
		g_variant_builder_add (&builder, "{sv}", "ui-hints", g_variant_new_uint32 (info->ui_hints));
	if (mask & EV_DOCUMENT_INFO_PERMISSIONS)
		g_variant_builder_add (&builder, "{sv}", "permissions", g_variant_new_uint32 (info->permissions));
	if (mask & EV_DOCUMENT_INFO_PAPER_SIZE)
		g_variant_builder_add (&builder, "{sv}", "paper-size",
				       g_variant_new ("(dd)", info->paper_width, info->paper_height));
	if (mask & EV_DOCUMENT_INFO_CONTAINS_JS)
		g_variant_builder_add (&builder, "{sv}", "contains-js", g_variant_new_uint32 (info->contains_js));
	if ((mask & EV_DOCUMENT_INFO_LICENSE) && info->license != NULL) {
		EvDocumentLicense *license = info->license;
		g_autofree gchar *text = g_utf8_make_valid (license->text != NULL ? license->text : "", -1);
		g_autofree gchar *uri = g_utf8_make_valid (license->uri != NULL ? license->uri : "", -1);
		g_autofree gchar *web = g_utf8_make_valid (license->web_statement != NULL ? license->web_statement : "", -1);

		g_variant_builder_add (&builder, "{sv}", "license",
				       g_variant_new ("(@as@as@as)",
						      _ev_sandbox_optional_new ("s", license->text != NULL ? g_variant_new_string (text) : NULL),
						      _ev_sandbox_optional_new ("s", license->uri != NULL ? g_variant_new_string (uri) : NULL),
						      _ev_sandbox_optional_new ("s", license->web_statement != NULL ? g_variant_new_string (web) : NULL)));
	}

	return g_variant_builder_end (&builder);
}

/* A field in the sent mask without a value keeps its bit, as in-process */
static gchar *
lookup_info_string (GVariant    *dict,
		    const gchar *key,
		    guint        sent,
		    guint       *mask,
		    guint        field)
{
	g_autoptr(GVariant) value = NULL;
	gsize length;

	if (!(sent & field))
		return NULL;

	value = g_variant_lookup_value (dict, key, NULL);
	if (value == NULL) {
		*mask |= field;
		return NULL;
	}

	if (!g_variant_is_of_type (value, G_VARIANT_TYPE_STRING))
		return NULL;
	g_variant_get_string (value, &length);
	if (length > EV_SANDBOX_MAX_STRING_LENGTH)
		return NULL;

	*mask |= field;
	return g_variant_dup_string (value, NULL);
}

static gboolean
lookup_info_uint (GVariant    *dict,
		  const gchar *key,
		  guint32      max,
		  guint32     *value)
{
	return g_variant_lookup (dict, key, "u", value) && *value <= max;
}

static GDateTime *
lookup_info_datetime (GVariant    *dict,
		      const gchar *key)
{
	const gchar *value;

	if (!g_variant_lookup (dict, key, "&s", &value) || strlen (value) > 64)
		return NULL;

	return g_date_time_new_from_iso8601 (value, NULL);
}

/*
 * Viewer side: a field that fails the checks is left out (it is not
 * in fields_mask), as if the document did not have it.
 */
EvDocumentInfo *
_ev_sandbox_document_info_parse (GVariant *dict)
{
	EvDocumentInfo *info = ev_document_info_new ();
	g_autoptr(GVariant) license = NULL;
	GDateTime *datetime;
	gdouble width, height;
	guint32 value, sent = 0;
	gint32 n_pages;

	if (g_variant_lookup (dict, "fields-mask", "u", &sent))
		sent &= INFO_FIELDS_MASK;

	info->title = lookup_info_string (dict, "title", sent, &info->fields_mask, EV_DOCUMENT_INFO_TITLE);
	info->format = lookup_info_string (dict, "format", sent, &info->fields_mask, EV_DOCUMENT_INFO_FORMAT);
	info->author = lookup_info_string (dict, "author", sent, &info->fields_mask, EV_DOCUMENT_INFO_AUTHOR);
	info->subject = lookup_info_string (dict, "subject", sent, &info->fields_mask, EV_DOCUMENT_INFO_SUBJECT);
	info->keywords = lookup_info_string (dict, "keywords", sent, &info->fields_mask, EV_DOCUMENT_INFO_KEYWORDS);
	info->creator = lookup_info_string (dict, "creator", sent, &info->fields_mask, EV_DOCUMENT_INFO_CREATOR);
	info->producer = lookup_info_string (dict, "producer", sent, &info->fields_mask, EV_DOCUMENT_INFO_PRODUCER);
	info->linearized = lookup_info_string (dict, "linearized", sent, &info->fields_mask, EV_DOCUMENT_INFO_LINEARIZED);
	info->security = lookup_info_string (dict, "security", sent, &info->fields_mask, EV_DOCUMENT_INFO_SECURITY);

	datetime = (sent & EV_DOCUMENT_INFO_CREATION_DATETIME) ? lookup_info_datetime (dict, "created") : NULL;
	if (datetime != NULL) {
		ev_document_info_take_created_datetime (info, datetime);
		info->fields_mask |= EV_DOCUMENT_INFO_CREATION_DATETIME;
	}
	datetime = (sent & EV_DOCUMENT_INFO_MOD_DATETIME) ? lookup_info_datetime (dict, "modified") : NULL;
	if (datetime != NULL) {
		ev_document_info_take_modified_datetime (info, datetime);
		info->fields_mask |= EV_DOCUMENT_INFO_MOD_DATETIME;
	}

	if ((sent & EV_DOCUMENT_INFO_N_PAGES) && g_variant_lookup (dict, "n-pages", "i", &n_pages) &&
	    n_pages >= 0 && n_pages <= EV_SANDBOX_MAX_PAGES) {
		info->n_pages = n_pages;
		info->fields_mask |= EV_DOCUMENT_INFO_N_PAGES;
	}
	if ((sent & EV_DOCUMENT_INFO_LAYOUT) && lookup_info_uint (dict, "layout", EV_DOCUMENT_LAYOUT_TWO_PAGE_RIGHT, &value)) {
		info->layout = value;
		info->fields_mask |= EV_DOCUMENT_INFO_LAYOUT;
	}
	if ((sent & EV_DOCUMENT_INFO_START_MODE) && lookup_info_uint (dict, "mode", EV_DOCUMENT_MODE_USE_ATTACHMENTS, &value)) {
		info->mode = value;
		info->fields_mask |= EV_DOCUMENT_INFO_START_MODE;
	}
	if ((sent & EV_DOCUMENT_INFO_UI_HINTS) && lookup_info_uint (dict, "ui-hints", G_MAXUINT32, &value) &&
	    (value & ~(guint32) ((EV_DOCUMENT_UI_HINT_DIRECTION_RTL << 1) - 1)) == 0) {
		info->ui_hints = value;
		info->fields_mask |= EV_DOCUMENT_INFO_UI_HINTS;
	}
	if ((sent & EV_DOCUMENT_INFO_PERMISSIONS) && lookup_info_uint (dict, "permissions", G_MAXUINT32, &value) &&
	    (value & ~(guint32) EV_DOCUMENT_PERMISSIONS_FULL) == 0) {
		info->permissions = value;
		info->fields_mask |= EV_DOCUMENT_INFO_PERMISSIONS;
	}
	if ((sent & EV_DOCUMENT_INFO_CONTAINS_JS) && lookup_info_uint (dict, "contains-js", EV_DOCUMENT_CONTAINS_JS_YES, &value)) {
		info->contains_js = value;
		info->fields_mask |= EV_DOCUMENT_INFO_CONTAINS_JS;
	}
	if ((sent & EV_DOCUMENT_INFO_PAPER_SIZE) &&
	    g_variant_lookup (dict, "paper-size", "(dd)", &width, &height) &&
	    is_valid_coordinate (width) && is_valid_coordinate (height) &&
	    width >= 0 && height >= 0) {
		info->paper_width = width;
		info->paper_height = height;
		info->fields_mask |= EV_DOCUMENT_INFO_PAPER_SIZE;
	}

	license = (sent & EV_DOCUMENT_INFO_LICENSE) ?
		g_variant_lookup_value (dict, "license", G_VARIANT_TYPE ("(asasas)")) : NULL;
	if (license != NULL) {
		g_autoptr(GVariant) text = NULL, uri = NULL, web = NULL;
		EvDocumentLicense *l = ev_document_license_new ();

		g_variant_get (license, "(@as@as@as)", &text, &uri, &web);
		if (parse_maybe_string (text, &l->text, NULL) &&
		    parse_maybe_string (uri, &l->uri, NULL) &&
		    parse_maybe_string (web, &l->web_statement, NULL)) {
			info->license = l;
			info->fields_mask |= EV_DOCUMENT_INFO_LICENSE;
		} else {
			ev_document_license_free (l);
		}
	}

	return info;
}

GVariant *
_ev_sandbox_link_mapping_serialize (EvMappingList       *mapping_list,
				    EvSandboxLayerTable *layers)
{
	GVariantBuilder builder;
	GList *l;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LINK_MAPPING_TYPE));
	for (l = mapping_list != NULL ? ev_mapping_list_get_list (mapping_list) : NULL; l != NULL; l = l->next) {
		EvMapping *mapping = l->data;

		if (!EV_IS_LINK (mapping->data))
			continue;
		g_variant_builder_add (&builder, "((dddd)@" EV_SANDBOX_LINK_TYPE ")",
				       mapping->area.x1, mapping->area.y1,
				       mapping->area.x2, mapping->area.y2,
				       _ev_sandbox_link_serialize (mapping->data, layers));
	}

	return g_variant_builder_end (&builder);
}

/**
 * _ev_sandbox_link_mapping_parse:
 * @value: an array of %EV_SANDBOX_LINK_MAPPING_TYPE
 *
 * A link that fails the checks is left out, with a debug message, as a
 * broken link would not work in-process either; a list that is too
 * long is refused.
 */
EvMappingList *
_ev_sandbox_link_mapping_parse (GVariant  *value,
				guint      page,
				gint       n_pages,
				gboolean   with_layers,
				GError   **error)
{
	GList *list = NULL;
	gsize i, n;

	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_LIST_LENGTH) {
		set_invalid (error, "link list");
		return NULL;
	}

	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (value, i);
		g_autoptr(GVariant) area = NULL;
		g_autoptr(GVariant) link_value = NULL;
		g_autoptr(GError) link_error = NULL;
		EvRectangle rectangle;
		EvMapping *mapping;
		EvLink *link;

		g_variant_get (child, "(@(dddd)@" EV_SANDBOX_LINK_TYPE ")", &area, &link_value);
		if (!_ev_sandbox_rectangle_parse (area, &rectangle, &link_error) ||
		    (link = _ev_sandbox_link_parse (link_value, n_pages, with_layers, &link_error)) == NULL) {
			g_debug ("Link %" G_GSIZE_FORMAT " of page %u left out: %s",
				 i, page, link_error->message);
			continue;
		}

		mapping = g_new (EvMapping, 1);
		mapping->area = rectangle;
		mapping->data = link;
		list = g_list_prepend (list, mapping);
	}

	return ev_mapping_list_new (page, g_list_reverse (list), g_object_unref);
}

GVariant *
_ev_sandbox_image_mapping_serialize (EvMappingList *mapping_list)
{
	GVariantBuilder builder;
	GList *l;

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_IMAGE_MAPPING_TYPE));
	for (l = mapping_list != NULL ? ev_mapping_list_get_list (mapping_list) : NULL; l != NULL; l = l->next) {
		EvMapping *mapping = l->data;

		if (!EV_IS_IMAGE (mapping->data))
			continue;
		g_variant_builder_add (&builder, EV_SANDBOX_IMAGE_MAPPING_TYPE,
				       ev_image_get_id (mapping->data),
				       mapping->area.x1, mapping->area.y1,
				       mapping->area.x2, mapping->area.y2);
	}

	return g_variant_builder_end (&builder);
}

/**
 * _ev_sandbox_image_mapping_parse:
 * @value: an array of %EV_SANDBOX_IMAGE_MAPPING_TYPE
 *
 * Images of @page, which keep the id that the helper gave them.  As
 * for links, an image whose area fails the checks is left out; a list
 * that is too long is refused.
 */
EvMappingList *
_ev_sandbox_image_mapping_parse (GVariant  *value,
				 guint      page,
				 GError   **error)
{
	GList *list = NULL;
	gsize i, n;

	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_LIST_LENGTH) {
		set_invalid (error, "image list");
		return NULL;
	}

	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (value, i);
		g_autoptr(GVariant) area = NULL;
		g_autoptr(GError) image_error = NULL;
		EvRectangle rectangle;
		EvMapping *mapping;
		gint32 id;

		g_variant_get (child, "(i@(dddd))", &id, &area);
		if (!_ev_sandbox_rectangle_parse (area, &rectangle, &image_error)) {
			g_debug ("Image %" G_GSIZE_FORMAT " of page %u left out: %s",
				 i, page, image_error->message);
			continue;
		}

		mapping = g_new (EvMapping, 1);
		mapping->area = rectangle;
		mapping->data = ev_image_new (page, id);
		list = g_list_prepend (list, mapping);
	}

	return ev_mapping_list_new (page, g_list_reverse (list), g_object_unref);
}

static gint
get_named_page (EvLink                *link,
		EvSandboxFindLinkPage  find_link_page,
		gpointer               user_data)
{
	EvLinkAction *action = link != NULL ? ev_link_get_action (link) : NULL;
	EvLinkDest *dest = action != NULL ? ev_link_action_get_dest (action) : NULL;

	if (dest == NULL || ev_link_action_get_action_type (action) != EV_LINK_ACTION_TYPE_GOTO_DEST ||
	    ev_link_dest_get_dest_type (dest) != EV_LINK_DEST_TYPE_NAMED ||
	    ev_link_dest_get_named_dest (dest) == NULL)
		return -2;

	return find_link_page (ev_link_dest_get_named_dest (dest), user_data);
}

static void
serialize_outline_level (GListModel            *model,
			 guint                  depth,
			 GVariantBuilder       *builder,
			 guint                 *n_items,
			 EvSandboxLayerTable   *layers,
			 EvSandboxFindLinkPage  find_link_page,
			 gpointer               user_data)
{
	guint i, n = g_list_model_get_n_items (model);

	for (i = 0; i < n; i++) {
		g_autoptr(EvOutlineItem) item = g_list_model_get_item (model, i);
		EvLink *link = ev_outline_item_get_link (item);
		GListModel *children = ev_outline_item_get_children (item);

		if (*n_items >= EV_SANDBOX_MAX_OUTLINE_ITEMS)
			return;

		g_variant_builder_add (builder, "(u@asb@a" EV_SANDBOX_LINK_TYPE "i)",
				       depth,
				       new_maybe_string (ev_outline_item_get_title (item)),
				       ev_outline_item_get_expand (item),
				       _ev_sandbox_optional_new (EV_SANDBOX_LINK_TYPE,
								 EV_IS_LINK (link) ? _ev_sandbox_link_serialize (link, layers) : NULL),
				       get_named_page (EV_IS_LINK (link) ? link : NULL,
						       find_link_page, user_data));
		(*n_items)++;

		/* Deeper items are left out, as the viewer would refuse them */
		if (children != NULL && depth < EV_SANDBOX_MAX_OUTLINE_DEPTH)
			serialize_outline_level (children, depth + 1, builder, n_items,
						 layers, find_link_page, user_data);
	}
}

/**
 * _ev_sandbox_links_model_serialize:
 * @model: (nullable): a model from ev_document_links_get_links_model()
 * @layers: see _ev_sandbox_link_serialize()
 * @find_link_page: resolves named destinations, so that the viewer
 *   does not ask for each item
 *
 * Returns: an optional array of %EV_SANDBOX_OUTLINE_ITEM_TYPE, the
 *   items in depth-first order
 */
GVariant *
_ev_sandbox_links_model_serialize (GListModel            *model,
				   EvSandboxLayerTable   *layers,
				   EvSandboxFindLinkPage  find_link_page,
				   gpointer               user_data)
{
	GVariantBuilder builder;
	guint n_items = 0;

	if (model == NULL)
		return _ev_sandbox_optional_new ("a" EV_SANDBOX_OUTLINE_ITEM_TYPE, NULL);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_OUTLINE_ITEM_TYPE));
	serialize_outline_level (model, 0, &builder, &n_items, layers, find_link_page, user_data);

	return _ev_sandbox_optional_new ("a" EV_SANDBOX_OUTLINE_ITEM_TYPE,
					 g_variant_builder_end (&builder));
}

/* The depth of the item after @i, or 0 if it is the last one */
static guint32
get_next_depth (GVariant *items,
		gsize     i)
{
	g_autoptr(GVariant) next = NULL;
	guint32 depth;

	if (i + 1 >= g_variant_n_children (items))
		return 0;

	next = g_variant_get_child_value (items, i + 1);
	g_variant_get_child (next, 0, "u", &depth);

	return depth;
}

/**
 * _ev_sandbox_links_model_parse:
 * @value: an optional array of %EV_SANDBOX_OUTLINE_ITEM_TYPE
 * @with_layers: see _ev_sandbox_link_parse()
 * @named_page: (nullable): called with the pages of named destinations
 *
 * Builds the model that ev_document_links_get_links_model() returns.
 * The tree structure is checked; an item whose link fails the checks
 * keeps its title, without the link.
 *
 * Returns: (transfer full) (nullable): the model, or %NULL without
 *   error if the document has no outline
 */
GListModel *
_ev_sandbox_links_model_parse (GVariant            *value,
			       gint                 n_pages,
			       gboolean             with_layers,
			       EvSandboxNamedPage   named_page,
			       gpointer             user_data,
			       GError             **error)
{
	g_autoptr(GVariant) items = NULL;
	/* Owned by the items that hold them, but the first */
	GListStore *stores[EV_SANDBOX_MAX_OUTLINE_DEPTH + 1];
	guint32 previous_depth = 0;
	gsize i, n;

	if (!_ev_sandbox_optional_get (value, &items, error) || items == NULL)
		return NULL;

	n = g_variant_n_children (items);
	if (n > EV_SANDBOX_MAX_OUTLINE_ITEMS) {
		set_invalid (error, "outline");
		return NULL;
	}

	stores[0] = g_list_store_new (EV_TYPE_OUTLINE_ITEM);

	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (items, i);
		g_autoptr(GVariant) title_value = NULL;
		g_autoptr(GVariant) link_value = NULL;
		g_autoptr(GVariant) link_child = NULL;
		g_autoptr(GError) link_error = NULL;
		g_autoptr(EvLink) link = NULL;
		g_autoptr(GListStore) children = NULL;
		g_autoptr(EvOutlineItem) item = NULL;
		g_autofree gchar *title = NULL;
		gboolean expand;
		guint32 depth;
		gint32 page;

		g_variant_get (child, "(u@asb@a" EV_SANDBOX_LINK_TYPE "i)",
			       &depth, &title_value, &expand, &link_value, &page);

		if (depth > EV_SANDBOX_MAX_OUTLINE_DEPTH ||
		    (i == 0 && depth != 0) || depth > previous_depth + 1 ||
		    !parse_maybe_string (title_value, &title, error)) {
			if (error != NULL && *error == NULL)
				set_invalid (error, "outline");
			g_object_unref (stores[0]);
			return NULL;
		}

		if (!_ev_sandbox_optional_get (link_value, &link_child, &link_error)) {
			g_debug ("Link of outline item %" G_GSIZE_FORMAT " left out: %s",
				 i, link_error->message);
		} else if (link_child != NULL) {
			link = _ev_sandbox_link_parse (link_child, n_pages, with_layers, &link_error);
			if (link == NULL)
				g_debug ("Link of outline item %" G_GSIZE_FORMAT " left out: %s",
					 i, link_error->message);
		}

		/* Items without children have no list of them, as in the backends */
		if (depth < EV_SANDBOX_MAX_OUTLINE_DEPTH && get_next_depth (items, i) == depth + 1) {
			children = g_list_store_new (EV_TYPE_OUTLINE_ITEM);
			stores[depth + 1] = children;
		}

		item = ev_outline_item_new (title, link, expand, G_LIST_MODEL (children));
		g_list_store_append (stores[depth], item);

		if (named_page != NULL && link != NULL && page >= -1 && page < n_pages) {
			EvLinkAction *action = ev_link_get_action (link);
			EvLinkDest *dest = action != NULL ? ev_link_action_get_dest (action) : NULL;

			if (dest != NULL &&
			    ev_link_action_get_action_type (action) == EV_LINK_ACTION_TYPE_GOTO_DEST &&
			    ev_link_dest_get_dest_type (dest) == EV_LINK_DEST_TYPE_NAMED &&
			    ev_link_dest_get_named_dest (dest) != NULL)
				named_page (ev_link_dest_get_named_dest (dest), page, user_data);
		}

		previous_depth = depth;
	}

	return G_LIST_MODEL (stores[0]);
}

static void
serialize_layers_level (GListModel          *model,
			guint                depth,
			GVariantBuilder     *builder,
			guint               *n_items,
			EvSandboxLayerTable *layers)
{
	guint i, n = g_list_model_get_n_items (model);

	for (i = 0; i < n; i++) {
		g_autoptr(EvLayerItem) item = g_list_model_get_item (model, i);
		EvLayer *layer = ev_layer_item_get_layer (item);
		GListModel *children = ev_layer_item_get_children (item);
		const gchar *title = ev_layer_item_get_title (item);
		g_autofree gchar *valid_title = NULL;
		gint32 handle = -1;

		if (*n_items >= EV_SANDBOX_MAX_LIST_LENGTH)
			return;

		if (EV_IS_LAYER (layer))
			handle = _ev_sandbox_layers_add (layers, layer);
		valid_title = g_utf8_make_valid (title != NULL ? title : "", -1);

		g_variant_builder_add (builder, EV_SANDBOX_LAYER_ITEM_TYPE,
				       depth, valid_title, handle,
				       handle != -1 && ev_layer_is_parent (layer),
				       handle != -1 ? ev_layer_get_rb_group (layer) : 0);
		(*n_items)++;

		/* Deeper items are left out, as the viewer would refuse them */
		if (children != NULL && depth < EV_SANDBOX_MAX_OUTLINE_DEPTH)
			serialize_layers_level (children, depth + 1, builder, n_items, layers);
	}
}

/**
 * _ev_sandbox_layers_model_serialize:
 * @model: (nullable): a model from ev_document_layers_get_layers()
 * @layers: where its layers are kept, see _ev_sandbox_layers_add()
 *
 * Returns: an optional array of %EV_SANDBOX_LAYER_ITEM_TYPE, the items
 *   in depth-first order
 */
GVariant *
_ev_sandbox_layers_model_serialize (GListModel          *model,
				    EvSandboxLayerTable *layers)
{
	GVariantBuilder builder;
	guint n_items = 0;

	if (model == NULL)
		return _ev_sandbox_optional_new ("a" EV_SANDBOX_LAYER_ITEM_TYPE, NULL);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_LAYER_ITEM_TYPE));
	serialize_layers_level (model, 0, &builder, &n_items, layers);

	return _ev_sandbox_optional_new ("a" EV_SANDBOX_LAYER_ITEM_TYPE,
					 g_variant_builder_end (&builder));
}

/**
 * _ev_sandbox_layers_model_parse:
 * @value: an optional array of %EV_SANDBOX_LAYER_ITEM_TYPE
 *
 * Builds the model that ev_document_layers_get_layers() returns, with
 * the layers by their handles (see _ev_sandbox_layer_get_handle()).
 *
 * Returns: (transfer full) (nullable): the model, or %NULL without
 *   error if the document has no layers
 */
GListModel *
_ev_sandbox_layers_model_parse (GVariant  *value,
				GError   **error)
{
	g_autoptr(GVariant) items = NULL;
	/* Owned by the items that hold them, but the first */
	GListStore *stores[EV_SANDBOX_MAX_OUTLINE_DEPTH + 1];
	guint32 previous_depth = 0;
	gsize i, n;

	if (!_ev_sandbox_optional_get (value, &items, error) || items == NULL)
		return NULL;

	n = g_variant_n_children (items);
	if (n > EV_SANDBOX_MAX_LIST_LENGTH) {
		set_invalid (error, "layers");
		return NULL;
	}

	stores[0] = g_list_store_new (EV_TYPE_LAYER_ITEM);

	for (i = 0; i < n; i++) {
		g_autoptr(EvLayer) layer = NULL;
		g_autoptr(GListStore) children = NULL;
		g_autoptr(EvLayerItem) item = NULL;
		const gchar *title;
		gboolean is_parent;
		gint32 handle, rb_group;
		guint32 depth;

		g_variant_get_child (items, i, "(u&sibi)", &depth, &title, &handle,
				     &is_parent, &rb_group);

		if (depth > EV_SANDBOX_MAX_OUTLINE_DEPTH ||
		    (i == 0 && depth != 0) || depth > previous_depth + 1 ||
		    strlen (title) > EV_SANDBOX_MAX_STRING_LENGTH ||
		    (handle != -1 && !is_valid_layer_handle (handle))) {
			set_invalid (error, "layers");
			g_object_unref (stores[0]);
			return NULL;
		}

		if (handle != -1)
			layer = new_layer (handle, is_parent, rb_group);

		/* Items without children have no list of them, as in the backends */
		if (depth < EV_SANDBOX_MAX_OUTLINE_DEPTH && get_next_depth (items, i) == depth + 1) {
			children = g_list_store_new (EV_TYPE_LAYER_ITEM);
			stores[depth + 1] = children;
		}

		item = ev_layer_item_new (title, layer, G_LIST_MODEL (children));
		g_list_store_append (stores[depth], item);

		previous_depth = depth;
	}

	return G_LIST_MODEL (stores[0]);
}

/**
 * _ev_sandbox_fonts_serialize:
 * @fonts: a list of #EvFont
 *
 * Returns: an array of %EV_SANDBOX_FONT_TYPE, the fonts of @fonts
 */
GVariant *
_ev_sandbox_fonts_serialize (GListModel *fonts)
{
	GVariantBuilder builder;
	guint i, n = MIN (g_list_model_get_n_items (fonts), EV_SANDBOX_MAX_LIST_LENGTH);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FONT_TYPE));
	for (i = 0; i < n; i++) {
		g_autoptr(EvFont) font = g_list_model_get_item (fonts, i);
		const gchar *name = ev_font_get_name (font);
		const gchar *details = ev_font_get_details (font);
		g_autofree gchar *valid_name = g_utf8_make_valid (name != NULL ? name : "", -1);
		g_autofree gchar *valid_details = g_utf8_make_valid (details != NULL ? details : "", -1);

		g_variant_builder_add (&builder, EV_SANDBOX_FONT_TYPE, valid_name, valid_details);
	}

	return g_variant_builder_end (&builder);
}

/*
 * Keeps the text of @markup and escapes it again, so that a helper
 * cannot send markup of its own (or markup that does not parse).
 */
static gchar *
sanitize_markup (const gchar *markup)
{
	g_autofree gchar *text = NULL;

	if (pango_parse_markup (markup, -1, 0, NULL, &text, NULL, NULL))
		return g_markup_escape_text (text, -1);

	return g_markup_escape_text (markup, -1);
}

static void
bold_start_element (GMarkupParseContext  *context,
		    const gchar          *element_name,
		    const gchar         **attribute_names,
		    const gchar         **attribute_values,
		    gpointer              user_data,
		    GError              **error)
{
	GString *out = user_data;
	gboolean root = g_markup_parse_context_get_element_stack (context)->next == NULL;

	if (attribute_names[0] != NULL ||
	    !g_str_equal (element_name, root ? "markup" : "b")) {
		g_set_error_literal (error, G_MARKUP_ERROR, G_MARKUP_ERROR_UNKNOWN_ELEMENT,
				     "Unexpected element");
		return;
	}

	if (!root)
		g_string_append (out, "<b>");
}

static void
bold_end_element (GMarkupParseContext  *context,
		  const gchar          *element_name,
		  gpointer              user_data,
		  GError              **error)
{
	if (g_markup_parse_context_get_element_stack (context)->next != NULL)
		g_string_append (user_data, "</b>");
}

static void
bold_text (GMarkupParseContext  *context,
	   const gchar          *text,
	   gsize                 text_len,
	   gpointer              user_data,
	   GError              **error)
{
	g_autofree gchar *escaped = g_markup_escape_text (text, text_len);

	g_string_append (user_data, escaped);
}

/*
 * Font details are Pango markup where backends only put <b> (poppler,
 * around the substitute font): keep those, without attributes, and
 * escape the text again.  Anything else is left as text.
 */
static gchar *
sanitize_font_details (const gchar *details)
{
	static const GMarkupParser parser = {
		bold_start_element, bold_end_element, bold_text, NULL, NULL
	};
	g_autoptr(GMarkupParseContext) context = NULL;
	g_autoptr(GString) out = g_string_new (NULL);

	context = g_markup_parse_context_new (&parser, 0, out, NULL);
	if (g_markup_parse_context_parse (context, "<markup>", -1, NULL) &&
	    g_markup_parse_context_parse (context, details, -1, NULL) &&
	    g_markup_parse_context_parse (context, "</markup>", -1, NULL) &&
	    g_markup_parse_context_end_parse (context, NULL))
		return g_string_free (g_steal_pointer (&out), FALSE);

	return sanitize_markup (details);
}

/**
 * _ev_sandbox_fonts_parse:
 * @value: an array of %EV_SANDBOX_FONT_TYPE
 *
 * Fonts whose name or details are too long are left out.
 *
 * Returns: (transfer full): a list of #EvFont, or %NULL if there are too
 *   many fonts
 */
GListModel *
_ev_sandbox_fonts_parse (GVariant  *value,
			 GError   **error)
{
	GListStore *fonts;
	gsize i, n = g_variant_n_children (value);

	if (n > EV_SANDBOX_MAX_LIST_LENGTH) {
		set_invalid (error, "fonts");
		return NULL;
	}

	fonts = g_list_store_new (EV_TYPE_FONT);
	for (i = 0; i < n; i++) {
		g_autoptr(EvFont) font = NULL;
		g_autofree gchar *details = NULL;
		const gchar *name, *markup;

		g_variant_get_child (value, i, "(&s&s)", &name, &markup);
		if (strlen (name) > EV_SANDBOX_MAX_STRING_LENGTH ||
		    strlen (markup) > EV_SANDBOX_MAX_STRING_LENGTH)
			continue;

		details = sanitize_font_details (markup);
		font = ev_font_new (name, details);
		g_list_store_append (fonts, font);
	}

	return G_LIST_MODEL (fonts);
}

/**
 * _ev_sandbox_transition_effect_serialize:
 * @effect: an effect from ev_document_transition_get_effect()
 *
 * Returns: an "a{sv}" with the properties of @effect by name
 */
GVariant *
_ev_sandbox_transition_effect_serialize (EvTransitionEffect *effect)
{
	EvTransitionEffectType type;
	EvTransitionEffectAlignment alignment;
	EvTransitionEffectDirection direction;
	gint duration, angle;
	gdouble duration_real, scale;
	gboolean rectangular;
	GVariantBuilder builder;

	g_object_get (effect,
		      "type", &type,
		      "alignment", &alignment,
		      "direction", &direction,
		      "duration", &duration,
		      "duration-real", &duration_real,
		      "angle", &angle,
		      "scale", &scale,
		      "rectangular", &rectangular,
		      NULL);

	g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&builder, "{sv}", "type", g_variant_new_uint32 (type));
	g_variant_builder_add (&builder, "{sv}", "alignment", g_variant_new_uint32 (alignment));
	g_variant_builder_add (&builder, "{sv}", "direction", g_variant_new_uint32 (direction));
	g_variant_builder_add (&builder, "{sv}", "duration", g_variant_new_int32 (duration));
	g_variant_builder_add (&builder, "{sv}", "duration-real", g_variant_new_double (duration_real));
	g_variant_builder_add (&builder, "{sv}", "angle", g_variant_new_int32 (angle));
	g_variant_builder_add (&builder, "{sv}", "scale", g_variant_new_double (scale));
	g_variant_builder_add (&builder, "{sv}", "rectangular", g_variant_new_boolean (rectangular));

	return g_variant_builder_end (&builder);
}

/* Leaves @value as it is if @key is missing */
static gboolean
lookup_effect_property (GVariant    *dict,
			const gchar *key,
			const gchar *type,
			gpointer     value)
{
	g_autoptr(GVariant) child = g_variant_lookup_value (dict, key, NULL);

	if (child == NULL)
		return TRUE;
	if (!g_variant_is_of_type (child, G_VARIANT_TYPE (type)))
		return FALSE;

	g_variant_get (child, type, value);
	return TRUE;
}

/**
 * _ev_sandbox_transition_effect_parse:
 * @value: an "a{sv}" from _ev_sandbox_transition_effect_serialize()
 *
 * Properties that are missing keep their default values; unknown ones
 * are ignored.  Values out of the ranges of the properties are refused.
 *
 * Returns: (transfer full) (nullable): the effect
 */
EvTransitionEffect *
_ev_sandbox_transition_effect_parse (GVariant  *value,
				     GError   **error)
{
	guint32 type = EV_TRANSITION_EFFECT_REPLACE;
	guint32 alignment = EV_TRANSITION_ALIGNMENT_HORIZONTAL;
	guint32 direction = EV_TRANSITION_DIRECTION_INWARD;
	gint32 duration = 0, angle = 0;
	gdouble duration_real = 0, scale = 1;
	gboolean rectangular = FALSE;

	if (!lookup_effect_property (value, "type", "u", &type) ||
	    !lookup_effect_property (value, "alignment", "u", &alignment) ||
	    !lookup_effect_property (value, "direction", "u", &direction) ||
	    !lookup_effect_property (value, "duration", "i", &duration) ||
	    !lookup_effect_property (value, "duration-real", "d", &duration_real) ||
	    !lookup_effect_property (value, "angle", "i", &angle) ||
	    !lookup_effect_property (value, "scale", "d", &scale) ||
	    !lookup_effect_property (value, "rectangular", "b", &rectangular) ||
	    type > EV_TRANSITION_EFFECT_FADE ||
	    alignment > EV_TRANSITION_ALIGNMENT_VERTICAL ||
	    direction > EV_TRANSITION_DIRECTION_OUTWARD ||
	    duration < 0 ||
	    !(duration_real >= 0 && duration_real <= EV_SANDBOX_MAX_DURATION) ||
	    angle < 0 || angle > 360 ||
	    !(scale >= 0 && scale <= 1)) {
		set_invalid (error, "transition effect");
		return NULL;
	}

	return ev_transition_effect_new (type,
					 "alignment", alignment,
					 "direction", direction,
					 "duration", duration,
					 "duration-real", duration_real,
					 "angle", angle,
					 "scale", scale,
					 "rectangular", rectangular,
					 NULL);
}

/**
 * _ev_sandbox_page_duration_parse:
 * @duration: the duration of a page, in seconds
 *
 * Returns: @duration, or -1 if it is negative (the page has none) or
 *   not a valid duration, with @error set in the latter case
 */
gdouble
_ev_sandbox_page_duration_parse (gdouble   duration,
				 GError  **error)
{
	if (!isfinite (duration) || duration > EV_SANDBOX_MAX_DURATION) {
		set_invalid (error, "page duration");
		return -1;
	}

	return duration < 0 ? -1 : duration;
}

/* Annotations */

#define ANNOTATION_HANDLE_KEY "ev-sandbox-annotation-handle"

/* The values of an EV_SANDBOX_ANNOTATION_TYPE, once checked */
typedef struct {
	gint32       handle;
	guint32      type;
	EvRectangle  area;
	gchar       *contents;
	gchar       *name;
	gchar       *modified;
	GdkRGBA      rgba;
	gchar       *label;
	gdouble      opacity;
	gboolean     can_have_popup;
	gboolean     has_popup;
	EvRectangle  rectangle;
	gboolean     popup_is_open;
	guint32      icon;
	gboolean     is_open;
	guint32      markup_type;
	gint32       attachment;
} AnnotationValues;

static void
annotation_values_clear (AnnotationValues *values)
{
	g_free (values->contents);
	g_free (values->name);
	g_free (values->modified);
	g_free (values->label);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (AnnotationValues, annotation_values_clear)

/**
 * _ev_sandbox_annotation_serialize:
 * @annot: an annotation
 * @handle: its handle, or -1 if it has none yet
 * @attachment: the index of its attachment in the reply, or -1
 *
 * Returns: an %EV_SANDBOX_ANNOTATION_TYPE
 */
GVariant *
_ev_sandbox_annotation_serialize (EvAnnotation *annot,
				  gint32        handle,
				  gint32        attachment)
{
	EvAnnotationMarkup *markup = EV_IS_ANNOTATION_MARKUP (annot) ? EV_ANNOTATION_MARKUP (annot) : NULL;
	EvAnnotationText *text = EV_IS_ANNOTATION_TEXT (annot) ? EV_ANNOTATION_TEXT (annot) : NULL;
	EvRectangle area, rectangle = { 0, };
	GdkRGBA rgba;

	ev_annotation_get_area (annot, &area);
	ev_annotation_get_rgba (annot, &rgba);
	if (markup != NULL)
		ev_annotation_markup_get_rectangle (markup, &rectangle);

	return g_variant_new ("(iu(dddd)@as@as@as(dddd)@asdbb(dddd)bubui)",
			      handle,
			      (guint32) ev_annotation_get_annotation_type (annot),
			      area.x1, area.y1, area.x2, area.y2,
			      new_maybe_string (ev_annotation_get_contents (annot)),
			      new_maybe_string (ev_annotation_get_name (annot)),
			      new_maybe_string (ev_annotation_get_modified (annot)),
			      rgba.red, rgba.green, rgba.blue, rgba.alpha,
			      new_maybe_string (markup != NULL ? ev_annotation_markup_get_label (markup) : NULL),
			      markup != NULL ? ev_annotation_markup_get_opacity (markup) : 1.,
			      markup != NULL && ev_annotation_markup_can_have_popup (markup),
			      markup != NULL && ev_annotation_markup_has_popup (markup),
			      rectangle.x1, rectangle.y1, rectangle.x2, rectangle.y2,
			      markup != NULL && ev_annotation_markup_get_popup_is_open (markup),
			      (guint32) (text != NULL ? ev_annotation_text_get_icon (text) :
					 EV_ANNOTATION_TEXT_ICON_UNKNOWN),
			      text != NULL && ev_annotation_text_get_is_open (text),
			      (guint32) (EV_IS_ANNOTATION_TEXT_MARKUP (annot) ?
					 ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot)) :
					 EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT),
			      attachment);
}

static gboolean
is_valid_fraction (gdouble value)
{
	return isfinite (value) && value >= 0 && value <= 1;
}

/* The attachment index is only checked to be -1 or more.  @limited is
 * %FALSE for what the viewer sends: the user can write longer texts
 * than those the viewer takes from the helper. */
static gboolean
annotation_values_get (GVariant          *value,
		       gboolean           limited,
		       AnnotationValues  *values,
		       GError           **error)
{
	g_autoptr(GVariant) area = NULL;
	g_autoptr(GVariant) contents = NULL;
	g_autoptr(GVariant) name = NULL;
	g_autoptr(GVariant) modified = NULL;
	g_autoptr(GVariant) label = NULL;
	g_autoptr(GVariant) rectangle = NULL;
	gsize max_contents = limited ? EV_SANDBOX_MAX_CONTENTS_LENGTH : G_MAXSIZE;
	gsize max_string = limited ? EV_SANDBOX_MAX_STRING_LENGTH : G_MAXSIZE;
	/* GdkRGBA has floats */
	gdouble red, green, blue, alpha;

	g_variant_get (value, "(iu@(dddd)@as@as@as(dddd)@asdbb@(dddd)bubui)",
		       &values->handle, &values->type, &area, &contents, &name, &modified,
		       &red, &green, &blue, &alpha,
		       &label, &values->opacity, &values->can_have_popup, &values->has_popup,
		       &rectangle, &values->popup_is_open, &values->icon, &values->is_open,
		       &values->markup_type, &values->attachment);

	if (values->handle < -1 || values->handle >= EV_SANDBOX_MAX_ANNOTATIONS ||
	    values->type == EV_ANNOTATION_TYPE_UNKNOWN || values->type > EV_ANNOTATION_TYPE_TEXT_MARKUP ||
	    !is_valid_fraction (red) || !is_valid_fraction (green) ||
	    !is_valid_fraction (blue) || !is_valid_fraction (alpha) ||
	    !is_valid_fraction (values->opacity) ||
	    values->icon > EV_ANNOTATION_TEXT_ICON_UNKNOWN ||
	    values->markup_type > EV_ANNOTATION_TEXT_MARKUP_SQUIGGLY ||
	    values->attachment < -1)
		return set_invalid (error, "annotation");

	values->rgba = (GdkRGBA) { red, green, blue, alpha };

	return _ev_sandbox_rectangle_parse (area, &values->area, error) &&
		_ev_sandbox_rectangle_parse (rectangle, &values->rectangle, error) &&
		parse_maybe_text (contents, max_contents, &values->contents, error) &&
		parse_maybe_text (name, max_string, &values->name, error) &&
		parse_maybe_text (modified, max_string, &values->modified, error) &&
		parse_maybe_text (label, max_string, &values->label, error);
}

/* All but the type, the attachment and the page, which cannot change */
static void
annotation_values_apply (const AnnotationValues *values,
			 EvAnnotation           *annot)
{
	if (values->handle != -1)
		g_object_set_data (G_OBJECT (annot), ANNOTATION_HANDLE_KEY,
				   GINT_TO_POINTER (values->handle + 1));

	ev_annotation_set_area (annot, &values->area);
	ev_annotation_set_contents (annot, values->contents);
	ev_annotation_set_name (annot, values->name);
	ev_annotation_set_modified (annot, values->modified);
	ev_annotation_set_rgba (annot, &values->rgba);

	if (EV_IS_ANNOTATION_MARKUP (annot)) {
		EvAnnotationMarkup *markup = EV_ANNOTATION_MARKUP (annot);

		/* A label cannot be unset */
		if (values->label != NULL)
			ev_annotation_markup_set_label (markup, values->label);
		ev_annotation_markup_set_opacity (markup, values->opacity);
		g_object_set (annot, "can-have-popup", values->can_have_popup, NULL);
		ev_annotation_markup_set_has_popup (markup, values->has_popup);
		ev_annotation_markup_set_rectangle (markup, &values->rectangle);
		ev_annotation_markup_set_popup_is_open (markup, values->popup_is_open);
	}

	if (EV_IS_ANNOTATION_TEXT (annot)) {
		ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (annot), values->icon);
		ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (annot), values->is_open);
	}

	if (EV_IS_ANNOTATION_TEXT_MARKUP (annot))
		ev_annotation_text_markup_set_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot),
							   values->markup_type);
}

/**
 * _ev_sandbox_annotation_new:
 * @value: an %EV_SANDBOX_ANNOTATION_TYPE
 * @page: the page of the annotation
 * @attachments: (nullable) (element-type EvAttachment): the attachments
 *   that the indices of @value refer to; without them, attachment
 *   annotations are refused
 * @from_viewer: whether the viewer sent @value, whose texts have no
 *   maximum length
 *
 * Both sides: the annotation that @value describes, with its handle,
 * if it has one.
 */
EvAnnotation *
_ev_sandbox_annotation_new (GVariant   *value,
			    EvPage     *page,
			    GPtrArray  *attachments,
			    gboolean    from_viewer,
			    GError    **error)
{
	g_auto(AnnotationValues) values = { 0, };
	EvAnnotation *annot = NULL;

	if (!annotation_values_get (value, !from_viewer, &values, error))
		return NULL;

	switch (values.type) {
	case EV_ANNOTATION_TYPE_TEXT:
		annot = ev_annotation_text_new (page);
		break;
	case EV_ANNOTATION_TYPE_TEXT_MARKUP:
		annot = ev_annotation_text_markup_highlight_new (page);
		break;
	case EV_ANNOTATION_TYPE_ATTACHMENT:
		if (attachments == NULL || values.attachment < 0 ||
		    (guint) values.attachment >= attachments->len) {
			set_invalid (error, "annotation attachment");
			return NULL;
		}
		annot = ev_annotation_attachment_new (page, g_ptr_array_index (attachments,
									      values.attachment));
		break;
	default:
		g_assert_not_reached ();
	}

	annotation_values_apply (&values, annot);

	return annot;
}

/**
 * _ev_sandbox_annotation_update:
 * @annot: an annotation
 * @value: an %EV_SANDBOX_ANNOTATION_TYPE of an annotation of the same
 *   type
 *
 * Helper side: sets @annot to the values that the viewer sent, but its
 * attachment.
 */
gboolean
_ev_sandbox_annotation_update (EvAnnotation  *annot,
			       GVariant      *value,
			       GError       **error)
{
	g_auto(AnnotationValues) values = { 0, };

	if (!annotation_values_get (value, FALSE, &values, error))
		return FALSE;

	if (values.type != ev_annotation_get_annotation_type (annot))
		return set_invalid (error, "annotation type");

	annotation_values_apply (&values, annot);

	return TRUE;
}

/**
 * _ev_sandbox_annotation_is_valid:
 * @annot: an annotation
 *
 * Helper side: whether the viewer takes the values of @annot.  It
 * refuses all the annotations of a page if one is not valid.
 */
gboolean
_ev_sandbox_annotation_is_valid (EvAnnotation *annot)
{
	g_autoptr(GVariant) value = g_variant_ref_sink (_ev_sandbox_annotation_serialize (annot, -1, -1));
	g_auto(AnnotationValues) values = { 0, };

	return annotation_values_get (value, TRUE, &values, NULL);
}

/**
 * _ev_sandbox_annotation_get_handle:
 *
 * Both sides: the handle that the helper gave to @annot.
 *
 * Returns: the handle, or -1 if @annot has none
 */
gint32
_ev_sandbox_annotation_get_handle (EvAnnotation *annot)
{
	return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (annot), ANNOTATION_HANDLE_KEY)) - 1;
}

/**
 * _ev_sandbox_annotation_set_handle:
 *
 * Both sides: gives @annot its handle.
 */
void
_ev_sandbox_annotation_set_handle (EvAnnotation *annot,
				   gint32        handle)
{
	g_object_set_data (G_OBJECT (annot), ANNOTATION_HANDLE_KEY, GINT_TO_POINTER (handle + 1));
}

/**
 * _ev_sandbox_annotations_parse:
 * @value: an array of %EV_SANDBOX_ANNOTATION_TYPE
 * @attachments_value: an array of %EV_SANDBOX_ATTACHMENT_TYPE
 * @fd: a sealed memfd with the data of the attachments, see
 *   _ev_sandbox_attachments_parse()
 * @page: the page of the annotations
 *
 * Viewer side: every annotation needs a handle, and the attachment of
 * an attachment annotation.  Several can share one.
 *
 * Returns: (transfer full) (element-type EvAnnotation): the annotations
 */
GPtrArray *
_ev_sandbox_annotations_parse (GVariant  *value,
			       GVariant  *attachments_value,
			       gint       fd,
			       EvPage    *page,
			       GError   **error)
{
	g_autoptr(GPtrArray) annots = NULL;
	g_autoptr(GPtrArray) attachments = NULL;
	GList *list, *l;
	gsize i, n;

	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_PAGE_ANNOTATIONS) {
		set_invalid (error, "annotation list");
		return NULL;
	}

	if (!_ev_sandbox_attachments_parse (attachments_value, fd, &list, error))
		return NULL;
	attachments = g_ptr_array_new_with_free_func (g_object_unref);
	for (l = list; l != NULL; l = l->next)
		g_ptr_array_add (attachments, l->data);
	g_list_free (list);

	annots = g_ptr_array_new_full (n, g_object_unref);
	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (value, i);
		EvAnnotation *annot;

		annot = _ev_sandbox_annotation_new (child, page, attachments, FALSE, error);
		if (annot == NULL)
			return NULL;

		g_ptr_array_add (annots, annot);
		if (_ev_sandbox_annotation_get_handle (annot) == -1) {
			set_invalid (error, "annotation handle");
			return NULL;
		}
	}

	return g_steal_pointer (&annots);
}

/**
 * _ev_sandbox_maybe_string_new:
 * @string: (nullable): a string, in UTF-8 or not
 *
 * Helper side.
 *
 * Returns: an optional string, "as", made valid UTF-8
 */
GVariant *
_ev_sandbox_maybe_string_new (const gchar *string)
{
	return new_maybe_string (string);
}

/**
 * _ev_sandbox_maybe_string_parse:
 * @maybe: an optional string, "as"
 * @max_length: its maximum length, in bytes
 * @string: (out) (transfer full) (nullable): the string, or %NULL
 *
 * Viewer side.
 */
gboolean
_ev_sandbox_maybe_string_parse (GVariant  *maybe,
				gsize      max_length,
				gchar    **string,
				GError   **error)
{
	return parse_maybe_text (maybe, max_length, string, error);
}

/* Form fields */

#define FORM_FIELD_HANDLE_KEY "ev-sandbox-form-field-handle"

/**
 * _ev_sandbox_form_field_mapping_serialize:
 * @mapping: the mapping of a form field
 * @handle: the handle of the field
 * @layers: see _ev_sandbox_link_serialize()
 *
 * Returns: an %EV_SANDBOX_FORM_FIELD_MAPPING_TYPE
 */
GVariant *
_ev_sandbox_form_field_mapping_serialize (EvMapping           *mapping,
					  gint32               handle,
					  EvSandboxLayerTable *layers)
{
	EvFormField *field = mapping->data;
	EvFormFieldText *text = EV_IS_FORM_FIELD_TEXT (field) ? EV_FORM_FIELD_TEXT (field) : NULL;
	EvFormFieldButton *button = EV_IS_FORM_FIELD_BUTTON (field) ? EV_FORM_FIELD_BUTTON (field) : NULL;
	EvFormFieldChoice *choice = EV_IS_FORM_FIELD_CHOICE (field) ? EV_FORM_FIELD_CHOICE (field) : NULL;
	EvSandboxFormFieldKind kind = EV_SANDBOX_FORM_FIELD_SIGNATURE;

	if (text != NULL)
		kind = EV_SANDBOX_FORM_FIELD_TEXT;
	else if (button != NULL)
		kind = EV_SANDBOX_FORM_FIELD_BUTTON;
	else if (choice != NULL)
		kind = EV_SANDBOX_FORM_FIELD_CHOICE;

	return g_variant_new ("((dddd)(iiubd@as@a" EV_SANDBOX_LINK_TYPE "ubbbbbi@asububbbb@as))",
			      mapping->area.x1, mapping->area.y1, mapping->area.x2, mapping->area.y2,
			      handle, field->id, (guint32) kind, field->is_read_only, field->font_size,
			      new_maybe_string (ev_form_field_get_alternate_name (field)),
			      _ev_sandbox_optional_new (EV_SANDBOX_LINK_TYPE,
							field->activation_link != NULL ?
							_ev_sandbox_link_serialize (field->activation_link, layers) :
							NULL),
			      (guint32) (text != NULL ? text->type : 0),
			      text != NULL && text->do_spell_check,
			      text != NULL && text->do_scroll,
			      text != NULL && text->comb,
			      text != NULL && text->is_rich_text,
			      text != NULL && text->is_password,
			      text != NULL ? CLAMP (text->max_len, 0, EV_SANDBOX_MAX_FIELD_LENGTH) : 0,
			      new_maybe_string (text != NULL ? text->text : NULL),
			      (guint32) (button != NULL ? button->type : 0),
			      button != NULL && button->state,
			      (guint32) (choice != NULL ? choice->type : 0),
			      choice != NULL && choice->multi_select,
			      choice != NULL && choice->is_editable,
			      choice != NULL && choice->do_spell_check,
			      choice != NULL && choice->commit_on_sel_change,
			      new_maybe_string (choice != NULL ? choice->text : NULL));
}

/* A link that is not valid is left out, as in the links of a page.  The
 * helper sends the maximum length clamped as GTK does in process. */
static EvFormField *
form_field_parse (GVariant  *value,
		  gint       n_pages,
		  gboolean   with_layers,
		  GError   **error)
{
	g_autoptr(GVariant) alt_name_value = NULL;
	g_autoptr(GVariant) link_value = NULL;
	g_autoptr(GVariant) link_child = NULL;
	g_autoptr(GVariant) text_value = NULL;
	g_autoptr(GVariant) choice_text_value = NULL;
	g_autoptr(GError) link_error = NULL;
	g_autofree gchar *alt_name = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *choice_text = NULL;
	gboolean is_read_only, spell_check, scroll, comb, rich_text, password, state;
	gboolean multi_select, editable, choice_spell_check, commit_on_change;
	guint32 kind, text_type, button_type, choice_type;
	gint32 handle, id, max_len;
	gdouble font_size;
	EvFormField *field;

	g_variant_get (value, "(iiubd@as@a" EV_SANDBOX_LINK_TYPE "ubbbbbi@asububbbb@as)",
		       &handle, &id, &kind, &is_read_only, &font_size, &alt_name_value, &link_value,
		       &text_type, &spell_check, &scroll, &comb, &rich_text, &password, &max_len,
		       &text_value, &button_type, &state, &choice_type, &multi_select, &editable,
		       &choice_spell_check, &commit_on_change, &choice_text_value);

	if (handle < 0 || handle >= EV_SANDBOX_MAX_FORM_FIELDS || id < 0 ||
	    kind > EV_SANDBOX_FORM_FIELD_SIGNATURE ||
	    !isfinite (font_size) || font_size < 0 || font_size > EV_SANDBOX_MAX_COORDINATE ||
	    text_type > EV_FORM_FIELD_TEXT_FILE_SELECT ||
	    max_len < 0 || max_len > EV_SANDBOX_MAX_FIELD_LENGTH ||
	    button_type > EV_FORM_FIELD_BUTTON_RADIO || choice_type > EV_FORM_FIELD_CHOICE_LIST) {
		set_invalid (error, "form field");
		return NULL;
	}

	if (!parse_maybe_string (alt_name_value, &alt_name, error) ||
	    !parse_maybe_text (text_value, EV_SANDBOX_MAX_CONTENTS_LENGTH, &text, error) ||
	    !parse_maybe_text (choice_text_value, EV_SANDBOX_MAX_CONTENTS_LENGTH, &choice_text, error) ||
	    !_ev_sandbox_optional_get (link_value, &link_child, error))
		return NULL;

	switch (kind) {
	case EV_SANDBOX_FORM_FIELD_TEXT: {
		EvFormFieldText *field_text;

		field = ev_form_field_text_new (id, text_type);
		field_text = EV_FORM_FIELD_TEXT (field);
		field_text->do_spell_check = spell_check;
		field_text->do_scroll = scroll;
		field_text->comb = comb;
		field_text->is_rich_text = rich_text;
		field_text->is_password = password;
		field_text->max_len = max_len;
		field_text->text = g_steal_pointer (&text);
		break;
	}
	case EV_SANDBOX_FORM_FIELD_BUTTON:
		field = ev_form_field_button_new (id, button_type);
		EV_FORM_FIELD_BUTTON (field)->state = state;
		break;
	case EV_SANDBOX_FORM_FIELD_CHOICE: {
		EvFormFieldChoice *field_choice;

		field = ev_form_field_choice_new (id, choice_type);
		field_choice = EV_FORM_FIELD_CHOICE (field);
		field_choice->multi_select = multi_select;
		field_choice->is_editable = editable;
		field_choice->do_spell_check = choice_spell_check;
		field_choice->commit_on_sel_change = commit_on_change;
		field_choice->text = g_steal_pointer (&choice_text);
		break;
	}
	default:
		field = ev_form_field_signature_new (id);
		break;
	}

	field->is_read_only = is_read_only;
	field->font_size = font_size;
	ev_form_field_set_alternate_name (field, g_steal_pointer (&alt_name));
	if (link_child != NULL) {
		field->activation_link = _ev_sandbox_link_parse (link_child, n_pages, with_layers,
								 &link_error);
		if (field->activation_link == NULL)
			g_debug ("Link of form field %d left out: %s", id, link_error->message);
	}
	g_object_set_data (G_OBJECT (field), FORM_FIELD_HANDLE_KEY, GINT_TO_POINTER (handle + 1));

	return field;
}

/**
 * _ev_sandbox_form_field_mapping_is_valid:
 * @value: an %EV_SANDBOX_FORM_FIELD_MAPPING_TYPE
 *
 * Helper side: whether the viewer takes @value.  It refuses all the
 * fields of a page if one is not valid.
 */
gboolean
_ev_sandbox_form_field_mapping_is_valid (GVariant *value)
{
	g_autoptr(GVariant) area = NULL;
	g_autoptr(GVariant) field_value = NULL;
	EvFormField *field;
	EvRectangle rectangle;

	g_variant_get (value, "(@(dddd)@" EV_SANDBOX_FORM_FIELD_TYPE ")", &area, &field_value);
	if (!_ev_sandbox_rectangle_parse (area, &rectangle, NULL))
		return FALSE;

	field = form_field_parse (field_value, EV_SANDBOX_MAX_PAGES, TRUE, NULL);
	if (field == NULL)
		return FALSE;

	g_object_unref (field);

	return TRUE;
}

/**
 * _ev_sandbox_form_fields_parse:
 * @value: an array of %EV_SANDBOX_FORM_FIELD_MAPPING_TYPE
 * @page: the page of the fields
 * @n_pages: see _ev_sandbox_link_parse()
 * @with_layers: see _ev_sandbox_link_parse()
 *
 * Viewer side.
 *
 * Returns: (nullable): the fields, %NULL if there are none or on error
 */
EvMappingList *
_ev_sandbox_form_fields_parse (GVariant  *value,
			       EvPage    *page,
			       gint       n_pages,
			       gboolean   with_layers,
			       GError   **error)
{
	GList *list = NULL;
	gsize i, n;

	n = g_variant_n_children (value);
	if (n > EV_SANDBOX_MAX_LIST_LENGTH) {
		set_invalid (error, "form field list");
		return NULL;
	}

	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (value, i);
		g_autoptr(GVariant) area = NULL;
		g_autoptr(GVariant) field_value = NULL;
		EvRectangle rectangle;
		EvFormField *field;
		EvMapping *mapping;

		g_variant_get (child, "(@(dddd)@" EV_SANDBOX_FORM_FIELD_TYPE ")", &area, &field_value);
		if (!_ev_sandbox_rectangle_parse (area, &rectangle, error) ||
		    (field = form_field_parse (field_value, n_pages, with_layers, error)) == NULL) {
			/* Frees the mappings and their fields */
			if (list != NULL)
				ev_mapping_list_unref (ev_mapping_list_new (page->index, list, g_object_unref));
			return NULL;
		}

		field->page = g_object_ref (page);
		mapping = g_new (EvMapping, 1);
		mapping->area = rectangle;
		mapping->data = field;
		list = g_list_prepend (list, mapping);
	}

	return list != NULL ? ev_mapping_list_new (page->index, g_list_reverse (list), g_object_unref) : NULL;
}

/**
 * _ev_sandbox_form_field_get_handle:
 *
 * Viewer side: the handle that the helper gave to @field.
 *
 * Returns: the handle, or -1 if @field did not come from the helper
 */
gint32
_ev_sandbox_form_field_get_handle (EvFormField *field)
{
	return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (field), FORM_FIELD_HANDLE_KEY)) - 1;
}
