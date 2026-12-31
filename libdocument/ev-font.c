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

#include "ev-font.h"

/**
 * EvFont:
 *
 * A font used in a document, as listed by [method@DocumentFonts.get_fonts].
 *
 * Since: 49.0
 */
struct _EvFont {
	GObject base_instance;

	gchar *name;
	gchar *details;
};

enum {
	PROP_0,
	PROP_NAME,
	PROP_DETAILS,
	N_PROPS
};

static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE (EvFont, ev_font, G_TYPE_OBJECT)

static void
ev_font_finalize (GObject *object)
{
	EvFont *font = EV_FONT (object);

	g_free (font->name);
	g_free (font->details);

	G_OBJECT_CLASS (ev_font_parent_class)->finalize (object);
}

static void
ev_font_get_property (GObject    *object,
		      guint       prop_id,
		      GValue     *value,
		      GParamSpec *pspec)
{
	EvFont *font = EV_FONT (object);

	switch (prop_id) {
	case PROP_NAME:
		g_value_set_string (value, font->name);
		break;
	case PROP_DETAILS:
		g_value_set_string (value, font->details);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_font_set_property (GObject      *object,
		      guint         prop_id,
		      const GValue *value,
		      GParamSpec   *pspec)
{
	EvFont *font = EV_FONT (object);

	switch (prop_id) {
	case PROP_NAME:
		font->name = g_value_dup_string (value);
		break;
	case PROP_DETAILS:
		font->details = g_value_dup_string (value);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
	}
}

static void
ev_font_class_init (EvFontClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	const GParamFlags flags = G_PARAM_READWRITE |
				  G_PARAM_CONSTRUCT_ONLY |
				  G_PARAM_STATIC_STRINGS;

	object_class->finalize = ev_font_finalize;
	object_class->get_property = ev_font_get_property;
	object_class->set_property = ev_font_set_property;

	/**
	 * EvFont:name:
	 *
	 * The name of the font. It comes from the document, and it is not
	 * markup.
	 *
	 * Since: 49.0
	 */
	props[PROP_NAME] =
		g_param_spec_string ("name", NULL, NULL, NULL, flags);

	/**
	 * EvFont:details:
	 *
	 * The description of the font for the user, as Pango markup. It can
	 * have several lines.
	 *
	 * Since: 49.0
	 */
	props[PROP_DETAILS] =
		g_param_spec_string ("details", NULL, NULL, NULL, flags);

	g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
ev_font_init (EvFont *font)
{
}

/**
 * ev_font_new:
 * @name: the name of the font
 * @details: (nullable): the description of the font, as Pango markup
 *
 * Returns: (transfer full): a new #EvFont
 *
 * Since: 49.0
 */
EvFont *
ev_font_new (const gchar *name,
	     const gchar *details)
{
	return g_object_new (EV_TYPE_FONT,
			     "name", name,
			     "details", details,
			     NULL);
}

/**
 * ev_font_get_name:
 * @font: an #EvFont
 *
 * Returns: the name of the font, which is not markup
 *
 * Since: 49.0
 */
const gchar *
ev_font_get_name (EvFont *font)
{
	g_return_val_if_fail (EV_IS_FONT (font), NULL);

	return font->name;
}

/**
 * ev_font_get_details:
 * @font: an #EvFont
 *
 * Returns: (nullable): the description of the font, as Pango markup
 *
 * Since: 49.0
 */
const gchar *
ev_font_get_details (EvFont *font)
{
	g_return_val_if_fail (EV_IS_FONT (font), NULL);

	return font->details;
}
