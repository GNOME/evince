/* ev-structure-element.c
 *  this file is part of evince, a gnome document viewer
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

#include "ev-structure-element.h"

/**
 * EvStructureElement:
 *
 * An element of the logical structure of a document, such as a heading,
 * a paragraph, a list or a figure.
 *
 * Structure elements form a tree in reading order. They are created by
 * backends implementing #EvDocumentStructure.
 *
 * Since: 49.0
 */
struct _EvStructureElement {
	GObject parent_instance;

	EvStructureElementKind kind;
	gint                   heading_level;
	gint                   page;

	gchar                 *text;
	gchar                 *alt_text;
	gchar                 *actual_text;
	gchar                 *language;

	gboolean               has_text_range;
	gint                   start_offset;
	gint                   end_offset;

	gboolean               has_area;
	EvRectangle            area;

	EvStructureElement    *parent;
	GList                 *children;
};

G_DEFINE_TYPE (EvStructureElement, ev_structure_element, G_TYPE_OBJECT)

static void
ev_structure_element_dispose (GObject *object)
{
	EvStructureElement *element = EV_STRUCTURE_ELEMENT (object);
	GList *l;

	for (l = element->children; l; l = l->next)
		EV_STRUCTURE_ELEMENT (l->data)->parent = NULL;
	g_list_free_full (g_steal_pointer (&element->children), g_object_unref);

	G_OBJECT_CLASS (ev_structure_element_parent_class)->dispose (object);
}

static void
ev_structure_element_finalize (GObject *object)
{
	EvStructureElement *element = EV_STRUCTURE_ELEMENT (object);

	g_free (element->text);
	g_free (element->alt_text);
	g_free (element->actual_text);
	g_free (element->language);

	G_OBJECT_CLASS (ev_structure_element_parent_class)->finalize (object);
}

static void
ev_structure_element_class_init (EvStructureElementClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);

	object_class->dispose = ev_structure_element_dispose;
	object_class->finalize = ev_structure_element_finalize;
}

static void
ev_structure_element_init (EvStructureElement *element)
{
	element->page = -1;
	element->start_offset = -1;
	element->end_offset = -1;
}

/**
 * ev_structure_element_new:
 * @kind: the kind of the element
 *
 * Creates a new structure element. This is meant to be used by backends.
 *
 * Returns: (transfer full): a new #EvStructureElement
 *
 * Since: 49.0
 */
EvStructureElement *
ev_structure_element_new (EvStructureElementKind kind)
{
	EvStructureElement *element;

	element = g_object_new (EV_TYPE_STRUCTURE_ELEMENT, NULL);
	element->kind = kind;

	return element;
}

/**
 * ev_structure_element_get_kind:
 * @element: a #EvStructureElement
 *
 * Returns: the kind of @element
 *
 * Since: 49.0
 */
EvStructureElementKind
ev_structure_element_get_kind (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), EV_STRUCTURE_ELEMENT_KIND_UNKNOWN);

	return element->kind;
}

/**
 * ev_structure_element_get_heading_level:
 * @element: a #EvStructureElement
 *
 * Gets the level of a heading, from 1 (the most important) to 6.
 * Generic headings, whose level depends on their nesting (H in PDF),
 * have level 0.
 *
 * Returns: the heading level, or 0 if @element is not a heading or its
 *   level is not known
 *
 * Since: 49.0
 */
gint
ev_structure_element_get_heading_level (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), 0);

	return element->heading_level;
}

/**
 * ev_structure_element_set_heading_level:
 * @element: a #EvStructureElement
 * @level: the heading level, or 0 if not known
 *
 * Sets the level of a heading element.
 *
 * Since: 49.0
 */
void
ev_structure_element_set_heading_level (EvStructureElement *element,
					gint                level)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));
	g_return_if_fail (level >= 0);

	element->heading_level = level;
}

/**
 * ev_structure_element_get_page:
 * @element: a #EvStructureElement
 *
 * Returns: the index of the page @element was retrieved for, or -1
 *
 * Since: 49.0
 */
gint
ev_structure_element_get_page (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), -1);

	return element->page;
}

/**
 * ev_structure_element_set_page:
 * @element: a #EvStructureElement
 * @page: a page index, or -1
 *
 * Since: 49.0
 */
void
ev_structure_element_set_page (EvStructureElement *element,
			       gint                page)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));

	element->page = page;
}

/**
 * ev_structure_element_get_text:
 * @element: a #EvStructureElement
 *
 * Gets the text contents of @element and its descendants on the page
 * it was retrieved for.
 *
 * Returns: (nullable): the text of @element
 *
 * Since: 49.0
 */
const gchar *
ev_structure_element_get_text (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), NULL);

	return element->text;
}

/**
 * ev_structure_element_set_text:
 * @element: a #EvStructureElement
 * @text: (nullable): the text contents
 *
 * Since: 49.0
 */
void
ev_structure_element_set_text (EvStructureElement *element,
			       const gchar        *text)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));

	g_free (element->text);
	element->text = g_strdup (text);
}

/**
 * ev_structure_element_get_alt_text:
 * @element: a #EvStructureElement
 *
 * Gets the alternate description of @element, typically set for
 * figures and formulas.
 *
 * Returns: (nullable): the alternate description of @element
 *
 * Since: 49.0
 */
const gchar *
ev_structure_element_get_alt_text (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), NULL);

	return element->alt_text;
}

/**
 * ev_structure_element_set_alt_text:
 * @element: a #EvStructureElement
 * @alt_text: (nullable): the alternate description
 *
 * Since: 49.0
 */
void
ev_structure_element_set_alt_text (EvStructureElement *element,
				   const gchar        *alt_text)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));

	g_free (element->alt_text);
	element->alt_text = g_strdup (alt_text);
}

/**
 * ev_structure_element_get_actual_text:
 * @element: a #EvStructureElement
 *
 * Gets the replacement text of @element, which should be used instead
 * of its contents, for instance for a ligature or a hyphenated word.
 *
 * Returns: (nullable): the replacement text of @element
 *
 * Since: 49.0
 */
const gchar *
ev_structure_element_get_actual_text (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), NULL);

	return element->actual_text;
}

/**
 * ev_structure_element_set_actual_text:
 * @element: a #EvStructureElement
 * @actual_text: (nullable): the replacement text
 *
 * Since: 49.0
 */
void
ev_structure_element_set_actual_text (EvStructureElement *element,
				      const gchar        *actual_text)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));

	g_free (element->actual_text);
	element->actual_text = g_strdup (actual_text);
}

/**
 * ev_structure_element_get_language:
 * @element: a #EvStructureElement
 *
 * Returns: (nullable): the language of @element, as a language tag
 *   such as "en-US"
 *
 * Since: 49.0
 */
const gchar *
ev_structure_element_get_language (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), NULL);

	return element->language;
}

/**
 * ev_structure_element_set_language:
 * @element: a #EvStructureElement
 * @language: (nullable): a language tag
 *
 * Since: 49.0
 */
void
ev_structure_element_set_language (EvStructureElement *element,
				   const gchar        *language)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));

	g_free (element->language);
	element->language = g_strdup (language);
}

/**
 * ev_structure_element_get_text_range:
 * @element: a #EvStructureElement
 * @start_offset: (out) (optional): return location for the start offset
 * @end_offset: (out) (optional): return location for the end offset
 *
 * Gets the range of characters covered by @element in the text of the
 * page it was retrieved for, as returned by ev_document_text_get_text().
 * The offsets are in characters, and @end_offset is exclusive.
 *
 * The range goes from the first to the last character of the contents
 * of @element, which need not be contiguous: text that belongs to no
 * element, such as the dot leaders of a table of contents, can be in
 * between. Elements whose contents are apart, with text of other
 * elements in between, have no range.
 *
 * Returns: %TRUE if the range is known
 *
 * Since: 49.0
 */
gboolean
ev_structure_element_get_text_range (EvStructureElement *element,
				     gint               *start_offset,
				     gint               *end_offset)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), FALSE);

	if (start_offset)
		*start_offset = element->start_offset;
	if (end_offset)
		*end_offset = element->end_offset;

	return element->has_text_range;
}

/**
 * ev_structure_element_set_text_range:
 * @element: a #EvStructureElement
 * @start_offset: the start offset, in characters
 * @end_offset: the end offset, in characters (exclusive)
 *
 * Since: 49.0
 */
void
ev_structure_element_set_text_range (EvStructureElement *element,
				     gint                start_offset,
				     gint                end_offset)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));
	g_return_if_fail (start_offset >= 0 && start_offset <= end_offset);

	element->has_text_range = TRUE;
	element->start_offset = start_offset;
	element->end_offset = end_offset;
}

/**
 * ev_structure_element_get_area:
 * @element: a #EvStructureElement
 * @area: (out): return location for the area
 *
 * Gets the area covered by @element on the page it was retrieved for,
 * in page coordinates, in the same units as #EvMapping areas.
 *
 * Returns: %TRUE if the area is known
 *
 * Since: 49.0
 */
gboolean
ev_structure_element_get_area (EvStructureElement *element,
			       EvRectangle        *area)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), FALSE);
	g_return_val_if_fail (area != NULL, FALSE);

	if (element->has_area)
		*area = element->area;

	return element->has_area;
}

/**
 * ev_structure_element_set_area:
 * @element: a #EvStructureElement
 * @area: (nullable): the area, or %NULL to unset it
 *
 * Since: 49.0
 */
void
ev_structure_element_set_area (EvStructureElement *element,
			       const EvRectangle  *area)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));

	element->has_area = area != NULL;
	if (area)
		element->area = *area;
}

/**
 * ev_structure_element_get_parent:
 * @element: a #EvStructureElement
 *
 * Returns: (transfer none) (nullable): the parent of @element
 *
 * Since: 49.0
 */
EvStructureElement *
ev_structure_element_get_parent (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), NULL);

	return element->parent;
}

/**
 * ev_structure_element_get_children:
 * @element: a #EvStructureElement
 *
 * Returns: (transfer none) (element-type EvStructureElement): the
 *   children of @element, in reading order
 *
 * Since: 49.0
 */
GList *
ev_structure_element_get_children (EvStructureElement *element)
{
	g_return_val_if_fail (EV_IS_STRUCTURE_ELEMENT (element), NULL);

	return element->children;
}

/**
 * ev_structure_element_append_child:
 * @element: a #EvStructureElement
 * @child: (transfer none): a #EvStructureElement without parent
 *
 * Adds @child as the last child of @element. @element takes a
 * reference on @child.
 *
 * Since: 49.0
 */
void
ev_structure_element_append_child (EvStructureElement *element,
				   EvStructureElement *child)
{
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (element));
	g_return_if_fail (EV_IS_STRUCTURE_ELEMENT (child));
	g_return_if_fail (child->parent == NULL && child != element);

	child->parent = element;
	element->children = g_list_append (element->children, g_object_ref (child));
}
