/* ev-link-preview-page.c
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

#include "config.h"

#include "ev-link-preview-page.h"
#include "ev-view-private.h"

/* The part of a page shown in the preview of a link. A GtkPicture would
 * draw it at the position of the popover, which may be between two device
 * pixels, and blur or distort it. */
struct _EvLinkPreviewPage
{
	GtkWidget parent;

	GdkTexture *texture;
	gint        x;
	gint        y;
};

G_DEFINE_FINAL_TYPE (EvLinkPreviewPage, ev_link_preview_page, GTK_TYPE_WIDGET)

static void
ev_link_preview_page_snapshot (GtkWidget   *widget,
			       GtkSnapshot *snapshot)
{
	EvLinkPreviewPage *preview = EV_LINK_PREVIEW_PAGE (widget);
	graphene_rect_t    area;

	gtk_snapshot_push_clip (snapshot,
				&GRAPHENE_RECT_INIT (0, 0,
						     gtk_widget_get_width (widget),
						     gtk_widget_get_height (widget)));
	_ev_view_snapshot_save_at_device_pixels (widget, snapshot,
						 -preview->x, -preview->y,
						 0, 0, &area);
	area.size.width = gdk_texture_get_width (preview->texture);
	area.size.height = gdk_texture_get_height (preview->texture);
	_ev_view_snapshot_texture (snapshot, preview->texture, &area, FALSE);
	gtk_snapshot_restore (snapshot);
	gtk_snapshot_pop (snapshot);
}

static void
ev_link_preview_page_dispose (GObject *object)
{
	EvLinkPreviewPage *preview = EV_LINK_PREVIEW_PAGE (object);

	g_clear_object (&preview->texture);

	G_OBJECT_CLASS (ev_link_preview_page_parent_class)->dispose (object);
}

static void
ev_link_preview_page_class_init (EvLinkPreviewPageClass *klass)
{
	G_OBJECT_CLASS (klass)->dispose = ev_link_preview_page_dispose;
	GTK_WIDGET_CLASS (klass)->snapshot = ev_link_preview_page_snapshot;
}

static void
ev_link_preview_page_init (EvLinkPreviewPage *preview)
{
}

/* Shows @width x @height pixels of the page in @texture, from @x, @y.
 * @texture is in device pixels, the rest in logical pixels */
GtkWidget *
ev_link_preview_page_new (GdkTexture *texture,
			  gint        x,
			  gint        y,
			  gint        width,
			  gint        height)
{
	EvLinkPreviewPage *preview = g_object_new (EV_TYPE_LINK_PREVIEW_PAGE, NULL);

	preview->texture = g_object_ref (texture);
	preview->x = x;
	preview->y = y;
	gtk_widget_set_size_request (GTK_WIDGET (preview), width, height);

	return GTK_WIDGET (preview);
}
