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

#pragma once

#if !defined (EVINCE_COMPILATION)
#error "This is a private header."
#endif

#include <gtk/gtk-a11y.h>
#include "ev-page-accessible.h"
#include "ev-structure-element.h"

#define EV_TYPE_STRUCTURE_ACCESSIBLE      (ev_structure_accessible_get_type ())
#define EV_STRUCTURE_ACCESSIBLE(obj)      (G_TYPE_CHECK_INSTANCE_CAST ((obj), EV_TYPE_STRUCTURE_ACCESSIBLE, EvStructureAccessible))
#define EV_IS_STRUCTURE_ACCESSIBLE(obj)   (G_TYPE_CHECK_INSTANCE_TYPE ((obj), EV_TYPE_STRUCTURE_ACCESSIBLE))

typedef struct _EvStructureAccessible        EvStructureAccessible;
typedef struct _EvStructureAccessibleClass   EvStructureAccessibleClass;
typedef struct _EvStructureAccessiblePrivate EvStructureAccessiblePrivate;

struct _EvStructureAccessible {
	AtkObject parent;
	EvStructureAccessiblePrivate *priv;
};

struct _EvStructureAccessibleClass {
	AtkObjectClass parent_class;
};

GType               ev_structure_accessible_get_type    (void);
void                ev_structure_accessible_build       (EvPageAccessible *page,
							 AtkObject        *parent,
							 GList            *elements,
							 GPtrArray        *accessibles);
EvStructureElement *ev_structure_accessible_get_element (EvStructureAccessible *accessible);
void                ev_structure_accessible_set_defunct (EvStructureAccessible *accessible);
