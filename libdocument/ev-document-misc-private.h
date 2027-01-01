/*
 * Copyright (C) 2027 Germán Poo-Caamaño <gpoo@gnome.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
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

G_BEGIN_DECLS

/* The texture uses the pixels of the pixbuf, without a copy */
static inline GdkTexture *
_ev_document_misc_texture_from_pixbuf (GdkPixbuf *pixbuf)
{
	g_autoptr (GBytes) bytes = NULL;

	g_return_val_if_fail (GDK_IS_PIXBUF (pixbuf), NULL);

	bytes = g_bytes_new_with_free_func (gdk_pixbuf_read_pixels (pixbuf),
					    gdk_pixbuf_get_byte_length (pixbuf),
					    g_object_unref,
					    g_object_ref (pixbuf));

	return gdk_memory_texture_new (gdk_pixbuf_get_width (pixbuf),
				       gdk_pixbuf_get_height (pixbuf),
				       gdk_pixbuf_get_has_alpha (pixbuf) ?
				       GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8,
				       bytes,
				       gdk_pixbuf_get_rowstride (pixbuf));
}

G_END_DECLS
