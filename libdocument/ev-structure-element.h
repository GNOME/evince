/* ev-structure-element.h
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

#pragma once

#if !defined (__EV_EVINCE_DOCUMENT_H_INSIDE__) && !defined (EVINCE_COMPILATION)
#error "Only <evince-document.h> can be included directly."
#endif

#include <glib-object.h>

#include "ev-macros.h"
#include "ev-document.h"

G_BEGIN_DECLS

/**
 * EvStructureElementKind:
 * @EV_STRUCTURE_ELEMENT_KIND_UNKNOWN: an element of a kind not listed here
 * @EV_STRUCTURE_ELEMENT_KIND_DOCUMENT: a whole document
 * @EV_STRUCTURE_ELEMENT_KIND_PART: a large division of a document
 * @EV_STRUCTURE_ELEMENT_KIND_ARTICLE: a self-contained body of text
 * @EV_STRUCTURE_ELEMENT_KIND_SECTION: a section
 * @EV_STRUCTURE_ELEMENT_KIND_DIV: a generic block-level grouping
 * @EV_STRUCTURE_ELEMENT_KIND_SPAN: a generic inline-level grouping
 * @EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH: a paragraph
 * @EV_STRUCTURE_ELEMENT_KIND_HEADING: a heading, see ev_structure_element_get_heading_level()
 * @EV_STRUCTURE_ELEMENT_KIND_LIST: a list
 * @EV_STRUCTURE_ELEMENT_KIND_LIST_ITEM: an item of a list
 * @EV_STRUCTURE_ELEMENT_KIND_LIST_LABEL: the label (bullet or number) of a list item
 * @EV_STRUCTURE_ELEMENT_KIND_LIST_BODY: the body of a list item
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE: a table
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE_ROW: a row of a table
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE_HEADER_CELL: a header cell of a table
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE_DATA_CELL: a data cell of a table
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE_HEADER: a group of header rows of a table
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE_BODY: a group of body rows of a table
 * @EV_STRUCTURE_ELEMENT_KIND_TABLE_FOOTER: a group of footer rows of a table
 * @EV_STRUCTURE_ELEMENT_KIND_FIGURE: a figure or image, see ev_structure_element_get_alt_text()
 * @EV_STRUCTURE_ELEMENT_KIND_FORMULA: a mathematical formula
 * @EV_STRUCTURE_ELEMENT_KIND_FORM: a form field
 * @EV_STRUCTURE_ELEMENT_KIND_LINK: a link
 * @EV_STRUCTURE_ELEMENT_KIND_ANNOT: an annotation
 * @EV_STRUCTURE_ELEMENT_KIND_QUOTE: an inline quotation
 * @EV_STRUCTURE_ELEMENT_KIND_BLOCK_QUOTE: a block quotation
 * @EV_STRUCTURE_ELEMENT_KIND_CAPTION: a caption of a figure or table
 * @EV_STRUCTURE_ELEMENT_KIND_CODE: computer code
 * @EV_STRUCTURE_ELEMENT_KIND_NOTE: a note, such as a footnote
 * @EV_STRUCTURE_ELEMENT_KIND_REFERENCE: a reference to other content
 * @EV_STRUCTURE_ELEMENT_KIND_BIBLIOGRAPHY_ENTRY: a bibliography entry
 * @EV_STRUCTURE_ELEMENT_KIND_TOC: a table of contents
 * @EV_STRUCTURE_ELEMENT_KIND_TOC_ITEM: an item of a table of contents
 * @EV_STRUCTURE_ELEMENT_KIND_INDEX: an index
 * @EV_STRUCTURE_ELEMENT_KIND_NON_STRUCT: a grouping with no structural meaning
 *
 * The kind of a #EvStructureElement, modelled after the standard
 * structure types of tagged PDF.
 *
 * Since: 49.0
 */
typedef enum {
	EV_STRUCTURE_ELEMENT_KIND_UNKNOWN,
	EV_STRUCTURE_ELEMENT_KIND_DOCUMENT,
	EV_STRUCTURE_ELEMENT_KIND_PART,
	EV_STRUCTURE_ELEMENT_KIND_ARTICLE,
	EV_STRUCTURE_ELEMENT_KIND_SECTION,
	EV_STRUCTURE_ELEMENT_KIND_DIV,
	EV_STRUCTURE_ELEMENT_KIND_SPAN,
	EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH,
	EV_STRUCTURE_ELEMENT_KIND_HEADING,
	EV_STRUCTURE_ELEMENT_KIND_LIST,
	EV_STRUCTURE_ELEMENT_KIND_LIST_ITEM,
	EV_STRUCTURE_ELEMENT_KIND_LIST_LABEL,
	EV_STRUCTURE_ELEMENT_KIND_LIST_BODY,
	EV_STRUCTURE_ELEMENT_KIND_TABLE,
	EV_STRUCTURE_ELEMENT_KIND_TABLE_ROW,
	EV_STRUCTURE_ELEMENT_KIND_TABLE_HEADER_CELL,
	EV_STRUCTURE_ELEMENT_KIND_TABLE_DATA_CELL,
	EV_STRUCTURE_ELEMENT_KIND_TABLE_HEADER,
	EV_STRUCTURE_ELEMENT_KIND_TABLE_BODY,
	EV_STRUCTURE_ELEMENT_KIND_TABLE_FOOTER,
	EV_STRUCTURE_ELEMENT_KIND_FIGURE,
	EV_STRUCTURE_ELEMENT_KIND_FORMULA,
	EV_STRUCTURE_ELEMENT_KIND_FORM,
	EV_STRUCTURE_ELEMENT_KIND_LINK,
	EV_STRUCTURE_ELEMENT_KIND_ANNOT,
	EV_STRUCTURE_ELEMENT_KIND_QUOTE,
	EV_STRUCTURE_ELEMENT_KIND_BLOCK_QUOTE,
	EV_STRUCTURE_ELEMENT_KIND_CAPTION,
	EV_STRUCTURE_ELEMENT_KIND_CODE,
	EV_STRUCTURE_ELEMENT_KIND_NOTE,
	EV_STRUCTURE_ELEMENT_KIND_REFERENCE,
	EV_STRUCTURE_ELEMENT_KIND_BIBLIOGRAPHY_ENTRY,
	EV_STRUCTURE_ELEMENT_KIND_TOC,
	EV_STRUCTURE_ELEMENT_KIND_TOC_ITEM,
	EV_STRUCTURE_ELEMENT_KIND_INDEX,
	EV_STRUCTURE_ELEMENT_KIND_NON_STRUCT
} EvStructureElementKind;

#define EV_TYPE_STRUCTURE_ELEMENT (ev_structure_element_get_type ())

EV_PUBLIC
G_DECLARE_FINAL_TYPE (EvStructureElement, ev_structure_element, EV, STRUCTURE_ELEMENT, GObject)

EV_PUBLIC
EvStructureElement     *ev_structure_element_new               (EvStructureElementKind kind);
EV_PUBLIC
EvStructureElementKind  ev_structure_element_get_kind          (EvStructureElement    *element);
EV_PUBLIC
gint                    ev_structure_element_get_heading_level (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_set_heading_level (EvStructureElement    *element,
								 gint                   level);
EV_PUBLIC
gint                    ev_structure_element_get_page          (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_set_page          (EvStructureElement    *element,
								 gint                   page);
EV_PUBLIC
const gchar            *ev_structure_element_get_text          (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_set_text          (EvStructureElement    *element,
								 const gchar           *text);
EV_PUBLIC
const gchar            *ev_structure_element_get_alt_text      (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_set_alt_text      (EvStructureElement    *element,
								 const gchar           *alt_text);
EV_PUBLIC
const gchar            *ev_structure_element_get_actual_text   (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_set_actual_text   (EvStructureElement    *element,
								 const gchar           *actual_text);
EV_PUBLIC
const gchar            *ev_structure_element_get_language      (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_set_language      (EvStructureElement    *element,
								 const gchar           *language);
EV_PUBLIC
gboolean                ev_structure_element_get_text_range    (EvStructureElement    *element,
								 gint                  *start_offset,
								 gint                  *end_offset);
EV_PUBLIC
void                    ev_structure_element_set_text_range    (EvStructureElement    *element,
								 gint                   start_offset,
								 gint                   end_offset);
EV_PUBLIC
gboolean                ev_structure_element_get_area          (EvStructureElement    *element,
								 EvRectangle           *area);
EV_PUBLIC
void                    ev_structure_element_set_area          (EvStructureElement    *element,
								 const EvRectangle     *area);
EV_PUBLIC
EvStructureElement     *ev_structure_element_get_parent        (EvStructureElement    *element);
EV_PUBLIC
GList                  *ev_structure_element_get_children      (EvStructureElement    *element);
EV_PUBLIC
void                    ev_structure_element_append_child      (EvStructureElement    *element,
								 EvStructureElement    *child);

G_END_DECLS
