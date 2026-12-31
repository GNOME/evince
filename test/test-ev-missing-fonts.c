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

#include <config.h>

#include <gtk/gtk.h>
#include <string.h>

#include "ev-application.h"
#include "ev-init.h"
#include "ev-message-area.h"
#include "ev-test-utils.h"
#include "ev-window.h"

static GtkWidget *
find_message_area (GtkWidget *widget)
{
	GtkWidget *child;

	if (EV_IS_MESSAGE_AREA (widget))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *area = find_message_area (child);

		if (area != NULL)
			return area;
	}

	return NULL;
}

static void
open_document (EvWindow    *window,
	       const gchar *filename)
{
	g_autofree gchar *uri = ev_test_get_uri (filename);

	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
}

static void
assert_missing_fonts_message (GtkWidget *area)
{
	g_autofree gchar *text = NULL;

	g_assert_nonnull (area);
	g_object_get (area, "text", &text, NULL);
	g_assert_nonnull (strstr (text, "Some fonts are missing; the text may look different"));
}

static void
test_missing_fonts_message (void)
{
	EvWindow  *window;
	GtkWidget *area;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	/* The sandbox does not find the fonts of the tests */
	open_document (window, ev_test_loads_in_sandbox ("shapes.dvi") ? "shapes.dvi" : "test-font.dvi");
	/* An action that needs a document: the window is not empty while it
	 * is still loading */
	ev_test_wait_until (g_action_group_get_action_enabled (G_ACTION_GROUP (window), "presentation"));
	g_assert_true (g_action_group_get_action_enabled (G_ACTION_GROUP (window), "presentation"));
	g_assert_null (find_message_area (GTK_WIDGET (window)));

	open_document (window, "test-missing-font.dvi");
	ev_test_wait_until ((area = find_message_area (GTK_WIDGET (window))) != NULL);
	assert_missing_fonts_message (area);

	/* LaTeX documents are reloaded often: do not repeat it */
	g_object_add_weak_pointer (G_OBJECT (area), (gpointer *) &area);
	g_action_group_activate_action (G_ACTION_GROUP (window), "reload", NULL);
	ev_test_wait_until (area == NULL);
	g_assert_null (area);
	g_assert_null (find_message_area (GTK_WIDGET (window)));

	/* It is another document */
	open_document (window, "test-missing-subfont.dvi");
	ev_test_wait_until ((area = find_message_area (GTK_WIDGET (window))) != NULL);
	assert_missing_fonts_message (area);
	g_signal_emit_by_name (area, "response", GTK_RESPONSE_CLOSE);
	g_assert_null (find_message_area (GTK_WIDGET (window)));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	gchar         *fonts_dir;
	int            result;

	g_test_init (&argc, &argv, NULL);

	/* Only the TeX fonts of the tests, and do not generate others */
	fonts_dir = g_test_build_filename (G_TEST_DIST, "data", "texfonts", NULL);
	g_setenv ("PKFONTS", fonts_dir, TRUE);
	g_setenv ("VFFONTS", fonts_dir, TRUE);
	g_setenv ("MKTEXPK", "0", TRUE);
	g_free (fonts_dir);

	if (!ev_init ())
		g_error ("No document backends found");

	/* The windows belong to the application, which needs a display */
	if (ev_test_init_gtk ()) {
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	g_test_add_func ("/shell/window/missing-fonts-message",
			 test_missing_fonts_message);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
