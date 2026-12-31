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

#include <glib/gstdio.h>

#include "ev-test-utils.h"

static gchar *tmp_dir;

/* A backend whose module cannot be loaded must fail with the loader's
 * reason, and without criticals from GModule (fatal in GLib tests) */
static void
test_module_cannot_be_loaded (void)
{
	g_autoptr (GError) error = NULL;
	g_autoptr (EvDocument) document = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *file = g_build_filename (tmp_dir, "hello.txt", NULL);

	g_file_set_contents (file, "Hello\n", -1, &error);
	g_assert_no_error (error);
	uri = g_filename_to_uri (file, NULL, &error);
	g_assert_no_error (error);
	document = ev_document_factory_get_document (uri, &error);

	g_assert_null (document);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
	g_assert_nonnull (strstr (error->message, "Failed to load backend"));
	g_assert_null (strstr (error->message, "unknown error"));
	g_assert_nonnull (strstr (error->message, "libbroken.so"));
}

int
main (int argc, char *argv[])
{
	g_autoptr (GError) error = NULL;
	g_autofree gchar *path = NULL;
	int result;

	g_test_init (&argc, &argv, NULL);

	/* Not in /tmp, which the sandbox does not expose to the helper */
	tmp_dir = g_test_build_filename (G_TEST_BUILT, "ev-backend-load-XXXXXX", NULL);
	g_assert_nonnull (g_mkdtemp (tmp_dir));

	path = g_build_filename (tmp_dir, "broken.evince-backend", NULL);
	g_file_set_contents (path,
			     "[Evince Backend]\n"
			     "Module=broken\n"
			     "TypeDescription=Broken\n"
			     "MimeType=text/plain;\n",
			     -1, &error);
	g_assert_no_error (error);
	g_free (path);

	path = g_build_filename (tmp_dir, "libbroken.so", NULL);
	g_file_set_contents (path, "This is not a shared object\n", -1, &error);
	g_assert_no_error (error);
	g_free (path);

	g_setenv ("EV_BACKENDS_DIR", tmp_dir, TRUE);
	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libdocument/backend-load/module-cannot-be-loaded",
			 test_module_cannot_be_loaded);

	result = g_test_run ();

	ev_shutdown ();

	path = g_build_filename (tmp_dir, "broken.evince-backend", NULL);
	g_unlink (path);
	g_free (path);
	path = g_build_filename (tmp_dir, "libbroken.so", NULL);
	g_unlink (path);
	g_free (path);
	path = g_build_filename (tmp_dir, "hello.txt", NULL);
	g_unlink (path);
	g_rmdir (tmp_dir);

	g_free (tmp_dir);

	return result;
}
