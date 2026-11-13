/* ev-document-structure.c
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

#include "ev-document-structure.h"

/**
 * EvDocumentStructure:
 *
 * Interface for documents with a logical structure, such as tagged PDF.
 *
 * The structure describes the document contents in reading order:
 * headings with their levels, paragraphs, lists, tables, figures with
 * their alternate descriptions, and so on. It is meant to be used to
 * make documents accessible, and does not depend on any accessibility
 * toolkit.
 *
 * Since: 49.0
 */

G_DEFINE_INTERFACE (EvDocumentStructure, ev_document_structure, 0)

static void
ev_document_structure_default_init (EvDocumentStructureInterface *klass)
{
}

/**
 * ev_document_structure_has_structure:
 * @document_structure: an #EvDocumentStructure
 *
 * Returns whether the document has a logical structure. For instance,
 * a PDF document has one only when it is tagged.
 *
 * Returns: %TRUE if the document has a logical structure
 *
 * Since: 49.0
 */
gboolean
ev_document_structure_has_structure (EvDocumentStructure *document_structure)
{
	EvDocumentStructureInterface *iface;

	g_return_val_if_fail (EV_IS_DOCUMENT_STRUCTURE (document_structure), FALSE);

	iface = EV_DOCUMENT_STRUCTURE_GET_IFACE (document_structure);
	if (!iface->has_structure)
		return FALSE;

	return iface->has_structure (document_structure);
}

/**
 * ev_document_structure_get_page_elements:
 * @document_structure: an #EvDocumentStructure
 * @page: an #EvPage
 *
 * Gets the structure elements with contents on @page, as a forest of
 * trees in reading order. Elements whose contents span several pages,
 * such as a section, are returned for each of those pages, with only
 * the descendants that are on that page. Text ranges and areas of the
 * elements refer to @page.
 *
 * This function may be slow, and must be called with the document
 * mutex held when the document is used by other threads.
 *
 * Returns: (transfer full) (element-type EvStructureElement): the
 *   top-level structure elements of @page, or %NULL if the document has
 *   no structure or the page has no structure elements. Free with
 *   g_list_free_full() and g_object_unref().
 *
 * Since: 49.0
 */
GList *
ev_document_structure_get_page_elements (EvDocumentStructure *document_structure,
					 EvPage              *page)
{
	EvDocumentStructureInterface *iface;

	g_return_val_if_fail (EV_IS_DOCUMENT_STRUCTURE (document_structure), NULL);
	g_return_val_if_fail (EV_IS_PAGE (page), NULL);

	iface = EV_DOCUMENT_STRUCTURE_GET_IFACE (document_structure);
	if (!iface->get_page_elements)
		return NULL;

	return iface->get_page_elements (document_structure, page);
}
