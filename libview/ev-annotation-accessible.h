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
#include "ev-annotation.h"

#define EV_TYPE_ANNOTATION_ACCESSIBLE      (ev_annotation_accessible_get_type ())
#define EV_ANNOTATION_ACCESSIBLE(obj)      (G_TYPE_CHECK_INSTANCE_CAST ((obj), EV_TYPE_ANNOTATION_ACCESSIBLE, EvAnnotationAccessible))
#define EV_IS_ANNOTATION_ACCESSIBLE(obj)   (G_TYPE_CHECK_INSTANCE_TYPE ((obj), EV_TYPE_ANNOTATION_ACCESSIBLE))

typedef struct _EvAnnotationAccessible        EvAnnotationAccessible;
typedef struct _EvAnnotationAccessibleClass   EvAnnotationAccessibleClass;
typedef struct _EvAnnotationAccessiblePrivate EvAnnotationAccessiblePrivate;

struct _EvAnnotationAccessible {
	AtkObject parent;
	EvAnnotationAccessiblePrivate *priv;
};

struct _EvAnnotationAccessibleClass {
	AtkObjectClass parent_class;
};

GType                   ev_annotation_accessible_get_type (void);
EvAnnotationAccessible *ev_annotation_accessible_new      (EvPageAccessible *page,
							   EvAnnotation     *annot,
							   EvRectangle      *area);
EvAnnotation           *ev_annotation_accessible_get_annotation (EvAnnotationAccessible *accessible);
void                    ev_annotation_accessible_set_area       (EvAnnotationAccessible *accessible,
								 const EvRectangle      *area);
