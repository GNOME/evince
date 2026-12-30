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

#include "ev-application.h"
#include "ev-init.h"
#include "ev-test-utils.h"
#include "ev-toolbar.h"
#include "ev-view.h"
#include "ev-window.h"

/* Written by the file manager of the test: its activation token and the
 * file it got, one per line */
static gchar *launched_path;

static GtkWidget *
find_widget_of_type (GtkWidget *widget,
		     GType      type)
{
	GtkWidget *child, *found = NULL;

	if (g_type_is_a (G_OBJECT_TYPE (widget), type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_widget_of_type (child, type);

	return found;
}

static GtkWidget *
find_menu_item (GtkWidget   *widget,
		const gchar *label)
{
	GtkWidget *child, *found = NULL;

	if (g_str_equal (G_OBJECT_TYPE_NAME (widget), "GtkModelButton")) {
		g_autofree gchar *text = NULL;

		g_object_get (widget, "text", &text, NULL);
		return g_strcmp0 (text, label) == 0 ? widget : NULL;
	}

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_menu_item (child, label);

	return found;
}

/* Without an activation token, the compositor does not let the file
 * manager take the focus */
static void
test_activation_token (void)
{
	EvWindow         *window;
	GtkWidget        *view, *toolbar, *item;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *launched = NULL;
	g_autoptr(GString) label = NULL;
	g_auto(GStrv)     lines = NULL;
	GError           *error = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	uri = ev_test_get_uri ("shapes.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));

	/* The view gets the focus once the document is loaded */
	view = find_widget_of_type (GTK_WIDGET (window), EV_TYPE_VIEW);
	g_assert_nonnull (view);
	gtk_window_set_focus (GTK_WINDOW (window), NULL);
	ev_test_wait_until (gtk_window_get_focus (GTK_WINDOW (window)) == view);
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (window)) == view);

	toolbar = find_widget_of_type (GTK_WIDGET (window), EV_TYPE_TOOLBAR);
	g_assert_nonnull (toolbar);
	/* The menu is translated, and the button does not return the mnemonic */
	label = g_string_new (g_dgettext (NULL, "Open Containing _Folder"));
	g_string_replace (label, "_", "", 0);
	ev_toolbar_action_menu_toggle (EV_TOOLBAR (toolbar));
	ev_test_wait_until ((item = find_menu_item (toolbar, label->str)) != NULL &&
			    gtk_widget_get_mapped (item));
	g_assert_nonnull (item);
	g_assert_true (gtk_widget_get_mapped (item));
	g_assert_true (gtk_widget_activate (item));

	ev_test_wait_until (g_file_test (launched_path, G_FILE_TEST_EXISTS));
	g_file_get_contents (launched_path, &launched, NULL, &error);
	g_assert_no_error (error);
	lines = g_strsplit (launched, "\n", -1);
	g_assert_cmpuint (g_strv_length (lines), ==, 3);
	g_assert_cmpstr (lines[0], !=, "");
	g_assert_cmpstr (lines[1], ==, path);

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

static void
write_file (const gchar *dir,
	    const gchar *name,
	    const gchar *contents,
	    gint         mode)
{
	g_autofree gchar *path = g_build_filename (dir, name, NULL);
	GError           *error = NULL;

	g_file_set_contents_full (path, contents, -1, G_FILE_SET_CONTENTS_NONE,
				  mode, &error);
	g_assert_no_error (error);
}

/* Makes a script the default file manager, before GLib reads which one is */
static void
install_file_manager (void)
{
	g_autofree gchar *dir = g_test_build_filename (G_TEST_BUILT, "containing-folder", NULL);
	g_autofree gchar *applications = g_build_filename (dir, "applications", NULL);
	g_autofree gchar *script = NULL;
	g_autofree gchar *desktop_file = NULL;
	g_autofree gchar *data_dirs = NULL;
	const gchar      *old_dirs = g_getenv ("XDG_DATA_DIRS");

	g_assert_cmpint (g_mkdir_with_parents (applications, 0700), ==, 0);
	launched_path = g_build_filename (dir, "launched", NULL);
	g_unlink (launched_path);

	script = g_strdup_printf ("#!/bin/sh\n"
				  "printf '%%s\\n' \"$XDG_ACTIVATION_TOKEN\" \"$1\" > '%s.tmp'\n"
				  "mv '%s.tmp' '%s'\n",
				  launched_path, launched_path, launched_path);
	write_file (dir, "file-manager", script, 0700);

	desktop_file = g_strdup_printf ("[Desktop Entry]\n"
					"Type=Application\n"
					"Name=Evince test file manager\n"
					"Exec=\"%s/file-manager\" %%f\n"
					"MimeType=inode/directory;\n"
					"StartupNotify=true\n",
					dir);
	write_file (applications, "evince-test-file-manager.desktop", desktop_file, 0600);
	write_file (dir, "mimeapps.list",
		    "[Default Applications]\n"
		    "inode/directory=evince-test-file-manager.desktop\n",
		    0600);

	data_dirs = g_strdup_printf ("%s:%s", dir,
				     old_dirs != NULL ? old_dirs : "/usr/local/share:/usr/share");
	g_setenv ("XDG_DATA_DIRS", data_dirs, TRUE);
	g_setenv ("XDG_CONFIG_HOME", dir, TRUE);
	/* Not the token of whoever runs the test */
	g_unsetenv ("XDG_ACTIVATION_TOKEN");
}

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	int            result;

	g_test_init (&argc, &argv, NULL);

	install_file_manager ();

	if (!ev_init ())
		g_error ("No document backends found");

	if (ev_test_init_gtk ()) {
		/* The windows belong to the application */
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	g_test_add_func ("/shell/containing-folder/activation-token",
			 test_activation_token);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();
	g_free (launched_path);

	return result;
}
