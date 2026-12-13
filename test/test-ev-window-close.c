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
#include "ev-test-utils.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails.h"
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
	EvWindow    *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	/* GIO's resources have no edit name, which the window asks for */
	if (g_str_has_prefix (uri, "resource:")) {
		g_test_expect_message ("GLib-GIO", G_LOG_LEVEL_CRITICAL,
				       "*standard::edit-name*");
		g_test_expect_message ("GLib-GIO", G_LOG_LEVEL_CRITICAL,
				       "*g_file_info_get_edit_name*");
	}

	window = ev_window_new ();
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_destroy (GTK_WINDOW (window));

	run_main_loop (1000);
	g_test_assert_expected_messages ();
}

static void
test_window_close_destroys_help_overlay (void)
{
	EvWindow  *window;
	GtkWidget *overlay;
	GtkWidget *content;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_window_new ();
	overlay = GTK_WIDGET (gtk_application_window_get_help_overlay (GTK_APPLICATION_WINDOW (window)));
	g_assert_nonnull (overlay);
	content = gtk_window_get_child (GTK_WINDOW (overlay));
	g_assert_nonnull (content);

	g_object_add_weak_pointer (G_OBJECT (overlay), (gpointer *) &overlay);
	g_object_add_weak_pointer (G_OBJECT (content), (gpointer *) &content);

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop (500);

	g_assert_null (overlay);
	g_assert_null (content);
}

/* Loading a document and rotating it reload the thumbnails, which
 * refreshes them from an idle source. It ran on the sidebar freed
 * before that */
static void
test_thumbnails_destroy_with_pending_idle (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *sidebar;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	model = ev_document_model_new ();

	sidebar = g_object_ref_sink (ev_sidebar_thumbnails_new ());
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (sidebar), model);
	ev_document_model_set_document (model, document);
	ev_document_model_set_rotation (model, 90);

	g_object_unref (sidebar);
	g_object_unref (model);
	g_object_unref (document);

	run_main_loop (100);
}

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	gchar         *local_uri;
	int            result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	/* The windows belong to the application, which needs a display */
	if (ev_test_init_gtk ()) {
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	local_uri = ev_test_get_uri ("shapes.pdf");

	g_test_add_data_func ("/shell/window/close-while-loading-local",
			      local_uri, test_window_close_while_loading);
	/* Not a native file: it is copied to a temporary file first */
	g_test_add_data_func ("/shell/window/close-while-loading-remote",
			      "resource:///org/gnome/evince/style.css",
			      test_window_close_while_loading);
	g_test_add_func ("/shell/window/close-destroys-help-overlay",
			 test_window_close_destroys_help_overlay);

	g_test_add_func ("/shell/sidebar-thumbnails/destroy-with-pending-idle",
			 test_thumbnails_destroy_with_pending_idle);

	result = g_test_run ();

	g_free (local_uri);
	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
