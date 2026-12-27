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

/*
 * The document factory and EV_SANDBOX, through the public API only:
 * this program links libevdocument and nothing of the sandbox code.
 * The sandbox method "none" runs the helper without isolation, so these
 * tests work where user namespaces are not available.
 */

#include "config.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>

#include <evince-document.h>

/* Only to read the backend info that the factory attaches */
#include "ev-backend-info.h"

/* The proxies are subtypes of it, named after their interfaces */
#define SANDBOX_TYPE_NAME "EvSandboxDocument"

static gboolean
is_sandboxed (EvDocument *document)
{
	return g_str_has_prefix (G_OBJECT_TYPE_NAME (document), SANDBOX_TYPE_NAME);
}

static gchar *
get_data_path (const gchar *filename)
{
	return g_test_build_filename (G_TEST_DIST, "data", filename, NULL);
}

static gchar *
get_data_uri (const gchar *filename)
{
	g_autofree gchar *path = get_data_path (filename);

	return g_filename_to_uri (path, NULL, NULL);
}

static void
set_sandbox (const gchar *value)
{
	if (value != NULL)
		g_setenv ("EV_SANDBOX", value, TRUE);
	else
		g_unsetenv ("EV_SANDBOX");
	g_unsetenv ("EV_SANDBOX_HELPER");
}

static EvDocument *
load_uri (const gchar *filename,
	  GError     **error)
{
	g_autofree gchar *uri = get_data_uri (filename);

	return ev_document_factory_get_document (uri, error);
}

/* Unset, the sandbox is opt-in until the proxy covers the viewer */
static void
test_unset_in_process (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	set_sandbox (NULL);
	document = load_uri ("shapes.pdf", &error);
	g_assert_no_error (error);
	g_assert_false (is_sandboxed (document));
	g_object_unref (document);
}

static void
test_off_in_process (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	set_sandbox ("off");
	document = load_uri ("shapes.pdf", &error);
	g_assert_no_error (error);
	g_assert_false (is_sandboxed (document));
	g_object_unref (document);
}

static void
assert_sandboxed_shapes (EvDocument *document)
{
	EvDocumentBackendInfo backend_info = { NULL, NULL };
	EvBackendInfo *info;
	EvRenderContext *rc;
	cairo_surface_t *surface;
	EvPage *page;

	g_assert_true (is_sandboxed (document));
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);

	/* The backend that the helper used, as for an in-process document;
	 * ev_document_factory_add_filters() uses it */
	info = g_object_get_data (G_OBJECT (document), EV_BACKEND_INFO_DATA_KEY);
	g_assert_nonnull (info);
	g_assert_cmpstr (info->module_name, ==, "pdfdocument");
	g_assert_true (g_strv_contains ((const gchar * const *) info->mime_types,
					"application/pdf"));
	g_assert_true (ev_document_get_backend_info (document, &backend_info));
	g_assert_true (g_str_has_prefix (backend_info.name, "poppler/"));
	g_assert_true (EV_IS_DOCUMENT_TEXT (document));
	g_assert_true (EV_IS_DOCUMENT_SECURITY (document));
	g_assert_true (EV_IS_DOCUMENT_LINKS (document));
	g_assert_true (ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document)));

	page = ev_document_get_page (document, 0);
	rc = ev_render_context_new (page, 0, 1.0);
	surface = ev_document_render (document, rc);
	g_assert_nonnull (surface);
	g_assert_cmpint (cairo_image_surface_get_width (surface), >, 0);
	cairo_surface_destroy (surface);
	g_object_unref (rc);
	g_object_unref (page);
}

static void
test_uri (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	set_sandbox ("none");
	document = load_uri ("shapes.pdf", &error);
	g_assert_no_error (error);
	assert_sandboxed_shapes (document);
	g_object_unref (document);
}

static void
test_gfile (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = get_data_path ("shapes.pdf");
	g_autoptr(GFile) file = g_file_new_for_path (path);
	EvDocument *document;

	set_sandbox ("none");
	document = ev_document_factory_get_document_for_gfile (file, EV_DOCUMENT_LOAD_FLAG_NONE,
							       NULL, &error);
	g_assert_no_error (error);
	assert_sandboxed_shapes (document);
	g_object_unref (document);
}

static void
test_fd (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = get_data_path ("shapes.pdf");
	EvDocument *document;
	int fd;

	set_sandbox ("none");
	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	document = ev_document_factory_get_document_for_fd (fd, "application/pdf",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_no_error (error);
	assert_sandboxed_shapes (document);
	g_object_unref (document);
}

/* A file without a path, as from gvfs: the viewer reads it for the helper */
static void
test_gfile_non_native (void)
{
	static const gchar *uri = "resource:///org/gnome/evince/test/shapes.pdf";
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = g_file_new_for_uri (uri);
	g_autofree gchar *path = g_file_get_path (file);
	EvDocument *document;

	g_assert_null (path);

	set_sandbox ("none");
	document = ev_document_factory_get_document_for_gfile (file, EV_DOCUMENT_LOAD_FLAG_NONE,
							       NULL, &error);
	g_assert_no_error (error);
	assert_sandboxed_shapes (document);
	g_object_unref (document);

	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	assert_sandboxed_shapes (document);
	g_object_unref (document);
}

/* Whether @fd, opened on @file, was closed: another thread (GDBus,
 * the helper's start) may have reused the number since, not for @file */
static gboolean
is_closed (int                fd,
	   const struct stat *file)
{
	struct stat statbuf;

	return fstat (fd, &statbuf) == -1 ||
		statbuf.st_dev != file->st_dev || statbuf.st_ino != file->st_ino;
}

/* As in-process: the backend is the one for the caller's type, and
 * there must be a type */
static void
test_fd_mime_type (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = get_data_path ("shapes.pdf");
	struct stat file;
	int fd;

	set_sandbox ("none");
	g_assert_cmpint (stat (path, &file), ==, 0);
	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	g_assert_null (ev_document_factory_get_document_for_fd (fd, "application/x-evince-test-unknown",
								EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error));
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
	g_assert_true (is_closed (fd, &file));
	g_clear_error (&error);

	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	g_assert_null (ev_document_factory_get_document_for_fd (fd, NULL,
								EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
	g_assert_true (is_closed (fd, &file));
}

/* The password retry loads from a descriptor with the same backend */
static void
test_fd_password (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = get_data_path ("test-password.pdf");
	EvDocument *document;
	int fd;

	set_sandbox ("none");
	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	document = ev_document_factory_get_document_for_fd (fd, "application/pdf",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_assert_nonnull (document);
	g_assert_true (is_sandboxed (document));
	g_clear_error (&error);

	ev_document_security_set_password (EV_DOCUMENT_SECURITY (document), "evince");
	fd = open (path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint (fd, !=, -1);
	g_assert_true (ev_document_load_fd (document, fd, EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error));
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), >, 0);
	g_object_unref (document);
}

/* Only regular files reach the helper, as in-process */
static void
test_fd_not_regular (void)
{
	g_autoptr(GError) error = NULL;
	struct stat statbuf;
	int fds[2];

	set_sandbox ("none");
	g_assert_cmpint (pipe (fds), ==, 0);
	close (fds[1]);
	g_assert_null (ev_document_factory_get_document_for_fd (fds[0], "application/pdf",
								EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error));
	g_assert_error (error, G_FILE_ERROR, G_FILE_ERROR_BADF);
	/* Closed; the helper's start may have reused the number */
	g_assert_true (fstat (fds[0], &statbuf) == -1 || !S_ISFIFO (statbuf.st_mode));
}

/* The helper takes files; a stream must not be parsed in-process instead */
static void
test_stream_refused (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = get_data_path ("shapes.pdf");
	g_autoptr(GFile) file = g_file_new_for_path (path);
	g_autoptr(GFileInputStream) stream = NULL;
	EvDocument *document;

	set_sandbox ("none");
	stream = g_file_read (file, NULL, &error);
	g_assert_no_error (error);
	document = ev_document_factory_get_document_for_stream (G_INPUT_STREAM (stream),
								"application/pdf",
								EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error);
	g_assert_null (document);
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
}

static void
test_password (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *uri = get_data_uri ("test-password.pdf");
	EvDocument *document;

	set_sandbox ("none");
	document = ev_document_factory_get_document (uri, &error);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_assert_nonnull (document);
	g_assert_true (is_sandboxed (document));
	g_clear_error (&error);

	ev_document_security_set_password (EV_DOCUMENT_SECURITY (document), "evince");
	g_assert_true (ev_document_load (document, uri, &error));
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), >, 0);
	g_object_unref (document);
}

static void
test_invalid (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	set_sandbox ("none");
	document = load_uri ("does-not-exist.pdf", &error);
	g_assert_null (document);
	g_assert_nonnull (error);
}

/* Inside the helper, the factory must load in-process */
static void
test_no_recursion (void)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	set_sandbox ("none");
	g_setenv ("EV_SANDBOX_HELPER", "1", TRUE);
	document = load_uri ("shapes.pdf", &error);
	g_assert_no_error (error);
	g_assert_false (is_sandboxed (document));
	g_object_unref (document);
	g_unsetenv ("EV_SANDBOX_HELPER");
}

/* An indirect DjVu document in @dir: index.djvu and a file per page */
static gchar *
make_indirect_djvu (const gchar *dir)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *djvmcvt = g_find_program_in_path ("djvmcvt");
	g_autofree gchar *bundled = get_data_path ("shapes.djvu");
	const gchar *argv[] = { djvmcvt, "-i", bundled, dir, "index.djvu", NULL };
	gint status;

	g_spawn_sync (NULL, (gchar **) argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL,
		      NULL, NULL, NULL, NULL, &status, &error);
	g_assert_no_error (error);
	g_assert_true (g_spawn_check_wait_status (status, NULL));

	return g_build_filename (dir, "index.djvu", NULL);
}

static void
remove_dir (const gchar *dir)
{
	g_autoptr(GDir) entries = g_dir_open (dir, 0, NULL);
	const gchar *name;

	while ((name = g_dir_read_name (entries)) != NULL) {
		g_autofree gchar *entry = g_build_filename (dir, name, NULL);

		g_unlink (entry);
	}
	g_rmdir (dir);
}

/*
 * The helper can read the directory of a document loaded from a URI or
 * a GFile: the pages of an indirect DjVu document are files next to it
 */
static void
test_document_dir (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autoptr(GFile) file = NULL;
	EvDocument *document;

	dir = g_dir_make_tmp ("ev-sandbox-factory-XXXXXX", &error);
	g_assert_no_error (error);
	path = make_indirect_djvu (dir);
	uri = g_filename_to_uri (path, NULL, NULL);
	file = g_file_new_for_path (path);

	set_sandbox ("none");
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_true (is_sandboxed (document));
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);

	document = ev_document_factory_get_document_for_gfile (file, EV_DOCUMENT_LOAD_FLAG_NONE,
							       NULL, &error);
	g_assert_no_error (error);
	g_assert_true (is_sandboxed (document));
	g_object_unref (document);

	remove_dir (dir);
}

/*
 * Not the viewer's temporary directory: the viewer copies remote
 * documents there, alone, next to other temporary files of its own
 */
static void
test_document_dir_tmp (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *contents = NULL;
	g_autoptr(GFile) copy = NULL;
	gsize length;
	EvDocument *document;

	set_sandbox ("none");

	/* A copy of a document */
	copy = ev_mkstemp_file ("document.XXXXXX-shapes.pdf", &error);
	g_assert_no_error (error);
	path = get_data_path ("shapes.pdf");
	g_file_get_contents (path, &contents, &length, &error);
	g_assert_no_error (error);
	g_file_replace_contents (copy, contents, length, NULL, FALSE,
				 G_FILE_CREATE_NONE, NULL, NULL, &error);
	g_assert_no_error (error);
	document = ev_document_factory_get_document_for_gfile (copy, EV_DOCUMENT_LOAD_FLAG_NONE,
							       NULL, &error);
	g_assert_no_error (error);
	assert_sandboxed_shapes (document);
	g_object_unref (document);
	g_file_delete (copy, NULL, NULL);

	/* The pages are not found */
	dir = ev_mkdtemp ("indirect.XXXXXX", &error);
	g_assert_no_error (error);
	g_free (path);
	path = make_indirect_djvu (dir);
	uri = g_filename_to_uri (path, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_null (document);
	g_assert_nonnull (error);

	remove_dir (dir);
}

/* The policy is read once per process: each case runs in a new one */
static void
run_in_subprocess (gconstpointer data)
{
	GTestFunc func = (GTestFunc) data;

	if (g_test_subprocess ()) {
		if (!ev_init ())
			g_error ("No document backends found");
		func ();
		ev_shutdown ();
		return;
	}

	g_test_trap_subprocess (NULL, 0, G_TEST_SUBPROCESS_INHERIT_STDERR);
	g_test_trap_assert_passed ();
}

static void
skip_no_pdf (void)
{
	g_test_skip ("PDF backend not built");
}

static void
skip_no_djvu (void)
{
	g_test_skip ("No DjVu backend or djvmcvt");
}

int
main (int argc, char *argv[])
{
	static const struct {
		const gchar *path;
		GTestFunc    func;
		gboolean     needs_pdf;
		gboolean     needs_djvu;
	} tests[] = {
		{ "/sandbox/factory/unset-in-process", test_unset_in_process, TRUE },
		{ "/sandbox/factory/off-in-process", test_off_in_process, TRUE },
		{ "/sandbox/factory/uri", test_uri, TRUE },
		{ "/sandbox/factory/gfile", test_gfile, TRUE },
		{ "/sandbox/factory/gfile-non-native", test_gfile_non_native, TRUE },
		{ "/sandbox/factory/fd", test_fd, TRUE },
		{ "/sandbox/factory/fd-mime-type", test_fd_mime_type, TRUE },
		{ "/sandbox/factory/fd-not-regular", test_fd_not_regular, FALSE },
		{ "/sandbox/factory/fd-password", test_fd_password, TRUE },
		{ "/sandbox/factory/stream-refused", test_stream_refused, TRUE },
		{ "/sandbox/factory/password", test_password, TRUE },
		{ "/sandbox/factory/invalid", test_invalid, FALSE },
		{ "/sandbox/factory/no-recursion", test_no_recursion, TRUE },
		{ "/sandbox/factory/document-dir", test_document_dir, FALSE, TRUE },
		{ "/sandbox/factory/document-dir-tmp", test_document_dir_tmp, TRUE, TRUE },
	};
	g_autofree gchar *djvmcvt = g_find_program_in_path ("djvmcvt");
	gboolean have_djvu = EV_TEST_HAVE_DJVU && djvmcvt != NULL;
	guint i;

	g_test_init (&argc, &argv, NULL);
	/* No warnings are expected, also with EV_SANDBOX=none */

	/* Skipped here: a subprocess that skips its test does not pass */
	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		if (tests[i].needs_pdf && !EV_TEST_HAVE_PDF)
			g_test_add_func (tests[i].path, skip_no_pdf);
		else if (tests[i].needs_djvu && !have_djvu)
			g_test_add_func (tests[i].path, skip_no_djvu);
		else
			g_test_add_data_func (tests[i].path, (gconstpointer) tests[i].func,
					      run_in_subprocess);
	}

	return g_test_run ();
}
