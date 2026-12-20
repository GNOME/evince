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

#include "ev-application.h"
#include "ev-init.h"
#include "ev-view-presentation.h"
#include "ev-window.h"

/* Longer than the delay of fullscreen and presentation from the menu */
#define PENDING_RUN_MS 500

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

static void
run_main_loop (guint ms)
{
	gboolean timed_out = FALSE;

	g_timeout_add (ms, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
}

static void
find_presentation_cb (GtkWidget *widget,
		      gpointer   user_data)
{
	gboolean *found = user_data;

	if (EV_IS_VIEW_PRESENTATION (widget))
		*found = TRUE;
	else if (GTK_IS_CONTAINER (widget))
		gtk_container_forall (GTK_CONTAINER (widget),
				      find_presentation_cb, found);
}

static gboolean
window_is_presentation (GtkWidget *window)
{
	gboolean found = FALSE;

	gtk_container_forall (GTK_CONTAINER (window),
			      find_presentation_cb, &found);

	return found;
}

static void
find_open_menu_cb (GtkWidget *widget,
		   gpointer   user_data)
{
	gboolean *found = user_data;

	if (GTK_IS_MENU_BUTTON (widget)) {
		GtkPopover *popover;

		popover = gtk_menu_button_get_popover (GTK_MENU_BUTTON (widget));
		if (popover != NULL && gtk_widget_get_mapped (GTK_WIDGET (popover)))
			*found = TRUE;
	} else if (GTK_IS_CONTAINER (widget)) {
		gtk_container_forall (GTK_CONTAINER (widget),
				      find_open_menu_cb, found);
	}
}

static gboolean
window_has_open_menu (GtkWidget *window)
{
	gboolean found = FALSE;

	gtk_container_forall (GTK_CONTAINER (window),
			      find_open_menu_cb, &found);

	return found;
}

static gboolean
window_is_fullscreen (GtkWidget *window)
{
	EvDocumentModel *model;

	model = ev_window_get_document_model (EV_WINDOW (window));

	return ev_document_model_get_fullscreen (model);
}

static GtkWidget *
open_window (void)
{
	GtkWidget *window;
	gchar     *uri;
	GError    *error = NULL;
	gint64     end;

	uri = g_filename_to_uri (EV_TEST_PDF, NULL, &error);
	g_assert_no_error (error);

	window = ev_window_new ();
	ev_window_open_uri (EV_WINDOW (window), uri, NULL,
			    EV_WINDOW_MODE_NORMAL, NULL);
	gtk_widget_show (window);
	g_free (uri);

	end = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
	while (!g_action_group_get_action_enabled (G_ACTION_GROUP (window),
						   "presentation")) {
		g_assert_cmpint (g_get_monotonic_time (), <, end);
		g_main_context_iteration (NULL, FALSE);
	}
	run_main_loop (100);

	return window;
}

/* Choose fullscreen in the action menu, then close the menu. The
 * window goes fullscreen a moment later (#2088) */
static void
choose_fullscreen_in_menu (GtkWidget *window)
{
	GActionGroup *group = G_ACTION_GROUP (window);
	gint64        end;

	g_action_group_activate_action (group, "toggle-menu", NULL);
	end = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
	while (!window_has_open_menu (window)) {
		g_assert_cmpint (g_get_monotonic_time (), <, end);
		g_main_context_iteration (NULL, FALSE);
	}
	g_action_group_activate_action (group, "fullscreen", NULL);
	g_action_group_activate_action (group, "toggle-menu", NULL);
	g_assert_false (window_is_fullscreen (window));
}

static void
test_fullscreen_from_menu (void)
{
	GtkWidget *window = open_window ();

	choose_fullscreen_in_menu (window);
	run_main_loop (PENDING_RUN_MS);
	g_assert_true (window_is_fullscreen (window));

	gtk_widget_destroy (window);
}

/* The pending run used the window after it was freed */
static void
test_close_with_pending_fullscreen (void)
{
	GtkWidget *window = open_window ();

	choose_fullscreen_in_menu (window);
	gtk_widget_destroy (window);
	run_main_loop (PENDING_RUN_MS);
}

/* F5 after choosing fullscreen in the menu: the pending run must not
 * turn the presentation back into fullscreen */
static void
test_presentation_cancels_pending_fullscreen (void)
{
	GtkWidget *window = open_window ();

	choose_fullscreen_in_menu (window);
	g_action_group_activate_action (G_ACTION_GROUP (window),
					"presentation", NULL);
	run_main_loop (PENDING_RUN_MS);
	g_assert_true (window_is_presentation (window));
	g_assert_false (window_is_fullscreen (window));

	gtk_widget_destroy (window);
}

/* F11 after choosing fullscreen in the menu leaves the window as it was */
static void
test_fullscreen_toggle_cancels_pending_fullscreen (void)
{
	GtkWidget *window = open_window ();
	GVariant  *state;

	choose_fullscreen_in_menu (window);
	g_action_group_activate_action (G_ACTION_GROUP (window),
					"fullscreen", NULL);
	run_main_loop (PENDING_RUN_MS);
	g_assert_false (window_is_fullscreen (window));

	state = g_action_group_get_action_state (G_ACTION_GROUP (window),
						 "fullscreen");
	g_assert_false (g_variant_get_boolean (state));
	g_variant_unref (state);

	gtk_widget_destroy (window);
}

/* Escape after choosing fullscreen in the menu */
static void
test_escape_cancels_pending_fullscreen (void)
{
	GtkWidget *window = open_window ();
	GVariant  *state;

	choose_fullscreen_in_menu (window);
	g_action_group_activate_action (G_ACTION_GROUP (window),
					"escape", NULL);
	run_main_loop (PENDING_RUN_MS);
	g_assert_false (window_is_fullscreen (window));

	state = g_action_group_get_action_state (G_ACTION_GROUP (window),
						 "fullscreen");
	g_assert_false (g_variant_get_boolean (state));
	g_variant_unref (state);

	gtk_widget_destroy (window);
}

int
main (int argc, char *argv[])
{
	EvApplication *application;
	GError        *error = NULL;
	int            result;

	/* Keep the settings and the metadata of the files of the user */
	g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
	g_setenv ("GIO_USE_VFS", "local", TRUE);

	g_test_init (&argc, &argv, NULL);

	if (!gtk_init_check (&argc, &argv)) {
		g_print ("1..0 # SKIP No display available\n");
		return 0;
	}

	/* Without the fade, the menu is hidden as soon as it is closed */
	g_object_set (gtk_settings_get_default (),
		      "gtk-enable-animations", FALSE, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	application = ev_application_new ();
	g_application_register (G_APPLICATION (application), NULL, &error);
	g_assert_no_error (error);

	g_test_add_func ("/shell/window/fullscreen/from-menu",
			 test_fullscreen_from_menu);
	g_test_add_func ("/shell/window/fullscreen/close-while-pending",
			 test_close_with_pending_fullscreen);
	g_test_add_func ("/shell/window/fullscreen/presentation-cancels-pending",
			 test_presentation_cancels_pending_fullscreen);
	g_test_add_func ("/shell/window/fullscreen/toggle-cancels-pending",
			 test_fullscreen_toggle_cancels_pending_fullscreen);
	g_test_add_func ("/shell/window/fullscreen/escape-cancels-pending",
			 test_escape_cancels_pending_fullscreen);

	result = g_test_run ();

	g_object_unref (application);
	ev_shutdown ();

	return result;
}
