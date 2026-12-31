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
 * evince-document-helper: loads one document with the regular backends
 * and serves it over a private D-Bus connection on EV_SANDBOX_SOCKET_FD.
 * It is meant to run inside the sandbox set up by ev-sandbox.c and
 * restricts itself further (seccomp) before reading the document.
 */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gio/gunixfdlist.h>
#include <glib/gstdio.h>

#include <evince-document.h>

#include "ev-backend-info.h"
#include "ev-document-private.h"
#include "ev-sandbox.h"
#include "ev-sandbox-protocol.h"
#include "ev-sandbox-seccomp.h"

EV_SANDBOX_SANITIZER_OPTIONS

typedef struct {
	GMainLoop  *loop;
	EvDocument *document;
	gchar      *uri;
	gchar      *tmp_dir;
	gchar      *link;
	gint        fd;
	/* From Load(): without a MIME type, the backend is chosen by
	 * looking at the file, as for a URI */
	gchar      *mime_type;
	EvDocumentLoadFlags flags;
	gboolean    loaded;
	/* The last page used: backends cache per page (poppler extracts
	 * the text once for the text, its layout and searches) */
	EvPage     *page;
	/* The SyncTeX file from Load(), next to the document's link */
	gchar      *synctex_link;
	gint        synctex_fd;
	/* Links to the files of the document's directory */
	GPtrArray  *directory_links;
	/* The EvLayers sent to the viewer, by handle, and the handles
	 * that each GetLinks(), GetLinksModel() and GetLayers() gave */
	EvSandboxLayerTable layers;
	GHashTable *layer_ranges;
	/* The file of the export in progress */
	gchar      *export_path;
	/* The annotations sent to the viewer or added by it, by handle;
	 * %NULL once removed */
	GPtrArray  *annotations;
	/* The latest form field of each handle, and the handles by page
	 * and id of the field */
	GPtrArray  *form_fields;
	GHashTable *form_field_handles;
} Helper;

/* Keys of Helper.layer_ranges besides the pages of GetLinks() */
#define OUTLINE_LAYERS -1
#define TREE_LAYERS    -2
#define FORM_LAYERS(page) (-3 - (page))

typedef struct {
	guint first;
	guint n;
} LayerRange;

/*
 * The backend makes new layers every time, but they are the same: the
 * viewer may still use the handles that @key gave them the first time
 * (in links of the page cache, the outline or the layers sidebar),
 * and giving new ones would grow the table without end.
 */
static void
begin_layers (Helper *helper,
	      gint    key)
{
	LayerRange *range = g_hash_table_lookup (helper->layer_ranges, GINT_TO_POINTER (key));

	if (range != NULL) {
		helper->layers.reuse_next = range->first;
		helper->layers.reuse_end = range->first + range->n;
	} else {
		/* Nothing to reuse: end_layers() finds where the new ones start */
		helper->layers.reuse_next = helper->layers.reuse_end = helper->layers.layers->len;
	}
}

static void
end_layers (Helper *helper,
	    gint    key)
{
	guint first = helper->layers.reuse_end;
	LayerRange *range;

	if (helper->layers.layers->len > first &&
	    !g_hash_table_contains (helper->layer_ranges, GINT_TO_POINTER (key))) {
		range = g_new (LayerRange, 1);
		range->first = first;
		range->n = helper->layers.layers->len - first;
		g_hash_table_insert (helper->layer_ranges, GINT_TO_POINTER (key), range);
	}
	helper->layers.reuse_next = helper->layers.reuse_end = 0;
}

static EvPage *
get_page (Helper *helper,
	  gint    index)
{
	if (helper->page == NULL || helper->page->index != index) {
		g_clear_object (&helper->page);
		helper->page = ev_document_get_page (helper->document, index);
	}

	return g_object_ref (helper->page);
}

static void
return_error (GDBusMethodInvocation *invocation,
	      GError                *error)
{
	g_dbus_method_invocation_return_gerror (invocation, error);
	g_error_free (error);
}

static gboolean
check_loaded (Helper                *helper,
	      GDBusMethodInvocation *invocation)
{
	if (!helper->loaded) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_INITIALIZED,
							       "No document loaded");
		return FALSE;
	}

	return TRUE;
}

static gboolean
get_page_arg (Helper                *helper,
	      gint                   index,
	      GDBusMethodInvocation *invocation)
{
	if (!check_loaded (helper, invocation))
		return FALSE;

	if (index < 0 || index >= ev_document_get_n_pages (helper->document)) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
						       G_IO_ERROR_INVALID_ARGUMENT,
						       "Invalid page %d", index);
		return FALSE;
	}

	return TRUE;
}

/* For tests: proves that the helper did restrict itself */
static void
add_restrictions (GVariantBuilder *builder,
		  gint             document_fd)
{
	g_autofree gchar *status = NULL;
	g_auto(GStrv) lines = NULL;
	guint i;

	g_variant_builder_add (builder, "{sv}", "landlock",
			       g_variant_new_boolean (_ev_sandbox_has_landlock ()));
	g_variant_builder_add (builder, "{sv}", "document-writable",
			       g_variant_new_boolean ((fcntl (document_fd, F_GETFL) & O_ACCMODE) != O_RDONLY));

	if (!g_file_get_contents ("/proc/self/status", &status, NULL, NULL))
		return;

	lines = g_strsplit (status, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		if (g_str_has_prefix (lines[i], "Seccomp:"))
			g_variant_builder_add (builder, "{sv}", "seccomp-mode",
					       g_variant_new_int32 (atoi (lines[i] + 8)));
		else if (g_str_has_prefix (lines[i], "NoNewPrivs:"))
			g_variant_builder_add (builder, "{sv}", "no-new-privs",
					       g_variant_new_boolean (atoi (lines[i] + 11) == 1));
	}
}

/* What the viewer needs to create a proxy of the right type */
static void
add_backend_description (GVariantBuilder *builder,
			 EvDocument      *document)
{
	GVariantBuilder ifaces;
	EvBackendInfo *backend_info;
	const gchar *module = NULL;
	GType *types;
	guint n_types, i;

	g_variant_builder_init (&ifaces, G_VARIANT_TYPE ("as"));
	types = g_type_interfaces (G_OBJECT_TYPE (document), &n_types);
	for (i = 0; i < n_types; i++)
		g_variant_builder_add (&ifaces, "s", g_type_name (types[i]));
	g_free (types);

	g_variant_builder_add (builder, "{sv}", "interfaces", g_variant_builder_end (&ifaces));
	g_variant_builder_add (builder, "{sv}", "capabilities",
			       _ev_sandbox_caps_to_variant (_ev_sandbox_caps_for_type (G_OBJECT_TYPE (document))));
	g_variant_builder_add (builder, "{sv}", "backend",
			       g_variant_new_string (G_OBJECT_TYPE_NAME (document)));

	if (EV_IS_DOCUMENT_SECURITY (document))
		g_variant_builder_add (builder, "{sv}", "has-security",
				       g_variant_new_boolean (ev_document_security_has_document_security (EV_DOCUMENT_SECURITY (document))));

	/* Set by the factory on the documents it creates */
	backend_info = g_object_get_data (G_OBJECT (document), EV_BACKEND_INFO_DATA_KEY);
	if (backend_info != NULL)
		module = backend_info->module_name;
	if (module != NULL && g_utf8_validate (module, -1, NULL))
		g_variant_builder_add (builder, "{sv}", "module", g_variant_new_string (module));
}

/* The label of the backend, empty if it has none: not the page number
 * that ev_document_get_page_label () gives instead, as the viewer
 * must tell whether the document has labels */
static gchar *
get_valid_page_label (EvDocument *document,
		      gint        index)
{
	EvDocumentClass *klass = EV_DOCUMENT_GET_CLASS (document);
	gchar *label = NULL;

	if (klass->get_page_label != NULL) {
		EvPage *page = ev_document_get_page (document, index);

		label = klass->get_page_label (document, page);
		g_object_unref (page);
	}

	if (label == NULL || !g_utf8_validate (label, -1, NULL)) {
		g_free (label);
		return g_strdup ("");
	}

	return label;
}

/* Every page is walked for its size and label, unless the caller
 * asked for no cache: then the viewer fetches them page by page */
static GVariant *
build_document_info (EvDocument          *document,
		     gint                 document_fd,
		     EvDocumentLoadFlags  flags)
{
	GVariantBuilder builder, sizes, labels;
	EvDocumentBackendInfo backend_info = { NULL, NULL };
	EvDocumentInfo *info;
	guint i;
	gint n_pages;

	n_pages = ev_document_get_n_pages (document);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a{sv}"));
	g_variant_builder_add (&builder, "{sv}", "n-pages", g_variant_new_int32 (n_pages));

	if (!(flags & EV_DOCUMENT_LOAD_FLAG_NO_CACHE)) {
		g_variant_builder_init (&sizes, G_VARIANT_TYPE ("a(dd)"));
		g_variant_builder_init (&labels, G_VARIANT_TYPE ("as"));
		for (i = 0; i < (guint) n_pages; i++) {
			g_autofree gchar *label = get_valid_page_label (document, i);
			gdouble width, height;

			ev_document_get_page_size (document, i, &width, &height);
			g_variant_builder_add (&sizes, "(dd)", width, height);
			g_variant_builder_add (&labels, "s", label);
		}
		g_variant_builder_add (&builder, "{sv}", "page-sizes", g_variant_builder_end (&sizes));
		g_variant_builder_add (&builder, "{sv}", "page-labels", g_variant_builder_end (&labels));
	}

	add_backend_description (&builder, document);

	add_restrictions (&builder, document_fd);

	if (EV_IS_DOCUMENT_FIND (document))
		g_variant_builder_add (&builder, "{sv}", "find-options",
				       g_variant_new_uint32 (ev_document_find_get_supported_options (EV_DOCUMENT_FIND (document))));

	if (EV_IS_FILE_EXPORTER (document))
		g_variant_builder_add (&builder, "{sv}", "export-capabilities",
				       g_variant_new_uint32 (ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (document))));

	if (EV_IS_DOCUMENT_LINKS (document))
		g_variant_builder_add (&builder, "{sv}", "has-links",
				       g_variant_new_boolean (ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document))));

	if (EV_IS_DOCUMENT_ATTACHMENTS (document))
		g_variant_builder_add (&builder, "{sv}", "has-attachments",
				       g_variant_new_boolean (ev_document_attachments_has_attachments (EV_DOCUMENT_ATTACHMENTS (document))));

	if (EV_IS_DOCUMENT_LAYERS (document))
		g_variant_builder_add (&builder, "{sv}", "has-layers",
				       g_variant_new_boolean (ev_document_layers_has_layers (EV_DOCUMENT_LAYERS (document))));

	info = ev_document_get_info (document);
	if (info != NULL)
		g_variant_builder_add (&builder, "{sv}", "info",
				       _ev_sandbox_document_info_serialize (info));

	if (ev_document_get_backend_info (document, &backend_info)) {
		if (backend_info.name != NULL && g_utf8_validate (backend_info.name, -1, NULL))
			g_variant_builder_add (&builder, "{sv}", "backend-name",
					       g_variant_new_string (backend_info.name));
		if (backend_info.version != NULL && g_utf8_validate (backend_info.version, -1, NULL))
			g_variant_builder_add (&builder, "{sv}", "backend-version",
					       g_variant_new_string (backend_info.version));
	}

	g_variant_builder_add (&builder, "{sv}", "missing-fonts",
			       g_variant_new_boolean (g_object_get_data (G_OBJECT (document),
									 EV_DOCUMENT_MISSING_FONTS_KEY) != NULL));
	g_variant_builder_add (&builder, "{sv}", "synctex",
			       g_variant_new_boolean (EV_DOCUMENT_GET_CLASS (document)->support_synctex != NULL &&
						      EV_DOCUMENT_GET_CLASS (document)->support_synctex (document)));
	g_variant_builder_add (&builder, "{sv}", "has-synctex",
			       g_variant_new_boolean (ev_document_has_synctex (document)));

	return g_variant_builder_end (&builder);
}

static gboolean
is_plain_name (const gchar *filename)
{
	return *filename != '\0' && strchr (filename, '/') == NULL &&
		!g_str_equal (filename, ".") && !g_str_equal (filename, "..") &&
		strlen (filename) <= 255;
}

static const gchar *
get_tmp_dir (Helper *helper)
{
	if (helper->tmp_dir == NULL)
		helper->tmp_dir = g_dir_make_tmp ("ev-document-XXXXXX", NULL);

	return helper->tmp_dir;
}

/*
 * The document is opened through /proc/PID/fd, so it is the file that
 * the viewer opened, even if its directory is exposed, and with the
 * same steps as EvJobLoad, including the password retry.  Not through
 * /proc/self: programs that a backend runs (dvipdfm) open it too.  The viewer
 * sends the file name too: type detection looks at the name first
 * (e.g. .cbz is a ZIP file by its contents), so the helper points a
 * symbolic link with that name to the fd.
 */
static gchar *
get_document_uri (Helper      *helper,
		  const gchar *filename,
		  gint         fd)
{
	g_autofree gchar *fd_path = g_strdup_printf ("/proc/%d/fd/%d", (gint) getpid (), fd);

	if (helper->link != NULL) {
		g_unlink (helper->link);
		g_clear_pointer (&helper->link, g_free);
	}

	if (!is_plain_name (filename))
		return g_filename_to_uri (fd_path, NULL, NULL);

	if (get_tmp_dir (helper) != NULL) {
		helper->link = g_build_filename (helper->tmp_dir, filename, NULL);
		if (symlink (fd_path, helper->link) == 0)
			return g_filename_to_uri (helper->link, NULL, NULL);
		g_clear_pointer (&helper->link, g_free);
	}

	return g_filename_to_uri (fd_path, NULL, NULL);
}

static void
clear_synctex_file (Helper *helper)
{
	if (helper->synctex_link != NULL) {
		g_unlink (helper->synctex_link);
		g_clear_pointer (&helper->synctex_link, g_free);
	}
	if (helper->synctex_fd != -1) {
		close (helper->synctex_fd);
		helper->synctex_fd = -1;
	}
}

/*
 * The SyncTeX file, sent by the viewer, is linked next to the
 * document's link, where the SyncTeX parser looks for it when the
 * document is loaded.  Takes ownership of @fd.
 */
static void
link_synctex_file (Helper      *helper,
		   const gchar *name,
		   gint         fd)
{
	g_autofree gchar *fd_path = g_strdup_printf ("/proc/self/fd/%d", fd);
	g_autofree gchar *link = NULL;

	if (helper->link == NULL || !is_plain_name (name)) {
		close (fd);
		return;
	}

	link = g_build_filename (helper->tmp_dir, name, NULL);
	if (symlink (fd_path, link) != 0) {
		close (fd);
		return;
	}

	helper->synctex_link = g_steal_pointer (&link);
	helper->synctex_fd = fd;
}

static void
clear_directory_links (Helper *helper)
{
	guint i;

	if (helper->directory_links == NULL)
		return;

	for (i = 0; i < helper->directory_links->len; i++)
		g_unlink (g_ptr_array_index (helper->directory_links, i));
	g_clear_pointer (&helper->directory_links, g_ptr_array_unref);
}

/*
 * Backends find the files that a document refers to (the pages of an
 * indirect DjVu document, the figures of a DVI file) next to the
 * document, so the files of its directory, which the launcher exposed
 * read-only, are linked next to the document's link.  The document
 * itself still comes from the viewer's fd: its link, and the SyncTeX
 * file's, are made first and keep their names.
 */
static void
link_directory (Helper      *helper,
		const gchar *directory)
{
	g_autoptr(GDir) dir = NULL;
	const gchar *name;

	if (helper->link == NULL || !g_path_is_absolute (directory))
		return;

	dir = g_dir_open (directory, 0, NULL);
	if (dir == NULL)
		return;

	helper->directory_links = g_ptr_array_new_with_free_func (g_free);
	while ((name = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *target = g_build_filename (directory, name, NULL);
		g_autofree gchar *link = g_build_filename (helper->tmp_dir, name, NULL);

		if (symlink (target, link) == 0)
			g_ptr_array_add (helper->directory_links, g_steal_pointer (&link));
	}
}

/* The backends' fd loaders take ownership of the descriptor */
static gint
dup_document_fd (Helper  *helper,
		 GError **error)
{
	gint fd = fcntl (helper->fd, F_DUPFD_CLOEXEC, 3);

	if (fd == -1) {
		int errsv = errno;

		g_set_error_literal (error, G_FILE_ERROR, g_file_error_from_errno (errsv),
				     g_strerror (errsv));
	}

	return fd;
}

static void
discard_export (Helper *helper)
{
	if (helper->export_path == NULL)
		return;

	g_unlink (helper->export_path);
	g_clear_pointer (&helper->export_path, g_free);
}

/* With a MIME type, as ev_document_factory_get_document_for_fd() */
static gboolean
helper_load (Helper       *helper,
	     const gchar  *password,
	     GError      **error)
{
	GError *err = NULL;
	gint fd = -1;

	if (helper->mime_type != NULL && (fd = dup_document_fd (helper, error)) == -1)
		return FALSE;

	if (helper->document != NULL) {
		const gchar *uri_unc;

		if (password != NULL && *password != '\0' && EV_IS_DOCUMENT_SECURITY (helper->document))
			ev_document_security_set_password (EV_DOCUMENT_SECURITY (helper->document),
							   password);

		uri_unc = g_object_get_data (G_OBJECT (helper->document), "uri-uncompressed");
		if (fd != -1)
			ev_document_load_fd (helper->document, fd, helper->flags, NULL, &err);
		else
			ev_document_load_full (helper->document, uri_unc != NULL ? uri_unc : helper->uri,
					       helper->flags, &err);
	} else {
		if (fd != -1)
			helper->document = ev_document_factory_get_document_for_fd (fd, helper->mime_type,
										    helper->flags,
										    NULL, &err);
		else
			helper->document = ev_document_factory_get_document_full (helper->uri,
										  helper->flags,
										  &err);

		if (helper->document != NULL && password != NULL && *password != '\0' &&
		    g_error_matches (err, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED)) {
			g_clear_error (&err);
			return helper_load (helper, password, error);
		}
	}

	if (err != NULL) {
		g_propagate_error (error, err);
		return FALSE;
	}

	helper->loaded = TRUE;

	return TRUE;
}

/* _ev_sandbox_check(): the descriptor of the viewer is read, and the
 * copy goes back in one of the helper's own */
static void
handle_check (GVariant              *parameters,
	      GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) reply_fds = NULL;
	g_autoptr(GBytes) data = NULL;
	GUnixFDList *fd_list;
	GError *error = NULL;
	gint32 handle;
	guint64 size;
	gint fd;

	g_variant_get (parameters, "(ht)", &handle, &size);
	fd_list = g_dbus_message_get_unix_fd_list (g_dbus_method_invocation_get_message (invocation));
	if (fd_list == NULL || handle < 0 || handle >= g_unix_fd_list_get_length (fd_list) ||
	    size > EV_SANDBOX_MAX_CHECK_SIZE) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Invalid check");
		return;
	}

	fd = g_unix_fd_list_get (fd_list, handle, &error);
	if (fd != -1) {
		data = _ev_sandbox_memfd_map (fd, size, &error);
		close (fd);
	}
	if (data == NULL) {
		return_error (invocation, error);
		return;
	}

	fd = _ev_sandbox_memfd_new ("ev-sandbox-check", &error);
	if (fd == -1 ||
	    !_ev_sandbox_memfd_write (fd, g_bytes_get_data (data, NULL), size, &error) ||
	    !_ev_sandbox_memfd_seal (fd, &error)) {
		if (fd != -1)
			close (fd);
		return_error (invocation, error);
		return;
	}

	reply_fds = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(h)", 0),
								 reply_fds);
}

static void
handle_load (Helper                *helper,
	     GVariant              *parameters,
	     GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariant) options = NULL;
	GUnixFDList *fd_list;
	GError *error = NULL;
	const gchar *filename, *password, *mime_type = NULL, *synctex_name = NULL;
	const gchar *directory = NULL;
	gint32 handle, synctex_handle = -1;
	guint32 flags = EV_DOCUMENT_LOAD_FLAG_NONE;
	gint fd;

	g_variant_get (parameters, "(h^&ay&s@a{sv})", &handle, &filename, &password, &options);
	g_variant_lookup (options, "mime-type", "&s", &mime_type);
	g_variant_lookup (options, "flags", "u", &flags);
	g_variant_lookup (options, "synctex-fd", "h", &synctex_handle);
	g_variant_lookup (options, "synctex-name", "^&ay", &synctex_name);
	g_variant_lookup (options, "directory", "^&ay", &directory);

	fd_list = g_dbus_message_get_unix_fd_list (g_dbus_method_invocation_get_message (invocation));
	if (fd_list == NULL || handle < 0 || handle >= g_unix_fd_list_get_length (fd_list)) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Missing file descriptor");
		return;
	}

	fd = g_unix_fd_list_get (fd_list, handle, &error);
	if (fd == -1) {
		return_error (invocation, error);
		return;
	}

	/* Every Load() starts from scratch, also when retrying with a password */
	if (helper->fd != -1)
		close (helper->fd);
	helper->fd = fd;
	helper->loaded = FALSE;
	discard_export (helper);
	g_ptr_array_set_size (helper->annotations, 0);
	g_ptr_array_set_size (helper->form_fields, 0);
	g_hash_table_remove_all (helper->form_field_handles);
	g_clear_object (&helper->page);
	g_ptr_array_set_size (helper->layers.layers, 0);
	g_hash_table_remove_all (helper->layer_ranges);
	g_clear_object (&helper->document);
	g_free (helper->uri);
	clear_directory_links (helper);
	helper->uri = get_document_uri (helper, filename, fd);
	clear_synctex_file (helper);
	if (synctex_name != NULL && synctex_handle >= 0 &&
	    synctex_handle < g_unix_fd_list_get_length (fd_list)) {
		gint synctex_fd = g_unix_fd_list_get (fd_list, synctex_handle, NULL);

		if (synctex_fd != -1)
			link_synctex_file (helper, synctex_name, synctex_fd);
	}
	if (directory != NULL)
		link_directory (helper, directory);
	g_free (helper->mime_type);
	helper->mime_type = mime_type != NULL && *mime_type != '\0' ? g_strdup (mime_type) : NULL;
	helper->flags = flags & EV_DOCUMENT_LOAD_FLAG_NO_CACHE;

	if (!helper_load (helper, password, &error)) {
		return_error (invocation, error);
		return;
	}

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(@a{sv})",
							      build_document_info (helper->document,
										   helper->fd,
										   helper->flags)));
}

/* After a load with EV_DOCUMENT_LOAD_FLAG_NO_CACHE */
static void
handle_get_page_info (Helper                *helper,
		      GVariant              *parameters,
		      GDBusMethodInvocation *invocation)
{
	g_autofree gchar *label = NULL;
	gdouble width, height;
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!get_page_arg (helper, index, invocation))
		return;

	ev_document_get_page_size (helper->document, index, &width, &height);
	label = get_valid_page_label (helper->document, index);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(dds)", width, height, label));
}

static void
handle_get_backend (Helper                *helper,
		    GVariant              *parameters,
		    GDBusMethodInvocation *invocation)
{
	GVariantBuilder builder;

	/* Also after a load that needs a password */
	if (helper->document == NULL) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_INITIALIZED,
							       "No document loaded");
		return;
	}

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a{sv}"));
	add_backend_description (&builder, helper->document);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(a{sv})", &builder));
}

/* Arguments "(iidii)": page, rotation, scale, target width and height */
static EvRenderContext *
get_render_context_arg (Helper                *helper,
			GVariant              *args,
			GDBusMethodInvocation *invocation)
{
	EvRenderContext *rc;
	EvPage *page;
	gint32 index, rotation, target_width, target_height;
	gdouble scale;

	g_variant_get (args, "(iidii)", &index, &rotation, &scale,
		       &target_width, &target_height);

	if (!get_page_arg (helper, index, invocation))
		return NULL;

	/* Scale 0 is valid with a target size, which then gives the scale */
	if (!isfinite (scale) || scale < 0 || scale > 100 ||
	    (scale == 0 && (target_width <= 0 || target_height <= 0)) ||
	    (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270)) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Invalid render parameters");
		return NULL;
	}

	page = get_page (helper, index);
	rc = ev_render_context_new (page, rotation, scale);
	if (target_width > 0 && target_height > 0)
		ev_render_context_set_target_size (rc, target_width, target_height);
	g_object_unref (page);

	return rc;
}

/* Replies "(hiii)": a sealed memfd with the image, width, height, stride */
static void
return_surface (GDBusMethodInvocation *invocation,
		cairo_surface_t       *surface,
		gint                   index)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	GError *error = NULL;
	gint width, height, stride;
	gint fd;

	if (surface == NULL) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR, G_IO_ERROR_FAILED,
						       "Cannot render page %d", index);
		return;
	}

	fd = _ev_sandbox_memfd_from_surface (surface, &width, &height, &stride, &error);
	cairo_surface_destroy (surface);
	if (fd == -1) {
		return_error (invocation, error);
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(hiii)", 0,
										width, height,
										stride),
								 fd_list);
}

static void
handle_render_page (Helper                *helper,
		    GVariant              *parameters,
		    GDBusMethodInvocation *invocation)
{
	EvRenderContext *rc;
	cairo_surface_t *surface;

	rc = get_render_context_arg (helper, parameters, invocation);
	if (rc == NULL)
		return;

	surface = ev_document_render (helper->document, rc);
	return_surface (invocation, surface, rc->page->index);
	g_object_unref (rc);
}

/* Arguments "((iidii)b)": the render context and whether as a GdkPixbuf */
static void
handle_render_thumbnail (Helper                *helper,
			 GVariant              *parameters,
			 GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariant) rc_args = NULL;
	EvRenderContext *rc;
	cairo_surface_t *surface = NULL;
	gboolean pixbuf;

	g_variant_get (parameters, "(@(iidii)b)", &rc_args, &pixbuf);

	rc = get_render_context_arg (helper, rc_args, invocation);
	if (rc == NULL)
		return;

	if (pixbuf) {
		GdkPixbuf *thumbnail = ev_document_get_thumbnail (helper->document, rc);

		if (thumbnail != NULL) {
			surface = ev_document_misc_surface_from_pixbuf (thumbnail);
			g_object_unref (thumbnail);
		}
	} else {
		surface = ev_document_get_thumbnail_surface (helper->document, rc);
	}

	return_surface (invocation, surface, rc->page->index);
	g_object_unref (rc);
}

static void
handle_get_page_text (Helper                *helper,
		      GVariant              *parameters,
		      GDBusMethodInvocation *invocation)
{
	g_autofree gchar *text = NULL;
	EvPage *page;
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!get_page_arg (helper, index, invocation))
		return;

	if (!EV_IS_DOCUMENT_TEXT (helper->document)) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_SUPPORTED,
							       "Document has no text");
		return;
	}

	page = get_page (helper, index);
	text = ev_document_text_get_text (EV_DOCUMENT_TEXT (helper->document), page);
	g_object_unref (page);

	if (text != NULL && !g_utf8_validate (text, -1, NULL)) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_DATA,
							       "Page text is not valid UTF-8");
		return;
	}

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(s)", text != NULL ? text : ""));
}

static gboolean require_interface (Helper                *helper,
				   GType                  type,
				   GDBusMethodInvocation *invocation);

static EvPage *
get_text_page_arg (Helper                *helper,
		   GVariant              *parameters,
		   GDBusMethodInvocation *invocation)
{
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_TEXT, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return NULL;

	return get_page (helper, index);
}

static void
handle_get_text_mapping (Helper                *helper,
			 GVariant              *parameters,
			 GDBusMethodInvocation *invocation)
{
	cairo_region_t *region;
	EvPage *page;
	GVariant *value;

	page = get_text_page_arg (helper, parameters, invocation);
	if (page == NULL)
		return;

	region = ev_document_text_get_text_mapping (EV_DOCUMENT_TEXT (helper->document), page);
	g_object_unref (page);

	value = _ev_sandbox_optional_new (EV_SANDBOX_REGION_TYPE,
					  region != NULL ? _ev_sandbox_region_serialize (region) : NULL);
	g_clear_pointer (&region, cairo_region_destroy);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&value, 1));
}

static void
handle_get_text_layout (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	g_autofree EvRectangle *areas = NULL;
	EvPage *page;
	guint n_areas = 0;
	gboolean result;

	page = get_text_page_arg (helper, parameters, invocation);
	if (page == NULL)
		return;

	result = ev_document_text_get_text_layout (EV_DOCUMENT_TEXT (helper->document), page,
						   &areas, &n_areas);
	g_object_unref (page);

	if (!result || areas == NULL)
		n_areas = 0;

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(b@" EV_SANDBOX_RECTANGLES_TYPE ")", result,
							      g_variant_new_fixed_array (G_VARIANT_TYPE_DOUBLE,
											 areas,
											 4 * MIN (n_areas, EV_SANDBOX_MAX_RECTANGLES),
											 sizeof (gdouble))));
}

static void
handle_get_text_attrs (Helper                *helper,
		       GVariant              *parameters,
		       GDBusMethodInvocation *invocation)
{
	PangoAttrList *attrs;
	EvPage *page;
	GVariant *value;

	page = get_text_page_arg (helper, parameters, invocation);
	if (page == NULL)
		return;

	attrs = ev_document_text_get_text_attrs (EV_DOCUMENT_TEXT (helper->document), page);
	g_object_unref (page);

	value = _ev_sandbox_optional_new ("a" EV_SANDBOX_TEXT_ATTR_TYPE,
					  attrs != NULL ? _ev_sandbox_text_attrs_serialize (attrs) : NULL);
	g_clear_pointer (&attrs, pango_attr_list_unref);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&value, 1));
}

static gboolean
get_selection_style_arg (guint32                style,
			 GDBusMethodInvocation *invocation)
{
	if (style > EV_SELECTION_STYLE_LINE) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Invalid selection style");
		return FALSE;
	}

	return TRUE;
}

static void
handle_get_selected_text (Helper                *helper,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	g_autofree gchar *text = NULL;
	EvRectangle points;
	EvPage *page;
	gint32 index;
	guint32 style;

	g_variant_get (parameters, "(iu(dddd))", &index, &style,
		       &points.x1, &points.y1, &points.x2, &points.y2);

	if (!require_interface (helper, EV_TYPE_SELECTION, invocation) ||
	    !get_page_arg (helper, index, invocation) ||
	    !get_selection_style_arg (style, invocation))
		return;

	page = get_page (helper, index);
	text = ev_selection_get_selected_text (EV_SELECTION (helper->document), page, style, &points);
	g_object_unref (page);

	if (text != NULL && !g_utf8_validate (text, -1, NULL)) {
		gchar *valid = g_utf8_make_valid (text, -1);

		g_free (text);
		text = valid;
	}

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(s)", text != NULL ? text : ""));
}

static void
handle_get_selection_region (Helper                *helper,
			     GVariant              *parameters,
			     GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariant) rc_args = NULL;
	EvRenderContext *rc;
	cairo_region_t *region;
	EvRectangle points;
	GVariant *value;
	guint32 style;

	g_variant_get (parameters, "(@(iidii)u(dddd))", &rc_args, &style,
		       &points.x1, &points.y1, &points.x2, &points.y2);

	if (!require_interface (helper, EV_TYPE_SELECTION, invocation) ||
	    !get_selection_style_arg (style, invocation))
		return;

	rc = get_render_context_arg (helper, rc_args, invocation);
	if (rc == NULL)
		return;

	region = ev_selection_get_selection_region (EV_SELECTION (helper->document), rc,
						    style, &points);
	g_object_unref (rc);

	value = _ev_sandbox_optional_new (EV_SANDBOX_REGION_TYPE,
					  region != NULL ? _ev_sandbox_region_serialize (region) : NULL);
	g_clear_pointer (&region, cairo_region_destroy);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&value, 1));
}

/*
 * From the 16-bit channels of the protocol.  Half a step up, so that the
 * backends' conversion back to 16 bits gives the same channel the viewer
 * had (see color_channel() in ev-sandbox-document.c).
 */
static void
set_color (GdkRGBA *color,
	   guint16  red,
	   guint16  green,
	   guint16  blue)
{
	color->red = (red + 0.5) / 65535.;
	color->green = (green + 0.5) / 65535.;
	color->blue = (blue + 0.5) / 65535.;
	color->alpha = 1.;
}

static void
handle_render_selection (Helper                *helper,
			 GVariant              *parameters,
			 GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariant) rc_args = NULL;
	g_autoptr(GVariant) old_value = NULL;
	EvRenderContext *rc;
	cairo_surface_t *surface = NULL;
	EvRectangle points, old_points;
	GdkRGBA text, base;
	guint16 text_red, text_green, text_blue;
	guint16 base_red, base_green, base_blue;
	guint32 style;

	g_variant_get (parameters, "(@(iidii)(dddd)@a(dddd)u(qqq)(qqq))", &rc_args,
		       &points.x1, &points.y1, &points.x2, &points.y2,
		       &old_value, &style,
		       &text_red, &text_green, &text_blue,
		       &base_red, &base_green, &base_blue);
	set_color (&text, text_red, text_green, text_blue);
	set_color (&base, base_red, base_green, base_blue);

	if (!require_interface (helper, EV_TYPE_SELECTION, invocation) ||
	    !get_selection_style_arg (style, invocation))
		return;

	if (g_variant_n_children (old_value) > 0)
		g_variant_get_child (old_value, 0, "(dddd)", &old_points.x1, &old_points.y1,
				     &old_points.x2, &old_points.y2);

	rc = get_render_context_arg (helper, rc_args, invocation);
	if (rc == NULL)
		return;

	ev_selection_render_selection (EV_SELECTION (helper->document), rc, &surface,
				       &points,
				       g_variant_n_children (old_value) > 0 ? &old_points : NULL,
				       style, &text, &base);
	return_surface (invocation, surface, rc->page->index);
	g_object_unref (rc);
}

static gboolean
require_interface (Helper                *helper,
		   GType                  type,
		   GDBusMethodInvocation *invocation)
{
	if (!helper->loaded) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_INITIALIZED,
							       "No document loaded");
		return FALSE;
	}

	if (!g_type_is_a (G_OBJECT_TYPE (helper->document), type)) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
						       G_IO_ERROR_NOT_SUPPORTED,
						       "The document does not implement %s",
						       g_type_name (type));
		return FALSE;
	}

	return TRUE;
}

static void
handle_find_text (Helper                *helper,
		  GVariant              *parameters,
		  GDBusMethodInvocation *invocation)
{
	GVariantBuilder builder;
	EvPage *page;
	GList *results, *l;
	const gchar *text;
	guint32 options, method;
	gint32 index;
	guint n = 0;

	g_variant_get (parameters, "(i&suu)", &index, &text, &options, &method);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_FIND, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	if (method != EV_SANDBOX_FIND_TEXT_EXTENDED || *text == '\0') {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Invalid search");
		return;
	}

	page = get_page (helper, index);
	results = ev_document_find_find_text (EV_DOCUMENT_FIND (helper->document), page, text, options);
	g_object_unref (page);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FIND_RESULT_TYPE));
	for (l = results; l != NULL && n < EV_SANDBOX_MAX_LIST_LENGTH; l = l->next, n++) {
		EvFindRectangle *r = l->data;

		/* Never the first part of a match without the second */
		if (r->next_line && n + 1 == EV_SANDBOX_MAX_LIST_LENGTH)
			break;

		g_variant_builder_add (&builder, EV_SANDBOX_FIND_RESULT_TYPE,
				       r->x1, r->y1, r->x2, r->y2,
				       r->next_line != FALSE, r->after_hyphen != FALSE);
	}
	g_list_free_full (results, (GDestroyNotify) ev_find_rectangle_free);

	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a" EV_SANDBOX_FIND_RESULT_TYPE ")",
									  &builder));
}

static gint
find_link_page (const gchar *name,
		gpointer     user_data)
{
	return ev_document_links_find_link_page (EV_DOCUMENT_LINKS (user_data), name);
}

static void
handle_get_links_model (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	g_autoptr(GListModel) model = NULL;
	GVariant *outline;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_LINKS, invocation))
		return;

	model = ev_document_links_get_links_model (EV_DOCUMENT_LINKS (helper->document));
	begin_layers (helper, OUTLINE_LAYERS);
	outline = _ev_sandbox_links_model_serialize (model, &helper->layers, find_link_page, helper->document);
	end_layers (helper, OUTLINE_LAYERS);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&outline, 1));
}

static void
handle_get_links (Helper                *helper,
		  GVariant              *parameters,
		  GDBusMethodInvocation *invocation)
{
	EvMappingList *mapping_list;
	EvPage *page;
	GVariant *links;
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_LINKS, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	page = get_page (helper, index);
	mapping_list = ev_document_links_get_links (EV_DOCUMENT_LINKS (helper->document), page);
	g_object_unref (page);

	begin_layers (helper, index);
	links = _ev_sandbox_link_mapping_serialize (mapping_list, &helper->layers);
	end_layers (helper, index);
	if (mapping_list != NULL)
		ev_mapping_list_unref (mapping_list);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&links, 1));
}

static void
handle_find_link_dest (Helper                *helper,
		       GVariant              *parameters,
		       GDBusMethodInvocation *invocation)
{
	g_autoptr(EvLinkDest) dest = NULL;
	const gchar *name;
	GVariant *value;

	g_variant_get (parameters, "(^&ay)", &name);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_LINKS, invocation))
		return;

	dest = ev_document_links_find_link_dest (EV_DOCUMENT_LINKS (helper->document), name);
	value = _ev_sandbox_optional_new (EV_SANDBOX_LINK_DEST_TYPE,
					  dest != NULL ? _ev_sandbox_link_dest_serialize (dest) : NULL);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&value, 1));
}

static void
handle_find_link_page (Helper                *helper,
		       GVariant              *parameters,
		       GDBusMethodInvocation *invocation)
{
	const gchar *name;

	g_variant_get (parameters, "(^&ay)", &name);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_LINKS, invocation))
		return;

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(i)", find_link_page (name, helper->document)));
}

static void
handle_synctex_backward_search (Helper                *helper,
				GVariant              *parameters,
				GDBusMethodInvocation *invocation)
{
	EvSourceLink *link;
	gint32 page;
	gdouble x, y;

	g_variant_get (parameters, "(idd)", &page, &x, &y);

	if (!get_page_arg (helper, page, invocation))
		return;

	link = ev_document_synctex_backward_search (helper->document, page, x, y);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(@a" EV_SANDBOX_SOURCE_LINK_TYPE ")",
							      _ev_sandbox_source_link_serialize (link)));
	if (link != NULL)
		ev_source_link_free (link);
}

static void
handle_synctex_forward_search (Helper                *helper,
			       GVariant              *parameters,
			       GDBusMethodInvocation *invocation)
{
	g_autofree EvMapping *mapping = NULL;
	EvSourceLink link;
	const gchar *filename;

	g_variant_get (parameters, "(^&ayii)", &filename, &link.line, &link.col);

	if (!check_loaded (helper, invocation))
		return;

	link.filename = (gchar *) filename;
	mapping = ev_document_synctex_forward_search (helper->document, &link);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(@a" EV_SANDBOX_SYNCTEX_MAPPING_TYPE ")",
							      _ev_sandbox_synctex_mapping_serialize (mapping)));
}

/*
 * EvAttachment gives its data only to ev_attachment_save(): it is saved
 * in a directory of its own in the temporary directory (where the
 * document's link and those of its directory could have any name),
 * and mapped, not read: the temporary directory is in memory too.
 * Returns the data, or %NULL if it cannot be saved or is larger than
 * @max_size.
 */
static GMappedFile *
get_attachment_data (Helper       *helper,
		     EvAttachment *attachment,
		     guint64       max_size)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GFile) file = NULL;
	GMappedFile *data = NULL;
	GStatBuf statbuf;

	if (get_tmp_dir (helper) == NULL)
		return NULL;

	dir = g_build_filename (helper->tmp_dir, "attachment-XXXXXX", NULL);
	if (g_mkdtemp (dir) == NULL)
		return NULL;

	path = g_build_filename (dir, "data", NULL);
	file = g_file_new_for_path (path);
	if (ev_attachment_save (attachment, file, NULL) &&
	    g_stat (path, &statbuf) == 0 && (guint64) statbuf.st_size <= max_size)
		data = g_mapped_file_new (path, FALSE, NULL);

	g_unlink (path);
	g_rmdir (dir);

	return data;
}

/* Replies "(a(sasasast)h)": the attachments, and their data in a sealed memfd */
static void
handle_get_attachments (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	GVariantBuilder builder;
	GError *error = NULL;
	GList *attachments;
	guint64 total = 0;
	guint n = 0;
	gint fd;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_ATTACHMENTS, invocation))
		return;

	fd = _ev_sandbox_memfd_new ("evince-attachments", &error);
	if (fd == -1) {
		return_error (invocation, error);
		return;
	}

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_ATTACHMENT_TYPE));
	attachments = ev_document_attachments_get_attachments (EV_DOCUMENT_ATTACHMENTS (helper->document));
	while (attachments != NULL && n < EV_SANDBOX_MAX_ATTACHMENTS && error == NULL) {
		g_autoptr(EvAttachment) attachment = attachments->data;
		g_autoptr(GMappedFile) data = NULL;
		g_autoptr(GVariant) value = NULL;
		gsize size;

		attachments = g_list_delete_link (attachments, attachments);
		data = get_attachment_data (helper, attachment, EV_SANDBOX_MAX_ATTACHMENTS_SIZE - total);
		if (data == NULL)
			continue;

		/* Released before the copy to the memfd: with its data, it
		 * would be the third copy in memory */
		size = g_mapped_file_get_length (data);
		value = g_variant_ref_sink (_ev_sandbox_attachment_serialize (attachment, size));
		g_clear_object (&attachment);
		if (!_ev_sandbox_memfd_write (fd, g_mapped_file_get_contents (data), size, &error))
			continue;

		g_variant_builder_add_value (&builder, value);
		total += size;
		n++;
	}
	g_list_free_full (attachments, g_object_unref);

	if (error != NULL || !_ev_sandbox_memfd_seal (fd, &error)) {
		g_variant_builder_clear (&builder);
		close (fd);
		return_error (invocation, error);
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
										&builder, 0),
								 fd_list);
}

static void
handle_get_image_mapping (Helper                *helper,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	EvMappingList *mapping_list;
	EvPage *page;
	GVariant *images;
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_IMAGES, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	page = get_page (helper, index);
	mapping_list = ev_document_images_get_image_mapping (EV_DOCUMENT_IMAGES (helper->document), page);
	g_object_unref (page);

	images = _ev_sandbox_image_mapping_serialize (mapping_list);
	if (mapping_list != NULL)
		ev_mapping_list_unref (mapping_list);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&images, 1));
}

/* Arguments "(ii)": page and id of the image.  The backend finds the
 * image by id in the page, and returns NULL for an id it does not know. */
static void
handle_get_image (Helper                *helper,
		  GVariant              *parameters,
		  GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GdkPixbuf) pixbuf = NULL;
	g_autoptr(EvImage) image = NULL;
	GError *error = NULL;
	gint32 index, id;
	gint rowstride;
	gint fd;

	g_variant_get (parameters, "(ii)", &index, &id);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_IMAGES, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	image = ev_image_new (index, id);
	pixbuf = ev_document_images_get_image (EV_DOCUMENT_IMAGES (helper->document), image);
	if (pixbuf == NULL) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
						       "No image %d in page %d", id, index);
		return;
	}

	fd = _ev_sandbox_memfd_from_pixbuf (pixbuf, &rowstride, &error);
	if (fd == -1) {
		return_error (invocation, error);
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(hbiii)", 0,
										gdk_pixbuf_get_has_alpha (pixbuf),
										gdk_pixbuf_get_width (pixbuf),
										gdk_pixbuf_get_height (pixbuf),
										rowstride),
								 fd_list);
}

static void
handle_get_layers (Helper                *helper,
		   GVariant              *parameters,
		   GDBusMethodInvocation *invocation)
{
	g_autoptr(GListModel) model = NULL;
	GVariant *layers;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_LAYERS, invocation))
		return;

	model = ev_document_layers_get_layers (EV_DOCUMENT_LAYERS (helper->document));
	begin_layers (helper, TREE_LAYERS);
	layers = _ev_sandbox_layers_model_serialize (model, &helper->layers);
	end_layers (helper, TREE_LAYERS);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&layers, 1));
}

/* Arguments "(i)": the handle of a layer sent by GetLayers() or in a link */
static EvLayer *
get_layer_arg (Helper                *helper,
	       GVariant              *parameters,
	       GDBusMethodInvocation *invocation)
{
	gint32 handle;

	g_variant_get (parameters, "(i)", &handle);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_LAYERS, invocation))
		return NULL;

	if (handle < 0 || (guint) handle >= helper->layers.layers->len) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
						       G_IO_ERROR_INVALID_ARGUMENT,
						       "Invalid layer %d", handle);
		return NULL;
	}

	return g_ptr_array_index (helper->layers.layers, handle);
}

static void
handle_show_layer (Helper                *helper,
		   GVariant              *parameters,
		   GDBusMethodInvocation *invocation,
		   gboolean               show)
{
	EvLayer *layer = get_layer_arg (helper, parameters, invocation);

	if (layer == NULL)
		return;

	if (show)
		ev_document_layers_show_layer (EV_DOCUMENT_LAYERS (helper->document), layer);
	else
		ev_document_layers_hide_layer (EV_DOCUMENT_LAYERS (helper->document), layer);
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static void
handle_is_layer_visible (Helper                *helper,
			 GVariant              *parameters,
			 GDBusMethodInvocation *invocation)
{
	EvLayer *layer = get_layer_arg (helper, parameters, invocation);

	if (layer == NULL)
		return;

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(b)",
							      ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (helper->document),
												   layer)));
}

static void
handle_scan_fonts (Helper                *helper,
		   GVariant              *parameters,
		   GDBusMethodInvocation *invocation)
{
	if (!require_interface (helper, EV_TYPE_DOCUMENT_FONTS, invocation))
		return;

	ev_document_fonts_scan (EV_DOCUMENT_FONTS (helper->document));
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static void
handle_get_fonts (Helper                *helper,
		  GVariant              *parameters,
		  GDBusMethodInvocation *invocation)
{
	g_autoptr(GListModel) fonts = NULL;
	GVariant *maybe;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_FONTS, invocation))
		return;

	fonts = ev_document_fonts_get_fonts (EV_DOCUMENT_FONTS (helper->document));
	maybe = _ev_sandbox_optional_new ("a" EV_SANDBOX_FONT_TYPE,
					  fonts != NULL ? _ev_sandbox_fonts_serialize (fonts) : NULL);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&maybe, 1));
}

static void
handle_get_fonts_summary (Helper                *helper,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	g_autofree gchar *summary = NULL;
	const gchar *value;
	GVariant *maybe;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_FONTS, invocation))
		return;

	value = ev_document_fonts_get_fonts_summary (EV_DOCUMENT_FONTS (helper->document));
	if (value != NULL)
		summary = g_utf8_make_valid (value, -1);
	maybe = _ev_sandbox_optional_new ("s", summary != NULL ? g_variant_new_string (summary) : NULL);
	g_dbus_method_invocation_return_value (invocation, g_variant_new_tuple (&maybe, 1));
}

/* Arguments "(i)": the page */
static void
handle_get_page_transition (Helper                *helper,
			    GVariant              *parameters,
			    GDBusMethodInvocation *invocation)
{
	EvDocumentTransition *document_transition;
	g_autoptr(EvTransitionEffect) effect = NULL;
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_TRANSITION, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	document_transition = EV_DOCUMENT_TRANSITION (helper->document);
	effect = ev_document_transition_get_effect (document_transition, index);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(d@a{sv})",
							      ev_document_transition_get_page_duration (document_transition,
													index),
							      _ev_sandbox_transition_effect_serialize (effect)));
}

static void
handle_export_begin (Helper                *helper,
		     GVariant              *parameters,
		     GDBusMethodInvocation *invocation)
{
	EvFileExporterContext fc = { 0, };
	GError *error = NULL;
	guint32 format;
	gint fd;

	g_variant_get (parameters, "(uiiddbi)", &format, &fc.first_page, &fc.last_page,
		       &fc.paper_width, &fc.paper_height, &fc.duplex, &fc.pages_per_sheet);

	if (!require_interface (helper, EV_TYPE_FILE_EXPORTER, invocation) ||
	    !get_page_arg (helper, fc.first_page, invocation) ||
	    !get_page_arg (helper, fc.last_page, invocation))
		return;

	if ((format != EV_FILE_FORMAT_PS && format != EV_FILE_FORMAT_PDF) ||
	    !isfinite (fc.paper_width) || fc.paper_width <= 0 ||
	    !isfinite (fc.paper_height) || fc.paper_height <= 0 ||
	    fc.pages_per_sheet < 1) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Invalid export parameters");
		return;
	}

	/* One that was cancelled has no end */
	discard_export (helper);
	fd = g_file_open_tmp ("ev-export-XXXXXX", &helper->export_path, &error);
	if (fd == -1) {
		return_error (invocation, error);
		return;
	}
	close (fd);

	fc.format = format;
	fc.filename = helper->export_path;
	ev_file_exporter_begin (EV_FILE_EXPORTER (helper->document), &fc);
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static gboolean
require_export (Helper                *helper,
		GDBusMethodInvocation *invocation)
{
	if (helper->export_path == NULL) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_INITIALIZED,
							       "No export in progress");
		return FALSE;
	}

	return TRUE;
}

static void
handle_export_begin_page (Helper                *helper,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	if (!require_export (helper, invocation))
		return;

	ev_file_exporter_begin_page (EV_FILE_EXPORTER (helper->document));
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static void
handle_export_page (Helper                *helper,
		    GVariant              *parameters,
		    GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariant) rc_args = g_variant_get_child_value (parameters, 0);
	EvRenderContext *rc;

	if (!require_export (helper, invocation))
		return;

	rc = get_render_context_arg (helper, rc_args, invocation);
	if (rc == NULL)
		return;

	ev_file_exporter_do_page (EV_FILE_EXPORTER (helper->document), rc);
	g_object_unref (rc);
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static void
handle_export_end_page (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	if (!require_export (helper, invocation))
		return;

	ev_file_exporter_end_page (EV_FILE_EXPORTER (helper->document));
	g_dbus_method_invocation_return_value (invocation, NULL);
}

static void
handle_export_end (Helper                *helper,
		   GVariant              *parameters,
		   GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	gint fd, errsv;

	if (!require_export (helper, invocation))
		return;

	ev_file_exporter_end (EV_FILE_EXPORTER (helper->document));

	fd = open (helper->export_path, O_RDONLY | O_CLOEXEC);
	errsv = errno;
	discard_export (helper);
	if (fd == -1) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR, G_IO_ERROR_FAILED,
						       "Cannot open the exported file: %s",
						       g_strerror (errsv));
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(h)", 0),
								 fd_list);
}

/* Annotations */

static void
clear_object (gpointer object)
{
	if (object != NULL)
		g_object_unref (object);
}

/* The handle that @annot has, or a new one; -1 if there are too many */
static gint32
add_annotation_handle (Helper       *helper,
		       EvAnnotation *annot)
{
	gint32 handle = _ev_sandbox_annotation_get_handle (annot);

	if (handle != -1)
		return handle;

	if (helper->annotations->len >= EV_SANDBOX_MAX_ANNOTATIONS)
		return -1;

	handle = helper->annotations->len;
	g_ptr_array_add (helper->annotations, g_object_ref (annot));
	_ev_sandbox_annotation_set_handle (annot, handle);

	return handle;
}

static EvAnnotation *
get_annotation_arg (Helper                *helper,
		    gint32                 handle,
		    GDBusMethodInvocation *invocation)
{
	if (!require_interface (helper, EV_TYPE_DOCUMENT_ANNOTATIONS, invocation))
		return NULL;

	if (handle < 0 || (guint) handle >= helper->annotations->len ||
	    g_ptr_array_index (helper->annotations, handle) == NULL) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
						       G_IO_ERROR_INVALID_ARGUMENT,
						       "Invalid annotation %d", handle);
		return NULL;
	}

	return g_ptr_array_index (helper->annotations, handle);
}

static gboolean
is_modified (Helper *helper)
{
	return ev_document_get_modified (helper->document);
}

/* Replies "(a(iu(dddd)asasas(dddd)asdbb(dddd)bubui)a(sasasast)h)": the
 * annotations of a page, and the attachments of attachment annotations
 * with their data in a sealed memfd, as GetAttachments() */
static void
handle_get_annotations (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	EvMappingList *mapping_list;
	GVariantBuilder annots, attachments;
	GError *error = NULL;
	guint64 total = 0;
	guint n = 0, n_attachments = 0;
	gint32 index;
	EvPage *page;
	GList *l;
	gint fd;

	g_variant_get (parameters, "(i)", &index);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_ANNOTATIONS, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	fd = _ev_sandbox_memfd_new ("evince-annotations", &error);
	if (fd == -1) {
		return_error (invocation, error);
		return;
	}

	page = get_page (helper, index);
	mapping_list = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (helper->document),
								page);
	g_object_unref (page);

	g_variant_builder_init (&annots, G_VARIANT_TYPE ("a" EV_SANDBOX_ANNOTATION_TYPE));
	g_variant_builder_init (&attachments, G_VARIANT_TYPE ("a" EV_SANDBOX_ATTACHMENT_TYPE));
	for (l = mapping_list != NULL ? ev_mapping_list_get_list (mapping_list) : NULL;
	     l != NULL && n < EV_SANDBOX_MAX_PAGE_ANNOTATIONS && error == NULL;
	     l = l->next) {
		EvAnnotation *annot = ((EvMapping *) l->data)->data;
		gint32 attachment = -1;
		gint32 handle;

		if (!EV_IS_ANNOTATION (annot))
			continue;

		/* Too long a text, for instance */
		if (!_ev_sandbox_annotation_is_valid (annot)) {
			g_warning ("Annotation of page %d left out", index);
			continue;
		}

		/* An attachment annotation without its attachment is left out */
		if (EV_IS_ANNOTATION_ATTACHMENT (annot)) {
			EvAttachment *data_attachment;
			g_autoptr(GMappedFile) data = NULL;
			gsize size;

			data_attachment = ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (annot));
			if (data_attachment == NULL || n_attachments >= EV_SANDBOX_MAX_ATTACHMENTS)
				continue;

			data = get_attachment_data (helper, data_attachment,
						    EV_SANDBOX_MAX_ATTACHMENTS_SIZE - total);
			if (data == NULL)
				continue;

			size = g_mapped_file_get_length (data);
			if (!_ev_sandbox_memfd_write (fd, g_mapped_file_get_contents (data), size, &error))
				continue;

			g_variant_builder_add_value (&attachments,
						     _ev_sandbox_attachment_serialize (data_attachment, size));
			total += size;
			attachment = n_attachments++;
		}

		handle = add_annotation_handle (helper, annot);
		if (handle == -1)
			break;

		g_variant_builder_add_value (&annots, _ev_sandbox_annotation_serialize (annot, handle,
											attachment));
		n++;
	}
	if (mapping_list != NULL)
		ev_mapping_list_unref (mapping_list);

	if (error != NULL || !_ev_sandbox_memfd_seal (fd, &error)) {
		g_variant_builder_clear (&annots);
		g_variant_builder_clear (&attachments);
		close (fd);
		return_error (invocation, error);
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(a" EV_SANDBOX_ANNOTATION_TYPE
										"a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
										&annots, &attachments, 0),
								 fd_list);
}

static void
handle_annotations_is_modified (Helper                *helper,
				GVariant              *parameters,
				GDBusMethodInvocation *invocation)
{
	if (!require_interface (helper, EV_TYPE_DOCUMENT_ANNOTATIONS, invocation))
		return;

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(b)",
							      ev_document_annotations_document_is_modified (EV_DOCUMENT_ANNOTATIONS (helper->document))));
}

static void
return_annotation (GDBusMethodInvocation *invocation,
		   Helper                *helper,
		   EvAnnotation          *annot)
{
	EvRectangle area;

	ev_annotation_get_area (annot, &area);
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("((i(dddd)@as)b)",
							      _ev_sandbox_annotation_get_handle (annot),
							      area.x1, area.y1, area.x2, area.y2,
							      _ev_sandbox_maybe_string_new (ev_annotation_get_name (annot)),
							      is_modified (helper)));
}

static void
return_invalid_annotation (GDBusMethodInvocation *invocation,
			   GError                *error)
{
	g_dbus_method_invocation_return_error (invocation, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
					       "Invalid annotation: %s", error->message);
	g_error_free (error);
}

/* The viewer sends a new annotation, without a handle */
static void
handle_add_annotation (Helper                *helper,
		       GVariant              *parameters,
		       GDBusMethodInvocation *invocation)
{
	EvDocumentAnnotations *document_annots;
	g_autoptr(GVariant) value = NULL;
	EvAnnotation *annot;
	GError *error = NULL;
	EvRectangle area;
	gint32 index;
	EvPage *page;

	g_variant_get (parameters, "(i@" EV_SANDBOX_ANNOTATION_TYPE ")", &index, &value);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_ANNOTATIONS, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	document_annots = EV_DOCUMENT_ANNOTATIONS (helper->document);
	if (!ev_document_annotations_can_add_annotation (document_annots)) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_SUPPORTED,
							       "Cannot add annotations");
		return;
	}

	/* Without its attachment, an attachment annotation is refused */
	page = get_page (helper, index);
	annot = _ev_sandbox_annotation_new (value, page, NULL, TRUE, &error);
	g_object_unref (page);
	if (annot == NULL) {
		return_invalid_annotation (invocation, error);
		return;
	}

	if (_ev_sandbox_annotation_get_handle (annot) != -1 ||
	    add_annotation_handle (helper, annot) == -1) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_INVALID_ARGUMENT,
							       "Cannot add the annotation");
		g_object_unref (annot);
		return;
	}

	/* The document takes the reference */
	ev_annotation_get_area (annot, &area);
	ev_document_annotations_add_annotation (document_annots, annot, &area);
	return_annotation (invocation, helper, annot);
}

static void
handle_save_annotation (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariant) value = NULL;
	EvAnnotation *annot;
	GError *error = NULL;
	guint32 mask;
	gint32 handle;

	g_variant_get (parameters, "(@" EV_SANDBOX_ANNOTATION_TYPE "u)", &value, &mask);
	g_variant_get_child (value, 0, "i", &handle);

	annot = get_annotation_arg (helper, handle, invocation);
	if (annot == NULL)
		return;

	if (!_ev_sandbox_annotation_update (annot, value, &error)) {
		return_invalid_annotation (invocation, error);
		return;
	}

	ev_document_annotations_save_annotation (EV_DOCUMENT_ANNOTATIONS (helper->document), annot,
						 mask & EV_ANNOTATIONS_SAVE_ALL);
	return_annotation (invocation, helper, annot);
}

static void
handle_remove_annotation (Helper                *helper,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	EvAnnotation *annot;
	gint32 handle;

	g_variant_get (parameters, "(i)", &handle);

	annot = get_annotation_arg (helper, handle, invocation);
	if (annot == NULL)
		return;

	if (!ev_document_annotations_can_remove_annotation (EV_DOCUMENT_ANNOTATIONS (helper->document))) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_SUPPORTED,
							       "Cannot remove annotations");
		return;
	}

	ev_document_annotations_remove_annotation (EV_DOCUMENT_ANNOTATIONS (helper->document), annot);
	helper->annotations->pdata[handle] = NULL;
	g_object_unref (annot);
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", is_modified (helper)));
}

static void
handle_over_markup (Helper                *helper,
		    GVariant              *parameters,
		    GDBusMethodInvocation *invocation)
{
	EvAnnotation *annot;
	gint32 handle;
	gdouble x, y;

	g_variant_get (parameters, "(idd)", &handle, &x, &y);

	annot = get_annotation_arg (helper, handle, invocation);
	if (annot == NULL)
		return;

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(u)",
							      (guint32) ev_document_annotations_over_markup (EV_DOCUMENT_ANNOTATIONS (helper->document),
													     annot, x, y)));
}

/* Form fields */

/* The backend makes new fields every time: the field takes the handle
 * that its page and id got first, or -1 when the table is full */
static gint32
add_form_field_handle (Helper      *helper,
		       EvFormField *field)
{
	gint64 key = ((gint64) field->page->index << 32) | (guint32) field->id;
	gpointer value;
	gint32 handle;

	if (g_hash_table_lookup_extended (helper->form_field_handles, &key, NULL, &value)) {
		handle = GPOINTER_TO_INT (value);
		g_object_unref (helper->form_fields->pdata[handle]);
	} else {
		if (helper->form_fields->len >= EV_SANDBOX_MAX_FORM_FIELDS)
			return -1;
		handle = helper->form_fields->len;
		g_ptr_array_add (helper->form_fields, NULL);
		g_hash_table_insert (helper->form_field_handles, g_memdup2 (&key, sizeof (key)),
				     GINT_TO_POINTER (handle));
	}
	helper->form_fields->pdata[handle] = g_object_ref (field);

	return handle;
}

/* Replies "(a((dddd)" EV_SANDBOX_FORM_FIELD_TYPE "))" */
static void
handle_get_form_fields (Helper                *helper,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	EvMappingList *mapping_list;
	GVariantBuilder builder;
	EvPage *page;
	GList *l;
	guint n = 0;
	gint32 index;

	g_variant_get (parameters, "(i)", &index);

	if (!require_interface (helper, EV_TYPE_DOCUMENT_FORMS, invocation) ||
	    !get_page_arg (helper, index, invocation))
		return;

	page = get_page (helper, index);
	mapping_list = ev_document_forms_get_form_fields (EV_DOCUMENT_FORMS (helper->document), page);
	g_object_unref (page);

	g_variant_builder_init (&builder, G_VARIANT_TYPE ("a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE));
	begin_layers (helper, FORM_LAYERS (index));
	for (l = mapping_list != NULL ? ev_mapping_list_get_list (mapping_list) : NULL;
	     l != NULL && n < EV_SANDBOX_MAX_LIST_LENGTH;
	     l = l->next) {
		EvMapping *mapping = l->data;
		gint32 handle = add_form_field_handle (helper, mapping->data);
		g_autoptr(GVariant) value = NULL;

		if (handle == -1)
			continue;

		value = g_variant_ref_sink (_ev_sandbox_form_field_mapping_serialize (mapping, handle,
										      &helper->layers));
		/* Too long a text, for instance */
		if (!_ev_sandbox_form_field_mapping_is_valid (value)) {
			g_warning ("Form field of page %d left out", index);
			continue;
		}
		n++;
		g_variant_builder_add_value (&builder, value);
	}
	end_layers (helper, FORM_LAYERS (index));
	if (mapping_list != NULL)
		ev_mapping_list_unref (mapping_list);

	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE ")",
									  &builder));
}

static void
handle_forms_is_modified (Helper                *helper,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	if (!require_interface (helper, EV_TYPE_DOCUMENT_FORMS, invocation))
		return;

	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(b)",
							      ev_document_forms_document_is_modified (EV_DOCUMENT_FORMS (helper->document))));
}

/* The field of @handle, if it is a @type */
static EvFormField *
get_form_field_arg (Helper                *helper,
		    gint32                 handle,
		    GType                  type,
		    GDBusMethodInvocation *invocation)
{
	EvFormField *field;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_FORMS, invocation))
		return NULL;

	field = handle >= 0 && (guint) handle < helper->form_fields->len ?
		helper->form_fields->pdata[handle] : NULL;
	if (field == NULL || !G_TYPE_CHECK_INSTANCE_TYPE (field, type)) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
						       G_IO_ERROR_INVALID_ARGUMENT,
						       "Invalid form field %d", handle);
		return NULL;
	}

	return field;
}

/* The field of the first parameter, and the item of the second if
 * there is one */
static EvFormField *
get_choice_arg (Helper                *helper,
		GVariant              *parameters,
		gint32                *index,
		GDBusMethodInvocation *invocation)
{
	EvFormField *field;
	gint32 handle;

	g_variant_get_child (parameters, 0, "i", &handle);
	field = get_form_field_arg (helper, handle, EV_TYPE_FORM_FIELD_CHOICE, invocation);
	if (field == NULL || index == NULL)
		return field;

	g_variant_get_child (parameters, 1, "i", index);
	if (*index < 0 ||
	    *index >= ev_document_forms_form_field_choice_get_n_items (EV_DOCUMENT_FORMS (helper->document), field)) {
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR,
						       G_IO_ERROR_INVALID_ARGUMENT,
						       "Invalid item %d", *index);
		return NULL;
	}

	return field;
}

static void
return_text (GDBusMethodInvocation *invocation,
	     gchar                 *text)
{
	g_dbus_method_invocation_return_value (invocation,
					       g_variant_new ("(@as)", _ev_sandbox_maybe_string_new (text)));
	g_free (text);
}

static void
return_modified (GDBusMethodInvocation *invocation,
		 Helper                *helper)
{
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", is_modified (helper)));
}

static void
handle_form_field_text (Helper                *helper,
			const gchar           *method_name,
			GVariant              *parameters,
			GDBusMethodInvocation *invocation)
{
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (helper->document);
	EvFormField *field;
	const gchar *text;
	gint32 handle;

	g_variant_get_child (parameters, 0, "i", &handle);
	field = get_form_field_arg (helper, handle, EV_TYPE_FORM_FIELD_TEXT, invocation);
	if (field == NULL)
		return;

	if (g_str_equal (method_name, "FormFieldTextGetText")) {
		return_text (invocation, ev_document_forms_form_field_text_get_text (forms, field));
	} else {
		g_variant_get_child (parameters, 1, "&s", &text);
		ev_document_forms_form_field_text_set_text (forms, field, text);
		return_modified (invocation, helper);
	}
}

static void
handle_form_field_button (Helper                *helper,
			  const gchar           *method_name,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (helper->document);
	EvFormField *field;
	gboolean state;
	gint32 handle;

	g_variant_get_child (parameters, 0, "i", &handle);
	field = get_form_field_arg (helper, handle, EV_TYPE_FORM_FIELD_BUTTON, invocation);
	if (field == NULL)
		return;

	if (g_str_equal (method_name, "FormFieldButtonGetState")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(b)",
								      ev_document_forms_form_field_button_get_state (forms, field)));
	} else {
		g_variant_get_child (parameters, 1, "b", &state);
		ev_document_forms_form_field_button_set_state (forms, field, state);
		return_modified (invocation, helper);
	}
}

static void
handle_form_field_choice (Helper                *helper,
			  const gchar           *method_name,
			  GVariant              *parameters,
			  GDBusMethodInvocation *invocation)
{
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (helper->document);
	gboolean with_index = g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(ii)"));
	EvFormField *field;
	const gchar *text;
	gint32 index = 0;

	field = get_choice_arg (helper, parameters, with_index ? &index : NULL, invocation);
	if (field == NULL)
		return;

	if (g_str_equal (method_name, "FormFieldChoiceGetItem")) {
		return_text (invocation, ev_document_forms_form_field_choice_get_item (forms, field, index));
	} else if (g_str_equal (method_name, "FormFieldChoiceGetNItems")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(i)",
								      ev_document_forms_form_field_choice_get_n_items (forms, field)));
	} else if (g_str_equal (method_name, "FormFieldChoiceIsItemSelected")) {
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(b)",
								      ev_document_forms_form_field_choice_is_item_selected (forms, field, index)));
	} else if (g_str_equal (method_name, "FormFieldChoiceGetText")) {
		return_text (invocation, ev_document_forms_form_field_choice_get_text (forms, field));
	} else {
		if (g_str_equal (method_name, "FormFieldChoiceSelectItem")) {
			ev_document_forms_form_field_choice_select_item (forms, field, index);
		} else if (g_str_equal (method_name, "FormFieldChoiceToggleItem")) {
			ev_document_forms_form_field_choice_toggle_item (forms, field, index);
		} else if (g_str_equal (method_name, "FormFieldChoiceUnselectAll")) {
			ev_document_forms_form_field_choice_unselect_all (forms, field);
		} else {
			g_variant_get_child (parameters, 1, "&s", &text);
			ev_document_forms_form_field_choice_set_text (forms, field, text);
		}
		return_modified (invocation, helper);
	}
}

static void
handle_reset_form (Helper                *helper,
		   GVariant              *parameters,
		   GDBusMethodInvocation *invocation)
{
	g_autoptr(GVariantIter) iter = NULL;
	g_autoptr(EvLinkAction) action = NULL;
	GList *fields = NULL;
	gboolean exclude;
	gchar *field;

	if (!require_interface (helper, EV_TYPE_DOCUMENT_FORMS, invocation))
		return;

	g_variant_get (parameters, "(asb)", &iter, &exclude);
	while (g_variant_iter_next (iter, "s", &field))
		fields = g_list_prepend (fields, field);

	/* The action takes the list */
	action = ev_link_action_new_reset_form (g_list_reverse (fields), exclude);
	ev_document_forms_reset_form (EV_DOCUMENT_FORMS (helper->document), action);
	return_modified (invocation, helper);
}

/* Saves in the helper's temporary directory, compressed if the document
 * was: the viewer copies the file as it is.  Returns the path. */
static gchar *
save_to_temp (Helper  *helper,
	      GError **error)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *compressed = NULL;
	EvCompressionType compression;
	gint fd;

	fd = g_file_open_tmp ("ev-save-XXXXXX", &path, error);
	if (fd == -1)
		return NULL;
	close (fd);

	uri = g_filename_to_uri (path, NULL, error);
	if (uri == NULL || !ev_document_save (helper->document, uri, error)) {
		g_unlink (path);
		return NULL;
	}

	compression = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (helper->document), "compression"));
	if (compression == EV_COMPRESSION_NONE)
		return g_steal_pointer (&path);

	compressed = ev_file_compress (uri, compression, error);
	g_unlink (path);
	if (compressed == NULL) {
		ev_document_discard_save (helper->document);
		return NULL;
	}

	return g_filename_from_uri (compressed, NULL, error);
}

/* The file goes to the viewer read-only, as an export */
static void
handle_save (Helper                *helper,
	     GVariant              *parameters,
	     GDBusMethodInvocation *invocation)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autofree gchar *path = NULL;
	GError *error = NULL;
	gint fd, errsv;

	if (!check_loaded (helper, invocation))
		return;

	if (EV_DOCUMENT_GET_CLASS (helper->document)->save == NULL) {
		g_dbus_method_invocation_return_error_literal (invocation, G_IO_ERROR,
							       G_IO_ERROR_NOT_SUPPORTED,
							       "The document cannot be saved");
		return;
	}

	path = save_to_temp (helper, &error);
	if (path == NULL) {
		return_error (invocation, error);
		return;
	}

	fd = open (path, O_RDONLY | O_CLOEXEC);
	errsv = errno;
	g_unlink (path);
	if (fd == -1) {
		/* The viewer gets nothing: the changes are still unsaved */
		ev_document_discard_save (helper->document);
		g_dbus_method_invocation_return_error (invocation, G_IO_ERROR, G_IO_ERROR_FAILED,
						       "Cannot open the saved file: %s",
						       g_strerror (errsv));
		return;
	}

	fd_list = g_unix_fd_list_new_from_array (&fd, 1);
	g_dbus_method_invocation_return_value_with_unix_fd_list (invocation,
								 g_variant_new ("(hb)", 0, is_modified (helper)),
								 fd_list);
}

static void
handle_discard_save (Helper                *helper,
		     GVariant              *parameters,
		     GDBusMethodInvocation *invocation)
{
	if (!check_loaded (helper, invocation))
		return;

	ev_document_discard_save (helper->document);
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(b)", is_modified (helper)));
}

static void
method_call (GDBusConnection       *connection,
	     const gchar           *sender,
	     const gchar           *object_path,
	     const gchar           *interface_name,
	     const gchar           *method_name,
	     GVariant              *parameters,
	     GDBusMethodInvocation *invocation,
	     gpointer               user_data)
{
	Helper *helper = user_data;

	if (g_str_equal (method_name, "Check"))
		handle_check (parameters, invocation);
	else if (g_str_equal (method_name, "Load"))
		handle_load (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetPageInfo"))
		handle_get_page_info (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetBackend"))
		handle_get_backend (helper, parameters, invocation);
	else if (g_str_equal (method_name, "RenderPage"))
		handle_render_page (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetPageText"))
		handle_get_page_text (helper, parameters, invocation);
	else if (g_str_equal (method_name, "RenderThumbnail"))
		handle_render_thumbnail (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetTextMapping"))
		handle_get_text_mapping (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetTextLayout"))
		handle_get_text_layout (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetTextAttrs"))
		handle_get_text_attrs (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetSelectedText"))
		handle_get_selected_text (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetSelectionRegion"))
		handle_get_selection_region (helper, parameters, invocation);
	else if (g_str_equal (method_name, "RenderSelection"))
		handle_render_selection (helper, parameters, invocation);
	else if (g_str_equal (method_name, "FindText"))
		handle_find_text (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetLinksModel"))
		handle_get_links_model (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetLinks"))
		handle_get_links (helper, parameters, invocation);
	else if (g_str_equal (method_name, "FindLinkDest"))
		handle_find_link_dest (helper, parameters, invocation);
	else if (g_str_equal (method_name, "FindLinkPage"))
		handle_find_link_page (helper, parameters, invocation);
	else if (g_str_equal (method_name, "SynctexBackwardSearch"))
		handle_synctex_backward_search (helper, parameters, invocation);
	else if (g_str_equal (method_name, "SynctexForwardSearch"))
		handle_synctex_forward_search (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetAttachments"))
		handle_get_attachments (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetImageMapping"))
		handle_get_image_mapping (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetImage"))
		handle_get_image (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetLayers"))
		handle_get_layers (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ShowLayer"))
		handle_show_layer (helper, parameters, invocation, TRUE);
	else if (g_str_equal (method_name, "HideLayer"))
		handle_show_layer (helper, parameters, invocation, FALSE);
	else if (g_str_equal (method_name, "IsLayerVisible"))
		handle_is_layer_visible (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ScanFonts"))
		handle_scan_fonts (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetFonts"))
		handle_get_fonts (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetFontsSummary"))
		handle_get_fonts_summary (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetPageTransition"))
		handle_get_page_transition (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ExportBegin"))
		handle_export_begin (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ExportBeginPage"))
		handle_export_begin_page (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ExportPage"))
		handle_export_page (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ExportEndPage"))
		handle_export_end_page (helper, parameters, invocation);
	else if (g_str_equal (method_name, "ExportEnd"))
		handle_export_end (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetAnnotations"))
		handle_get_annotations (helper, parameters, invocation);
	else if (g_str_equal (method_name, "AnnotationsIsModified"))
		handle_annotations_is_modified (helper, parameters, invocation);
	else if (g_str_equal (method_name, "AddAnnotation"))
		handle_add_annotation (helper, parameters, invocation);
	else if (g_str_equal (method_name, "SaveAnnotation"))
		handle_save_annotation (helper, parameters, invocation);
	else if (g_str_equal (method_name, "RemoveAnnotation"))
		handle_remove_annotation (helper, parameters, invocation);
	else if (g_str_equal (method_name, "OverMarkup"))
		handle_over_markup (helper, parameters, invocation);
	else if (g_str_equal (method_name, "GetFormFields"))
		handle_get_form_fields (helper, parameters, invocation);
	else if (g_str_equal (method_name, "FormsIsModified"))
		handle_forms_is_modified (helper, parameters, invocation);
	else if (g_str_has_prefix (method_name, "FormFieldText"))
		handle_form_field_text (helper, method_name, parameters, invocation);
	else if (g_str_has_prefix (method_name, "FormFieldButton"))
		handle_form_field_button (helper, method_name, parameters, invocation);
	else if (g_str_has_prefix (method_name, "FormFieldChoice"))
		handle_form_field_choice (helper, method_name, parameters, invocation);
	else if (g_str_equal (method_name, "ResetForm"))
		handle_reset_form (helper, parameters, invocation);
	else if (g_str_equal (method_name, "Save"))
		handle_save (helper, parameters, invocation);
	else if (g_str_equal (method_name, "DiscardSave"))
		handle_discard_save (helper, parameters, invocation);
	else
		g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR,
						       G_DBUS_ERROR_UNKNOWN_METHOD,
						       "Unknown method %s", method_name);
}

static const GDBusInterfaceVTable vtable = {
	method_call, NULL, NULL
};

static void
connection_closed (GDBusConnection *connection,
		   gboolean         remote_peer_vanished,
		   GError          *error,
		   Helper          *helper)
{
	g_main_loop_quit (helper->loop);
}

int
main (int argc, char **argv)
{
	g_autoptr(GDBusNodeInfo) node = NULL;
	g_autoptr(GDBusConnection) connection = NULL;
	g_autoptr(GSocketConnection) stream = NULL;
	g_autoptr(GSocket) socket = NULL;
	g_autoptr(GError) error = NULL;
	Helper helper = { NULL, NULL, NULL, NULL, NULL, -1, NULL, 0, FALSE, NULL, NULL, -1, NULL };
	EvSandboxFlags flags = EV_SANDBOX_FLAGS_NONE;
	gboolean check = FALSE;
	struct stat statbuf;
	int i;

	/* As the viewer: GTK sets it there, and the backends sort by name */
	setlocale (LC_ALL, "");

	for (i = 1; i < argc; i++) {
		if (g_str_equal (argv[i], EV_SANDBOX_REQUIRE_LANDLOCK_ARG)) {
			flags |= EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK;
		} else if (g_str_equal (argv[i], EV_SANDBOX_CHECK_ARG)) {
			check = TRUE;
		} else {
			g_printerr ("Unknown argument %s\n", argv[i]);
			return EXIT_FAILURE;
		}
	}

	if (!check &&
	    (fstat (EV_SANDBOX_SOCKET_FD, &statbuf) == -1 || !S_ISSOCK (statbuf.st_mode))) {
		g_printerr ("%s must be run by the document viewer\n", argv[0]);
		return EXIT_FAILURE;
	}

	_ev_sandbox_register_error_domain ();

	if (!ev_init ()) {
		g_printerr ("No document backends found\n");
		return EXIT_FAILURE;
	}

	/* Before any untrusted data is read */
	if (!_ev_sandbox_restrict_self (flags, &error)) {
		g_printerr ("Cannot restrict the helper: %s\n", error->message);
		return EXIT_FAILURE;
	}

	/* _ev_sandbox_check(): the helper starts and restricts itself */
	if (check) {
		ev_shutdown ();
		return EXIT_SUCCESS;
	}

	socket = g_socket_new_from_fd (EV_SANDBOX_SOCKET_FD, &error);
	if (socket == NULL) {
		g_printerr ("Invalid socket: %s\n", error->message);
		return EXIT_FAILURE;
	}

	stream = g_socket_connection_factory_create_connection (socket);
	connection = g_dbus_connection_new_sync (G_IO_STREAM (stream), NULL,
						 G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
						 G_DBUS_CONNECTION_FLAGS_DELAY_MESSAGE_PROCESSING,
						 NULL, NULL, &error);
	if (connection == NULL) {
		g_printerr ("Cannot connect to the viewer: %s\n", error->message);
		return EXIT_FAILURE;
	}

	node = g_dbus_node_info_new_for_xml (EV_SANDBOX_INTROSPECTION_XML, &error);
	g_assert_no_error (error);

	helper.layers.layers = g_ptr_array_new_with_free_func (g_object_unref);
	helper.layer_ranges = g_hash_table_new_full (NULL, NULL, NULL, g_free);
	helper.annotations = g_ptr_array_new_with_free_func (clear_object);
	helper.form_fields = g_ptr_array_new_with_free_func (clear_object);
	helper.form_field_handles = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
	if (!g_dbus_connection_register_object (connection, EV_SANDBOX_OBJECT_PATH,
						node->interfaces[0], &vtable,
						&helper, NULL, &error)) {
		g_printerr ("Cannot export the document: %s\n", error->message);
		return EXIT_FAILURE;
	}

	helper.loop = g_main_loop_new (NULL, FALSE);
	g_signal_connect (connection, "closed", G_CALLBACK (connection_closed), &helper);
	g_dbus_connection_set_exit_on_close (connection, FALSE);
	g_dbus_connection_start_message_processing (connection);

	g_main_loop_run (helper.loop);

	g_main_loop_unref (helper.loop);
	g_clear_object (&helper.page);
	g_ptr_array_unref (helper.layers.layers);
	g_hash_table_unref (helper.layer_ranges);
	g_ptr_array_unref (helper.annotations);
	g_ptr_array_unref (helper.form_fields);
	g_hash_table_unref (helper.form_field_handles);
	g_clear_object (&helper.document);
	g_free (helper.uri);
	g_free (helper.mime_type);
	clear_synctex_file (&helper);
	discard_export (&helper);
	clear_directory_links (&helper);
	if (helper.link != NULL) {
		g_unlink (helper.link);
		g_free (helper.link);
	}
	if (helper.tmp_dir != NULL) {
		g_rmdir (helper.tmp_dir);
		g_free (helper.tmp_dir);
	}
	if (helper.fd != -1)
		close (helper.fd);
	ev_shutdown ();

	return EXIT_SUCCESS;
}
