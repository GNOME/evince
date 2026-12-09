/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8; c-indent-level: 8 -*- */
/* this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
 *
 * Evince is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Evince is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include <config.h>

#include "ev-structure-accessible.h"
#include "ev-view-private.h"

struct _EvStructureAccessiblePrivate {
	EvPageAccessible   *page;
	AtkObject          *parent;
	EvStructureElement *element;
	GPtrArray          *children;

	gchar              *name;
	gboolean            has_range;
	gint                start_offset;
	gint                end_offset;
};

typedef struct {
	EvStructureAccessible parent;
} EvStructureTextAccessible;

typedef struct {
	EvStructureAccessibleClass parent_class;
} EvStructureTextAccessibleClass;

#define EV_TYPE_STRUCTURE_TEXT_ACCESSIBLE (ev_structure_text_accessible_get_type ())

static GType ev_structure_text_accessible_get_type (void);

static void ev_structure_accessible_component_iface_init (AtkComponentIface *iface);
static void ev_structure_accessible_image_iface_init     (AtkImageIface     *iface);
static void ev_structure_text_accessible_text_iface_init (AtkTextIface      *iface);

G_DEFINE_TYPE_WITH_CODE (EvStructureAccessible, ev_structure_accessible, ATK_TYPE_OBJECT,
			 G_ADD_PRIVATE (EvStructureAccessible)
			 G_IMPLEMENT_INTERFACE (ATK_TYPE_COMPONENT, ev_structure_accessible_component_iface_init))

G_DEFINE_TYPE_WITH_CODE (EvStructureTextAccessible, ev_structure_text_accessible, EV_TYPE_STRUCTURE_ACCESSIBLE,
			 G_IMPLEMENT_INTERFACE (ATK_TYPE_TEXT, ev_structure_text_accessible_text_iface_init))

typedef struct {
	EvStructureAccessible parent;
} EvStructureImageAccessible;

typedef struct {
	EvStructureAccessibleClass parent_class;
} EvStructureImageAccessibleClass;

#define EV_TYPE_STRUCTURE_IMAGE_ACCESSIBLE (ev_structure_image_accessible_get_type ())

static GType ev_structure_image_accessible_get_type (void);

G_DEFINE_TYPE_WITH_CODE (EvStructureImageAccessible, ev_structure_image_accessible, EV_TYPE_STRUCTURE_ACCESSIBLE,
			 G_IMPLEMENT_INTERFACE (ATK_TYPE_IMAGE, ev_structure_accessible_image_iface_init))

/* Returns ATK_ROLE_INVALID for elements whose children are exposed
 * directly in their parent: groupings without meaning, inline elements,
 * and links, annotations and form fields, which already have their own
 * accessible objects.
 */
static AtkRole
get_role_for_kind (EvStructureElementKind kind)
{
	switch (kind) {
	case EV_STRUCTURE_ELEMENT_KIND_PART:
	case EV_STRUCTURE_ELEMENT_KIND_SECTION:
	case EV_STRUCTURE_ELEMENT_KIND_INDEX:
		return ATK_ROLE_SECTION;
	case EV_STRUCTURE_ELEMENT_KIND_ARTICLE:
		return ATK_ROLE_ARTICLE;
	case EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH:
		return ATK_ROLE_PARAGRAPH;
	case EV_STRUCTURE_ELEMENT_KIND_HEADING:
		return ATK_ROLE_HEADING;
	case EV_STRUCTURE_ELEMENT_KIND_LIST:
	case EV_STRUCTURE_ELEMENT_KIND_TOC:
		return ATK_ROLE_LIST;
	case EV_STRUCTURE_ELEMENT_KIND_LIST_ITEM:
	case EV_STRUCTURE_ELEMENT_KIND_TOC_ITEM:
		return ATK_ROLE_LIST_ITEM;
	case EV_STRUCTURE_ELEMENT_KIND_TABLE:
		return ATK_ROLE_TABLE;
	case EV_STRUCTURE_ELEMENT_KIND_TABLE_ROW:
		return ATK_ROLE_TABLE_ROW;
	case EV_STRUCTURE_ELEMENT_KIND_TABLE_HEADER_CELL:
		return ATK_ROLE_COLUMN_HEADER;
	case EV_STRUCTURE_ELEMENT_KIND_TABLE_DATA_CELL:
		return ATK_ROLE_TABLE_CELL;
	case EV_STRUCTURE_ELEMENT_KIND_FIGURE:
		return ATK_ROLE_IMAGE;
	case EV_STRUCTURE_ELEMENT_KIND_FORMULA:
		return ATK_ROLE_MATH;
	case EV_STRUCTURE_ELEMENT_KIND_BLOCK_QUOTE:
		return ATK_ROLE_BLOCK_QUOTE;
	case EV_STRUCTURE_ELEMENT_KIND_CAPTION:
		return ATK_ROLE_CAPTION;
	case EV_STRUCTURE_ELEMENT_KIND_NOTE:
		return ATK_ROLE_FOOTNOTE;
	default:
		return ATK_ROLE_INVALID;
	}
}

static gboolean
has_accessible_descendants (EvStructureElement *element)
{
	GList *l;

	for (l = ev_structure_element_get_children (element); l; l = l->next) {
		EvStructureElement *child = l->data;

		if (get_role_for_kind (ev_structure_element_get_kind (child)) != ATK_ROLE_INVALID ||
		    has_accessible_descendants (child))
			return TRUE;
	}

	return FALSE;
}

/* Elements with text and accessible descendants without text, like a
 * paragraph with an inline figure, expose their text too */
static gboolean
has_text_in_accessible_descendants (EvStructureElement *element)
{
	GList *l;

	for (l = ev_structure_element_get_children (element); l; l = l->next) {
		EvStructureElement *child = l->data;

		if (get_role_for_kind (ev_structure_element_get_kind (child)) != ATK_ROLE_INVALID &&
		    ev_structure_element_get_text_range (child, NULL, NULL))
			return TRUE;
		if (has_text_in_accessible_descendants (child))
			return TRUE;
	}

	return FALSE;
}

static void
ev_structure_accessible_get_extents (AtkComponent *atk_component,
				     gint         *x,
				     gint         *y,
				     gint         *width,
				     gint         *height,
				     AtkCoordType  coord_type)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (atk_component);
	EvViewAccessible *view_accessible;
	EvRectangle area, atk_rect;

	*x = *y = *width = *height = 0;
	if (!self->priv->page || !ev_structure_element_get_area (self->priv->element, &area))
		return;

	view_accessible = ev_page_accessible_get_view_accessible (self->priv->page);
	_transform_doc_rect_to_atk_rect (view_accessible,
					 ev_page_accessible_get_page (self->priv->page),
					 &area, &atk_rect, coord_type);
	*x = atk_rect.x1;
	*y = atk_rect.y1;
	*width = atk_rect.x2 - atk_rect.x1;
	*height = atk_rect.y2 - atk_rect.y1;
}

static void
ev_structure_accessible_component_iface_init (AtkComponentIface *iface)
{
	iface->get_extents = ev_structure_accessible_get_extents;
}

static const gchar *
ev_structure_accessible_get_image_description (AtkImage *atk_image)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (atk_image);

	return ev_structure_element_get_alt_text (self->priv->element);
}

static const gchar *
ev_structure_accessible_get_image_locale (AtkImage *atk_image)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (atk_image);

	return ev_structure_element_get_language (self->priv->element);
}

static void
ev_structure_accessible_get_image_size (AtkImage *atk_image,
					gint     *width,
					gint     *height)
{
	gint x, y;

	ev_structure_accessible_get_extents (ATK_COMPONENT (atk_image), &x, &y, width, height, ATK_XY_WINDOW);
}

static void
ev_structure_accessible_get_image_position (AtkImage     *atk_image,
					    gint         *x,
					    gint         *y,
					    AtkCoordType  coord_type)
{
	gint width, height;

	ev_structure_accessible_get_extents (ATK_COMPONENT (atk_image), x, y, &width, &height, coord_type);
}

static void
ev_structure_accessible_image_iface_init (AtkImageIface *iface)
{
	iface->get_image_description = ev_structure_accessible_get_image_description;
	iface->get_image_locale = ev_structure_accessible_get_image_locale;
	iface->get_image_size = ev_structure_accessible_get_image_size;
	iface->get_image_position = ev_structure_accessible_get_image_position;
}

/* NULL once the page is gone */
static AtkText *
get_page_text (EvStructureAccessible *self)
{
	return self->priv->page ? ATK_TEXT (self->priv->page) : NULL;
}

/* 0 while the text of the page is not available */
static gint
get_length (EvStructureAccessible *self)
{
	AtkText *page_text = get_page_text (self);

	if (!page_text || atk_text_get_character_count (page_text) < self->priv->end_offset)
		return 0;

	return self->priv->end_offset - self->priv->start_offset;
}

static gint
to_page_offset (EvStructureAccessible *self,
		gint                   offset)
{
	return self->priv->start_offset + CLAMP (offset, 0, get_length (self));
}

static gchar *
ev_structure_text_accessible_get_text (AtkText *text,
				       gint     start_offset,
				       gint     end_offset)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);
	gchar *retval;

	if (end_offset < 0)
		end_offset = get_length (self);
	if (start_offset > end_offset || !get_page_text (self))
		return g_strdup ("");

	retval = atk_text_get_text (get_page_text (self),
				    to_page_offset (self, start_offset),
				    to_page_offset (self, end_offset));

	return retval ? retval : g_strdup ("");
}

static gint
ev_structure_text_accessible_get_character_count (AtkText *text)
{
	return get_length (EV_STRUCTURE_ACCESSIBLE (text));
}

static gunichar
ev_structure_text_accessible_get_character_at_offset (AtkText *text,
						      gint     offset)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);

	if (offset < 0 || offset >= get_length (self) || !get_page_text (self))
		return 0;

	return atk_text_get_character_at_offset (get_page_text (self), to_page_offset (self, offset));
}

static gint
ev_structure_text_accessible_get_caret_offset (AtkText *text)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);
	gint caret;

	if (!get_page_text (self))
		return -1;

	caret = atk_text_get_caret_offset (get_page_text (self));
	if (caret < self->priv->start_offset || caret > self->priv->end_offset)
		return -1;

	return caret - self->priv->start_offset;
}

static gboolean
ev_structure_text_accessible_set_caret_offset (AtkText *text,
					       gint     offset)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);

	if (offset < 0 || offset > get_length (self) || !get_page_text (self))
		return FALSE;

	return atk_text_set_caret_offset (get_page_text (self), to_page_offset (self, offset));
}

static gchar *
ev_structure_text_accessible_get_string_at_offset (AtkText            *text,
						   gint                offset,
						   AtkTextGranularity  granularity,
						   gint               *start_offset,
						   gint               *end_offset)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);
	gint start = -1, end = -1;
	gchar *retval;

	*start_offset = *end_offset = -1;
	if (offset < 0 || offset > get_length (self) || !get_page_text (self))
		return NULL;

	retval = atk_text_get_string_at_offset (get_page_text (self), to_page_offset (self, offset),
						granularity, &start, &end);
	g_free (retval);
	if (start < 0 || end < 0)
		return NULL;

	start = CLAMP (start, self->priv->start_offset, self->priv->end_offset);
	end = CLAMP (end, start, self->priv->end_offset);
	*start_offset = start - self->priv->start_offset;
	*end_offset = end - self->priv->start_offset;

	return atk_text_get_text (get_page_text (self), start, end);
}

static gchar *
ev_structure_text_accessible_get_text_at_offset (AtkText         *text,
						 gint             offset,
						 AtkTextBoundary  boundary_type,
						 gint            *start_offset,
						 gint            *end_offset)
{
	AtkTextGranularity granularity;

	switch (boundary_type) {
	case ATK_TEXT_BOUNDARY_CHAR:
		granularity = ATK_TEXT_GRANULARITY_CHAR;
		break;
	case ATK_TEXT_BOUNDARY_WORD_START:
	case ATK_TEXT_BOUNDARY_WORD_END:
		granularity = ATK_TEXT_GRANULARITY_WORD;
		break;
	case ATK_TEXT_BOUNDARY_SENTENCE_START:
	case ATK_TEXT_BOUNDARY_SENTENCE_END:
		granularity = ATK_TEXT_GRANULARITY_SENTENCE;
		break;
	default:
		granularity = ATK_TEXT_GRANULARITY_LINE;
		break;
	}

	return ev_structure_text_accessible_get_string_at_offset (text, offset, granularity,
								  start_offset, end_offset);
}

static void
ev_structure_text_accessible_get_character_extents (AtkText      *text,
						    gint          offset,
						    gint         *x,
						    gint         *y,
						    gint         *width,
						    gint         *height,
						    AtkCoordType  coords)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);

	*x = *y = *width = *height = -1;
	if (offset < 0 || offset >= get_length (self) || !get_page_text (self))
		return;

	atk_text_get_character_extents (get_page_text (self), to_page_offset (self, offset),
					x, y, width, height, coords);
}

static gint
ev_structure_text_accessible_get_offset_at_point (AtkText      *text,
						  gint          x,
						  gint          y,
						  AtkCoordType  coords)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);
	gint offset;

	if (!get_page_text (self))
		return -1;

	offset = atk_text_get_offset_at_point (get_page_text (self), x, y, coords);
	if (offset < self->priv->start_offset || offset >= self->priv->end_offset)
		return -1;

	return offset - self->priv->start_offset;
}

static AtkAttributeSet *
ev_structure_text_accessible_get_run_attributes (AtkText *text,
						 gint     offset,
						 gint    *start_offset,
						 gint    *end_offset)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (text);
	AtkAttributeSet *attributes;
	gint start = -1, end = -1;

	*start_offset = *end_offset = -1;
	if (offset < 0 || offset >= get_length (self) || !get_page_text (self))
		return NULL;

	attributes = atk_text_get_run_attributes (get_page_text (self), to_page_offset (self, offset),
						  &start, &end);
	if (start >= 0 && end >= 0) {
		start = CLAMP (start, self->priv->start_offset, self->priv->end_offset);
		end = CLAMP (end, start, self->priv->end_offset);
		*start_offset = start - self->priv->start_offset;
		*end_offset = end - self->priv->start_offset;
	}

	return attributes;
}

static AtkAttributeSet *
ev_structure_text_accessible_get_default_attributes (AtkText *text)
{
	AtkText *page_text = get_page_text (EV_STRUCTURE_ACCESSIBLE (text));

	return page_text ? atk_text_get_default_attributes (page_text) : NULL;
}

static void
ev_structure_text_accessible_text_iface_init (AtkTextIface *iface)
{
	iface->get_text = ev_structure_text_accessible_get_text;
	iface->get_character_count = ev_structure_text_accessible_get_character_count;
	iface->get_character_at_offset = ev_structure_text_accessible_get_character_at_offset;
	iface->get_caret_offset = ev_structure_text_accessible_get_caret_offset;
	iface->set_caret_offset = ev_structure_text_accessible_set_caret_offset;
	iface->get_text_at_offset = ev_structure_text_accessible_get_text_at_offset;
	iface->get_string_at_offset = ev_structure_text_accessible_get_string_at_offset;
	iface->get_character_extents = ev_structure_text_accessible_get_character_extents;
	iface->get_offset_at_point = ev_structure_text_accessible_get_offset_at_point;
	iface->get_run_attributes = ev_structure_text_accessible_get_run_attributes;
	iface->get_default_attributes = ev_structure_text_accessible_get_default_attributes;
}

static const gchar *
get_element_text (EvStructureElement *element)
{
	const gchar *text;

	text = ev_structure_element_get_actual_text (element);
	if (text && *text)
		return text;

	return ev_structure_element_get_text (element);
}

static const gchar *
ev_structure_accessible_get_name (AtkObject *atk_object)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;
	const gchar *text;

	if (atk_object->name)
		return atk_object->name;

	if (priv->name)
		return priv->name;

	switch (ev_structure_element_get_kind (priv->element)) {
	case EV_STRUCTURE_ELEMENT_KIND_FIGURE:
	case EV_STRUCTURE_ELEMENT_KIND_FORMULA:
		text = ev_structure_element_get_alt_text (priv->element);
		if (!text || !*text)
			text = get_element_text (priv->element);
		break;
	case EV_STRUCTURE_ELEMENT_KIND_HEADING:
		text = get_element_text (priv->element);
		break;
	default:
		/* Elements exposing AtkText or children need no name */
		if (priv->has_range || has_accessible_descendants (priv->element))
			return NULL;
		text = get_element_text (priv->element);
		break;
	}

	if (!text)
		return NULL;

	priv->name = g_strstrip (g_strdup (text));

	return priv->name;
}

static const gchar *
ev_structure_accessible_get_description (AtkObject *atk_object)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;

	if (atk_object->description)
		return atk_object->description;

	return ev_structure_element_get_alt_text (priv->element);
}

static AtkAttributeSet *
ev_structure_accessible_get_attributes (AtkObject *atk_object)
{
	AtkObjectClass *parent_class = ATK_OBJECT_CLASS (ev_structure_accessible_parent_class);
	AtkAttributeSet *attributes = NULL;
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;
	gint level;

	if (parent_class->get_attributes)
		attributes = parent_class->get_attributes (atk_object);

	level = ev_structure_element_get_heading_level (priv->element);
	if (ev_structure_element_get_kind (priv->element) == EV_STRUCTURE_ELEMENT_KIND_HEADING && level > 0) {
		AtkAttribute *attr = g_new (AtkAttribute, 1);

		attr->name = g_strdup ("level");
		attr->value = g_strdup_printf ("%d", level);
		attributes = g_slist_prepend (attributes, attr);
	}

	return attributes;
}

static const gchar *
ev_structure_accessible_get_object_locale (AtkObject *atk_object)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;

	return ev_structure_element_get_language (priv->element);
}

static AtkObject *
ev_structure_accessible_get_parent (AtkObject *atk_object)
{
	return EV_STRUCTURE_ACCESSIBLE (atk_object)->priv->parent;
}

static gint
ev_structure_accessible_get_n_children (AtkObject *atk_object)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;

	return priv->children ? priv->children->len : 0;
}

static AtkObject *
ev_structure_accessible_ref_child (AtkObject *atk_object,
				   gint       i)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;

	if (!priv->children || i < 0 || i >= priv->children->len)
		return NULL;

	return g_object_ref (g_ptr_array_index (priv->children, i));
}

static gint
ev_structure_accessible_get_index_in_parent (AtkObject *atk_object)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (atk_object)->priv;
	gint i, n;

	if (!priv->parent)
		return -1;

	n = atk_object_get_n_accessible_children (priv->parent);
	for (i = 0; i < n; i++) {
		AtkObject *child = atk_object_ref_accessible_child (priv->parent, i);

		if (child)
			g_object_unref (child);
		if (child == atk_object)
			return i;
	}

	return -1;
}

static AtkStateSet *
ev_structure_accessible_ref_state_set (AtkObject *atk_object)
{
	EvStructureAccessible *self = EV_STRUCTURE_ACCESSIBLE (atk_object);
	AtkStateSet *state_set;
	AtkStateSet *copy_set;
	AtkStateSet *page_accessible_state_set;
	EvRectangle area;

	state_set = ATK_OBJECT_CLASS (ev_structure_accessible_parent_class)->ref_state_set (atk_object);
	atk_state_set_clear_states (state_set);
	if (!self->priv->page) {
		atk_state_set_add_state (state_set, ATK_STATE_DEFUNCT);
		return state_set;
	}

	page_accessible_state_set = atk_object_ref_state_set (ATK_OBJECT (self->priv->page));
	copy_set = atk_state_set_or_sets (state_set, page_accessible_state_set);
	atk_state_set_remove_state (copy_set, ATK_STATE_FOCUSABLE);
	atk_state_set_remove_state (copy_set, ATK_STATE_FOCUSED);

	if (ev_structure_element_get_area (self->priv->element, &area)) {
		EvViewAccessible *view_accessible;

		view_accessible = ev_page_accessible_get_view_accessible (self->priv->page);
		if (!ev_view_accessible_is_doc_rect_showing (view_accessible,
							     ev_page_accessible_get_page (self->priv->page),
							     &area))
			atk_state_set_remove_state (copy_set, ATK_STATE_SHOWING);
	}

	g_object_unref (state_set);
	g_object_unref (page_accessible_state_set);

	return copy_set;
}

static void
ev_structure_accessible_finalize (GObject *object)
{
	EvStructureAccessiblePrivate *priv = EV_STRUCTURE_ACCESSIBLE (object)->priv;

	if (priv->page)
		g_object_remove_weak_pointer (G_OBJECT (priv->page), (gpointer *) &priv->page);
	if (priv->parent)
		g_object_remove_weak_pointer (G_OBJECT (priv->parent), (gpointer *) &priv->parent);
	g_clear_pointer (&priv->children, g_ptr_array_unref);
	g_object_unref (priv->element);
	g_free (priv->name);

	G_OBJECT_CLASS (ev_structure_accessible_parent_class)->finalize (object);
}

static void
ev_structure_accessible_class_init (EvStructureAccessibleClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *atk_class = ATK_OBJECT_CLASS (klass);

	object_class->finalize = ev_structure_accessible_finalize;
	atk_class->get_name = ev_structure_accessible_get_name;
	atk_class->get_description = ev_structure_accessible_get_description;
	atk_class->get_attributes = ev_structure_accessible_get_attributes;
	atk_class->get_object_locale = ev_structure_accessible_get_object_locale;
	atk_class->get_parent = ev_structure_accessible_get_parent;
	atk_class->get_n_children = ev_structure_accessible_get_n_children;
	atk_class->ref_child = ev_structure_accessible_ref_child;
	atk_class->get_index_in_parent = ev_structure_accessible_get_index_in_parent;
	atk_class->ref_state_set = ev_structure_accessible_ref_state_set;
}

static void
ev_structure_accessible_init (EvStructureAccessible *accessible)
{
	accessible->priv = ev_structure_accessible_get_instance_private (accessible);
}

static void
ev_structure_text_accessible_class_init (EvStructureTextAccessibleClass *klass)
{
}

static void
ev_structure_text_accessible_init (EvStructureTextAccessible *accessible)
{
}

static void
ev_structure_image_accessible_class_init (EvStructureImageAccessibleClass *klass)
{
}

static void
ev_structure_image_accessible_init (EvStructureImageAccessible *accessible)
{
}

static EvStructureAccessible *
ev_structure_accessible_new (EvPageAccessible   *page,
			     AtkObject          *parent,
			     EvStructureElement *element,
			     AtkRole             role)
{
	EvStructureAccessible *accessible;
	gint start = 0, end = 0;
	GType type;
	gboolean has_range;

	has_range = ev_structure_element_get_text_range (element, &start, &end) &&
		    !has_text_in_accessible_descendants (element) && start < end;

	if (role == ATK_ROLE_IMAGE)
		type = EV_TYPE_STRUCTURE_IMAGE_ACCESSIBLE;
	else if (has_range)
		type = EV_TYPE_STRUCTURE_TEXT_ACCESSIBLE;
	else
		type = EV_TYPE_STRUCTURE_ACCESSIBLE;

	accessible = g_object_new (type, NULL);
	accessible->priv->page = page;
	g_object_add_weak_pointer (G_OBJECT (page), (gpointer *) &accessible->priv->page);
	accessible->priv->parent = parent;
	g_object_add_weak_pointer (G_OBJECT (parent), (gpointer *) &accessible->priv->parent);
	accessible->priv->element = g_object_ref (element);
	accessible->priv->has_range = type == EV_TYPE_STRUCTURE_TEXT_ACCESSIBLE;
	accessible->priv->start_offset = start;
	accessible->priv->end_offset = end;
	atk_object_set_role (ATK_OBJECT (accessible), role);

	return accessible;
}

/* Text in an element without a role (a Div) is exposed as a section,
 * unless an ancestor exposes it, or it is a link, an annotation or a form
 * field, which have accessibles of their own.
 */
static gboolean
is_loose_text (EvStructureElement *element)
{
	switch (ev_structure_element_get_kind (element)) {
	case EV_STRUCTURE_ELEMENT_KIND_LINK:
	case EV_STRUCTURE_ELEMENT_KIND_ANNOT:
	case EV_STRUCTURE_ELEMENT_KIND_FORM:
		return FALSE;
	default:
		return ev_structure_element_get_text_range (element, NULL, NULL) &&
		       !has_accessible_descendants (element);
	}
}

/* Elements without a role of their own are skipped, and their children
 * added to @parent instead.
 */
static void
build_accessibles (EvPageAccessible *page,
		   AtkObject        *parent,
		   GList            *elements,
		   GPtrArray        *accessibles,
		   gboolean          in_text)
{
	GList *l;

	for (l = elements; l; l = l->next) {
		EvStructureElement *element = l->data;
		EvStructureAccessible *accessible;
		GList *children;
		AtkRole role;

		role = get_role_for_kind (ev_structure_element_get_kind (element));
		children = ev_structure_element_get_children (element);
		if (role == ATK_ROLE_INVALID) {
			if (in_text || !is_loose_text (element)) {
				build_accessibles (page, parent, children, accessibles, in_text);
				continue;
			}
			role = ATK_ROLE_SECTION;
		}

		accessible = ev_structure_accessible_new (page, parent, element, role);
		if (children) {
			accessible->priv->children = g_ptr_array_new_with_free_func (g_object_unref);
			build_accessibles (page, ATK_OBJECT (accessible), children,
					   accessible->priv->children,
					   in_text || accessible->priv->has_range);
		}
		g_ptr_array_add (accessibles, accessible);
	}
}

void
ev_structure_accessible_build (EvPageAccessible *page,
			       AtkObject        *parent,
			       GList            *elements,
			       GPtrArray        *accessibles)
{
	build_accessibles (page, parent, elements, accessibles, FALSE);
}

EvStructureElement *
ev_structure_accessible_get_element (EvStructureAccessible *accessible)
{
	return accessible->priv->element;
}

void
ev_structure_accessible_set_defunct (EvStructureAccessible *accessible)
{
	EvStructureAccessiblePrivate *priv = accessible->priv;
	guint i;

	for (i = 0; priv->children && i < priv->children->len; i++)
		ev_structure_accessible_set_defunct (g_ptr_array_index (priv->children, i));

	atk_object_notify_state_change (ATK_OBJECT (accessible), ATK_STATE_DEFUNCT, TRUE);
}
