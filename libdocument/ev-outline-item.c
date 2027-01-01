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

#include "ev-outline-item.h"

/**
 * EvOutlineItem:
 *
 * An entry in the outline of a document, as listed by
 * [method@DocumentLinks.get_links_model]. It usually has a link to a place in
 * the document, and may have other entries below it.
 *
 * Since: 49.0
 */
struct _EvOutlineItem {
	GObject base_instance;

	gchar      *title;
	EvLink     *link;
	gboolean    expand;
	gchar      *page_label;
	GListModel *children;
};

enum {
	PROP_0,
	PROP_TITLE,
	PROP_LINK,
	PROP_EXPAND,
	PROP_PAGE_LABEL,
	PROP_CHILDREN,
	N_PROPS
};

static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE (EvOutlineItem, ev_outline_item, G_TYPE_OBJECT)

static void
ev_outline_item_finalize (GObject *object)
{
	EvOutlineItem *item = EV_OUTLINE_ITEM (object);

	g_free (item->title);
	g_clear_object (&item->link);
	g_free (item->page_label);
	g_clear_object (&item->children);

	G_OBJECT_CLASS (ev_outline_item_parent_class)->finalize (object);
}

static void
ev_outline_item_get_property (GObject    *object,
			      guint       prop_id,
			      GValue     *value,
			      GParamSpec *pspec)
{
	EvOutlineItem *item = EV_OUTLINE_ITEM (object);

	switch (prop_id) {
	case PROP_TITLE:
		g_value_set_string (value, item->title);
		break;
	case PROP_LINK:
		g_value_set_object (value, item->link);
		break;
	case PROP_EXPAND:
		g_value_set_boolean (value, item->expand);
		break;
	case PROP_PAGE_LABEL:
		g_value_set_string (value, item->page_label);
		break;
	case PROP_CHILDREN:
		g_value_set_object (value, item->children);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_outline_item_set_property (GObject      *object,
			      guint         prop_id,
			      const GValue *value,
			      GParamSpec   *pspec)
{
	EvOutlineItem *item = EV_OUTLINE_ITEM (object);

	switch (prop_id) {
	case PROP_TITLE:
		item->title = g_value_dup_string (value);
		break;
	case PROP_LINK:
		item->link = g_value_dup_object (value);
		break;
	case PROP_EXPAND:
		item->expand = g_value_get_boolean (value);
		break;
	case PROP_PAGE_LABEL:
		ev_outline_item_set_page_label (item, g_value_get_string (value));
		break;
	case PROP_CHILDREN:
		item->children = g_value_dup_object (value);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_outline_item_class_init (EvOutlineItemClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	const GParamFlags flags = G_PARAM_READWRITE |
				  G_PARAM_CONSTRUCT_ONLY |
				  G_PARAM_STATIC_STRINGS;

	object_class->finalize = ev_outline_item_finalize;
	object_class->get_property = ev_outline_item_get_property;
	object_class->set_property = ev_outline_item_set_property;

	/**
	 * EvOutlineItem:title:
	 *
	 * The title of the item. It comes from the document, and it is not
	 * markup.
	 *
	 * Since: 49.0
	 */
	props[PROP_TITLE] =
		g_param_spec_string ("title", NULL, NULL, NULL, flags);

	/**
	 * EvOutlineItem:link:
	 *
	 * The link of the item, or %NULL if it has none.
	 *
	 * Since: 49.0
	 */
	props[PROP_LINK] =
		g_param_spec_object ("link", NULL, NULL, EV_TYPE_LINK, flags);

	/**
	 * EvOutlineItem:expand:
	 *
	 * Whether the document asks to show the items below this one when it
	 * is opened.
	 *
	 * Since: 49.0
	 */
	props[PROP_EXPAND] =
		g_param_spec_boolean ("expand", NULL, NULL, FALSE, flags);

	/**
	 * EvOutlineItem:page-label:
	 *
	 * The label of the page that the link goes to, or %NULL if it is not
	 * known. The documents do not set it, but `EvJobLinks` does.
	 *
	 * Since: 49.0
	 */
	props[PROP_PAGE_LABEL] =
		g_param_spec_string ("page-label", NULL, NULL, NULL,
				     G_PARAM_READWRITE |
				     G_PARAM_EXPLICIT_NOTIFY |
				     G_PARAM_STATIC_STRINGS);

	/**
	 * EvOutlineItem:children:
	 *
	 * The items below this one, as a #GListModel of #EvOutlineItem, or
	 * %NULL if there are none.
	 *
	 * Since: 49.0
	 */
	props[PROP_CHILDREN] =
		g_param_spec_object ("children", NULL, NULL, G_TYPE_LIST_MODEL, flags);

	g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
ev_outline_item_init (EvOutlineItem *item)
{
}

/**
 * ev_outline_item_new:
 * @title: the title of the item
 * @link: (nullable): the link of the item, or %NULL
 * @expand: whether to show the items below this one at first
 * @children: (nullable): a #GListModel of #EvOutlineItem, or %NULL
 *
 * Returns: (transfer full): a new #EvOutlineItem
 *
 * Since: 49.0
 */
EvOutlineItem *
ev_outline_item_new (const gchar *title,
		     EvLink      *link,
		     gboolean     expand,
		     GListModel  *children)
{
	return g_object_new (EV_TYPE_OUTLINE_ITEM,
			     "title", title,
			     "link", link,
			     "expand", expand,
			     "children", children,
			     NULL);
}

/**
 * ev_outline_item_get_title:
 * @item: an #EvOutlineItem
 *
 * Returns: the title of the item, which is not markup
 *
 * Since: 49.0
 */
const gchar *
ev_outline_item_get_title (EvOutlineItem *item)
{
	g_return_val_if_fail (EV_IS_OUTLINE_ITEM (item), NULL);

	return item->title;
}

/**
 * ev_outline_item_get_link:
 * @item: an #EvOutlineItem
 *
 * Returns: (transfer none) (nullable): the link of the item, or %NULL if it
 *   has none
 *
 * Since: 49.0
 */
EvLink *
ev_outline_item_get_link (EvOutlineItem *item)
{
	g_return_val_if_fail (EV_IS_OUTLINE_ITEM (item), NULL);

	return item->link;
}

/**
 * ev_outline_item_get_expand:
 * @item: an #EvOutlineItem
 *
 * Returns: whether the document asks to show the items below this one when
 *   it is opened
 *
 * Since: 49.0
 */
gboolean
ev_outline_item_get_expand (EvOutlineItem *item)
{
	g_return_val_if_fail (EV_IS_OUTLINE_ITEM (item), FALSE);

	return item->expand;
}

/**
 * ev_outline_item_get_page_label:
 * @item: an #EvOutlineItem
 *
 * Returns: (nullable): the label of the page that the link goes to, or
 *   %NULL if it is not known
 *
 * Since: 49.0
 */
const gchar *
ev_outline_item_get_page_label (EvOutlineItem *item)
{
	g_return_val_if_fail (EV_IS_OUTLINE_ITEM (item), NULL);

	return item->page_label;
}

/**
 * ev_outline_item_set_page_label:
 * @item: an #EvOutlineItem
 * @page_label: (nullable): the label of the page that the link goes to
 *
 * Since: 49.0
 */
void
ev_outline_item_set_page_label (EvOutlineItem *item,
				const gchar   *page_label)
{
	g_return_if_fail (EV_IS_OUTLINE_ITEM (item));

	if (g_strcmp0 (item->page_label, page_label) == 0)
		return;

	g_free (item->page_label);
	item->page_label = g_strdup (page_label);
	g_object_notify_by_pspec (G_OBJECT (item), props[PROP_PAGE_LABEL]);
}

/**
 * ev_outline_item_get_children:
 * @item: an #EvOutlineItem
 *
 * Returns: (transfer none) (nullable): a #GListModel of #EvOutlineItem, or
 *   %NULL if there are no items below this one
 *
 * Since: 49.0
 */
GListModel *
ev_outline_item_get_children (EvOutlineItem *item)
{
	g_return_val_if_fail (EV_IS_OUTLINE_ITEM (item), NULL);

	return item->children;
}
