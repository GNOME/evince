/* ev-document-structure.h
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
#include <glib.h>

#include "ev-macros.h"
#include "ev-document.h"
#include "ev-structure-element.h"

G_BEGIN_DECLS

#define EV_TYPE_DOCUMENT_STRUCTURE            (ev_document_structure_get_type ())
#define EV_DOCUMENT_STRUCTURE(o)              (G_TYPE_CHECK_INSTANCE_CAST ((o), EV_TYPE_DOCUMENT_STRUCTURE, EvDocumentStructure))
#define EV_IS_DOCUMENT_STRUCTURE(o)           (G_TYPE_CHECK_INSTANCE_TYPE ((o), EV_TYPE_DOCUMENT_STRUCTURE))
#define EV_DOCUMENT_STRUCTURE_IFACE(k)        (G_TYPE_CHECK_CLASS_CAST((k), EV_TYPE_DOCUMENT_STRUCTURE, EvDocumentStructureInterface))
#define EV_IS_DOCUMENT_STRUCTURE_IFACE(k)     (G_TYPE_CHECK_CLASS_TYPE ((k), EV_TYPE_DOCUMENT_STRUCTURE))
#define EV_DOCUMENT_STRUCTURE_GET_IFACE(inst) (G_TYPE_INSTANCE_GET_INTERFACE ((inst), EV_TYPE_DOCUMENT_STRUCTURE, EvDocumentStructureInterface))

typedef struct _EvDocumentStructure          EvDocumentStructure;
typedef struct _EvDocumentStructureInterface EvDocumentStructureInterface;

/**
 * EvDocumentStructureInterface:
 * @base_iface: the parent interface
 * @has_structure: returns whether the document has a logical structure
 * @get_page_elements: returns the structure elements of a page
 *
 * Since: 48.6
 */
struct _EvDocumentStructureInterface {
	GTypeInterface base_iface;

	/* Methods */
	gboolean  (* has_structure)     (EvDocumentStructure *document_structure);
	GList    *(* get_page_elements) (EvDocumentStructure *document_structure,
					 EvPage              *page);
};

EV_PUBLIC
GType     ev_document_structure_get_type          (void) G_GNUC_CONST;
EV_PUBLIC
gboolean  ev_document_structure_has_structure     (EvDocumentStructure *document_structure);
EV_PUBLIC
GList    *ev_document_structure_get_page_elements (EvDocumentStructure *document_structure,
						   EvPage              *page);

G_END_DECLS
