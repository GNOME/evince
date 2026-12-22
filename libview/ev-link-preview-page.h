/* ev-link-preview-page.h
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
#error "This is a private header."
#endif

#include <gtk/gtk.h>

#define EV_TYPE_LINK_PREVIEW_PAGE (ev_link_preview_page_get_type ())
G_DECLARE_FINAL_TYPE (EvLinkPreviewPage, ev_link_preview_page, EV, LINK_PREVIEW_PAGE, GtkWidget)

GtkWidget *ev_link_preview_page_new (GdkTexture *texture,
				     gint        x,
				     gint        y,
				     gint        width,
				     gint        height);
