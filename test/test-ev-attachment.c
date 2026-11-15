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

#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include "ev-test-utils.h"

static gchar *test_tmp_dir = NULL;

static EvAttachment *
new_attachment (void)
{
	return ev_attachment_new ("hello.txt", "A text file", 0, 0, 6,
				  g_strdup ("hello\n"));
}

static guint
count_open_dirs (void)
{
	GDir *dir = g_dir_open (test_tmp_dir, 0, NULL);
	const gchar *name;
	guint n = 0;

	g_assert_nonnull (dir);
	while ((name = g_dir_read_name (dir)) != NULL) {
		if (g_str_has_prefix (name, "evince."))
			n++;
	}
	g_dir_close (dir);

	return n;
}

static GdkScreen *
get_screen_or_skip (void)
{
	GdkScreen *screen = NULL;

	if (gtk_init_check (NULL, NULL))
		screen = gdk_screen_get_default ();
	if (screen == NULL)
		g_test_skip ("No display");

	return screen;
}

static void
clean_tmp_dir (void)
{
	GDir *dir = g_dir_open (test_tmp_dir, 0, NULL);
	const gchar *name;

	g_assert_nonnull (dir);
	while ((name = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *path = g_build_filename (test_tmp_dir, name, NULL);
		g_autofree gchar *file = g_build_filename (path, "hello.txt", NULL);

		g_unlink (file);
		g_rmdir (path);
	}
	g_dir_close (dir);
}

static void
test_open_removes_temp_dir (void)
{
	g_autoptr(GError) error = NULL;
	EvAttachment *attachment;
	GdkScreen *screen = get_screen_or_skip ();

	if (screen == NULL)
		return;

	attachment = new_attachment ();
	g_assert_true (ev_attachment_open (attachment, screen, GDK_CURRENT_TIME, &error));
	g_assert_no_error (error);
	g_assert_cmpuint (count_open_dirs (), ==, 1);

	g_object_unref (attachment);
	g_assert_cmpuint (count_open_dirs (), ==, 0);
}

static void
test_open_without_temp_dir (void)
{
	g_autoptr(GError) error = NULL;
	EvAttachment *attachment;
	GdkScreen *screen = get_screen_or_skip ();

	if (screen == NULL)
		return;

	/* g_dir_make_tmp() uses the cached temp dir, so remove it instead */
	g_assert_cmpint (g_rmdir (test_tmp_dir), ==, 0);

	attachment = new_attachment ();
	g_assert_false (ev_attachment_open (attachment, screen, GDK_CURRENT_TIME, &error));
	g_assert_error (error, G_FILE_ERROR, G_FILE_ERROR_NOENT);

	g_object_unref (attachment);
	g_assert_cmpint (g_mkdir (test_tmp_dir, 0700), ==, 0);
}

int
main (int argc, char *argv[])
{
	g_autofree gchar *config = NULL;
	g_autofree gchar *data = NULL;
	g_autofree gchar *xdg_data_dirs = NULL;
	const gchar *old_dirs;
	int result;

	g_test_init (&argc, &argv, NULL);

	/* Use a private temp dir, and a test viewer as the default
	 * application for text/plain, before GLib caches any of them */
	test_tmp_dir = g_test_build_filename (G_TEST_BUILT, "attachment-tmp", NULL);
	g_assert_cmpint (g_mkdir_with_parents (test_tmp_dir, 0700), ==, 0);
	g_setenv ("TMPDIR", test_tmp_dir, TRUE);
	clean_tmp_dir ();

	config = g_test_build_filename (G_TEST_DIST, "data", "attachment", "config", NULL);
	data = g_test_build_filename (G_TEST_DIST, "data", "attachment", "data", NULL);
	old_dirs = g_getenv ("XDG_DATA_DIRS");
	xdg_data_dirs = g_strdup_printf ("%s:%s", data,
					 old_dirs != NULL ? old_dirs : "/usr/local/share:/usr/share");
	g_setenv ("XDG_CONFIG_HOME", config, TRUE);
	g_setenv ("XDG_DATA_DIRS", xdg_data_dirs, TRUE);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libdocument/attachment/open-removes-temp-dir",
			 test_open_removes_temp_dir);
	g_test_add_func ("/libdocument/attachment/open-without-temp-dir",
			 test_open_without_temp_dir);

	result = g_test_run ();

	ev_shutdown ();
	g_rmdir (test_tmp_dir);
	g_free (test_tmp_dir);

	return result;
}
