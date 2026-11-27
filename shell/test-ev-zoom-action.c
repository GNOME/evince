/*
 * Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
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

#include "config.h"

#include <gtk/gtk.h>

#include "ev-document-misc.h"
#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-zoom-action.h"

/* Position of the section with the zoom levels in the menu */
#define ZOOM_FREE_SECTION 1

static gdouble
get_max_level (GtkWidget *zoom_action)
{
	GMenuModel *menu;
	GMenuModel *section;
	GVariant   *target;
	gdouble     level;
	gint        n_items;

	menu = G_MENU_MODEL (gtk_widget_get_template_child (zoom_action,
							    EV_TYPE_ZOOM_ACTION,
							    "menu"));
	section = g_menu_model_get_item_link (menu, ZOOM_FREE_SECTION,
					      G_MENU_LINK_SECTION);
	g_assert_nonnull (section);
	n_items = g_menu_model_get_n_items (section);
	g_assert_cmpint (n_items, >, 0);

	target = g_menu_model_get_item_attribute_value (section, n_items - 1,
							G_MENU_ATTRIBUTE_TARGET,
							G_VARIANT_TYPE_DOUBLE);
	level = g_variant_get_double (target);
	g_variant_unref (target);
	g_object_unref (section);

	return level;
}

/* The zoom levels of the menu are at 72 dpi, but the maximum scale of
 * the model is at the dpi of the screen */
static void
test_max_scale (void)
{
	EvDocumentModel *model;
	GtkWidget       *zoom_action;
	gdouble          dpi;

	model = ev_document_model_new ();
	zoom_action = g_object_ref_sink (g_object_new (EV_TYPE_ZOOM_ACTION, NULL));
	ev_zoom_action_set_model (EV_ZOOM_ACTION (zoom_action), model);

	dpi = ev_document_misc_get_widget_dpi (zoom_action);
	if (dpi / 72.0 < 1.19) {
		g_test_skip ("The dpi is too low to tell 100% from 125%");
		goto out;
	}

	/* A maximum of 100% */
	ev_document_model_set_max_scale (model, dpi / 72.0);
	g_assert_cmpfloat (get_max_level (zoom_action), ==, 1.0);

out:
	gtk_widget_destroy (zoom_action);
	g_object_unref (zoom_action);
	g_object_unref (model);
}

int
main (int argc, char *argv[])
{
	int ret;

	g_test_init (&argc, &argv, NULL);

	/* 77 tells meson that the test was skipped. */
	if (!gtk_init_check (&argc, &argv)) {
		g_printerr ("No display available\n");
		return 77;
	}

	ev_init ();

	g_test_add_func ("/shell/zoom-action/max-scale", test_max_scale);

	ret = g_test_run ();
	ev_shutdown ();

	return ret;
}
