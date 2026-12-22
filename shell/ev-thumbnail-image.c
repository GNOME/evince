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

/* An image that draws a thumbnail pixel by pixel. GtkImage and GtkPicture
 * scale a texture to their size in logical pixels and draw it where they
 * are, which at fractional scales is often not a whole device pixel. */

#include <config.h>

#include <math.h>

#include "ev-thumbnail-image.h"
#include "ev-utils.h"

struct _EvThumbnailImage {
	GtkWidget      parent_instance;

	GdkPaintable  *paintable;
	gboolean       drop_shadow;

	/* The adjustments of the scrolled window, while mapped */
	GtkAdjustment *hadjustment;
	GtkAdjustment *vadjustment;
};

enum {
	PROP_0,
	PROP_PAINTABLE,
	PROP_DROP_SHADOW,
	N_PROPS
};

static GParamSpec *props[N_PROPS];

G_DEFINE_TYPE (EvThumbnailImage, ev_thumbnail_image, GTK_TYPE_WIDGET)

/* The shadow of the icon-dropshadow style class of GTK, which only
 * applies to its own images */
static const GskShadow drop_shadow[] = {
	{ { 0, 0, 0, 0.05 }, 0, 1, 12 },
	{ { 0, 0, 0, 0.05 }, 0, -1, 0 },
	{ { 0, 0, 0, 0.1 }, 1, 0, 0 },
	{ { 0, 0, 0, 0.3 }, 0, 1, 0 },
	{ { 0, 0, 0, 0.1 }, -1, 0, 0 },
};

static void
snapshot_icon (GtkWidget    *widget,
	       GtkSnapshot  *snapshot,
	       GdkPaintable *icon)
{
	int width = gtk_widget_get_width (widget);
	int height = gtk_widget_get_height (widget);
	int size = MIN (width, height);

	gtk_snapshot_translate (snapshot,
				&GRAPHENE_POINT_INIT ((width - size) / 2,
						      (height - size) / 2));

	if (GTK_IS_SYMBOLIC_PAINTABLE (icon)) {
		GdkRGBA color;

		gtk_widget_get_color (widget, &color);
		gtk_symbolic_paintable_snapshot_symbolic (GTK_SYMBOLIC_PAINTABLE (icon),
							  snapshot, size, size,
							  &color, 1);
	} else {
		gdk_paintable_snapshot (icon, snapshot, size, size);
	}
}

static void
snapshot_texture (GtkWidget   *widget,
		  GtkSnapshot *snapshot,
		  GdkTexture  *texture)
{
	double           scale = ev_widget_get_surface_scale (widget);
	double           width = gdk_texture_get_width (texture);
	double           height = gdk_texture_get_height (texture);
	double           fit;
	graphene_point_t origin, point;
	GtkNative       *native = gtk_widget_get_native (widget);

	/* A texture made for this scale is less than one logical pixel away
	 * from the size of the widget. Others are scaled to fit, until they
	 * are rendered again */
	fit = MIN (gtk_widget_get_width (widget) * scale / width,
		   gtk_widget_get_height (widget) * scale / height);
	if (fabs (fit - 1) * MAX (width, height) <= scale)
		fit = 1;
	width *= fit;
	height *= fit;

	origin = GRAPHENE_POINT_INIT ((gtk_widget_get_width (widget) - width / scale) / 2,
				      (gtk_widget_get_height (widget) - height / scale) / 2);

	/* Move it to the nearest device pixel */
	if (native != NULL &&
	    gtk_widget_compute_point (widget, GTK_WIDGET (native), &origin, &point)) {
		double x, y;

		gtk_native_get_surface_transform (native, &x, &y);
		x = (x + point.x) * scale;
		y = (y + point.y) * scale;
		origin.x += (round (x) - x) / scale;
		origin.y += (round (y) - y) / scale;
	}

	gtk_snapshot_translate (snapshot, &origin);
	gtk_snapshot_scale (snapshot, 1 / scale, 1 / scale);
	gtk_snapshot_append_scaled_texture (snapshot, texture,
					    fit == 1 ? GSK_SCALING_FILTER_NEAREST
						     : GSK_SCALING_FILTER_TRILINEAR,
					    &GRAPHENE_RECT_INIT (0, 0, width, height));
}

static void
ev_thumbnail_image_snapshot (GtkWidget   *widget,
			     GtkSnapshot *snapshot)
{
	EvThumbnailImage *image = EV_THUMBNAIL_IMAGE (widget);

	if (image->paintable == NULL)
		return;

	if (image->drop_shadow)
		gtk_snapshot_push_shadow (snapshot, drop_shadow, G_N_ELEMENTS (drop_shadow));

	gtk_snapshot_save (snapshot);
	if (GDK_IS_TEXTURE (image->paintable))
		snapshot_texture (widget, snapshot, GDK_TEXTURE (image->paintable));
	else
		snapshot_icon (widget, snapshot, image->paintable);
	gtk_snapshot_restore (snapshot);

	if (image->drop_shadow)
		gtk_snapshot_pop (snapshot);
}

/* GTK reuses the last snapshot of a widget that only moves, but the
 * distance to the nearest device pixel changes with the position */
static void
ev_thumbnail_image_map (GtkWidget *widget)
{
	EvThumbnailImage  *image = EV_THUMBNAIL_IMAGE (widget);
	GtkScrolledWindow *swindow;

	GTK_WIDGET_CLASS (ev_thumbnail_image_parent_class)->map (widget);

	swindow = GTK_SCROLLED_WINDOW (gtk_widget_get_ancestor (widget, GTK_TYPE_SCROLLED_WINDOW));
	if (swindow == NULL)
		return;

	image->hadjustment = g_object_ref (gtk_scrolled_window_get_hadjustment (swindow));
	image->vadjustment = g_object_ref (gtk_scrolled_window_get_vadjustment (swindow));
	g_signal_connect_swapped (image->hadjustment, "changed",
				  G_CALLBACK (gtk_widget_queue_draw), widget);
	g_signal_connect_swapped (image->vadjustment, "changed",
				  G_CALLBACK (gtk_widget_queue_draw), widget);
	g_signal_connect_swapped (image->vadjustment, "value-changed",
				  G_CALLBACK (gtk_widget_queue_draw), widget);
}

static void
ev_thumbnail_image_unmap (GtkWidget *widget)
{
	EvThumbnailImage *image = EV_THUMBNAIL_IMAGE (widget);

	if (image->vadjustment != NULL) {
		g_signal_handlers_disconnect_by_data (image->hadjustment, widget);
		g_signal_handlers_disconnect_by_data (image->vadjustment, widget);
		g_clear_object (&image->hadjustment);
		g_clear_object (&image->vadjustment);
	}

	GTK_WIDGET_CLASS (ev_thumbnail_image_parent_class)->unmap (widget);
}

static void
ev_thumbnail_image_set_property (GObject      *object,
				 guint         prop_id,
				 const GValue *value,
				 GParamSpec   *pspec)
{
	EvThumbnailImage *image = EV_THUMBNAIL_IMAGE (object);

	switch (prop_id) {
	case PROP_PAINTABLE:
		if (g_set_object (&image->paintable, g_value_get_object (value)))
			gtk_widget_queue_draw (GTK_WIDGET (image));
		break;
	case PROP_DROP_SHADOW:
		image->drop_shadow = g_value_get_boolean (value);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_thumbnail_image_dispose (GObject *object)
{
	EvThumbnailImage *image = EV_THUMBNAIL_IMAGE (object);

	g_clear_object (&image->paintable);

	G_OBJECT_CLASS (ev_thumbnail_image_parent_class)->dispose (object);
}

static void
ev_thumbnail_image_class_init (EvThumbnailImageClass *klass)
{
	GObjectClass   *object_class = G_OBJECT_CLASS (klass);
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

	object_class->set_property = ev_thumbnail_image_set_property;
	object_class->dispose = ev_thumbnail_image_dispose;
	widget_class->snapshot = ev_thumbnail_image_snapshot;
	widget_class->map = ev_thumbnail_image_map;
	widget_class->unmap = ev_thumbnail_image_unmap;

	/* A GdkTexture, drawn in device pixels, or an icon */
	props[PROP_PAINTABLE] =
		g_param_spec_object ("paintable", NULL, NULL,
				     GDK_TYPE_PAINTABLE,
				     G_PARAM_WRITABLE | G_PARAM_STATIC_STRINGS);
	props[PROP_DROP_SHADOW] =
		g_param_spec_boolean ("drop-shadow", NULL, NULL,
				      FALSE,
				      G_PARAM_WRITABLE | G_PARAM_CONSTRUCT_ONLY |
				      G_PARAM_STATIC_STRINGS);
	g_object_class_install_properties (object_class, N_PROPS, props);

	gtk_widget_class_set_css_name (widget_class, "image");
	gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void
ev_thumbnail_image_init (EvThumbnailImage *image)
{
}
