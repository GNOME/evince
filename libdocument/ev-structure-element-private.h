/* ev-structure-element-private.h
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

#if !defined (EVINCE_COMPILATION)
#error "This header is private to Evince and its backends."
#endif

#include "ev-macros.h"
#include "ev-structure-element.h"

G_BEGIN_DECLS

/* For backends building the structure tree */
EV_PRIVATE
void                    ev_structure_element_set_heading_level (EvStructureElement    *element,
								 gint                   level);
EV_PRIVATE
void                    ev_structure_element_set_text          (EvStructureElement    *element,
								 const gchar           *text);
EV_PRIVATE
void                    ev_structure_element_set_alt_text      (EvStructureElement    *element,
								 const gchar           *alt_text);
EV_PRIVATE
void                    ev_structure_element_set_actual_text   (EvStructureElement    *element,
								 const gchar           *actual_text);
EV_PRIVATE
void                    ev_structure_element_set_language      (EvStructureElement    *element,
								 const gchar           *language);
EV_PRIVATE
void                    ev_structure_element_set_text_range    (EvStructureElement    *element,
								 gint                   start_offset,
								 gint                   end_offset);
EV_PRIVATE
void                    ev_structure_element_set_area          (EvStructureElement    *element,
								 const EvRectangle     *area);
EV_PRIVATE
void                    ev_structure_element_append_child      (EvStructureElement    *element,
								 EvStructureElement    *child);

G_END_DECLS
