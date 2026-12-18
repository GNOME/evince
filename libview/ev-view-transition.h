/* ev-view-transition.h
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2010 Carlos Garcia Campos <carlosgc@gnome.org>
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

#include <gtk/gtk.h>
#include <evince-document.h>

/* Appends to @snapshot the transition of @effect between the pages
 * @previous (may be NULL) and @current, drawn in @area, with their
 * colours inverted if @inverted_colors. @progress goes from 0 (the
 * previous page) to 1 (the current one). Returns FALSE, without drawing
 * anything, if the transition cannot be drawn. */
gboolean ev_view_transition_snapshot (GtkSnapshot           *snapshot,
				      GskRenderer           *renderer,
				      EvTransitionEffect    *effect,
				      GdkTexture            *previous,
				      GdkTexture            *current,
				      const graphene_rect_t *area,
				      gdouble                progress,
				      gboolean               inverted_colors);
