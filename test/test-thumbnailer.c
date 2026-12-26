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
#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>

#include "ev-test-utils.h"

#define SIZE 64

typedef struct {
	const gchar *backend;
	const gchar *filename;
	gboolean     built;
} ThumbnailTest;

static const ThumbnailTest thumbnail_tests[] = {
	{ "pdf", "shapes.pdf", EV_TEST_HAVE_PDF },
	{ "ps", "shapes.ps", EV_TEST_HAVE_PS },
	{ "djvu", "shapes.djvu", EV_TEST_HAVE_DJVU },
	{ "tiff", "shapes.tiff", EV_TEST_HAVE_TIFF },
	{ "comics", "shapes.cbz", EV_TEST_HAVE_COMICS },
	{ "xps", "shapes.xps", EV_TEST_HAVE_XPS },
};

static void
set_file_size_limit (gpointer data)
{
	const rlim_t *size = data;
	struct rlimit limit;

	/* It can be inherited as ignored, for instance from Python */
	signal (SIGXFSZ, SIG_DFL);
	getrlimit (RLIMIT_FSIZE, &limit);
	limit.rlim_cur = *size;
	setrlimit (RLIMIT_FSIZE, &limit);
}

static gboolean
run_thumbnailer_full (const gchar *input,
		      const gchar *output,
		      gchar      **envp,
		      rlim_t      *file_size_limit)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *size = g_strdup_printf ("%d", SIZE);
	const gchar *thumbnailer = g_getenv ("EV_TEST_THUMBNAILER");
	const gchar *argv[] = { thumbnailer, "-s", size, input, output, NULL };
	gint status;

	g_assert_nonnull (thumbnailer);

	g_spawn_sync (NULL, (gchar **) argv, envp, G_SPAWN_STDOUT_TO_DEV_NULL,
		      file_size_limit != NULL ? set_file_size_limit : NULL,
		      file_size_limit, NULL, NULL, &status, &error);
	g_assert_no_error (error);

	return g_spawn_check_wait_status (status, NULL);
}

static gboolean
run_thumbnailer (const gchar *input,
		 const gchar *output)
{
	return run_thumbnailer_full (input, output, NULL, NULL);
}

static void
test_thumbnail (gconstpointer data)
{
	const ThumbnailTest *test = data;
	g_autofree gchar *input = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *output = NULL;
	cairo_surface_t *surface;
	g_autoptr(GError) error = NULL;

	if (!test->built) {
		g_test_skip ("Backend not built");
		return;
	}

	/* The thumbnailer saves the thumbnail with gdk-pixbuf */
	if (!ev_test_can_decode_images ()) {
		g_test_skip ("Images cannot be decoded");
		return;
	}

	input = g_test_build_filename (G_TEST_DIST, "data", test->filename, NULL);
	dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "thumbnail.png", NULL);

	g_assert_true (run_thumbnailer (input, output));

	surface = cairo_image_surface_create_from_png (output);
	g_assert_cmpint (cairo_surface_status (surface), ==, CAIRO_STATUS_SUCCESS);

	/* The page is 200x300, see data/generate.py */
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, SIZE);
	g_assert_cmpint (ABS (cairo_image_surface_get_width (surface) - SIZE * 2 / 3), <=, 1);

	ev_test_assert_pixel (surface, 50 * SIZE / 300, 50 * SIZE / 300, 0xff0000);
	ev_test_assert_pixel (surface, 150 * SIZE / 300, 250 * SIZE / 300, 0x0000ff);
	ev_test_assert_pixel (surface, 50 * SIZE / 300, 250 * SIZE / 300, 0xffffff);

	cairo_surface_destroy (surface);
	g_unlink (output);
	g_rmdir (dir);
}

static void
test_missing_file (void)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *output = NULL;
	g_autoptr(GError) error = NULL;

	dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "thumbnail.png", NULL);

	g_assert_false (run_thumbnailer ("does-not-exist.pdf", output));
	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

	g_rmdir (dir);
}

/* Issue #2150: the time limit did not cover loading the document. Opening
 * a FIFO without a writer blocks while loading, until the time limit, and
 * the thumbnailer must then report a failure.
 */
static void
test_load_time_limit (void)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *input = NULL;
	g_autofree gchar *output = NULL;
	g_autoptr(GError) error = NULL;
	gint64 start;

	if (!g_test_slow ()) {
		g_test_skip ("Waits for the time limit of 15 seconds; use -m slow");
		return;
	}

	dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
	g_assert_no_error (error);
	input = g_build_filename (dir, "document.pdf", NULL);
	output = g_build_filename (dir, "thumbnail.png", NULL);
	g_assert_cmpint (mkfifo (input, 0600), ==, 0);

	start = g_get_monotonic_time ();
	g_assert_false (run_thumbnailer (input, output));
	g_assert_cmpint (g_get_monotonic_time () - start, <, 25 * G_USEC_PER_SEC);
	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

	g_unlink (input);
	g_rmdir (dir);
}

/* Issue #467: a small compressed document could fill the temporary directory */
static void
test_size_limit (gconstpointer data)
{
	const gchar *command = data;
	static const struct {
		gsize    size;
		rlim_t   limit;
		gboolean thumbnail;
	} tests[] = {
		{ 16384, 16384, TRUE },
		/* The last write is short */
		{ 16384, 16383, FALSE },
		/* The last write fails, when the command has already ended */
		{ 16384, 15360, FALSE },
		/* A write fails when the command is still writing */
		{ 1024 * 1024, 8192, FALSE },
	};
	g_autofree gchar *program = g_find_program_in_path (command);
	g_autofree gchar *pdf = NULL;
	gsize pdf_size;
	guint i;

	if (!EV_TEST_HAVE_PDF || program == NULL || !ev_test_can_decode_images ()) {
		g_test_skip ("PDF backend, command or image loaders not available");
		return;
	}

	g_file_get_contents (g_test_get_filename (G_TEST_DIST, "data", "shapes.pdf", NULL),
			     &pdf, &pdf_size, NULL);
	g_assert_nonnull (pdf);
	g_assert_cmpint (pdf_size, <, 8192);

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		g_autoptr(GError)  error = NULL;
		g_autofree gchar  *dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
		g_autofree gchar  *tmp = g_build_filename (dir, "tmp", NULL);
		g_autofree gchar  *input = g_build_filename (dir, "document.pdf", NULL);
		g_autofree gchar  *output = g_build_filename (dir, "thumbnail.png", NULL);
		g_autofree gchar  *compressed = NULL;
		g_autofree gchar  *contents = NULL;
		g_auto(GStrv)      envp = g_environ_setenv (g_get_environ (), "TMPDIR", tmp, TRUE);
		const gchar       *argv[] = { program, input, NULL };
		rlim_t             limit = tests[i].limit;
		gint               status;

		g_assert_no_error (error);
		g_assert_cmpint (g_mkdir (tmp, 0700), ==, 0);
		contents = g_malloc0 (tests[i].size);
		memcpy (contents, pdf, pdf_size);
		g_file_set_contents (input, contents, tests[i].size, &error);
		g_assert_no_error (error);
		g_spawn_sync (NULL, (gchar **) argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
			      NULL, NULL, &status, &error);
		g_assert_no_error (error);
		g_assert_true (g_spawn_check_wait_status (status, NULL));
		compressed = g_strconcat (input, g_str_equal (command, "gzip") ? ".gz" :
					  g_str_equal (command, "bzip2") ? ".bz2" : ".xz", NULL);

		g_test_message ("%" G_GSIZE_FORMAT " bytes, limit of %" G_GSIZE_FORMAT,
				tests[i].size, (gsize) limit);
		g_assert_cmpint (run_thumbnailer_full (compressed, output, envp, &limit), ==,
				 tests[i].thumbnail);
		g_assert_cmpint (g_file_test (output, G_FILE_TEST_EXISTS), ==, tests[i].thumbnail);
		/* Nothing is left in the temporary directory */
		g_assert_cmpint (g_rmdir (tmp), ==, 0);

		g_unlink (output);
		g_unlink (compressed);
		g_rmdir (dir);
	}
}

/* The uncompressed file of an encrypted document was left behind, and so
 * were the files of the other failures */
static void
test_failure_files (void)
{
	const gchar script[] = "#!/nonexistent\n";
	g_autoptr(GError)  error = NULL;
	g_autofree gchar  *dir = NULL;
	g_autofree gchar  *tmp = NULL;
	g_autofree gchar  *input = NULL;
	g_autofree gchar  *compressed = NULL;
	g_autofree gchar  *gzip = NULL;
	g_autofree gchar  *output = NULL;
	g_autofree gchar  *program = g_find_program_in_path ("gzip");
	g_autofree gchar  *contents = NULL;
	g_auto(GStrv)      envp = NULL;
	gsize              size;

	dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
	g_assert_no_error (error);
	tmp = g_build_filename (dir, "tmp", NULL);
	g_assert_cmpint (g_mkdir (tmp, 0700), ==, 0);
	output = g_build_filename (dir, "thumbnail.png", NULL);
	envp = g_environ_setenv (g_get_environ (), "TMPDIR", tmp, TRUE);

	/* A remote document that cannot be copied */
	g_assert_false (run_thumbnailer_full ("unsupported:///document.pdf", output, envp, NULL));
	g_assert_cmpint (g_rmdir (tmp), ==, 0);

	if (EV_TEST_HAVE_PDF && program != NULL) {
		const gchar *argv[] = { program, NULL, NULL };
		gint         status;

		input = g_build_filename (dir, "document.pdf", NULL);
		compressed = g_strconcat (input, ".gz", NULL);
		gzip = g_build_filename (dir, "gzip", NULL);

		g_file_get_contents (g_test_get_filename (G_TEST_DIST, "data", "test-encrypt.pdf", NULL),
				     &contents, &size, &error);
		g_assert_no_error (error);
		g_file_set_contents (input, contents, size, &error);
		g_assert_no_error (error);
		argv[1] = input;
		g_spawn_sync (NULL, (gchar **) argv, NULL, G_SPAWN_DEFAULT, NULL, NULL,
			      NULL, NULL, &status, &error);
		g_assert_no_error (error);
		g_assert_true (g_spawn_check_wait_status (status, NULL));

		g_assert_cmpint (g_mkdir (tmp, 0700), ==, 0);
		g_assert_false (run_thumbnailer_full (compressed, output, envp, NULL));
		g_assert_cmpint (g_rmdir (tmp), ==, 0);

		/* A command that cannot be launched */
		g_file_set_contents_full (gzip, script, -1, G_FILE_SET_CONTENTS_NONE, 0700, &error);
		g_assert_no_error (error);
		envp = g_environ_setenv (envp, "PATH", dir, TRUE);
		g_assert_cmpint (g_mkdir (tmp, 0700), ==, 0);
		g_assert_false (run_thumbnailer_full (compressed, output, envp, NULL));
		g_assert_cmpint (g_rmdir (tmp), ==, 0);

		g_unlink (gzip);
		g_unlink (compressed);
	}

	g_rmdir (dir);
}

/* The time limit ended the thumbnailer without removing its files */
static void
test_time_limit_files (void)
{
	const gchar script[] = "#!/bin/sh\necho partial\nexec sleep 20\n";
	g_autoptr(GError)  error = NULL;
	g_autofree gchar  *dir = NULL;
	g_autofree gchar  *tmp = NULL;
	g_autofree gchar  *gzip = NULL;
	g_autofree gchar  *input = NULL;
	g_autofree gchar  *output = NULL;
	g_autofree gchar  *path = NULL;
	g_auto(GStrv)      envp = g_get_environ ();
	gint64             start;

	if (!g_test_slow () || !EV_TEST_HAVE_PDF) {
		g_test_skip ("Waits for the time limit of 15 seconds; use -m slow");
		return;
	}

	dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
	g_assert_no_error (error);
	tmp = g_build_filename (dir, "tmp", NULL);
	g_assert_cmpint (g_mkdir (tmp, 0700), ==, 0);
	input = g_build_filename (dir, "document.pdf.gz", NULL);
	output = g_build_filename (dir, "thumbnail.png", NULL);
	g_file_set_contents (input, "compressed", -1, &error);
	g_assert_no_error (error);

	/* A command that does not end in time */
	gzip = g_build_filename (dir, "gzip", NULL);
	g_file_set_contents_full (gzip, script, -1, G_FILE_SET_CONTENTS_NONE, 0700, &error);
	g_assert_no_error (error);
	path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
	envp = g_environ_setenv (envp, "PATH", path, TRUE);
	envp = g_environ_setenv (envp, "TMPDIR", tmp, TRUE);

	start = g_get_monotonic_time ();
	g_assert_false (run_thumbnailer_full (input, output, envp, NULL));
	g_assert_cmpint (g_get_monotonic_time () - start, >, 10 * G_USEC_PER_SEC);
	g_assert_cmpint (g_rmdir (tmp), ==, 0);

	g_unlink (gzip);
	g_unlink (input);
	g_rmdir (dir);
}

/* The files at the time limit are only removed from its own directory */
static void
test_time_limit_link (void)
{
	const gchar script[] = "#!/bin/sh\n"
			       "ln -s .. \"$TMPDIR/evince-thumbnailer-$$\"\n"
			       "exec \"$THUMBNAILER\" \"$@\"\n";
	g_autoptr(GError)  error = NULL;
	g_autofree gchar  *dir = NULL;
	g_autofree gchar  *tmp = NULL;
	g_autofree gchar  *link = NULL;
	g_autofree gchar  *wrapper = NULL;
	g_autofree gchar  *input = NULL;
	g_autofree gchar  *output = NULL;
	g_autofree gchar  *thumbnailer = g_strdup (g_getenv ("EV_TEST_THUMBNAILER"));
	g_auto(GStrv)      envp = g_get_environ ();
	const gchar       *name;
	GDir              *files;

	if (!g_test_slow ()) {
		g_test_skip ("Waits for the time limit of 15 seconds; use -m slow");
		return;
	}

	dir = g_dir_make_tmp ("test-thumbnailer-XXXXXX", &error);
	g_assert_no_error (error);
	input = g_build_filename (dir, "document.pdf", NULL);
	output = g_build_filename (dir, "thumbnail.png", NULL);
	g_assert_cmpint (mkfifo (input, 0600), ==, 0);
	wrapper = g_build_filename (dir, "wrapper", NULL);
	g_file_set_contents_full (wrapper, script, -1, G_FILE_SET_CONTENTS_NONE, 0700, &error);
	g_assert_no_error (error);
	tmp = g_build_filename (dir, "tmp", NULL);
	g_assert_cmpint (g_mkdir (tmp, 0700), ==, 0);
	envp = g_environ_setenv (envp, "TMPDIR", tmp, TRUE);
	envp = g_environ_setenv (envp, "THUMBNAILER", thumbnailer, TRUE);

	g_setenv ("EV_TEST_THUMBNAILER", wrapper, TRUE);
	g_assert_false (run_thumbnailer_full (input, output, envp, NULL));
	g_setenv ("EV_TEST_THUMBNAILER", thumbnailer, TRUE);

	g_assert_true (g_file_test (input, G_FILE_TEST_EXISTS));
	g_assert_true (g_file_test (wrapper, G_FILE_TEST_EXISTS));

	files = g_dir_open (tmp, 0, &error);
	g_assert_no_error (error);
	name = g_dir_read_name (files);
	g_assert_nonnull (name);
	link = g_build_filename (tmp, name, NULL);
	g_dir_close (files);

	g_unlink (link);
	g_rmdir (tmp);
	g_unlink (wrapper);
	g_unlink (input);
	g_rmdir (dir);
}

/* Issue #967: file managers launch the thumbnailer on their own, for the
 * types in this file */
static void
test_mime_types (void)
{
	static const struct {
		gboolean     has_backend;
		const gchar *mime_type;
	} kept[] = {
		{ EV_TEST_HAVE_COMICS, "application/vnd.comicbook+zip" },
		{ EV_TEST_HAVE_DJVU, "image/vnd.djvu" },
		{ EV_TEST_HAVE_DVI, "application/x-dvi" },
		{ EV_TEST_HAVE_DVI, "application/x-gzdvi" },
		{ EV_TEST_HAVE_PDF, "application/pdf" },
		{ EV_TEST_HAVE_PDF, "application/x-gzpdf" },
		{ EV_TEST_HAVE_TIFF, "image/tiff" },
		{ EV_TEST_HAVE_XPS, "application/oxps" },
	};
	static const gchar *left_out[] = {
		"application/postscript", "application/x-ext-ps",
		"application/x-bzpostscript", "application/x-gzpostscript",
		"image/x-eps", "application/x-ext-eps",
		"image/x-bzeps", "image/x-gzeps",
		"application/illustrator",
	};
	const gchar          *entry = g_getenv ("EV_TEST_THUMBNAILER_ENTRY");
	g_autoptr(GKeyFile)   key_file = g_key_file_new ();
	g_autoptr(GError)     error = NULL;
	g_auto(GStrv)         mime_types = NULL;
	guint                 i;

	g_assert_nonnull (entry);
	g_key_file_load_from_file (key_file, entry, G_KEY_FILE_NONE, &error);
	g_assert_no_error (error);
	mime_types = g_key_file_get_string_list (key_file, "Thumbnailer Entry", "MimeType",
						 NULL, &error);
	g_assert_no_error (error);

	for (i = 0; i < G_N_ELEMENTS (left_out); i++) {
		if (g_strv_contains ((const gchar * const *) mime_types, left_out[i]))
			g_error ("The thumbnailer is registered for %s", left_out[i]);
	}

	for (i = 0; i < G_N_ELEMENTS (kept); i++) {
		if (kept[i].has_backend &&
		    !g_strv_contains ((const gchar * const *) mime_types, kept[i].mime_type))
			g_error ("The thumbnailer is not registered for %s", kept[i].mime_type);
	}
}

int
main (int argc, char *argv[])
{
	guint i;

	g_test_init (&argc, &argv, NULL);

	for (i = 0; i < G_N_ELEMENTS (thumbnail_tests); i++) {
		const ThumbnailTest *test = &thumbnail_tests[i];
		g_autofree gchar *path = NULL;

		path = g_strdup_printf ("/thumbnailer/%s", test->backend);
		g_test_add_data_func (path, test, test_thumbnail);
	}

	g_test_add_func ("/thumbnailer/mime-types", test_mime_types);
	g_test_add_func ("/thumbnailer/missing-file", test_missing_file);
	g_test_add_func ("/thumbnailer/load-time-limit", test_load_time_limit);
	g_test_add_func ("/thumbnailer/failure-files", test_failure_files);
	g_test_add_func ("/thumbnailer/time-limit-files", test_time_limit_files);
	g_test_add_func ("/thumbnailer/time-limit-link", test_time_limit_link);
	g_test_add_data_func ("/thumbnailer/size-limit/gzip", "gzip", test_size_limit);
	g_test_add_data_func ("/thumbnailer/size-limit/bzip2", "bzip2", test_size_limit);
	g_test_add_data_func ("/thumbnailer/size-limit/xz", "xz", test_size_limit);

	return g_test_run ();
}
