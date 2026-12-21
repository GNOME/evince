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

/* Longer than the fade of the menu, after which the mode changes */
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
	GtkPopover **open_menu = user_data;

	if (GTK_IS_MENU_BUTTON (widget)) {
		GtkPopover *popover;

		popover = gtk_menu_button_get_popover (GTK_MENU_BUTTON (widget));
		if (popover != NULL && gtk_widget_get_mapped (GTK_WIDGET (popover)))
			*open_menu = popover;
	} else if (GTK_IS_CONTAINER (widget)) {
		gtk_container_forall (GTK_CONTAINER (widget),
				      find_open_menu_cb, open_menu);
	}
}

static GtkPopover *
window_get_open_menu (GtkWidget *window)
{
	GtkPopover *open_menu = NULL;

	gtk_container_forall (GTK_CONTAINER (window),
			      find_open_menu_cb, &open_menu);

	return open_menu;
}

typedef struct {
	const gchar *label;
	GtkWidget   *item;
} MenuItemSearch;

static void
find_menu_item_cb (GtkWidget *widget,
		   gpointer   user_data)
{
	MenuItemSearch *search = user_data;

	if (GTK_IS_MODEL_BUTTON (widget)) {
		gchar *text;

		g_object_get (widget, "text", &text, NULL);
		if (g_strcmp0 (text, search->label) == 0)
			search->item = widget;
		g_free (text);
	} else if (GTK_IS_CONTAINER (widget)) {
		gtk_container_forall (GTK_CONTAINER (widget),
				      find_menu_item_cb, search);
	}
}

static gboolean
window_is_fullscreen (GtkWidget *window)
{
	EvDocumentModel *model;

	model = ev_window_get_document_model (EV_WINDOW (window));

	return ev_document_model_get_fullscreen (model);
}

static gboolean
window_is_not_fullscreen (GtkWidget *window)
{
	return !window_is_fullscreen (window);
}

/* The mode changes once the fade of the menu ends, which takes longer
 * under sanitizers */
static void
wait_until (gboolean  (*done) (GtkWidget *window),
	    GtkWidget  *window)
{
	gint64 end = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;

	while (!done (window)) {
		g_assert_cmpint (g_get_monotonic_time (), <, end);
		g_main_context_iteration (NULL, FALSE);
	}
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

/* Click an item of the action menu, as the user does. The window
 * changes its mode a moment later (#2088) */
static void
choose_in_menu (GtkWidget   *window,
		const gchar *label)
{
	MenuItemSearch search = { label, NULL };
	GtkPopover    *menu;
	gint64         end;

	g_action_group_activate_action (G_ACTION_GROUP (window),
					"toggle-menu", NULL);
	end = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
	while ((menu = window_get_open_menu (window)) == NULL) {
		g_assert_cmpint (g_get_monotonic_time (), <, end);
		g_main_context_iteration (NULL, FALSE);
	}

	gtk_container_forall (GTK_CONTAINER (menu), find_menu_item_cb, &search);
	g_assert_nonnull (search.item);
	gtk_button_clicked (GTK_BUTTON (search.item));
}

static void
choose_fullscreen_in_menu (GtkWidget *window)
{
	choose_in_menu (window, "Fullscreen");
	g_assert_false (window_is_fullscreen (window));
}

static void
fullscreen_changed_cb (EvDocumentModel *model,
		       GParamSpec      *pspec,
		       GtkWidget       *window)
{
	g_object_set_data (G_OBJECT (window), "menu-open-on-change",
			   GINT_TO_POINTER (window_get_open_menu (window) != NULL));
}

/* The menu must be closed before the window goes fullscreen; otherwise,
 * on Wayland, it stays drawn over the document. Fullscreen is a toggle
 * in the menu, so clicking it does not close the menu */
static void
test_fullscreen_from_menu (void)
{
	GtkWidget       *window = open_window ();
	EvDocumentModel *model;

	model = ev_window_get_document_model (EV_WINDOW (window));
	g_signal_connect (model, "notify::fullscreen",
			  G_CALLBACK (fullscreen_changed_cb), window);

	choose_fullscreen_in_menu (window);
	wait_until (window_is_fullscreen, window);
	g_assert_false (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (window),
							    "menu-open-on-change")));

	g_signal_handlers_disconnect_by_func (model, fullscreen_changed_cb, window);
	gtk_widget_destroy (window);
}

/* Fullscreen is also left from the menu, which must be closed before */
static void
test_leave_fullscreen_from_menu (void)
{
	GtkWidget       *window = open_window ();
	EvDocumentModel *model;

	g_action_group_activate_action (G_ACTION_GROUP (window),
					"fullscreen", NULL);
	g_assert_true (window_is_fullscreen (window));
	run_main_loop (100);

	model = ev_window_get_document_model (EV_WINDOW (window));
	g_signal_connect (model, "notify::fullscreen",
			  G_CALLBACK (fullscreen_changed_cb), window);

	choose_in_menu (window, "Fullscreen");
	wait_until (window_is_not_fullscreen, window);
	g_assert_false (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (window),
							    "menu-open-on-change")));

	g_signal_handlers_disconnect_by_func (model, fullscreen_changed_cb, window);
	gtk_widget_destroy (window);
}

static void
test_presentation_from_menu (void)
{
	GtkWidget *window = open_window ();

	choose_in_menu (window, "Present as Slideshow");
	g_assert_false (window_is_presentation (window));
	wait_until (window_is_presentation, window);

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
 * turn the presentation back into fullscreen. While the menu fades,
 * the presentation waits for it too */
static void
test_presentation_cancels_pending_fullscreen (void)
{
	GtkWidget *window = open_window ();

	choose_fullscreen_in_menu (window);
	g_action_group_activate_action (G_ACTION_GROUP (window),
					"presentation", NULL);
	wait_until (window_is_presentation, window);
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

	/* Keep the fade of the menu: with it, the menu is still visible
	 * when the action of a plain item runs, as on the desktop */
	g_object_set (gtk_settings_get_default (),
		      "gtk-enable-animations", TRUE, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	application = ev_application_new ();
	g_application_register (G_APPLICATION (application), NULL, &error);
	g_assert_no_error (error);

	g_test_add_func ("/shell/window/fullscreen/from-menu",
			 test_fullscreen_from_menu);
	g_test_add_func ("/shell/window/fullscreen/leave-from-menu",
			 test_leave_fullscreen_from_menu);
	g_test_add_func ("/shell/window/fullscreen/presentation-from-menu",
			 test_presentation_from_menu);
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
