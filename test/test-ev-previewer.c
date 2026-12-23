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

#include <adwaita.h>
#include <glib/gstdio.h>
#include <unistd.h>

#include "ev-previewer-window.h"
#include "ev-test-utils.h"

static GtkWindow *
find_dialog (GtkWindow *window)
{
	GListModel *toplevels = gtk_window_get_toplevels ();
	guint       i;

	for (i = 0; i < g_list_model_get_n_items (toplevels); i++) {
		g_autoptr(GtkWindow) toplevel = g_list_model_get_item (toplevels, i);

		if (GTK_IS_MESSAGE_DIALOG (toplevel) &&
		    gtk_window_get_transient_for (toplevel) == window)
			return toplevel;
	}

	return NULL;
}

static void
set_print_settings (EvPreviewerWindow *window,
		    const gchar       *settings)
{
	GError           *error = NULL;
	g_autofree gchar *path = NULL;

	close (g_file_open_tmp ("test-ev-previewer-XXXXXX", &path, &error));
	g_assert_no_error (error);
	g_file_set_contents (path, settings, -1, &error);
	g_assert_no_error (error);
	ev_previewer_window_set_print_settings (window, path, &error);
	g_assert_no_error (error);
	g_unlink (path);
}

/* Printing must fail with a visible dialog, and keep the window */
static void
check_print_error (EvPreviewerWindow *window,
		   const gchar       *expected)
{
	GtkWindow        *dialog = NULL;
	g_autofree gchar *message = NULL;

	g_action_group_activate_action (G_ACTION_GROUP (window), "print", NULL);
	ev_test_wait_until ((dialog = find_dialog (GTK_WINDOW (window))) != NULL);
	g_assert_nonnull (dialog);
	g_assert_true (gtk_widget_get_visible (GTK_WIDGET (dialog)));
	g_assert_true (gtk_widget_get_visible (GTK_WIDGET (window)));
	g_object_get (dialog, "secondary-text", &message, NULL);
	if (expected != NULL)
		g_assert_cmpstr (message, ==, expected);

	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
	ev_test_wait_until (find_dialog (GTK_WINDOW (window)) == NULL);
	g_assert_null (find_dialog (GTK_WINDOW (window)));
}

static void
destroy_window (EvPreviewerWindow *window)
{
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* Issue #645: the message was about a printer named "(null)" */
static void
test_print_no_printer (void)
{
	EvPreviewerWindow *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_previewer_window_new ();
	gtk_window_present (GTK_WINDOW (window));

	check_print_error (window, "The default printer could not be found");
	set_print_settings (window, "[Print Settings]\nprinter=\n");
	check_print_error (window, "The default printer could not be found");
	set_print_settings (window, "[Print Settings]\nprinter=Missing\n");
	check_print_error (window, "The selected printer “Missing” could not be found");

	destroy_window (window);
}

static void
test_print_failed (void)
{
	EvPreviewerWindow *window;
	g_autofree gchar  *settings = NULL;
	g_autofree gchar  *source = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_previewer_window_new ();
	gtk_window_present (GTK_WINDOW (window));

	/* The name is translated */
	settings = g_strdup_printf ("[Print Settings]\nprinter=%s\n"
				    "output-uri=file:///nonexistent/output.pdf\n",
				    g_dgettext ("gtk40", "Print to File"));
	set_print_settings (window, settings);
	check_print_error (window, "Neither file nor FD to print.");

	/* The error of the file system */
	source = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	ev_previewer_window_set_source_file (window, source);
	check_print_error (window, NULL);

	/* The printer of the previous attempts is not used again */
	set_print_settings (window, "[Print Settings]\nprinter=Missing\n"
				    "output-uri=file:///nonexistent/output.pdf\n");
	check_print_error (window, "The selected printer “Missing” could not be found");

	destroy_window (window);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	if (ev_test_init_gtk ())
		adw_init ();

	g_test_add_func ("/previewer/print/no-printer", test_print_no_printer);
	g_test_add_func ("/previewer/print/failed", test_print_failed);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
