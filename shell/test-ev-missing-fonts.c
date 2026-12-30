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
#include "ev-window.h"

static void
find_message_area_cb (GtkWidget *widget,
		      gpointer   user_data)
{
	GtkWidget **area = user_data;

	if (EV_IS_MESSAGE_AREA (widget))
		*area = widget;
	else if (GTK_IS_CONTAINER (widget))
		gtk_container_forall (GTK_CONTAINER (widget),
				      find_message_area_cb, area);
}

static GtkWidget *
find_message_area (GtkWidget *window)
{
	GtkWidget *area = NULL;

	find_message_area_cb (window, &area);

	return area;
}

/* Runs the main loop until @condition, at most 10 seconds */
#define wait_until(condition) \
	G_STMT_START { \
		gint64 end_ = g_get_monotonic_time () + 10 * G_USEC_PER_SEC; \
		while (!(condition)) { \
			g_assert_cmpint (g_get_monotonic_time (), <, end_); \
			g_main_context_iteration (NULL, FALSE); \
		} \
	} G_STMT_END

static void
open_document (GtkWidget   *window,
	       const gchar *filename)
{
	g_autofree gchar *path = g_build_filename (EV_TEST_DATA_DIR, filename, NULL);
	g_autofree gchar *uri = g_filename_to_uri (path, NULL, NULL);

	ev_window_open_uri (EV_WINDOW (window), uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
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
	GtkWidget *window;
	GtkWidget *area;

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	open_document (window, "test-font.dvi");
	/* An action that needs a document: the window is not empty while it
	 * is still loading */
	wait_until (g_action_group_get_action_enabled (G_ACTION_GROUP (window), "presentation"));
	g_assert_null (find_message_area (window));

	open_document (window, "test-missing-font.dvi");
	wait_until ((area = find_message_area (window)) != NULL);
	assert_missing_fonts_message (area);

	/* LaTeX documents are reloaded often: do not repeat it */
	g_object_add_weak_pointer (G_OBJECT (area), (gpointer *) &area);
	g_action_group_activate_action (G_ACTION_GROUP (window), "reload", NULL);
	wait_until (area == NULL);
	g_assert_null (find_message_area (window));

	/* It is another document */
	open_document (window, "test-missing-subfont.dvi");
	wait_until ((area = find_message_area (window)) != NULL);
	assert_missing_fonts_message (area);

	gtk_widget_destroy (window);
	wait_until (window == NULL);
}

int
main (int argc, char *argv[])
{
	EvApplication *application;
	GError        *error = NULL;
	gchar         *fonts_dir;
	int            result;

	/* Keep the settings and the metadata of the files of the user */
	g_setenv ("GSETTINGS_BACKEND", "memory", TRUE);
	g_setenv ("GIO_USE_VFS", "local", TRUE);

	/* Only the TeX fonts of the tests, and do not generate others */
	fonts_dir = g_build_filename (EV_TEST_DATA_DIR, "texfonts", NULL);
	g_setenv ("PKFONTS", fonts_dir, TRUE);
	g_setenv ("VFFONTS", fonts_dir, TRUE);
	g_setenv ("MKTEXPK", "0", TRUE);
	g_free (fonts_dir);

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

	g_test_add_func ("/shell/window/missing-fonts-message",
			 test_missing_fonts_message);

	result = g_test_run ();

	g_object_unref (application);
	ev_shutdown ();

	return result;
}
