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

#include <config.h>

#include "ev-layer-item.h"

/**
 * EvLayerItem:
 *
 * A row in the tree of layers of a document, as listed by
 * [method@DocumentLayers.get_layers]. It is either a layer, or a title for
 * the layers below it.
 *
 * Since: 49.0
 */
struct _EvLayerItem {
	GObject base_instance;

	gchar      *title;
	EvLayer    *layer;
	GListModel *children;
};

enum {
	PROP_0,
	PROP_TITLE,
	PROP_LAYER,
	PROP_CHILDREN,
	N_PROPS
};

static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE (EvLayerItem, ev_layer_item, G_TYPE_OBJECT)

static void
ev_layer_item_finalize (GObject *object)
{
	EvLayerItem *item = EV_LAYER_ITEM (object);

	g_free (item->title);
	g_clear_object (&item->layer);
	g_clear_object (&item->children);

	G_OBJECT_CLASS (ev_layer_item_parent_class)->finalize (object);
}

static void
ev_layer_item_get_property (GObject    *object,
			    guint       prop_id,
			    GValue     *value,
			    GParamSpec *pspec)
{
	EvLayerItem *item = EV_LAYER_ITEM (object);

	switch (prop_id) {
	case PROP_TITLE:
		g_value_set_string (value, item->title);
		break;
	case PROP_LAYER:
		g_value_set_object (value, item->layer);
		break;
	case PROP_CHILDREN:
		g_value_set_object (value, item->children);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_layer_item_set_property (GObject      *object,
			    guint         prop_id,
			    const GValue *value,
			    GParamSpec   *pspec)
{
	EvLayerItem *item = EV_LAYER_ITEM (object);

	switch (prop_id) {
	case PROP_TITLE:
		item->title = g_value_dup_string (value);
		break;
	case PROP_LAYER:
		item->layer = g_value_dup_object (value);
		break;
	case PROP_CHILDREN:
		item->children = g_value_dup_object (value);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_layer_item_class_init (EvLayerItemClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	const GParamFlags flags = G_PARAM_READWRITE |
				  G_PARAM_CONSTRUCT_ONLY |
				  G_PARAM_STATIC_STRINGS;

	object_class->finalize = ev_layer_item_finalize;
	object_class->get_property = ev_layer_item_get_property;
	object_class->set_property = ev_layer_item_set_property;

	/**
	 * EvLayerItem:title:
	 *
	 * The title of the item. It comes from the document, and it is not
	 * markup.
	 *
	 * Since: 49.0
	 */
	props[PROP_TITLE] =
		g_param_spec_string ("title", NULL, NULL, NULL, flags);

	/**
	 * EvLayerItem:layer:
	 *
	 * The layer to show or hide, or %NULL if the item is only a title.
	 *
	 * Since: 49.0
	 */
	props[PROP_LAYER] =
		g_param_spec_object ("layer", NULL, NULL, EV_TYPE_LAYER, flags);

	/**
	 * EvLayerItem:children:
	 *
	 * The items below this one, as a #GListModel of #EvLayerItem, or
	 * %NULL if there are none.
	 *
	 * Since: 49.0
	 */
	props[PROP_CHILDREN] =
		g_param_spec_object ("children", NULL, NULL, G_TYPE_LIST_MODEL, flags);

	g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
ev_layer_item_init (EvLayerItem *item)
{
}

/**
 * ev_layer_item_new:
 * @title: the title of the item
 * @layer: (nullable): the layer, or %NULL if the item is only a title
 * @children: (nullable): a #GListModel of #EvLayerItem, or %NULL
 *
 * Returns: (transfer full): a new #EvLayerItem
 *
 * Since: 49.0
 */
EvLayerItem *
ev_layer_item_new (const gchar *title,
		   EvLayer     *layer,
		   GListModel  *children)
{
	return g_object_new (EV_TYPE_LAYER_ITEM,
			     "title", title,
			     "layer", layer,
			     "children", children,
			     NULL);
}

/**
 * ev_layer_item_get_title:
 * @item: an #EvLayerItem
 *
 * Returns: the title of the item, which is not markup
 *
 * Since: 49.0
 */
const gchar *
ev_layer_item_get_title (EvLayerItem *item)
{
	g_return_val_if_fail (EV_IS_LAYER_ITEM (item), NULL);

	return item->title;
}

/**
 * ev_layer_item_get_layer:
 * @item: an #EvLayerItem
 *
 * Returns: (transfer none) (nullable): the layer, or %NULL if the item is
 *   only a title
 *
 * Since: 49.0
 */
EvLayer *
ev_layer_item_get_layer (EvLayerItem *item)
{
	g_return_val_if_fail (EV_IS_LAYER_ITEM (item), NULL);

	return item->layer;
}

/**
 * ev_layer_item_get_children:
 * @item: an #EvLayerItem
 *
 * Returns: (transfer none) (nullable): a #GListModel of #EvLayerItem, or
 *   %NULL if there are no items below this one
 *
 * Since: 49.0
 */
GListModel *
ev_layer_item_get_children (EvLayerItem *item)
{
	g_return_val_if_fail (EV_IS_LAYER_ITEM (item), NULL);

	return item->children;
}
