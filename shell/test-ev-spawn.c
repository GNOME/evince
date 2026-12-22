/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include <config.h>

#include <string.h>
#include <sys/wait.h>
#include <glib/gstdio.h>
#include <gio/gdesktopappinfo.h>

#include "ev-utils.h"

#define ARGS_SCRIPT "#!/bin/sh\nfor a; do printf '%s\\0' \"$a\"; done > \"${0%/*}/out\"\n"

typedef struct {
	gchar *dir;
	gchar *script;
	gchar *path;
	gchar *uri;
} Fixture;

static void
fixture_setup (Fixture       *fixture,
	       gconstpointer  data)
{
	GError *error = NULL;
	fixture->dir = g_dir_make_tmp ("test-ev-spawn-XXXXXX", &error);
	g_assert_no_error (error);

	fixture->script = g_build_filename (fixture->dir, "args.sh", NULL);
	g_file_set_contents (fixture->script, ARGS_SCRIPT, -1, &error);
	g_assert_no_error (error);
	g_assert_cmpint (g_chmod (fixture->script, 0700), ==, 0);

	fixture->path = g_build_filename (fixture->dir, "x --foo.pdf", NULL);
	fixture->uri = g_filename_to_uri (fixture->path, NULL, &error);
	g_assert_no_error (error);
}

static void
fixture_teardown (Fixture       *fixture,
		  gconstpointer  data)
{
	gchar *out;

	out = g_build_filename (fixture->dir, "out", NULL);
	g_unlink (out);
	g_free (out);
	g_unlink (fixture->script);
	g_rmdir (fixture->dir);

	g_free (fixture->dir);
	g_free (fixture->script);
	g_free (fixture->path);
	g_free (fixture->uri);
}

static void
child_pid_cb (GDesktopAppInfo *appinfo,
	      GPid             pid,
	      gpointer         user_data)
{
	*(GPid *) user_data = pid;
}

/* Launches the command line and returns the arguments the script received */
static gchar **
launch (Fixture     *fixture,
	const gchar *cmdline,
	GList       *uris)
{
	GError    *error = NULL;
	GAppInfo  *app;
	GPid       pid = 0;
	gchar     *out, *contents;
	gsize      length;
	GPtrArray *args;
	gsize      i;

	app = g_app_info_create_from_commandline (cmdline, NULL,
						  uris ? G_APP_INFO_CREATE_SUPPORTS_URIS : 0,
						  &error);
	g_assert_no_error (error);

	g_desktop_app_info_launch_uris_as_manager (G_DESKTOP_APP_INFO (app),
						   uris, NULL,
						   G_SPAWN_DO_NOT_REAP_CHILD,
						   NULL, NULL,
						   child_pid_cb, &pid,
						   &error);
	g_assert_no_error (error);
	g_assert_cmpint (pid, >, 0);
	g_assert_cmpint (waitpid (pid, NULL, 0), ==, pid);
	g_object_unref (app);

	out = g_build_filename (fixture->dir, "out", NULL);
	g_file_get_contents (out, &contents, &length, &error);
	g_assert_no_error (error);
	g_unlink (out);
	g_free (out);

	args = g_ptr_array_new ();
	for (i = 0; i < length; i += strlen (contents + i) + 1)
		g_ptr_array_add (args, g_strdup (contents + i));
	g_ptr_array_add (args, NULL);
	g_free (contents);

	return (gchar **) g_ptr_array_free (args, FALSE);
}

/* Launches the script the way ev_spawn() launches evince, and returns the
 * arguments it received. GLib passes the local file URI as a path.
 */
static gchar **
launch_with_find (Fixture     *fixture,
		  const gchar *value)
{
	GList   uris = { fixture->uri, NULL, NULL };
	gchar  *script, *quoted, *cmdline;
	gchar **args;

	script = ev_spawn_quote_argument (fixture->script);
	quoted = ev_spawn_quote_argument (value);
	cmdline = g_strdup_printf ("%s --find=%s", script, quoted);
	g_free (script);
	g_free (quoted);

	args = launch (fixture, cmdline, &uris);
	g_free (cmdline);

	return args;
}

static const gchar *find_values[] = {
	"%f",
	"%u",
	"%F %U %i %c %k",
	"%%",
	"50% off",
	"%",
	"a b -- --page-label=1",
	"it's \"quoted\" $HOME `id`",
};

static void
test_spawn_find_string (Fixture       *fixture,
			gconstpointer  data)
{
	gsize i;

	for (i = 0; i < G_N_ELEMENTS (find_values); i++) {
		gchar **args;
		gchar  *expected;

		args = launch_with_find (fixture, find_values[i]);
		expected = g_strconcat ("--find=", find_values[i], NULL);

		g_assert_cmpuint (g_strv_length (args), ==, 2);
		g_assert_cmpstr (args[0], ==, expected);
		g_assert_cmpstr (args[1], ==, fixture->path);

		g_free (expected);
		g_strfreev (args);
	}
}

/* evince --preview runs evince-previewer with the same print settings and
 * file */
static void
test_spawn_previewer (Fixture       *fixture,
		      gconstpointer  data)
{
	gchar *script = ev_spawn_quote_argument (fixture->script);
	gsize i;

	for (i = 0; i < G_N_ELEMENTS (find_values); i++) {
		gchar **args;
		gchar  *file, *cmdline;

		file = g_strconcat (find_values[i], ".pdf", NULL);
		cmdline = ev_previewer_command_line (script, find_values[i],
						     TRUE, file);
		args = launch (fixture, cmdline, NULL);

		g_assert_cmpuint (g_strv_length (args), ==, 4);
		g_assert_cmpstr (args[0], ==, "--print-settings");
		g_assert_cmpstr (args[1], ==, find_values[i]);
		g_assert_cmpstr (args[2], ==, "--unlink-tempfile");
		g_assert_cmpstr (args[3], ==, file);

		g_strfreev (args);
		g_free (cmdline);
		g_free (file);
	}
	g_free (script);
}

static void
test_spawn_send_to (Fixture       *fixture,
		    gconstpointer  data)
{
	const gchar *names[] = {
		"plain.pdf",
		"a\" --gtk-module=evil.so \"b.pdf",
		"50% off.pdf",
		"%f %u.pdf",
		"it's $HOME `id`.pdf",
	};
	gsize i;

	for (i = 0; i < G_N_ELEMENTS (names); i++) {
		GError *error = NULL;
		gchar **args;
		gchar  *script, *path, *uri, *cmdline;

		script = ev_spawn_quote_argument (fixture->script);
		path = g_build_filename (fixture->dir, names[i], NULL);
		uri = g_filename_to_uri (path, NULL, &error);
		g_assert_no_error (error);
		cmdline = ev_send_to_command_line (script, uri);
		args = launch (fixture, cmdline, NULL);

		g_assert_cmpuint (g_strv_length (args), ==, 1);
		g_assert_cmpstr (args[0], ==, uri);

		g_strfreev (args);
		g_free (cmdline);
		g_free (uri);
		g_free (path);
		g_free (script);
	}
}

/* Issue #2055: the name of a local file may look like a URI, or have a '#' */
static void
test_commandline_arg (void)
{
	static const struct {
		const gchar *arg;
		const gchar *name;
		const gchar *fragment;
	} tests[] = {
		{ "a:test.pdf", "a:test.pdf", NULL },
		{ "./a:test.pdf", "a:test.pdf", NULL },
		{ "a:test.pdf#5", "a:test.pdf", "5" },
		{ "a:doc#1.pdf", "a:doc#1.pdf", NULL },
		{ "a:doc#1.pdf#page=2", "a:doc#1.pdf", "page=2" },
		{ "doc#1.pdf", "doc#1.pdf", NULL },
		{ "doc.pdf", "doc.pdf", NULL },
		{ "doc.pdf#3", "doc.pdf", "3" },
		{ "missing.pdf#3", "missing.pdf", "3" },
	};
	const gchar      *names[] = { "a:test.pdf", "a:doc#1.pdf", "doc#1.pdf", "doc.pdf" };
	g_autofree gchar *dir = NULL;
	g_autofree gchar *cwd = g_get_current_dir ();
	g_autoptr(GFile)  folder = NULL;
	GFile            *file;
	gchar            *fragment;
	gchar            *path;
	gchar            *uri;
	GError           *error = NULL;
	gsize             i;

	dir = g_dir_make_tmp ("test-ev-spawn-XXXXXX", &error);
	g_assert_no_error (error);
	g_assert_cmpint (g_chdir (dir), ==, 0);
	folder = g_file_new_for_path (dir);
	for (i = 0; i < G_N_ELEMENTS (names); i++) {
		g_file_set_contents (names[i], "", 0, &error);
		g_assert_no_error (error);
	}

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		g_autoptr(GFile) expected = g_file_get_child (folder, tests[i].name);

		file = ev_file_new_for_commandline_arg (tests[i].arg, &fragment);
		g_assert_true (g_file_equal (file, expected));
		g_assert_cmpstr (fragment, ==, tests[i].fragment);
		g_object_unref (file);
		g_free (fragment);
	}

	uri = g_strdup_printf ("file://%s/doc%%231.pdf#page=2", dir);
	file = ev_file_new_for_commandline_arg (uri, &fragment);
	path = g_file_get_path (file);
	g_assert_true (g_str_has_suffix (path, "/doc#1.pdf"));
	g_assert_cmpstr (fragment, ==, "page=2");
	g_free (path);
	g_object_unref (file);
	g_free (fragment);
	g_free (uri);

	file = ev_file_new_for_commandline_arg ("https://example.com/doc.pdf", &fragment);
	uri = g_file_get_uri (file);
	g_assert_cmpstr (uri, ==, "https://example.com/doc.pdf");
	g_assert_null (fragment);
	g_object_unref (file);
	g_free (uri);

	for (i = 0; i < G_N_ELEMENTS (names); i++)
		g_unlink (names[i]);
	g_assert_cmpint (g_chdir (cwd), ==, 0);
	g_rmdir (dir);
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	g_test_add ("/shell/spawn/find-string", Fixture, NULL,
		    fixture_setup, test_spawn_find_string, fixture_teardown);
	g_test_add ("/shell/spawn/previewer", Fixture, NULL,
		    fixture_setup, test_spawn_previewer, fixture_teardown);
	g_test_add ("/shell/spawn/send-to", Fixture, NULL,
		    fixture_setup, test_spawn_send_to, fixture_teardown);

	g_test_add_func ("/shell/commandline-arg", test_commandline_arg);

	return g_test_run ();
}
