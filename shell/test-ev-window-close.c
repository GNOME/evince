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

#include <glib/gstdio.h>
#include <gtk/gtk.h>
#if GTKUNIXPRINT_ENABLED
#include <gtk/gtkunixprint.h>
#endif

#include "ev-application.h"
#include "ev-init.h"
#include "ev-progress-message-area.h"
#include "ev-window.h"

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

/* The window starts reading or copying the file in the background; it was
 * freed under those operations when closed before they finished */
static void
test_window_close_while_loading (gconstpointer data)
{
	const gchar *uri = data;
	GtkWidget   *window;

	/* GIO's resources have no edit name, which the window asks for */
	if (g_str_has_prefix (uri, "resource:")) {
		g_test_expect_message ("GLib-GIO", G_LOG_LEVEL_CRITICAL,
				       "*standard::edit-name*");
		g_test_expect_message ("GLib-GIO", G_LOG_LEVEL_CRITICAL,
				       "*g_file_info_get_edit_name*");
	}

	window = ev_window_new ();
	ev_window_open_uri (EV_WINDOW (window), uri, NULL,
			    EV_WINDOW_MODE_NORMAL, NULL);
	gtk_widget_destroy (window);

	run_main_loop (1000);
	g_test_assert_expected_messages ();
}

/* GTK does not destroy the content of the help overlay, left pointing to the
 * freed overlay, and the next change of style fails on it. libhandy changes
 * the style once soon after the first window is created, so this was hit by
 * closing that window at once */
static void
test_window_close_help_overlay (void)
{
	GtkWidget          *window;
	GtkShortcutsWindow *help_overlay;
	GtkWidget          *content;
	GtkCssProvider     *provider;

	window = ev_window_new ();
	help_overlay = gtk_application_window_get_help_overlay (GTK_APPLICATION_WINDOW (window));
	g_assert_nonnull (help_overlay);
	content = gtk_bin_get_child (GTK_BIN (help_overlay));
	g_assert_nonnull (content);
	g_object_add_weak_pointer (G_OBJECT (content), (gpointer *) &content);

	gtk_widget_destroy (window);
	g_assert_null (content);

	provider = gtk_css_provider_new ();
	gtk_style_context_add_provider_for_screen (gdk_screen_get_default (),
						   GTK_STYLE_PROVIDER (provider),
						   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	run_main_loop (1000);
	gtk_style_context_remove_provider_for_screen (gdk_screen_get_default (),
						      GTK_STYLE_PROVIDER (provider));
	g_object_unref (provider);
}

#if GTKUNIXPRINT_ENABLED
static GtkWidget *
find_widget_of_type (GtkWidget *widget,
		     GType      type)
{
	GtkWidget *found = NULL;
	GList     *children, *l;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	if (!GTK_IS_CONTAINER (widget))
		return NULL;

	children = gtk_container_get_children (GTK_CONTAINER (widget));
	for (l = children; l != NULL && found == NULL; l = l->next)
		found = find_widget_of_type (l->data, type);
	g_list_free (children);

	return found;
}

static GtkWidget *
wait_for_widget (GtkWidget *window,
		 GType      type)
{
	GtkWidget *widget = NULL;
	guint      i;

	for (i = 0; i < 1000 && widget == NULL; i++) {
		run_main_loop (10);
		widget = find_widget_of_type (window, type);
	}
	g_assert_nonnull (widget);

	return widget;
}

static GtkWidget *
wait_for_dialog (GtkWidget *window,
		 GType      type)
{
	GtkWidget *dialog = NULL;
	guint      i;

	for (i = 0; i < 1000 && dialog == NULL; i++) {
		GList *toplevels, *l;

		toplevels = gtk_window_list_toplevels ();
		for (l = toplevels; l != NULL && dialog == NULL; l = l->next) {
			if (G_TYPE_CHECK_INSTANCE_TYPE (l->data, type) &&
			    gtk_window_get_transient_for (l->data) == GTK_WINDOW (window))
				dialog = l->data;
		}
		g_list_free (toplevels);
		if (dialog == NULL)
			run_main_loop (10);
	}
	g_assert_nonnull (dialog);

	return dialog;
}

static gboolean
select_print_to_file (GtkPrintUnixDialog *dialog,
		      const gchar        *output_uri)
{
	/* The name is translated */
	const gchar      *name = g_dgettext ("gtk30", "Print to File");
	GtkPrintSettings *settings = gtk_print_settings_new ();
	gboolean          selected = FALSE;
	guint             i;

	gtk_print_settings_set_printer (settings, name);
	gtk_print_settings_set (settings, GTK_PRINT_SETTINGS_OUTPUT_URI, output_uri);
	gtk_print_unix_dialog_set_settings (dialog, settings);
	g_object_unref (settings);

	for (i = 0; i < 1000 && !selected; i++) {
		GtkPrinter *printer;

		run_main_loop (10);
		printer = gtk_print_unix_dialog_get_selected_printer (dialog);
		selected = printer != NULL &&
			g_strcmp0 (gtk_printer_get_name (printer), name) == 0;
	}

	return selected;
}

/* The window waited for the print job to be cancelled without returning to
 * the main loop, where it is cancelled */
static void
test_window_close_cancel_print (gconstpointer data)
{
	GtkWidget *window;
	GtkWidget *dialog;
	GtkWidget *button;
	GError    *error = NULL;
	gchar     *dir, *output, *output_uri;
	guint      i;

	dir = g_dir_make_tmp ("test-ev-window-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "output.pdf", NULL);
	output_uri = g_filename_to_uri (output, NULL, &error);
	g_assert_no_error (error);

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (EV_WINDOW (window), data, NULL,
			    EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	for (i = 0; i < 1000 && !g_action_group_get_action_enabled (G_ACTION_GROUP (window), "print"); i++)
		run_main_loop (10);

	g_action_group_activate_action (G_ACTION_GROUP (window), "print", NULL);
	dialog = wait_for_dialog (window, GTK_TYPE_PRINT_UNIX_DIALOG);
	/* Never print on a real printer */
	g_assert_true (select_print_to_file (GTK_PRINT_UNIX_DIALOG (dialog), output_uri));
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
	wait_for_widget (window, EV_TYPE_PROGRESS_MESSAGE_AREA);

	g_action_group_activate_action (G_ACTION_GROUP (window), "close", NULL);
	dialog = wait_for_dialog (window, GTK_TYPE_MESSAGE_DIALOG);
	button = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), GTK_RESPONSE_NO);
	g_assert_nonnull (button);
	gtk_button_clicked (GTK_BUTTON (button));

	for (i = 0; i < 1000 && window != NULL; i++)
		run_main_loop (10);
	g_assert_null (window);
	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

	g_rmdir (dir);
	g_free (output_uri);
	g_free (output);
	g_free (dir);
}
#endif /* GTKUNIXPRINT_ENABLED */

int
main (int argc, char *argv[])
{
	EvApplication *application;
	GError        *error = NULL;
	gchar         *local_uri;
	int            result;

	/* Keep the settings and the metadata of the files of the user */
	g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
	g_setenv ("GIO_USE_VFS", "local", TRUE);

	g_test_init (&argc, &argv, NULL);

	if (!gtk_init_check (&argc, &argv)) {
		g_print ("1..0 # SKIP No display available\n");
		return 0;
	}

	if (!ev_init ())
		g_error ("No document backends found");

	application = ev_application_new ();
	g_application_register (G_APPLICATION (application), NULL, &error);
	g_assert_no_error (error);

	local_uri = g_filename_to_uri (EV_TEST_PDF, NULL, &error);
	g_assert_no_error (error);

	g_test_add_func ("/shell/window/close-help-overlay",
			 test_window_close_help_overlay);
	g_test_add_data_func ("/shell/window/close-while-loading-local",
			      local_uri, test_window_close_while_loading);
	/* Not a native file: it is copied to a temporary file first */
	g_test_add_data_func ("/shell/window/close-while-loading-remote",
			      "resource:///org/gnome/evince/ui/thumbnail-frame.png",
			      test_window_close_while_loading);
#if GTKUNIXPRINT_ENABLED
	g_test_add_data_func ("/shell/window/close-cancel-print",
			      local_uri, test_window_close_cancel_print);
#endif

	result = g_test_run ();

	g_free (local_uri);
	g_object_unref (application);
	ev_shutdown ();

	return result;
}
