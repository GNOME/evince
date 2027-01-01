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

#if !defined (__EV_EVINCE_DOCUMENT_H_INSIDE__) && !defined (EVINCE_COMPILATION)
#error "Only <evince-document.h> can be included directly."
#endif

#include <gio/gio.h>
#include <glib-object.h>

#include "ev-link.h"
#include "ev-macros.h"

G_BEGIN_DECLS

#define EV_TYPE_OUTLINE_ITEM (ev_outline_item_get_type ())

EV_PUBLIC
G_DECLARE_FINAL_TYPE (EvOutlineItem, ev_outline_item, EV, OUTLINE_ITEM, GObject)

EV_PUBLIC
EvOutlineItem *ev_outline_item_new            (const gchar   *title,
					       EvLink        *link,
					       gboolean       expand,
					       GListModel    *children);
EV_PUBLIC
const gchar   *ev_outline_item_get_title      (EvOutlineItem *item);
EV_PUBLIC
EvLink        *ev_outline_item_get_link       (EvOutlineItem *item);
EV_PUBLIC
gboolean       ev_outline_item_get_expand     (EvOutlineItem *item);
EV_PUBLIC
const gchar   *ev_outline_item_get_page_label (EvOutlineItem *item);
EV_PUBLIC
void           ev_outline_item_set_page_label (EvOutlineItem *item,
					       const gchar   *page_label);
EV_PUBLIC
GListModel    *ev_outline_item_get_children   (EvOutlineItem *item);

G_END_DECLS
