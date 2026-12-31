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
 * EvSandboxDocument: an EvDocument whose backend runs in the sandboxed
 * evince-document-helper.  Callers use the regular EvDocument API.
 *
 * The factory loads the document in a proxy of this type, which has no
 * interfaces, and then moves the helper to a proxy of a subtype with
 * the interfaces of the backend's type (see _ev_sandbox_document_load_typed()),
 * so that EV_IS_DOCUMENT_LINKS() and the like answer as they would for
 * the backend itself.
 */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gio/gunixfdlist.h>
#include <gio/gunixoutputstream.h>
#include <glib/gstdio.h>

#include "ev-document-annotations.h"
#include "ev-document-attachments.h"
#include "ev-document-find.h"
#include "ev-document-fonts.h"
#include "ev-document-forms.h"
#include "ev-document-images.h"
#include "ev-document-layers.h"
#include "ev-document-info.h"
#include "ev-document-misc.h"
#include "ev-document-private.h"
#include "ev-document-links.h"
#include "ev-document-security.h"
#include "ev-document-text.h"
#include "ev-document-transition.h"
#include "ev-file-exporter.h"
#include "ev-render-context.h"
#include "ev-selection.h"
#include "ev-sandbox-document.h"
#include "ev-sandbox-protocol.h"

#define HANDSHAKE_TIMEOUT_MS (30 * 1000)
#define LOAD_TIMEOUT_MS      (120 * 1000)
#define RENDER_TIMEOUT_MS    (60 * 1000)
/* ExportEnd(), in render timeouts: DVI and DjVu convert all the pages
 * there, and a timeout loses the open document.  Ten minutes, as the
 * main thread waits for it */
#define EXPORT_END_TIMEOUTS  10
/* Calls made from the main thread, e.g. to follow a link */
#define QUERY_TIMEOUT_MS     (10 * 1000)
/* For the helper to exit after the connection is closed */
#define EXIT_TIMEOUT_MS      (2 * 1000)

/* Named destinations resolved to pages, per document */
#define MAX_NAMED_PAGES      (64 * 1024)
/* Distinct fonts summaries kept, per document: backends have two */
#define MAX_FONTS_SUMMARIES  16

/* Can be shortened by tests */
static gint handshake_timeout_ms = HANDSHAKE_TIMEOUT_MS;
static gint load_timeout_ms = LOAD_TIMEOUT_MS;
static gint render_timeout_ms = RENDER_TIMEOUT_MS;
static guint64 max_annotations_size = EV_SANDBOX_MAX_ANNOTATIONS_SIZE;

typedef struct {
	gint n_chars;
	gint n_bytes;
} TextLength;

/* What the helper sent for a page, once checked: the effect is NULL if
 * it was refused */
typedef struct {
	gdouble   duration;
	GVariant *effect;
} PageTransition;

/* What was changed in a document */
typedef enum {
	CHANGED_ANNOTATIONS = 1 << 0,
	CHANGED_FORMS       = 1 << 1
} ChangeFlags;

/* Moved to the typed proxy by transfer_state(): keep both in sync */
struct _EvSandboxDocument {
	EvDocument       parent;

	EvSandboxMethod  method;
	GSubprocess     *helper;
	GDBusConnection *connection;
	/* The document's directory, which the helper can read */
	gchar           *document_dir;

	gchar           *password;

	/* Read-only descriptor of the document the helper loaded, to save
	 * a copy of it */
	int              source_fd;

	/* The backend, fixed once known, as the type of an in-process document */
	gchar           *backend;
	gchar           *module;
	EvSandboxCaps    caps;
	gboolean         has_security;

	/* Loaded before the typed proxy was created: its first load is a no-op */
	gboolean         preloaded;
	/* Of a document loaded from a descriptor: picks the backend */
	gchar           *mime_type;

	gint             n_pages;
	/* After a load without cache, a negative width until the size and
	 * label of the page are fetched */
	gdouble         *page_sizes;
	gchar          **page_labels;
	/* The "info" of Load(), parsed for each get_info() */
	GVariant        *info;
	gchar           *backend_name;
	gchar           *backend_version;
	gboolean         synctex;
	/* The helper found and parsed the SyncTeX file */
	gboolean         has_synctex;
	gboolean         has_links;
	gboolean         has_attachments;
	gboolean         has_layers;
	EvFindOptions    find_options;
	EvFileExporterCapabilities export_caps;
	/* Length of the text of each page given to callers, -1 if
	 * unknown: the text layout must have one rectangle per character,
	 * the text attributes must be within its bytes */
	TextLength      *text_lengths;

	gint             seccomp_mode;
	gboolean         no_new_privs;
	gboolean         landlock;
	gboolean         document_writable;

	/* The helper exited or was stopped: every call fails at once */
	gboolean         helper_lost;

	/* Not moved: where the export in progress goes, %NULL if it failed */
	gchar           *export_filename;
	/* Not moved: what was changed in the helper, the document is
	 * saved from there; and what could not be changed, so that a
	 * save would lose it */
	ChangeFlags      changed;
	ChangeFlags      lost_changes;

	/* Not moved: per instance; protects the tables below, text_lengths
	 * and the page sizes and labels fetched after a load without cache */
	GMutex           cache_lock;
	GHashTable      *named_pages;
	/* Every fonts summary returned, kept for the document's life as
	 * callers do not own it */
	GHashTable      *fonts_summaries;
	/* PageTransitions by page: the presentation asks for the effect
	 * of the page at every frame of its transition */
	GHashTable      *transitions;
	/* EvMappingLists of annotations by page: as the backends, the
	 * proxy gives the same annotations every time, and keeps them up
	 * to date when they are added or removed */
	GHashTable      *annotations;
	/* How many there are, and the size of what the helper sent */
	guint            n_annotations;
	guint64          annotations_size;
};

struct _EvSandboxDocumentClass {
	EvDocumentClass parent_class;
};

G_DEFINE_TYPE (EvSandboxDocument, _ev_sandbox_document, EV_TYPE_DOCUMENT)

static void
clear_document_data (EvSandboxDocument *self)
{
	gint i;

	/* Not a string vector: pages without a label leave holes */
	for (i = 0; self->page_labels != NULL && i < self->n_pages; i++)
		g_free (self->page_labels[i]);
	g_clear_pointer (&self->page_labels, g_free);
	self->n_pages = 0;
	g_clear_pointer (&self->page_sizes, g_free);
	g_clear_pointer (&self->info, g_variant_unref);
	g_clear_pointer (&self->backend_name, g_free);
	g_clear_pointer (&self->backend_version, g_free);
	self->synctex = FALSE;
	self->has_synctex = FALSE;
	self->has_links = FALSE;
	self->has_attachments = FALSE;
	self->has_layers = FALSE;
	self->find_options = 0;
	self->export_caps = 0;
	self->changed = 0;
	self->lost_changes = 0;

	g_mutex_lock (&self->cache_lock);
	if (self->named_pages != NULL)
		g_hash_table_remove_all (self->named_pages);
	if (self->transitions != NULL)
		g_hash_table_remove_all (self->transitions);
	if (self->annotations != NULL)
		g_hash_table_remove_all (self->annotations);
	self->n_annotations = 0;
	self->annotations_size = 0;
	g_clear_pointer (&self->text_lengths, g_free);
	g_mutex_unlock (&self->cache_lock);
}

static void
wait_for_helper (GSubprocess *helper,
		 gint         timeout_ms)
{
	g_autoptr(GCancellable) cancellable = g_cancellable_new ();
	EvSandboxTimer *timer;

	timer = _ev_sandbox_timer_start (cancellable, timeout_ms);
	g_subprocess_wait (helper, cancellable, NULL);
	_ev_sandbox_timer_stop (timer);
}

static void
ev_sandbox_document_finalize (GObject *object)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (object);
	gboolean connected = self->connection != NULL;

	if (self->connection != NULL) {
		g_dbus_connection_close_sync (self->connection, NULL, NULL);
		g_object_unref (self->connection);
	}

	/* The helper has nothing to save.  But it removes its temporary
	 * directory only when it exits by itself, which it does once the
	 * connection is closed: give it a moment, unless that directory
	 * is in bwrap's private /tmp, which goes with the helper */
	if (self->helper != NULL) {
		if (connected && self->method != EV_SANDBOX_METHOD_BWRAP)
			wait_for_helper (self->helper, EXIT_TIMEOUT_MS);
		g_subprocess_force_exit (self->helper);
		g_object_unref (self->helper);
	}

	clear_document_data (self);
	if (self->source_fd != -1)
		close (self->source_fd);
	g_free (self->document_dir);
	g_free (self->password);
	g_free (self->mime_type);
	g_free (self->export_filename);
	g_free (self->backend);
	g_free (self->module);
	g_clear_pointer (&self->named_pages, g_hash_table_unref);
	g_clear_pointer (&self->fonts_summaries, g_hash_table_unref);
	g_clear_pointer (&self->transitions, g_hash_table_unref);
	g_clear_pointer (&self->annotations, g_hash_table_unref);
	g_mutex_clear (&self->cache_lock);

	G_OBJECT_CLASS (_ev_sandbox_document_parent_class)->finalize (object);
}

/*
 * A helper that does not answer in time is stuck (or malicious), and it
 * would make every later call wait for the full timeout again: stop it,
 * so that later calls fail at once.  Likewise after a cancelled load,
 * since the helper keeps working on the request.
 */
static void
stop_helper_after_error (EvSandboxDocument *self,
			 const GError      *error)
{
	if (g_dbus_error_is_remote_error (error) ||
	    (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) &&
	     !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)))
		return;

	if (self->helper != NULL)
		g_subprocess_force_exit (self->helper);
	if (self->connection != NULL && !g_dbus_connection_is_closed (self->connection))
		g_dbus_connection_close_sync (self->connection, NULL, NULL);
}

/*
 * Errors sent by the helper are untrusted: keep only those the viewer
 * acts on, and turn anything else into EV_DOCUMENT_ERROR_INVALID.  A
 * remote G_IO_ERROR_CANCELLED, for instance, would look like the
 * caller's own cancellation.  Local errors (timeouts, cancellation, a
 * closed connection) are kept.
 */
static gboolean
is_allowed_remote_error (const GError *error)
{
	if (error->domain == EV_DOCUMENT_ERROR)
		return error->code == EV_DOCUMENT_ERROR_INVALID ||
			error->code == EV_DOCUMENT_ERROR_UNSUPPORTED_CONTENT ||
			error->code == EV_DOCUMENT_ERROR_ENCRYPTED;

	if (error->domain == G_IO_ERROR)
		return error->code == G_IO_ERROR_FAILED ||
			error->code == G_IO_ERROR_NOT_SUPPORTED ||
			error->code == G_IO_ERROR_NOT_FOUND ||
			error->code == G_IO_ERROR_INVALID_DATA ||
			error->code == G_IO_ERROR_INVALID_ARGUMENT;

	return FALSE;
}

static GError *
sanitize_remote_error (GError *error)
{
	g_autofree gchar *message = NULL;
	GError *sanitized;

	if (!g_dbus_error_is_remote_error (error))
		return error;

	g_dbus_error_strip_remote_error (error);
	message = g_utf8_substring (error->message, 0,
				    MIN (g_utf8_strlen (error->message, -1),
					 EV_SANDBOX_MAX_ERROR_LENGTH));

	if (is_allowed_remote_error (error))
		sanitized = g_error_new_literal (error->domain, error->code, message);
	else
		sanitized = g_error_new (EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID,
					 "The document helper failed: %s", message);
	g_error_free (error);

	return sanitized;
}

/* Once the helper is lost, its failures were reported already */
#define report_failure(self, ...) G_STMT_START {	\
	if ((self)->helper_lost)			\
		g_debug (__VA_ARGS__);			\
	else						\
		g_warning (__VA_ARGS__);		\
} G_STMT_END

/*
 * Before and after each call: a helper that crashed, was killed or was
 * stopped after a timeout cannot come back (its document state is
 * gone), so the document enters an error state.  The window keeps
 * showing what it had; new renders fail, as EvJobRender reports.
 */
static gboolean
check_helper (EvSandboxDocument  *self,
	      const GError       *call_error,
	      GError            **error)
{
	if (!self->helper_lost &&
	    (self->connection == NULL || g_dbus_connection_is_closed (self->connection))) {
		self->helper_lost = TRUE;
		g_warning ("The document helper stopped%s%s; the document cannot be shown any more",
			   call_error ? ": " : "", call_error ? call_error->message : "");
	}

	if (self->helper_lost && error != NULL && *error == NULL)
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_CLOSED,
				     "The document helper stopped");

	return !self->helper_lost;
}

/*
 * A synchronous call to the helper that returns a reply of @reply_type
 * or %NULL, with an error that the helper cannot fake (see
 * sanitize_remote_error()), and the file descriptors of the reply in
 * @fd_list, if not %NULL.
 */
static GVariant *
call_helper_full (EvSandboxDocument  *self,
		  const gchar        *method,
		  GVariant           *parameters,
		  const gchar        *reply_type,
		  gint                timeout_ms,
		  GUnixFDList       **fd_list,
		  GError            **error)
{
	g_autoptr(GError) local_error = NULL;
	GVariant *reply;

	if (!check_helper (self, NULL, error)) {
		if (parameters != NULL)
			g_variant_unref (g_variant_ref_sink (parameters));
		return NULL;
	}

	reply = g_dbus_connection_call_with_unix_fd_list_sync (self->connection,
							       NULL,
							       EV_SANDBOX_OBJECT_PATH,
							       EV_SANDBOX_INTERFACE,
							       method,
							       parameters,
							       G_VARIANT_TYPE (reply_type),
							       G_DBUS_CALL_FLAGS_NONE,
							       timeout_ms,
							       NULL, fd_list,
							       NULL, &local_error);
	if (reply == NULL) {
		stop_helper_after_error (self, local_error);
		if (!check_helper (self, local_error, error))
			return NULL;
		g_propagate_error (error, sanitize_remote_error (g_steal_pointer (&local_error)));
	}

	return reply;
}

static GVariant *
call_helper (EvSandboxDocument  *self,
	     const gchar        *method,
	     GVariant           *parameters,
	     const gchar        *reply_type,
	     gint                timeout_ms,
	     GError            **error)
{
	return call_helper_full (self, method, parameters, reply_type, timeout_ms, NULL, error);
}

/* The descriptor @handle of a reply, to close, or -1 */
static gint
get_reply_fd (GUnixFDList  *fd_list,
	      gint32        handle,
	      GError      **error)
{
	if (fd_list == NULL || handle < 0 || handle >= g_unix_fd_list_get_length (fd_list)) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
				     "No file descriptor in the reply");
		return -1;
	}

	return g_unix_fd_list_get (fd_list, handle, error);
}

static gint
get_query_timeout (void)
{
	return MIN (render_timeout_ms, QUERY_TIMEOUT_MS);
}

static gchar *
dup_valid_string (GVariant    *dict,
		  const gchar *key)
{
	const gchar *value = NULL;

	if (!g_variant_lookup (dict, key, "&s", &value) || *value == '\0' ||
	    strlen (value) > EV_SANDBOX_MAX_NAME_LENGTH)
		return NULL;

	return g_strdup (value);
}

static gboolean
is_valid_name (const gchar *name)
{
	return name != NULL && *name != '\0' && strlen (name) <= EV_SANDBOX_MAX_NAME_LENGTH;
}

/*
 * The backend is part of the proxy's type, so it cannot change once
 * known: a document that the helper loads with another backend after a
 * password, say, is refused.
 */
static gboolean
parse_backend (EvSandboxDocument *self,
	       GVariant          *dict,
	       GError           **error)
{
	g_autoptr(GVariant) names = NULL;
	const gchar *backend = NULL, *module = NULL;
	gboolean has_security = FALSE;
	EvSandboxCaps caps = 0;

	if (!g_variant_lookup (dict, "backend", "&s", &backend) || !is_valid_name (backend) ||
	    (g_variant_lookup (dict, "module", "&s", &module) && !is_valid_name (module))) {
		g_set_error_literal (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID,
				     "Invalid reply from the document helper");
		return FALSE;
	}

	names = g_variant_lookup_value (dict, "capabilities", G_VARIANT_TYPE_STRING_ARRAY);
	if (names != NULL)
		caps = _ev_sandbox_caps_from_variant (names);
	if ((caps & EV_SANDBOX_CAP_SECURITY) &&
	    !g_variant_lookup (dict, "has-security", "b", &has_security))
		has_security = FALSE;

	if (self->backend != NULL) {
		if (!g_str_equal (self->backend, backend) ||
		    g_strcmp0 (self->module, module) != 0 || self->caps != caps) {
			g_set_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID,
				     "The document helper changed the backend from %s to %s",
				     self->backend, backend);
			return FALSE;
		}
	} else {
		self->backend = g_strdup (backend);
		self->module = g_strdup (module);
		self->caps = caps;
	}
	self->has_security = has_security;

	return TRUE;
}

static gboolean
is_valid_page_size (gdouble width,
		    gdouble height)
{
	return isfinite (width) && isfinite (height) &&
		width >= 0 && height >= 0 &&
		width <= EV_SANDBOX_MAX_COORDINATE && height <= EV_SANDBOX_MAX_COORDINATE;
}

static gchar *
dup_page_label (const gchar *label)
{
	return *label != '\0' && strlen (label) <= EV_SANDBOX_MAX_STRING_LENGTH ?
		g_strdup (label) : NULL;
}

/* As the backends do in-process, for the window to warn about it */
static void
set_missing_fonts (EvSandboxDocument *self,
		   gboolean           missing_fonts)
{
	g_object_set_data (G_OBJECT (self), EV_DOCUMENT_MISSING_FONTS_KEY,
			   GINT_TO_POINTER (missing_fonts));
}

/* The helper is not trusted: check everything before using it */
static gboolean
parse_document_info (EvSandboxDocument *self,
		     GVariant          *info,
		     GError           **error)
{
	g_autoptr(GVariant) sizes = NULL;
	g_autoptr(GVariant) labels = NULL;
	gboolean missing_fonts = FALSE;
	gint32 n_pages;
	gsize i;

	clear_document_data (self);

	if (!parse_backend (self, info, error))
		return FALSE;

	if (!g_variant_lookup (info, "n-pages", "i", &n_pages) ||
	    n_pages < 0 || n_pages > EV_SANDBOX_MAX_PAGES)
		goto invalid;

	/* None after a load without cache: fetched by get_page_info() */
	sizes = g_variant_lookup_value (info, "page-sizes", G_VARIANT_TYPE ("a(dd)"));
	labels = g_variant_lookup_value (info, "page-labels", G_VARIANT_TYPE ("as"));
	if ((sizes != NULL && g_variant_n_children (sizes) != (gsize) n_pages) ||
	    (labels != NULL && (sizes == NULL || g_variant_n_children (labels) != (gsize) n_pages)))
		goto invalid;

	self->n_pages = n_pages;
	self->text_lengths = g_new (TextLength, MAX (n_pages, 1));
	for (i = 0; i < (gsize) n_pages; i++)
		self->text_lengths[i].n_chars = self->text_lengths[i].n_bytes = -1;
	self->page_sizes = g_new0 (gdouble, 2 * (gsize) n_pages);
	for (i = 0; i < (gsize) n_pages; i++) {
		gdouble width = -1, height = -1;

		if (sizes != NULL) {
			g_variant_get_child (sizes, i, "(dd)", &width, &height);
			if (!is_valid_page_size (width, height))
				goto invalid;
		}

		self->page_sizes[2 * i] = width;
		self->page_sizes[2 * i + 1] = height;
	}

	if (labels != NULL || sizes == NULL)
		self->page_labels = g_new0 (gchar *, n_pages + 1);
	for (i = 0; labels != NULL && i < (gsize) n_pages; i++) {
		const gchar *label;

		g_variant_get_child (labels, i, "&s", &label);
		self->page_labels[i] = dup_page_label (label);
	}

	if ((self->caps & EV_SANDBOX_CAP_LINKS) &&
	    !g_variant_lookup (info, "has-links", "b", &self->has_links))
		self->has_links = FALSE;

	if ((self->caps & EV_SANDBOX_CAP_ATTACHMENTS) &&
	    !g_variant_lookup (info, "has-attachments", "b", &self->has_attachments))
		self->has_attachments = FALSE;

	if ((self->caps & EV_SANDBOX_CAP_LAYERS) &&
	    !g_variant_lookup (info, "has-layers", "b", &self->has_layers))
		self->has_layers = FALSE;

	if ((self->caps & EV_SANDBOX_CAP_FIND_SUPPORTED_OPTIONS) &&
	    g_variant_lookup (info, "find-options", "u", &self->find_options))
		self->find_options &= EV_FIND_CASE_SENSITIVE | EV_FIND_WHOLE_WORDS_ONLY;

	if ((self->caps & EV_SANDBOX_CAP_FILE_EXPORTER) &&
	    g_variant_lookup (info, "export-capabilities", "u", &self->export_caps))
		self->export_caps &= (EV_FILE_EXPORTER_CAN_NUMBER_UP << 1) - 1;

	self->info = g_variant_lookup_value (info, "info", G_VARIANT_TYPE_VARDICT);
	self->backend_name = dup_valid_string (info, "backend-name");
	self->backend_version = dup_valid_string (info, "backend-version");
	if (!g_variant_lookup (info, "synctex", "b", &self->synctex))
		self->synctex = FALSE;
	if (!g_variant_lookup (info, "has-synctex", "b", &self->has_synctex))
		self->has_synctex = FALSE;

	g_variant_lookup (info, "missing-fonts", "b", &missing_fonts);
	set_missing_fonts (self, missing_fonts);

	if (!g_variant_lookup (info, "seccomp-mode", "i", &self->seccomp_mode))
		self->seccomp_mode = 0;
	if (!g_variant_lookup (info, "no-new-privs", "b", &self->no_new_privs))
		self->no_new_privs = FALSE;
	if (!g_variant_lookup (info, "landlock", "b", &self->landlock))
		self->landlock = FALSE;
	if (!g_variant_lookup (info, "document-writable", "b", &self->document_writable))
		self->document_writable = FALSE;

	return TRUE;
 invalid:
	clear_document_data (self);
	g_set_error_literal (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID,
			     "Invalid reply from the document helper");
	return FALSE;
}

/* The first load of a typed proxy only completes the one that created it */
static gboolean
consume_preload (EvSandboxDocument *self)
{
	gboolean preloaded = self->preloaded;

	self->preloaded = FALSE;

	return preloaded;
}

/*
 * @synctex_fd, if not -1, is the SyncTeX file named @synctex_name;
 * the caller keeps it.  @directory, if not %NULL, is the document's
 * directory, which the helper can read.
 */
static gboolean
load_fd_with_name (EvSandboxDocument   *self,
		   int                  fd,
		   const gchar         *filename,
		   const gchar         *directory,
		   const gchar         *mime_type,
		   int                  synctex_fd,
		   const gchar         *synctex_name,
		   EvDocumentLoadFlags  flags,
		   GCancellable        *cancellable,
		   GError             **error)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) info = NULL;
	g_autoptr(GError) local_error = NULL;
	GVariantBuilder options;
	gint handle;

	if (mime_type != NULL && !g_utf8_validate (mime_type, -1, NULL)) {
		g_set_error_literal (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID,
				     "Invalid MIME type");
		close (fd);
		return FALSE;
	}

	g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
	if (mime_type != NULL)
		g_variant_builder_add (&options, "{sv}", "mime-type", g_variant_new_string (mime_type));
	g_variant_builder_add (&options, "{sv}", "flags", g_variant_new_uint32 (flags));
	if (directory != NULL)
		g_variant_builder_add (&options, "{sv}", "directory",
				       g_variant_new_bytestring (directory));

	fd_list = g_unix_fd_list_new ();
	handle = g_unix_fd_list_append (fd_list, fd, error);
	if (handle == -1) {
		g_variant_builder_clear (&options);
		close (fd);
		return FALSE;
	}

	if (synctex_fd != -1) {
		gint synctex_handle = g_unix_fd_list_append (fd_list, synctex_fd, NULL);

		if (synctex_handle != -1) {
			g_variant_builder_add (&options, "{sv}", "synctex-fd",
					       g_variant_new_handle (synctex_handle));
			g_variant_builder_add (&options, "{sv}", "synctex-name",
					       g_variant_new_bytestring (synctex_name));
		}
	}

	reply = g_dbus_connection_call_with_unix_fd_list_sync (self->connection,
							       NULL,
							       EV_SANDBOX_OBJECT_PATH,
							       EV_SANDBOX_INTERFACE,
							       "Load",
							       g_variant_new ("(h^aysa{sv})", handle,
									      filename != NULL ? filename : "",
									      self->password != NULL ? self->password : "",
									      &options),
							       G_VARIANT_TYPE ("(a{sv})"),
							       G_DBUS_CALL_FLAGS_NONE,
							       load_timeout_ms,
							       fd_list, NULL,
							       cancellable, &local_error);
	if (reply == NULL) {
		close (fd);
		stop_helper_after_error (self, local_error);
		g_propagate_error (error, sanitize_remote_error (g_steal_pointer (&local_error)));
		return FALSE;
	}

	g_variant_get (reply, "(@a{sv})", &info);
	if (!parse_document_info (self, info, error)) {
		close (fd);
		return FALSE;
	}

	if (self->source_fd != -1)
		close (self->source_fd);
	self->source_fd = fd;

	return TRUE;
}

/*
 * The helper gets a file of its own, read-only: Landlock checks the
 * access when a file is opened, so a writable fd stays writable in the
 * helper; and through a shared one the helper could move the offset of
 * the caller's descriptors.  A read-only fd that cannot be reopened
 * (the file's mode or a security module may refuse it by path) is sent
 * as it is.  Takes ownership of @fd.
 */
static int
reopen_read_only (int           fd,
		  const gchar  *fd_path,
		  GError      **error)
{
	struct stat before, after;
	int flags, new_fd, errsv;

	flags = fcntl (fd, F_GETFL);

	if (fstat (fd, &before) == -1) {
		errsv = errno;
		goto fail;
	}

	new_fd = open (fd_path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	if (new_fd == -1) {
		errsv = errno;
		goto fail;
	}

	if (fstat (new_fd, &after) == -1 ||
	    before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
		close (new_fd);
		errsv = ESTALE;
		goto fail;
	}

	close (fd);
	return new_fd;
 fail:
	if (flags != -1 && (flags & O_ACCMODE) == O_RDONLY) {
		g_debug ("Sandbox: sending the document's descriptor as it is: %s",
			 g_strerror (errsv));
		return fd;
	}

	close (fd);
	g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errsv),
		     "Cannot reopen the document read-only: %s", g_strerror (errsv));
	return -1;
}

static gboolean
ev_sandbox_document_load_fd (EvDocument          *document,
			     int                  fd,
			     EvDocumentLoadFlags  flags,
			     GCancellable        *cancellable,
			     GError             **error)
{
	g_autofree gchar *fd_path = g_strdup_printf ("/proc/self/fd/%d", fd);
	g_autofree gchar *target = g_file_read_link (fd_path, NULL);
	g_autofree gchar *filename = NULL;

	struct stat statbuf;
	int fd_flags;

	if (consume_preload (EV_SANDBOX_DOCUMENT (document))) {
		close (fd);
		return TRUE;
	}

	/* As ev_document_load_fd(), before the helper gets it: a
	 * directory fd would let the helper walk the host file system */
	if (fstat (fd, &statbuf) == -1 || (fd_flags = fcntl (fd, F_GETFL)) == -1) {
		int errsv = errno;

		g_set_error_literal (error, G_FILE_ERROR, g_file_error_from_errno (errsv),
				     g_strerror (errsv));
		close (fd);
		return FALSE;
	}

	if (!S_ISREG (statbuf.st_mode) || (fd_flags & O_ACCMODE) == O_WRONLY) {
		g_set_error_literal (error, G_FILE_ERROR, G_FILE_ERROR_BADF,
				     S_ISREG (statbuf.st_mode) ? "Not a readable file descriptor." :
				     "Not a regular file.");
		close (fd);
		return FALSE;
	}

	if (target != NULL && g_path_is_absolute (target))
		filename = g_path_get_basename (target);

	fd = reopen_read_only (fd, fd_path, error);
	if (fd == -1)
		return FALSE;

	return load_fd_with_name (EV_SANDBOX_DOCUMENT (document), fd, filename, NULL,
				  EV_SANDBOX_DOCUMENT (document)->mime_type, -1, NULL, flags,
				  cancellable, error);
}

/*
 * The SyncTeX file that synctex_scanner_new_with_output_file() finds
 * next to the document at @path: the name of the document without its
 * extension, first quoted if it has spaces (pdfTeX in TeX Live 2008),
 * with ".synctex" or ".synctex.gz".  The parser renames a quoted file;
 * the helper gets it under the unquoted name, @name, which the parser
 * finds as well.
 *
 * Returns: a read-only descriptor of the file, or -1
 */
static int
open_synctex_file (const gchar  *path,
		   gchar       **name)
{
	static const gchar *suffixes[] = { ".synctex", ".synctex.gz" };
	g_autofree gchar *dir = g_path_get_dirname (path);
	g_autofree gchar *stem = g_path_get_basename (path);
	g_autofree gchar *quoted = NULL;
	const gchar *stems[2];
	gchar *dot;
	guint i, j;

	/* Not a leading dot, as the parser */
	dot = strrchr (stem, '.');
	if (dot != NULL && dot != stem)
		*dot = '\0';

	if (strchr (stem, ' ') != NULL && stem[0] != '"' && stem[strlen (stem) - 1] != '"')
		quoted = g_strdup_printf ("\"%s\"", stem);
	stems[0] = quoted;
	stems[1] = stem;

	for (i = 0; i < G_N_ELEMENTS (stems); i++) {
		for (j = 0; stems[i] != NULL && j < G_N_ELEMENTS (suffixes); j++) {
			g_autofree gchar *filename = g_strconcat (stems[i], suffixes[j], NULL);
			g_autofree gchar *synctex_path = g_build_filename (dir, filename, NULL);
			struct stat statbuf;
			int fd;

			fd = open (synctex_path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
			if (fd == -1)
				continue;

			if (fstat (fd, &statbuf) == -1 || !S_ISREG (statbuf.st_mode)) {
				close (fd);
				continue;
			}

			*name = g_strconcat (stem, suffixes[j], NULL);
			return fd;
		}
	}

	return -1;
}

/*
 * A sealed copy in memory of @file, which has no local path (a gvfs
 * location, a resource): the viewer reads it, so that the helper gets
 * neither the URI nor access to the network or the session bus.
 *
 * Returns: the memfd, or -1 with @error set
 */
static int
copy_to_memfd (GFile         *file,
	       GCancellable  *cancellable,
	       GError       **error)
{
	g_autoptr(GFileInputStream) input = NULL;
	g_autoptr(GOutputStream) output = NULL;
	int fd;

	input = g_file_read (file, cancellable, error);
	if (input == NULL)
		return -1;

	fd = _ev_sandbox_memfd_new ("ev-document", error);
	if (fd == -1)
		return -1;

	output = g_unix_output_stream_new (fd, FALSE);
	if (g_output_stream_splice (output, G_INPUT_STREAM (input),
				    G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE |
				    G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET,
				    cancellable, error) == -1 ||
	    !_ev_sandbox_memfd_seal (fd, error)) {
		close (fd);
		return -1;
	}

	return fd;
}

static gboolean
ev_sandbox_document_load_gfile (EvDocument          *document,
				GFile               *file,
				EvDocumentLoadFlags  flags,
				GCancellable        *cancellable,
				GError             **error)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autofree gchar *path = g_file_get_path (file);
	g_autofree gchar *filename = NULL;
	g_autofree gchar *synctex_name = NULL;
	g_autofree gchar *directory = NULL;
	struct stat statbuf;
	int fd, synctex_fd = -1;
	gboolean loaded;

	if (consume_preload (EV_SANDBOX_DOCUMENT (document)))
		return TRUE;

	/* Read by the viewer; the name is only for the type detection */
	if (path == NULL) {
		fd = copy_to_memfd (file, cancellable, error);
		if (fd == -1)
			return FALSE;

		filename = g_file_get_basename (file);

		return load_fd_with_name (self, fd, filename, NULL, NULL, -1, NULL,
					  flags, cancellable, error);
	}

	/* O_NONBLOCK: a FIFO must not block; only regular files are sent,
	 * a directory fd would let the helper walk the host file system */
	fd = open (path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	if (fd == -1) {
		int errsv = errno;

		g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errsv),
			     "%s: %s", path, g_strerror (errsv));
		return FALSE;
	}

	if (fstat (fd, &statbuf) == -1 || !S_ISREG (statbuf.st_mode)) {
		g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_BADF,
			     "%s: not a regular file", path);
		close (fd);
		return FALSE;
	}

	filename = g_path_get_basename (path);

	/* Only the directory exposed when the helper started: a document
	 * elsewhere is loaded without its directory */
	if (self->document_dir != NULL) {
		directory = _ev_sandbox_get_document_dir (path);
		if (g_strcmp0 (directory, self->document_dir) != 0)
			g_clear_pointer (&directory, g_free);
	}

	/* The helper parses it if the backend supports SyncTeX */
	synctex_fd = open_synctex_file (path, &synctex_name);

	loaded = load_fd_with_name (self, fd, filename, directory, NULL,
				    synctex_fd, synctex_name, flags, cancellable, error);
	if (synctex_fd != -1)
		close (synctex_fd);

	return loaded;
}

/* EvDocumentClass::load has no cancellable: use ev_document_load_gfile()
 * or ev_document_load_fd() to be able to cancel */
static gboolean
ev_sandbox_document_load (EvDocument  *document,
			  const char  *uri,
			  GError     **error)
{
	g_autoptr(GFile) file = g_file_new_for_uri (uri);

	return ev_sandbox_document_load_gfile (document, file, EV_DOCUMENT_LOAD_FLAG_NONE,
					       NULL, error);
}

static void
discard_stream (GFileOutputStream *stream)
{
	g_autoptr(GCancellable) cancellable = g_cancellable_new ();

	g_cancellable_cancel (cancellable);
	g_output_stream_close (G_OUTPUT_STREAM (stream), cancellable, NULL);
}

/*
 * Copies @size bytes of @fd, from its start, or up to its end if @size
 * is -1.  pread() leaves alone the file offset, which the helper's
 * descriptor may share.
 */
static gboolean
copy_to_stream (gint            fd,
		goffset         size,
		GOutputStream  *stream,
		GError        **error)
{
	gchar buffer[16384];
	off_t offset = 0;
	gssize n;

	while (size == -1 || offset < size) {
		gsize count = size == -1 ? sizeof (buffer) : MIN ((goffset) sizeof (buffer), size - offset);

		n = pread (fd, buffer, count, offset);
		if (n == -1 && errno == EINTR)
			continue;
		if (n == 0 && size == -1)
			break;
		if (n <= 0) {
			int errsv = n == 0 ? EIO : errno;

			g_set_error_literal (error, G_IO_ERROR, g_io_error_from_errno (errsv),
					     g_strerror (errsv));
			return FALSE;
		}

		if (!g_output_stream_write_all (stream, buffer, n, NULL, NULL, error))
			return FALSE;

		offset += n;
	}

	return TRUE;
}

/* Copies the file that the helper saved, up to the size it has now:
 * the helper can still change its own */
static gboolean
copy_saved_file (gint            fd,
		 GOutputStream  *stream,
		 GError        **error)
{
	struct stat statbuf;

	if (fstat (fd, &statbuf) == -1 || !S_ISREG (statbuf.st_mode) ||
	    statbuf.st_size <= 0 || statbuf.st_size > EV_SANDBOX_MAX_EXPORT_SIZE) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
				     "Invalid saved file");
		return FALSE;
	}

	return copy_to_stream (fd, statbuf.st_size, stream, error);
}

/* The changes that the helper reports as unsaved, and those it never got */
static void
set_modified_from_reply (EvSandboxDocument *self,
			 GVariant          *reply)
{
	gboolean modified;

	g_variant_get_child (reply, g_variant_n_children (reply) - 1, "b", &modified);
	ev_document_set_modified (EV_DOCUMENT (self), modified || self->lost_changes != 0);
}

/* The document has a change of the user that the helper does not */
static void
set_change_lost (EvSandboxDocument *self,
		 ChangeFlags        change)
{
	self->lost_changes |= change;
	ev_document_set_modified (EV_DOCUMENT (self), TRUE);
}

static void
ev_sandbox_document_discard_save (EvDocument *document)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;

	if (self->changed == 0)
		return;

	reply = call_helper (self, "DiscardSave", NULL, "(b)", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed discard of a save failed: %s", error->message);
		return;
	}

	set_modified_from_reply (self, reply);
}

/* Saves the changes made in the helper */
static gboolean
save_changes (EvSandboxDocument  *self,
	      GOutputStream      *stream,
	      GError            **error)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	gboolean copied = FALSE;
	gint32 handle;
	gint fd;

	reply = call_helper_full (self, "Save", NULL, "(hb)", render_timeout_ms, &fd_list, error);
	if (reply == NULL)
		return FALSE;

	g_variant_get (reply, "(hb)", &handle, NULL);
	fd = get_reply_fd (fd_list, handle, error);
	if (fd != -1) {
		copied = copy_saved_file (fd, stream, error) &&
			g_output_stream_close (stream, NULL, error);
		close (fd);
	}

	/* The helper saved: what it saved is unsaved again */
	if (!copied) {
		ev_sandbox_document_discard_save (EV_DOCUMENT (self));
		return FALSE;
	}

	set_modified_from_reply (self, reply);

	return TRUE;
}

/*
 * The viewer writes the copy: the helper never gets write access to
 * the user's files.  Until the document is changed, it has the bytes
 * that the helper loaded; then the helper saves it in its own
 * directory.
 */
static gboolean
ev_sandbox_document_save (EvDocument  *document,
			  const char  *uri,
			  GError     **error)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GFile) file = NULL;
	g_autoptr(GFileOutputStream) stream = NULL;

	if (self->source_fd == -1) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_INITIALIZED,
				     "No document loaded");
		return FALSE;
	}

	if (self->lost_changes != 0) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
				     "Some changes could not be made in the document");
		return FALSE;
	}

	file = g_file_new_for_uri (uri);
	stream = g_file_replace (file, NULL, FALSE, G_FILE_CREATE_NONE, NULL, error);
	if (stream == NULL)
		return FALSE;

	if (self->changed != 0) {
		if (save_changes (self, G_OUTPUT_STREAM (stream), error))
			return TRUE;
	} else if (copy_to_stream (self->source_fd, -1, G_OUTPUT_STREAM (stream), error)) {
		return g_output_stream_close (G_OUTPUT_STREAM (stream), NULL, error);
	}

	discard_stream (stream);
	return FALSE;
}

static gint
ev_sandbox_document_get_n_pages (EvDocument *document)
{
	return EV_SANDBOX_DOCUMENT (document)->n_pages;
}

/*
 * The size and label (nullable) of a valid page.  After a load without
 * cache, they are fetched when first asked for.
 */
static gboolean
get_page_info (EvSandboxDocument  *self,
	       gint                index,
	       gdouble            *width,
	       gdouble            *height,
	       gchar             **label,
	       GError            **error)
{
	g_autoptr(GVariant) reply = NULL;
	const gchar *fetched_label = "";
	gdouble fetched_width = 0, fetched_height = 0;
	gboolean known;

	g_mutex_lock (&self->cache_lock);
	known = self->page_sizes[2 * index] >= 0;
	g_mutex_unlock (&self->cache_lock);

	if (!known) {
		reply = call_helper (self, "GetPageInfo", g_variant_new ("(i)", index),
				     "(dds)", get_query_timeout (), error);
		if (reply == NULL)
			return FALSE;

		g_variant_get (reply, "(dd&s)", &fetched_width, &fetched_height, &fetched_label);
		if (!is_valid_page_size (fetched_width, fetched_height)) {
			g_set_error_literal (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID,
					     "Invalid reply from the document helper");
			return FALSE;
		}
	}

	g_mutex_lock (&self->cache_lock);
	if (self->page_sizes[2 * index] < 0) {
		self->page_sizes[2 * index] = fetched_width;
		self->page_sizes[2 * index + 1] = fetched_height;
		self->page_labels[index] = dup_page_label (fetched_label);
	}
	if (width != NULL)
		*width = self->page_sizes[2 * index];
	if (height != NULL)
		*height = self->page_sizes[2 * index + 1];
	if (label != NULL)
		*label = self->page_labels != NULL ? g_strdup (self->page_labels[index]) : NULL;
	g_mutex_unlock (&self->cache_lock);

	return TRUE;
}

static void
ev_sandbox_document_get_page_size (EvDocument *document,
				   EvPage     *page,
				   double     *width,
				   double     *height)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GError) error = NULL;
	gint index = page->index;

	if (width != NULL)
		*width = 0;
	if (height != NULL)
		*height = 0;
	g_return_if_fail (index >= 0 && index < self->n_pages);

	if (!get_page_info (self, index, width, height, NULL, &error))
		report_failure (self, "Sandboxed size of page %d failed: %s", index, error->message);
}

static gchar *
ev_sandbox_document_get_page_label (EvDocument *document,
				    EvPage     *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GError) error = NULL;
	gchar *label = NULL;

	if (page->index < 0 || page->index >= self->n_pages)
		return NULL;

	if (!get_page_info (self, page->index, NULL, NULL, &label, &error))
		report_failure (self, "Sandboxed label of page %d failed: %s",
				page->index, error->message);

	return label;
}

static EvDocumentInfo *
ev_sandbox_document_get_info (EvDocument *document)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);

	/* Never NULL: EvDocument reads the info of every document */
	return self->info != NULL ? _ev_sandbox_document_info_parse (self->info) : ev_document_info_new ();
}

/* The strings live as long as the document, as in the backends */
static gboolean
ev_sandbox_document_get_backend_info (EvDocument            *document,
				      EvDocumentBackendInfo *info)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);

	if (self->backend_name == NULL)
		return FALSE;

	info->name = self->backend_name;
	info->version = self->backend_version;

	return TRUE;
}

/* Whether the backend supports SyncTeX; the file is the helper's,
 * see sandbox_synctex */
static gboolean
ev_sandbox_document_support_synctex (EvDocument *document)
{
	return EV_SANDBOX_DOCUMENT (document)->synctex;
}

/* EvSandboxSynctex: the helper parses the SyncTeX file (see
 * open_synctex_file()) */
static gboolean
ev_sandbox_document_has_synctex (EvDocument *document)
{
	return EV_SANDBOX_DOCUMENT (document)->has_synctex;
}

static EvSourceLink *
ev_sandbox_document_synctex_backward_search (EvDocument *document,
					     gint        page_index,
					     gfloat      x,
					     gfloat      y)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GError) error = NULL;
	EvSourceLink *link;

	if (!self->has_synctex || page_index < 0 || page_index >= self->n_pages)
		return NULL;

	reply = call_helper (self, "SynctexBackwardSearch",
			     g_variant_new ("(idd)", page_index, (gdouble) x, (gdouble) y),
			     "(a" EV_SANDBOX_SOURCE_LINK_TYPE ")", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed SyncTeX backward search failed: %s",
				error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_SOURCE_LINK_TYPE ")", &value);
	if (!_ev_sandbox_source_link_parse (value, &link, &error))
		report_failure (self, "Sandboxed SyncTeX backward search refused: %s",
				error->message);

	return link;
}

static EvMapping *
ev_sandbox_document_synctex_forward_search (EvDocument   *document,
					    EvSourceLink *link)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GError) error = NULL;
	EvMapping *mapping;

	g_return_val_if_fail (link != NULL && link->filename != NULL, NULL);

	if (!self->has_synctex || strlen (link->filename) > EV_SANDBOX_MAX_STRING_LENGTH)
		return NULL;

	reply = call_helper (self, "SynctexForwardSearch",
			     g_variant_new ("(^ayii)", link->filename, link->line, link->col),
			     "(a" EV_SANDBOX_SYNCTEX_MAPPING_TYPE ")", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed SyncTeX forward search failed: %s",
				error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_SYNCTEX_MAPPING_TYPE ")", &value);
	if (!_ev_sandbox_synctex_mapping_parse (value, self->n_pages, &mapping, &error))
		report_failure (self, "Sandboxed SyncTeX forward search refused: %s",
				error->message);

	return mapping;
}

static const EvSandboxSynctex sandbox_synctex = {
	ev_sandbox_document_has_synctex,
	ev_sandbox_document_synctex_backward_search,
	ev_sandbox_document_synctex_forward_search
};

/*
 * A surface from a "(hiii)" reply.  It must have the size the viewer
 * asked for (give or take rounding), so that the helper cannot make the
 * viewer use more memory than it asked for.
 */
static cairo_surface_t *
surface_from_reply (GVariant     *reply,
		    GUnixFDList  *fd_list,
		    gint          expected_width,
		    gint          expected_height,
		    GError      **error)
{
	cairo_surface_t *surface;
	gint32 handle, width, height, stride;
	gint fd;

	g_variant_get (reply, "(hiii)", &handle, &width, &height, &stride);
	if (width > expected_width + 2 || height > expected_height + 2) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			     "Unexpected surface size %dx%d", width, height);
		return NULL;
	}

	fd = get_reply_fd (fd_list, handle, error);
	if (fd == -1)
		return NULL;

	surface = _ev_sandbox_surface_from_memfd (fd, width, height, stride, error);
	close (fd);

	return surface;
}

static GVariant *
render_context_to_variant (EvRenderContext *rc)
{
	return g_variant_new ("(iidii)", rc->page->index, rc->rotation, rc->scale,
			      rc->target_width, rc->target_height);
}

static cairo_surface_t *
render (EvSandboxDocument *self,
	const gchar       *method,
	GVariant          *parameters,
	EvRenderContext   *rc,
	gboolean           rotated,
	gint               timeout_ms,
	GError           **error)
{
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	gint index = rc->page->index;
	gint expected_width, expected_height;
	gdouble page_width, page_height;

	if (index < 0 || index >= self->n_pages) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid page %d", index);
		g_variant_unref (g_variant_ref_sink (parameters));
		return NULL;
	}

	if (!get_page_info (self, index, &page_width, &page_height, NULL, error)) {
		g_variant_unref (g_variant_ref_sink (parameters));
		return NULL;
	}

	reply = call_helper_full (self, method, parameters, "(hiii)", timeout_ms, &fd_list, error);
	if (reply == NULL)
		return NULL;

	if (rotated)
		ev_render_context_compute_transformed_size (rc, page_width, page_height,
							    &expected_width, &expected_height);
	else
		ev_render_context_compute_scaled_size (rc, page_width, page_height,
						       &expected_width, &expected_height);

	return surface_from_reply (reply, fd_list, expected_width, expected_height, error);
}

/* As the backends' own thumbnails can differ from a rendered page */
static cairo_surface_t *
render_thumbnail (EvDocument      *document,
		  EvRenderContext *rc,
		  gboolean         pixbuf)
{
	g_autoptr(GError) error = NULL;
	cairo_surface_t *surface;

	surface = render (EV_SANDBOX_DOCUMENT (document), "RenderThumbnail",
			  g_variant_new ("(@(iidii)b)", render_context_to_variant (rc), pixbuf),
			  rc, TRUE, render_timeout_ms, &error);
	if (surface == NULL)
		report_failure (EV_SANDBOX_DOCUMENT (document), "Sandboxed thumbnail of page %d failed: %s",
				rc->page->index, error->message);

	return surface;
}

static cairo_surface_t *
ev_sandbox_document_get_thumbnail_surface (EvDocument      *document,
					   EvRenderContext *rc)
{
	return render_thumbnail (document, rc, FALSE);
}

static GdkPixbuf *
ev_sandbox_document_get_thumbnail (EvDocument      *document,
				   EvRenderContext *rc)
{
	cairo_surface_t *surface = render_thumbnail (document, rc, TRUE);
	GdkPixbuf *pixbuf;

	if (surface == NULL)
		return NULL;

	pixbuf = ev_document_misc_pixbuf_from_surface (surface);
	cairo_surface_destroy (surface);

	return pixbuf;
}

static cairo_surface_t *
ev_sandbox_document_render (EvDocument      *document,
			    EvRenderContext *rc)
{
	g_autoptr(GError) error = NULL;
	cairo_surface_t *surface;

	surface = render (EV_SANDBOX_DOCUMENT (document), "RenderPage",
			  render_context_to_variant (rc), rc, TRUE, render_timeout_ms, &error);
	if (surface == NULL)
		report_failure (EV_SANDBOX_DOCUMENT (document), "Sandboxed rendering of page %d failed: %s",
				rc->page->index, error->message);

	return surface;
}

/*
 * Whether @n_chars and @n_bytes agree with the text of page @index that
 * callers already got: libview indexes the text layout and the text's
 * log attributes with the same offsets, and its attributes with the
 * same bytes.
 */
static gboolean
check_text_length (EvSandboxDocument *self,
		   gint               index,
		   glong              n_chars,
		   gsize              n_bytes)
{
	gboolean valid = FALSE;

	g_mutex_lock (&self->cache_lock);
	if (self->text_lengths != NULL && index >= 0 && index < self->n_pages) {
		TextLength *length = &self->text_lengths[index];

		if (length->n_chars == -1) {
			length->n_chars = n_chars;
			length->n_bytes = n_bytes;
		}
		valid = length->n_chars == n_chars && length->n_bytes == (gint) n_bytes;
	}
	g_mutex_unlock (&self->cache_lock);

	return valid;
}

static gboolean
lookup_text_length (EvSandboxDocument *self,
		    gint               index,
		    TextLength        *length)
{
	g_mutex_lock (&self->cache_lock);
	if (self->text_lengths != NULL && index >= 0 && index < self->n_pages)
		*length = self->text_lengths[index];
	else
		length->n_chars = length->n_bytes = -1;
	g_mutex_unlock (&self->cache_lock);

	return length->n_chars != -1;
}

static gchar *
ev_sandbox_document_text_get_text (EvDocumentText *document_text,
				   EvPage         *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_text);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *text;
	gsize length;

	reply = call_helper (self, "GetPageText", g_variant_new ("(i)", page->index),
			     "(s)", render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed text extraction of page %d failed: %s",
				page->index, error->message);
		return NULL;
	}

	/* GVariant already guarantees valid UTF-8 */
	g_variant_get (reply, "(&s)", &text);
	length = strlen (text);
	if (length > EV_SANDBOX_MAX_TEXT_LENGTH) {
		report_failure (self, "Sandboxed text of page %d refused: too long", page->index);
		return NULL;
	}

	if (!check_text_length (self, page->index, g_utf8_strlen (text, length), length)) {
		report_failure (self, "Sandboxed text of page %d refused: it changed", page->index);
		return NULL;
	}

	return g_strndup (text, length);
}

/* Gets the text first if callers did not */
static gboolean
get_text_length (EvSandboxDocument *self,
		 EvPage            *page,
		 TextLength        *length)
{
	if (!lookup_text_length (self, page->index, length))
		g_free (ev_sandbox_document_text_get_text (EV_DOCUMENT_TEXT (self), page));

	return lookup_text_length (self, page->index, length);
}

/*
 * One rectangle per character of the page's text, or fewer: poppler gives
 * none for the marks that it adds around right-to-left text. Never more,
 * nor an empty layout, as callers use the rectangles' indices as offsets
 * in the text, and the find sidebar reads the first one.
 */
static gboolean
ev_sandbox_document_text_get_text_layout (EvDocumentText  *document_text,
					  EvPage          *page,
					  EvRectangle    **areas,
					  guint           *n_areas)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_text);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GError) error = NULL;
	TextLength length;
	gboolean result;

	*areas = NULL;
	*n_areas = 0;

	/* As poppler, which fails when the page has no text */
	if (!get_text_length (self, page, &length) || length.n_chars == 0)
		return FALSE;

	reply = call_helper (self, "GetTextLayout", g_variant_new ("(i)", page->index),
			     "(b" EV_SANDBOX_RECTANGLES_TYPE ")", render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed text layout of page %d failed: %s",
				page->index, error->message);
		return FALSE;
	}

	g_variant_get (reply, "(b@" EV_SANDBOX_RECTANGLES_TYPE ")", &result, &value);
	if (!result)
		return FALSE;

	if (!_ev_sandbox_rectangles_parse (value, areas, n_areas, &error)) {
		report_failure (self, "Sandboxed text layout of page %d refused: %s",
				page->index, error->message);
		return FALSE;
	}

	if (*n_areas == 0 || *n_areas > (guint) length.n_chars) {
		report_failure (self, "Sandboxed text layout of page %d refused: %u rectangles for %d characters",
				page->index, *n_areas, length.n_chars);
		g_clear_pointer (areas, g_free);
		*n_areas = 0;
		return FALSE;
	}

	return TRUE;
}

static cairo_region_t *
ev_sandbox_document_text_get_text_mapping (EvDocumentText *document_text,
					   EvPage         *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_text);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) region_value = NULL;
	g_autoptr(GError) error = NULL;
	cairo_region_t *region;

	reply = call_helper (self, "GetTextMapping", g_variant_new ("(i)", page->index),
			     "(a" EV_SANDBOX_REGION_TYPE ")", render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed text mapping of page %d failed: %s",
				page->index, error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_REGION_TYPE ")", &value);
	if (!_ev_sandbox_optional_get (value, &region_value, &error) ||
	    (region_value != NULL &&
	     (region = _ev_sandbox_region_parse (region_value, &error)) == NULL)) {
		report_failure (self, "Sandboxed text mapping of page %d refused: %s",
				page->index, error->message);
		return NULL;
	}

	return region_value != NULL ? region : NULL;
}

static PangoAttrList *
ev_sandbox_document_text_get_text_attrs (EvDocumentText *document_text,
					 EvPage         *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_text);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) attrs_value = NULL;
	g_autoptr(GError) error = NULL;
	PangoAttrList *attrs;
	TextLength length;

	if (!get_text_length (self, page, &length))
		return NULL;

	reply = call_helper (self, "GetTextAttrs", g_variant_new ("(i)", page->index),
			     "(aa" EV_SANDBOX_TEXT_ATTR_TYPE ")", render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed text attributes of page %d failed: %s",
				page->index, error->message);
		return NULL;
	}

	g_variant_get (reply, "(@aa" EV_SANDBOX_TEXT_ATTR_TYPE ")", &value);
	if (!_ev_sandbox_optional_get (value, &attrs_value, &error) ||
	    (attrs_value != NULL &&
	     (attrs = _ev_sandbox_text_attrs_parse (attrs_value, length.n_bytes, &error)) == NULL)) {
		report_failure (self, "Sandboxed text attributes of page %d refused: %s",
				page->index, error->message);
		return NULL;
	}

	return attrs_value != NULL ? attrs : NULL;
}

/* Selections: called from the main thread, when drawing and copying */

static void
copy_surface_data (cairo_surface_t *source,
		   cairo_surface_t *destination)
{
	gint height = cairo_image_surface_get_height (source);
	gint source_stride = cairo_image_surface_get_stride (source);
	gint destination_stride = cairo_image_surface_get_stride (destination);
	gint row_size = MIN (source_stride, destination_stride);
	const guchar *source_data;
	guchar *destination_data;
	gint y;

	cairo_surface_flush (source);
	cairo_surface_flush (destination);
	source_data = cairo_image_surface_get_data (source);
	destination_data = cairo_image_surface_get_data (destination);
	for (y = 0; y < height; y++)
		memcpy (destination_data + y * destination_stride,
			source_data + y * source_stride, row_size);
	cairo_surface_mark_dirty (destination);
}

/*
 * The protocol sends colours as 16-bit channels, as the GTK 3 API has
 * them; the backends convert GdkRGBA the same way, in single precision
 * (alpha is not used).
 */
static guint16
color_channel (float value)
{
	return (guint16) (CLAMP (value, 0.f, 1.f) * 65535);
}

/* As the backends do, a surface given by the caller is drawn into */
static void
ev_sandbox_document_selection_render_selection (EvSelection      *selection,
						EvRenderContext  *rc,
						cairo_surface_t **surface,
						EvRectangle      *points,
						EvRectangle      *old_points,
						EvSelectionStyle  style,
						GdkRGBA          *text,
						GdkRGBA          *base)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (selection);
	g_autoptr(GError) error = NULL;
	cairo_surface_t *rendered;
	GVariant *old_value;

	old_value = _ev_sandbox_optional_new (EV_SANDBOX_RECTANGLE_TYPE,
					      old_points != NULL ? g_variant_new (EV_SANDBOX_RECTANGLE_TYPE,
										  old_points->x1, old_points->y1,
										  old_points->x2, old_points->y2) : NULL);
	rendered = render (self, "RenderSelection",
			   g_variant_new ("(@(iidii)(dddd)@a(dddd)u(qqq)(qqq))",
					  render_context_to_variant (rc),
					  points->x1, points->y1, points->x2, points->y2,
					  old_value, (guint32) style,
					  color_channel (text->red), color_channel (text->green),
					  color_channel (text->blue),
					  color_channel (base->red), color_channel (base->green),
					  color_channel (base->blue)),
			   rc, FALSE, get_query_timeout (), &error);
	if (rendered == NULL) {
		gint width = 0, height = 0;
		gdouble page_width, page_height;

		report_failure (self, "Sandboxed selection of page %d failed: %s",
				rc->page->index, error->message);

		/* libview expects a surface, as poppler always gives: an
		 * empty selection */
		if (rc->page->index >= 0 && rc->page->index < self->n_pages &&
		    get_page_info (self, rc->page->index, &page_width, &page_height, NULL, NULL))
			ev_render_context_compute_scaled_size (rc, page_width, page_height,
							       &width, &height);
		rendered = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
	}

	if (*surface != NULL &&
	    cairo_surface_get_type (*surface) == CAIRO_SURFACE_TYPE_IMAGE &&
	    cairo_image_surface_get_format (*surface) == CAIRO_FORMAT_ARGB32 &&
	    cairo_image_surface_get_width (*surface) == cairo_image_surface_get_width (rendered) &&
	    cairo_image_surface_get_height (*surface) == cairo_image_surface_get_height (rendered)) {
		copy_surface_data (rendered, *surface);
		cairo_surface_destroy (rendered);
		return;
	}

	if (*surface != NULL)
		cairo_surface_destroy (*surface);
	*surface = rendered;
}

static gchar *
ev_sandbox_document_selection_get_selected_text (EvSelection      *selection,
						 EvPage           *page,
						 EvSelectionStyle  style,
						 EvRectangle      *points)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (selection);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *text;
	gsize length;

	reply = call_helper (self, "GetSelectedText",
			     g_variant_new ("(iu(dddd))", page->index, (guint32) style,
					    points->x1, points->y1, points->x2, points->y2),
			     "(s)", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed selected text of page %d failed: %s",
				page->index, error->message);
		return NULL;
	}

	g_variant_get (reply, "(&s)", &text);
	length = strlen (text);
	if (length > EV_SANDBOX_MAX_TEXT_LENGTH) {
		report_failure (self, "Sandboxed selected text of page %d refused: too long", page->index);
		return NULL;
	}

	return g_strndup (text, length);
}

/* libview expects a region, as poppler always gives */
static cairo_region_t *
ev_sandbox_document_selection_get_selection_region (EvSelection      *selection,
						    EvRenderContext  *rc,
						    EvSelectionStyle  style,
						    EvRectangle      *points)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (selection);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) region_value = NULL;
	g_autoptr(GError) error = NULL;
	cairo_region_t *region;

	if (!(self->caps & EV_SANDBOX_CAP_SELECTION_REGION))
		return cairo_region_create ();

	reply = call_helper (self, "GetSelectionRegion",
			     g_variant_new ("(@(iidii)u(dddd))", render_context_to_variant (rc),
					    (guint32) style,
					    points->x1, points->y1, points->x2, points->y2),
			     "(a" EV_SANDBOX_REGION_TYPE ")", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed selection region of page %d failed: %s",
				rc->page->index, error->message);
		return cairo_region_create ();
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_REGION_TYPE ")", &value);
	if (!_ev_sandbox_optional_get (value, &region_value, &error) ||
	    (region_value != NULL &&
	     (region = _ev_sandbox_region_parse (region_value, &error)) == NULL)) {
		report_failure (self, "Sandboxed selection region of page %d refused: %s",
				rc->page->index, error->message);
		return cairo_region_create ();
	}

	return region_value != NULL ? region : cairo_region_create ();
}

static void
ev_sandbox_document_selection_iface_init (gpointer g_iface,
					  gpointer data)
{
	EvSelectionInterface *iface = g_iface;
	EvSandboxCaps caps = GPOINTER_TO_UINT (data);

	if (caps & EV_SANDBOX_CAP_SELECTION_RENDER)
		iface->render_selection = ev_sandbox_document_selection_render_selection;
	iface->get_selected_text = ev_sandbox_document_selection_get_selected_text;
	iface->get_selection_region = ev_sandbox_document_selection_get_selection_region;
}

static gboolean
ev_sandbox_document_links_has_document_links (EvDocumentLinks *document_links)
{
	return EV_SANDBOX_DOCUMENT (document_links)->has_links;
}

static void
remember_named_page (const gchar *name,
		     gint         page,
		     gpointer     user_data)
{
	EvSandboxDocument *self = user_data;

	g_mutex_lock (&self->cache_lock);
	if (g_hash_table_size (self->named_pages) < MAX_NAMED_PAGES)
		g_hash_table_insert (self->named_pages, g_strdup (name), GINT_TO_POINTER (page));
	g_mutex_unlock (&self->cache_lock);
}

static GListModel *
new_empty_links_model (void)
{
	return G_LIST_MODEL (g_list_store_new (EV_TYPE_OUTLINE_ITEM));
}

/* Callers do not expect NULL when has_document_links() is TRUE */
static GListModel *
ev_sandbox_document_links_get_links_model (EvDocumentLinks *document_links)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_links);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) outline = NULL;
	g_autoptr(GError) error = NULL;
	GListModel *model;

	reply = call_helper (self, "GetLinksModel", NULL,
			     "(aa" EV_SANDBOX_OUTLINE_ITEM_TYPE ")",
			     render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed outline failed: %s", error->message);
		return new_empty_links_model ();
	}

	g_variant_get (reply, "(@aa" EV_SANDBOX_OUTLINE_ITEM_TYPE ")", &outline);
	model = _ev_sandbox_links_model_parse (outline, self->n_pages,
					       (self->caps & EV_SANDBOX_CAP_LAYERS) != 0,
					       remember_named_page, self, &error);
	if (model == NULL && error != NULL) {
		report_failure (self, "Sandboxed outline refused: %s", error->message);
		return new_empty_links_model ();
	}

	return model;
}

static EvMappingList *
ev_sandbox_document_links_get_links (EvDocumentLinks *document_links,
				     EvPage          *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_links);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) links = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *mapping_list;

	reply = call_helper (self, "GetLinks", g_variant_new ("(i)", page->index),
			     "(a" EV_SANDBOX_LINK_MAPPING_TYPE ")",
			     render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed links of page %d failed: %s", page->index, error->message);
		return ev_mapping_list_new (page->index, NULL, g_object_unref);
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_LINK_MAPPING_TYPE ")", &links);
	mapping_list = _ev_sandbox_link_mapping_parse (links, page->index, self->n_pages,
						       (self->caps & EV_SANDBOX_CAP_LAYERS) != 0, &error);
	if (mapping_list == NULL) {
		report_failure (self, "Sandboxed links of page %d refused: %s", page->index, error->message);
		return ev_mapping_list_new (page->index, NULL, g_object_unref);
	}

	return mapping_list;
}

static gboolean
is_valid_link_name (const gchar *link_name)
{
	return link_name != NULL && strlen (link_name) <= EV_SANDBOX_MAX_STRING_LENGTH;
}

static EvLinkDest *
ev_sandbox_document_links_find_link_dest (EvDocumentLinks *document_links,
					  const gchar     *link_name)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_links);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GVariant) dest_value = NULL;
	g_autoptr(GError) error = NULL;
	EvLinkDest *dest;

	if (!is_valid_link_name (link_name))
		return NULL;

	reply = call_helper (self, "FindLinkDest",
			     g_variant_new ("(@ay)", g_variant_new_bytestring (link_name)),
			     "(a" EV_SANDBOX_LINK_DEST_TYPE ")",
			     get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed link destination failed: %s", error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_LINK_DEST_TYPE ")", &value);
	if (!_ev_sandbox_optional_get (value, &dest_value, &error)) {
		report_failure (self, "Sandboxed link destination refused: %s", error->message);
		return NULL;
	}
	if (dest_value == NULL)
		return NULL;

	dest = _ev_sandbox_link_dest_parse (dest_value, self->n_pages, &error);
	if (dest == NULL)
		report_failure (self, "Sandboxed link destination refused: %s", error->message);

	return dest;
}

static gint
ev_sandbox_document_links_find_link_page (EvDocumentLinks *document_links,
					  const gchar     *link_name)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_links);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	gpointer cached;
	gint32 page;
	gboolean found;

	if (!is_valid_link_name (link_name))
		return -1;

	g_mutex_lock (&self->cache_lock);
	found = g_hash_table_lookup_extended (self->named_pages, link_name, NULL, &cached);
	g_mutex_unlock (&self->cache_lock);
	if (found)
		return GPOINTER_TO_INT (cached);

	reply = call_helper (self, "FindLinkPage",
			     g_variant_new ("(@ay)", g_variant_new_bytestring (link_name)),
			     "(i)", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed link page failed: %s", error->message);
		return -1;
	}

	g_variant_get (reply, "(i)", &page);
	if (page < -1 || page >= self->n_pages) {
		report_failure (self, "Sandboxed link page refused: %d", page);
		return -1;
	}

	remember_named_page (link_name, page, self);

	return page;
}

static void
ev_sandbox_document_links_iface_init (gpointer g_iface,
				      gpointer data)
{
	EvDocumentLinksInterface *iface = g_iface;

	iface->has_document_links = ev_sandbox_document_links_has_document_links;
	iface->get_links_model = ev_sandbox_document_links_get_links_model;
	iface->get_links = ev_sandbox_document_links_get_links;
	iface->find_link_dest = ev_sandbox_document_links_find_link_dest;
	iface->find_link_page = ev_sandbox_document_links_find_link_page;
}

static gboolean
ev_sandbox_document_attachments_has_attachments (EvDocumentAttachments *document_attachments)
{
	return EV_SANDBOX_DOCUMENT (document_attachments)->has_attachments;
}

static GList *
ev_sandbox_document_attachments_get_attachments (EvDocumentAttachments *document_attachments)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_attachments);
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) list = NULL;
	g_autoptr(GError) error = NULL;
	GList *attachments = NULL;
	gint32 handle;
	gint fd;

	reply = call_helper_full (self, "GetAttachments", NULL,
				  "(a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
				  render_timeout_ms, &fd_list, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed attachments failed: %s", error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_ATTACHMENT_TYPE "h)", &list, &handle);
	fd = get_reply_fd (fd_list, handle, &error);
	if (fd != -1) {
		_ev_sandbox_attachments_parse (list, fd, &attachments, &error);
		close (fd);
	}
	if (error != NULL)
		report_failure (self, "Sandboxed attachments refused: %s", error->message);

	return attachments;
}

static void
ev_sandbox_document_attachments_iface_init (gpointer g_iface,
					    gpointer data)
{
	EvDocumentAttachmentsInterface *iface = g_iface;

	iface->has_attachments = ev_sandbox_document_attachments_has_attachments;
	iface->get_attachments = ev_sandbox_document_attachments_get_attachments;
}

static EvMappingList *
ev_sandbox_document_images_get_image_mapping (EvDocumentImages *document_images,
					      EvPage           *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_images);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) images = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *mapping_list;

	reply = call_helper (self, "GetImageMapping", g_variant_new ("(i)", page->index),
			     "(a" EV_SANDBOX_IMAGE_MAPPING_TYPE ")",
			     render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed images of page %d failed: %s", page->index, error->message);
		return ev_mapping_list_new (page->index, NULL, g_object_unref);
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_IMAGE_MAPPING_TYPE ")", &images);
	mapping_list = _ev_sandbox_image_mapping_parse (images, page->index, &error);
	if (mapping_list == NULL) {
		report_failure (self, "Sandboxed images of page %d refused: %s", page->index, error->message);
		return ev_mapping_list_new (page->index, NULL, g_object_unref);
	}

	return mapping_list;
}

static GdkPixbuf *
ev_sandbox_document_images_get_image (EvDocumentImages *document_images,
				      EvImage          *image)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_images);
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	GdkPixbuf *pixbuf = NULL;
	gboolean has_alpha;
	gint32 handle, width, height, rowstride;
	gint fd;

	reply = call_helper_full (self, "GetImage",
				  g_variant_new ("(ii)", ev_image_get_page (image), ev_image_get_id (image)),
				  "(hbiii)", render_timeout_ms, &fd_list, &error);
	/* As the backends, silent for an image they do not have */
	if (reply == NULL) {
		if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
			report_failure (self, "Sandboxed image failed: %s", error->message);
		return NULL;
	}

	g_variant_get (reply, "(hbiii)", &handle, &has_alpha, &width, &height, &rowstride);
	fd = get_reply_fd (fd_list, handle, &error);
	if (fd != -1) {
		pixbuf = _ev_sandbox_pixbuf_from_memfd (fd, has_alpha, width, height, rowstride, &error);
		close (fd);
	}
	if (pixbuf == NULL)
		report_failure (self, "Sandboxed image refused: %s", error->message);

	return pixbuf;
}

static void
ev_sandbox_document_images_iface_init (gpointer g_iface,
				       gpointer data)
{
	EvDocumentImagesInterface *iface = g_iface;

	iface->get_image_mapping = ev_sandbox_document_images_get_image_mapping;
	iface->get_image = ev_sandbox_document_images_get_image;
}

static gboolean
ev_sandbox_document_layers_has_layers (EvDocumentLayers *document_layers)
{
	return EV_SANDBOX_DOCUMENT (document_layers)->has_layers;
}

static GListModel *
ev_sandbox_document_layers_get_layers (EvDocumentLayers *document_layers)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_layers);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) layers = NULL;
	g_autoptr(GError) error = NULL;
	GListModel *model;

	reply = call_helper (self, "GetLayers", NULL,
			     "(aa" EV_SANDBOX_LAYER_ITEM_TYPE ")",
			     render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed layers failed: %s", error->message);
		return NULL;
	}

	g_variant_get (reply, "(@aa" EV_SANDBOX_LAYER_ITEM_TYPE ")", &layers);
	model = _ev_sandbox_layers_model_parse (layers, &error);
	if (error != NULL)
		report_failure (self, "Sandboxed layers refused: %s", error->message);

	return model;
}

/* Only layers that came from the helper have a handle */
static GVariant *
call_layer_method (EvSandboxDocument *self,
		   const gchar       *method,
		   EvLayer           *layer,
		   const gchar       *reply_type)
{
	g_autoptr(GError) error = NULL;
	gint32 handle = _ev_sandbox_layer_get_handle (layer);
	GVariant *reply;

	if (handle == -1) {
		g_warning ("Layer not from the document helper");
		return NULL;
	}

	reply = call_helper (self, method, g_variant_new ("(i)", handle), reply_type,
			     get_query_timeout (), &error);
	if (reply == NULL)
		report_failure (self, "Sandboxed %s failed: %s", method, error->message);

	return reply;
}

static void
ev_sandbox_document_layers_show_layer (EvDocumentLayers *document_layers,
				       EvLayer          *layer)
{
	g_autoptr(GVariant) reply = NULL;

	reply = call_layer_method (EV_SANDBOX_DOCUMENT (document_layers), "ShowLayer", layer, "()");
}

static void
ev_sandbox_document_layers_hide_layer (EvDocumentLayers *document_layers,
				       EvLayer          *layer)
{
	g_autoptr(GVariant) reply = NULL;

	reply = call_layer_method (EV_SANDBOX_DOCUMENT (document_layers), "HideLayer", layer, "()");
}

static gboolean
ev_sandbox_document_layers_layer_is_visible (EvDocumentLayers *document_layers,
					     EvLayer          *layer)
{
	g_autoptr(GVariant) reply = NULL;
	gboolean visible = FALSE;

	reply = call_layer_method (EV_SANDBOX_DOCUMENT (document_layers), "IsLayerVisible", layer, "(b)");
	if (reply != NULL)
		g_variant_get (reply, "(b)", &visible);

	return visible;
}

static void
ev_sandbox_document_layers_iface_init (gpointer g_iface,
				       gpointer data)
{
	EvDocumentLayersInterface *iface = g_iface;

	iface->has_layers = ev_sandbox_document_layers_has_layers;
	iface->get_layers = ev_sandbox_document_layers_get_layers;
	iface->show_layer = ev_sandbox_document_layers_show_layer;
	iface->hide_layer = ev_sandbox_document_layers_hide_layer;
	iface->layer_is_visible = ev_sandbox_document_layers_layer_is_visible;
}

static void
ev_sandbox_document_fonts_scan (EvDocumentFonts *document_fonts)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_fonts);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;

	reply = call_helper (self, "ScanFonts", NULL, "()", render_timeout_ms, &error);
	if (reply == NULL)
		report_failure (self, "Sandboxed fonts scan failed: %s", error->message);
}

static GListModel *
ev_sandbox_document_fonts_get_fonts (EvDocumentFonts *document_fonts)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_fonts);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) maybe = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GError) error = NULL;
	GListModel *fonts = NULL;

	reply = call_helper (self, "GetFonts", NULL, "(aa" EV_SANDBOX_FONT_TYPE ")",
			     render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed fonts failed: %s", error->message);
		return NULL;
	}

	g_variant_get (reply, "(@aa" EV_SANDBOX_FONT_TYPE ")", &maybe);
	if (_ev_sandbox_optional_get (maybe, &value, &error) && value != NULL)
		fonts = _ev_sandbox_fonts_parse (value, &error);
	if (error != NULL)
		report_failure (self, "Sandboxed fonts refused: %s", error->message);

	return fonts;
}

static const gchar *
ev_sandbox_document_fonts_get_fonts_summary (EvDocumentFonts *document_fonts)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_fonts);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) maybe = NULL;
	g_autoptr(GVariant) value = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *summary;
	gchar *kept;

	reply = call_helper (self, "GetFontsSummary", NULL, "(as)", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed fonts summary failed: %s", error->message);
		return NULL;
	}

	g_variant_get (reply, "(@as)", &maybe);
	if (!_ev_sandbox_optional_get (maybe, &value, &error)) {
		report_failure (self, "Sandboxed fonts summary refused: %s", error->message);
		return NULL;
	}
	if (value == NULL)
		return NULL;

	summary = g_variant_get_string (value, NULL);
	if (strlen (summary) > EV_SANDBOX_MAX_STRING_LENGTH) {
		report_failure (self, "Sandboxed fonts summary refused: too long");
		return NULL;
	}

	g_mutex_lock (&self->cache_lock);
	kept = g_hash_table_lookup (self->fonts_summaries, summary);
	if (kept == NULL && g_hash_table_size (self->fonts_summaries) < MAX_FONTS_SUMMARIES) {
		kept = g_strdup (summary);
		g_hash_table_add (self->fonts_summaries, kept);
	}
	g_mutex_unlock (&self->cache_lock);

	if (kept == NULL)
		report_failure (self, "Sandboxed fonts summary refused: too many summaries");

	return kept;
}

static void
ev_sandbox_document_fonts_iface_init (gpointer g_iface,
				      gpointer data)
{
	EvDocumentFontsInterface *iface = g_iface;

	iface->scan = ev_sandbox_document_fonts_scan;
	iface->get_fonts = ev_sandbox_document_fonts_get_fonts;
	iface->get_fonts_summary = ev_sandbox_document_fonts_get_fonts_summary;
}

static void
page_transition_free (gpointer data)
{
	PageTransition *transition = data;

	g_clear_pointer (&transition->effect, g_variant_unref);
	g_free (transition);
}

/* From the helper, or the cache: FALSE if the helper failed */
static gboolean
get_page_transition (EvSandboxDocument  *self,
		     gint                page,
		     gdouble            *duration,
		     GVariant          **effect)
{
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) dict = NULL;
	g_autoptr(EvTransitionEffect) checked = NULL;
	g_autoptr(GError) error = NULL;
	PageTransition *transition;
	gdouble value;

	if (page < 0 || page >= self->n_pages)
		return FALSE;

	g_mutex_lock (&self->cache_lock);
	transition = g_hash_table_lookup (self->transitions, GINT_TO_POINTER (page));
	if (transition != NULL) {
		*duration = transition->duration;
		*effect = transition->effect != NULL ? g_variant_ref (transition->effect) : NULL;
	}
	g_mutex_unlock (&self->cache_lock);
	if (transition != NULL)
		return TRUE;

	reply = call_helper (self, "GetPageTransition", g_variant_new ("(i)", page),
			     "(da{sv})", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed transition of page %d failed: %s", page, error->message);
		return FALSE;
	}

	g_variant_get (reply, "(d@a{sv})", &value, &dict);
	transition = g_new0 (PageTransition, 1);
	transition->duration = _ev_sandbox_page_duration_parse (value, &error);
	if (error != NULL) {
		report_failure (self, "Sandboxed duration of page %d refused: %s", page, error->message);
		g_clear_error (&error);
	}

	checked = _ev_sandbox_transition_effect_parse (dict, &error);
	if (checked != NULL)
		transition->effect = g_variant_ref (dict);
	else
		report_failure (self, "Sandboxed transition of page %d refused: %s", page, error->message);

	*duration = transition->duration;
	*effect = transition->effect != NULL ? g_variant_ref (transition->effect) : NULL;

	g_mutex_lock (&self->cache_lock);
	g_hash_table_replace (self->transitions, GINT_TO_POINTER (page), transition);
	g_mutex_unlock (&self->cache_lock);

	return TRUE;
}

static gdouble
ev_sandbox_document_transition_get_page_duration (EvDocumentTransition *document_transition,
						  gint                  page)
{
	g_autoptr(GVariant) effect = NULL;
	gdouble duration;

	if (!get_page_transition (EV_SANDBOX_DOCUMENT (document_transition), page, &duration, &effect))
		return -1;

	return duration;
}

static EvTransitionEffect *
ev_sandbox_document_transition_get_effect (EvDocumentTransition *document_transition,
					   gint                  page)
{
	g_autoptr(GVariant) effect = NULL;
	gdouble duration;

	if (!get_page_transition (EV_SANDBOX_DOCUMENT (document_transition), page, &duration, &effect) ||
	    effect == NULL)
		return NULL;

	return _ev_sandbox_transition_effect_parse (effect, NULL);
}

static void
ev_sandbox_document_transition_iface_init (gpointer g_iface,
					   gpointer data)
{
	EvDocumentTransitionInterface *iface = g_iface;

	iface->get_page_duration = ev_sandbox_document_transition_get_page_duration;
	iface->get_effect = ev_sandbox_document_transition_get_effect;
}

static GList *
ev_sandbox_document_find_find_text (EvDocumentFind *document_find,
				    EvPage         *page,
				    const gchar    *text,
				    EvFindOptions   options)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_find);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) results = NULL;
	g_autoptr(GError) error = NULL;
	GList *list = NULL;
	gsize i, n;

	if (text == NULL || *text == '\0' || strlen (text) > EV_SANDBOX_MAX_STRING_LENGTH ||
	    !g_utf8_validate (text, -1, NULL))
		return NULL;

	reply = call_helper (self, "FindText",
			     g_variant_new ("(isuu)", page->index, text, (guint32) options,
					    (guint32) EV_SANDBOX_FIND_TEXT_EXTENDED),
			     "(a" EV_SANDBOX_FIND_RESULT_TYPE ")",
			     render_timeout_ms, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed search in page %d failed: %s", page->index, error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_FIND_RESULT_TYPE ")", &results);
	n = g_variant_n_children (results);
	if (n > EV_SANDBOX_MAX_LIST_LENGTH) {
		report_failure (self, "Sandboxed search in page %d: too many results", page->index);
		return NULL;
	}

	for (i = 0; i < n; i++) {
		g_autoptr(GVariant) child = g_variant_get_child_value (results, i);
		g_autoptr(GVariant) area = NULL;
		EvRectangle rectangle;
		EvFindRectangle *r;
		gboolean next_line, after_hyphen;

		g_variant_get (child, "(@" EV_SANDBOX_RECTANGLE_TYPE "bb)", &area, &next_line, &after_hyphen);
		if (!_ev_sandbox_rectangle_parse (area, &rectangle, &error)) {
			report_failure (self, "Sandboxed search in page %d refused: %s",
					page->index, error->message);
			g_list_free_full (list, (GDestroyNotify) ev_find_rectangle_free);
			return NULL;
		}

		r = ev_find_rectangle_new ();
		r->x1 = rectangle.x1;
		r->y1 = rectangle.y1;
		r->x2 = rectangle.x2;
		r->y2 = rectangle.y2;
		r->next_line = next_line != FALSE;
		r->after_hyphen = after_hyphen != FALSE;
		list = g_list_prepend (list, r);
	}

	/* libview reads the second part of a match that goes on to the
	 * next line */
	if (list != NULL && ((EvFindRectangle *) list->data)->next_line) {
		report_failure (self, "Sandboxed search in page %d refused: incomplete last match",
				page->index);
		g_list_free_full (list, (GDestroyNotify) ev_find_rectangle_free);
		return NULL;
	}

	return g_list_reverse (list);
}

static EvFindOptions
ev_sandbox_document_find_get_supported_options (EvDocumentFind *document_find)
{
	return EV_SANDBOX_DOCUMENT (document_find)->find_options;
}

static void
ev_sandbox_document_find_iface_init (gpointer g_iface,
				     gpointer data)
{
	EvDocumentFindInterface *iface = g_iface;
	EvSandboxCaps caps = GPOINTER_TO_UINT (data);

	/* Not optional: every backend has it */
	iface->find_text = ev_sandbox_document_find_find_text;
	if (caps & EV_SANDBOX_CAP_FIND_SUPPORTED_OPTIONS)
		iface->get_supported_options = ev_sandbox_document_find_get_supported_options;
}

static gboolean
ev_sandbox_document_has_document_security (EvDocumentSecurity *document_security)
{
	return EV_SANDBOX_DOCUMENT (document_security)->has_security;
}

static void
ev_sandbox_document_set_password (EvDocumentSecurity *document_security,
				  const char         *password)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_security);

	g_free (self->password);
	self->password = g_strdup (password);
}

/* The interfaces get the proxy's EvSandboxCaps as data: only the
 * methods that the backend has are set */

static void
ev_sandbox_document_text_iface_init (gpointer g_iface,
				     gpointer data)
{
	EvDocumentTextInterface *iface = g_iface;
	EvSandboxCaps caps = GPOINTER_TO_UINT (data);

	if (caps & EV_SANDBOX_CAP_TEXT_GET_TEXT)
		iface->get_text = ev_sandbox_document_text_get_text;
	if (caps & EV_SANDBOX_CAP_TEXT_MAPPING)
		iface->get_text_mapping = ev_sandbox_document_text_get_text_mapping;
	if (caps & EV_SANDBOX_CAP_TEXT_LAYOUT)
		iface->get_text_layout = ev_sandbox_document_text_get_text_layout;
	if (caps & EV_SANDBOX_CAP_TEXT_ATTRS)
		iface->get_text_attrs = ev_sandbox_document_text_get_text_attrs;
}

static void
ev_sandbox_document_security_iface_init (gpointer g_iface,
					 gpointer data)
{
	EvDocumentSecurityInterface *iface = g_iface;

	iface->has_document_security = ev_sandbox_document_has_document_security;
	iface->set_password = ev_sandbox_document_set_password;
}

/*
 * EvFileExporter has no errors: after a failure the rest of the export
 * is skipped and the file is left empty, which the print operation
 * reports.
 */
static void
export_failed (EvSandboxDocument *self,
	       const GError      *error)
{
	report_failure (self, "Sandboxed export failed: %s", error->message);
	g_clear_pointer (&self->export_filename, g_free);
}

static void
export_call (EvSandboxDocument *self,
	     const gchar       *method,
	     GVariant          *parameters)
{
	g_autoptr(GVariant) args = parameters != NULL ? g_variant_ref_sink (parameters) : NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;

	if (self->export_filename == NULL)
		return;

	reply = call_helper (self, method, args, "()", render_timeout_ms, &error);
	if (reply == NULL)
		export_failed (self, error);
}

static void
ev_sandbox_document_file_exporter_begin (EvFileExporter        *exporter,
					 EvFileExporterContext *fc)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (exporter);

	g_free (self->export_filename);
	self->export_filename = g_strdup (fc->filename);
	export_call (self, "ExportBegin",
		     g_variant_new ("(uiiddbi)", fc->format, fc->first_page, fc->last_page,
				    fc->paper_width, fc->paper_height, fc->duplex,
				    fc->pages_per_sheet));
}

static void
ev_sandbox_document_file_exporter_begin_page (EvFileExporter *exporter)
{
	export_call (EV_SANDBOX_DOCUMENT (exporter), "ExportBeginPage", NULL);
}

static void
ev_sandbox_document_file_exporter_do_page (EvFileExporter  *exporter,
					   EvRenderContext *rc)
{
	export_call (EV_SANDBOX_DOCUMENT (exporter), "ExportPage",
		     g_variant_new ("(@(iidii))", render_context_to_variant (rc)));
}

static void
ev_sandbox_document_file_exporter_end_page (EvFileExporter *exporter)
{
	export_call (EV_SANDBOX_DOCUMENT (exporter), "ExportEndPage", NULL);
}

/*
 * Copies the exported file, up to the size it has now: the helper can
 * still change its own.  On error, @filename is left empty.
 */
static gboolean
copy_export (gint          fd,
	     const gchar  *filename,
	     GError      **error)
{
	guchar buffer[16 * 1024];
	struct stat statbuf;
	goffset offset = 0;
	gint out, errsv;

	if (fstat (fd, &statbuf) == -1 || !S_ISREG (statbuf.st_mode) ||
	    statbuf.st_size <= 0 || statbuf.st_size > EV_SANDBOX_MAX_EXPORT_SIZE) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
				     "Invalid exported file");
		return FALSE;
	}

	out = g_open (filename, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (out == -1)
		goto fail;

	while (offset < statbuf.st_size) {
		gssize n, written = 0;

		n = pread (fd, buffer, MIN ((goffset) sizeof (buffer), statbuf.st_size - offset), offset);
		if (n == -1 && errno == EINTR)
			continue;
		if (n == 0)
			errno = EIO;
		if (n <= 0)
			goto fail;

		while (written < n) {
			gssize w = write (out, buffer + written, n - written);

			if (w == -1 && errno == EINTR)
				continue;
			if (w == -1)
				goto fail;
			written += w;
		}
		offset += n;
	}

	if (close (out) == 0)
		return TRUE;
	out = -1;
 fail:
	errsv = errno;
	if (out != -1)
		close (out);
	if (truncate (filename, 0) == -1)
		g_unlink (filename);
	g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
		     "Cannot copy the exported file: %s", g_strerror (errsv));
	return FALSE;
}

static void
ev_sandbox_document_file_exporter_end (EvFileExporter *exporter)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (exporter);
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	gboolean copied = FALSE;
	gint32 handle;
	gint fd;

	if (self->export_filename == NULL)
		return;

	reply = call_helper_full (self, "ExportEnd", NULL, "(h)",
				  EXPORT_END_TIMEOUTS * render_timeout_ms, &fd_list, &error);
	if (reply != NULL) {
		g_variant_get (reply, "(h)", &handle);
		fd = get_reply_fd (fd_list, handle, &error);
		if (fd != -1) {
			copied = copy_export (fd, self->export_filename, &error);
			close (fd);
		}
	}

	if (copied)
		g_clear_pointer (&self->export_filename, g_free);
	else
		export_failed (self, error);
}

static EvFileExporterCapabilities
ev_sandbox_document_file_exporter_get_capabilities (EvFileExporter *exporter)
{
	return EV_SANDBOX_DOCUMENT (exporter)->export_caps;
}

static void
ev_sandbox_document_file_exporter_iface_init (gpointer g_iface,
					      gpointer data)
{
	EvFileExporterInterface *iface = g_iface;

	iface->begin = ev_sandbox_document_file_exporter_begin;
	iface->begin_page = ev_sandbox_document_file_exporter_begin_page;
	iface->do_page = ev_sandbox_document_file_exporter_do_page;
	iface->end_page = ev_sandbox_document_file_exporter_end_page;
	iface->end = ev_sandbox_document_file_exporter_end;
	iface->get_capabilities = ev_sandbox_document_file_exporter_get_capabilities;
}

static void
annotation_area_changed_cb (EvAnnotation *annot,
			    GParamSpec   *pspec,
			    EvMapping    *mapping)
{
	ev_annotation_get_area (annot, &mapping->area);
}

/* An annotation can outlive its mapping */
static void
annotation_mapping_data_free (gpointer annot)
{
	g_signal_handlers_disconnect_matched (annot, G_SIGNAL_MATCH_FUNC, 0, 0, NULL,
					      annotation_area_changed_cb, NULL);
	g_object_unref (annot);
}

/* Takes the reference to @annot; the mapping follows its area */
static EvMapping *
new_annotation_mapping (EvAnnotation *annot)
{
	EvMapping *mapping = g_new (EvMapping, 1);

	ev_annotation_get_area (annot, &mapping->area);
	mapping->data = annot;
	g_signal_connect (annot, "notify::area",
			  G_CALLBACK (annotation_area_changed_cb), mapping);

	return mapping;
}

static EvMappingList *
lookup_annotations (EvSandboxDocument *self,
		    gint               page)
{
	EvMappingList *mapping_list;

	g_mutex_lock (&self->cache_lock);
	mapping_list = g_hash_table_lookup (self->annotations, GINT_TO_POINTER (page));
	if (mapping_list != NULL)
		ev_mapping_list_ref (mapping_list);
	g_mutex_unlock (&self->cache_lock);

	return mapping_list;
}

static EvMappingList *
ev_sandbox_document_annotations_get_annotations (EvDocumentAnnotations *document_annots,
						 EvPage                *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_annots);
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) annots_value = NULL;
	g_autoptr(GVariant) attachments_value = NULL;
	g_autoptr(GPtrArray) annots = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *mapping_list;
	GList *list = NULL;
	struct stat statbuf;
	guint64 size;
	gint32 handle;
	gint fd;
	guint i;

	mapping_list = lookup_annotations (self, page->index);
	if (mapping_list != NULL)
		return mapping_list;

	reply = call_helper_full (self, "GetAnnotations", g_variant_new ("(i)", page->index),
				  "(a" EV_SANDBOX_ANNOTATION_TYPE "a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
				  render_timeout_ms, &fd_list, &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed annotations of page %d failed: %s",
				page->index, error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_ANNOTATION_TYPE "@a" EV_SANDBOX_ATTACHMENT_TYPE "h)",
		       &annots_value, &attachments_value, &handle);
	size = g_variant_get_size (annots_value);
	fd = get_reply_fd (fd_list, handle, &error);
	if (fd != -1) {
		annots = _ev_sandbox_annotations_parse (annots_value, attachments_value, fd, page, &error);
		/* The memfd was sealed, or refused */
		if (fstat (fd, &statbuf) == 0)
			size += statbuf.st_size;
		close (fd);
	}
	if (annots == NULL) {
		report_failure (self, "Sandboxed annotations of page %d refused: %s",
				page->index, error->message);
		return NULL;
	}

	/* As the backends, a page without annotations has no list */
	if (annots->len == 0)
		return NULL;

	for (i = annots->len; i > 0; i--)
		list = g_list_prepend (list, new_annotation_mapping (g_object_ref (annots->pdata[i - 1])));
	mapping_list = ev_mapping_list_new (page->index, list, annotation_mapping_data_free);

	/* Another thread may have got them first: there must be one list */
	g_mutex_lock (&self->cache_lock);
	if (g_hash_table_contains (self->annotations, GINT_TO_POINTER (page->index))) {
		ev_mapping_list_unref (mapping_list);
		mapping_list = g_hash_table_lookup (self->annotations, GINT_TO_POINTER (page->index));
	} else if (self->n_annotations + annots->len > EV_SANDBOX_MAX_ANNOTATIONS ||
		   self->annotations_size + size > max_annotations_size) {
		/* They stay in memory as long as the document */
		g_clear_pointer (&mapping_list, ev_mapping_list_unref);
	} else {
		self->n_annotations += annots->len;
		self->annotations_size += size;
		g_hash_table_insert (self->annotations, GINT_TO_POINTER (page->index), mapping_list);
	}
	if (mapping_list != NULL)
		ev_mapping_list_ref (mapping_list);
	g_mutex_unlock (&self->cache_lock);

	if (mapping_list == NULL)
		report_failure (self, "Sandboxed annotations of page %d refused: too many in the document",
				page->index);

	return mapping_list;
}

/* The answer of AnnotationsIsModified() or FormsIsModified().  Without
 * it, what was changed and not saved is still so: otherwise the window
 * would be closed without a warning. */
static gboolean
get_is_modified (EvSandboxDocument *self,
		 const gchar       *method,
		 ChangeFlags        change)
{
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	gboolean modified;

	if (self->lost_changes & change)
		return TRUE;

	reply = call_helper (self, method, NULL, "(b)", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed %s failed: %s", method, error->message);
		return (self->changed & change) && ev_document_get_modified (EV_DOCUMENT (self));
	}

	g_variant_get (reply, "(b)", &modified);

	return modified;
}

static gboolean
ev_sandbox_document_annotations_document_is_modified (EvDocumentAnnotations *document_annots)
{
	return get_is_modified (EV_SANDBOX_DOCUMENT (document_annots), "AnnotationsIsModified",
				CHANGED_ANNOTATIONS);
}

/* Sets what the backend changed in an annotation added or saved, and
 * nothing else: a change of the contents would make EvView save them */
static gboolean
update_annotation (EvSandboxDocument *self,
		   EvAnnotation      *annot,
		   GVariant          *reply,
		   gint32             handle)
{
	g_autoptr(GVariant) area_value = NULL;
	g_autoptr(GVariant) name_value = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *name = NULL;
	EvRectangle area;
	gint32 sent_handle;

	g_variant_get (reply, "((i@(dddd)@as)b)", &sent_handle, &area_value, &name_value, NULL);
	if (sent_handle < 0 || sent_handle >= EV_SANDBOX_MAX_ANNOTATIONS ||
	    (handle != -1 && sent_handle != handle))
		g_set_error_literal (&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
				     "Invalid annotation handle from the document helper");

	if (error != NULL ||
	    !_ev_sandbox_rectangle_parse (area_value, &area, &error) ||
	    !_ev_sandbox_maybe_string_parse (name_value, EV_SANDBOX_MAX_STRING_LENGTH, &name, &error)) {
		report_failure (self, "Sandboxed annotation refused: %s", error->message);
		return FALSE;
	}

	_ev_sandbox_annotation_set_handle (annot, sent_handle);
	ev_annotation_set_area (annot, &area);
	ev_annotation_set_name (annot, name);
	set_modified_from_reply (self, reply);

	return TRUE;
}

/*
 * The document takes the reference to @annot, as the backends do, and
 * keeps it also when the helper fails: callers go on using it.
 */
static void
ev_sandbox_document_annotations_add_annotation (EvDocumentAnnotations *document_annots,
						EvAnnotation          *annot,
						EvRectangle           *rect)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_annots);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *mapping_list;
	EvMapping *mapping;
	GList *list;
	gint index = ev_annotation_get_page_index (annot);

	self->changed |= CHANGED_ANNOTATIONS;
	/* No backend adds them: the PDF backend aborts */
	if (EV_IS_ANNOTATION_ATTACHMENT (annot)) {
		g_warning ("Sandboxed attachment annotations cannot be added");
		set_change_lost (self, CHANGED_ANNOTATIONS);
	} else {
		reply = call_helper (self, "AddAnnotation",
				     g_variant_new ("(i@" EV_SANDBOX_ANNOTATION_TYPE ")", index,
						    _ev_sandbox_annotation_serialize (annot, -1, -1)),
				     "(" EV_SANDBOX_ANNOTATION_RESULT_TYPE "b)", get_query_timeout (), &error);
		if (reply == NULL)
			report_failure (self, "Sandboxed annotation could not be added: %s", error->message);
		if (reply == NULL || !update_annotation (self, annot, reply, -1))
			set_change_lost (self, CHANGED_ANNOTATIONS);
	}

	mapping = new_annotation_mapping (annot);

	g_mutex_lock (&self->cache_lock);
	mapping_list = g_hash_table_lookup (self->annotations, GINT_TO_POINTER (index));
	if (mapping_list != NULL) {
		/* Appended to a non-empty list, whose head stays */
		list = g_list_append (ev_mapping_list_get_list (mapping_list), mapping);
	} else {
		list = g_list_prepend (NULL, mapping);
		mapping_list = ev_mapping_list_new (index, list, annotation_mapping_data_free);
		g_hash_table_insert (self->annotations, GINT_TO_POINTER (index), mapping_list);
	}
	g_mutex_unlock (&self->cache_lock);
}

static gint32
get_annotation_handle (EvAnnotation *annot)
{
	gint32 handle = _ev_sandbox_annotation_get_handle (annot);

	if (handle == -1)
		g_warning ("Annotation not from the document helper");

	return handle;
}

static void
ev_sandbox_document_annotations_save_annotation (EvDocumentAnnotations *document_annots,
						 EvAnnotation          *annot,
						 EvAnnotationsSaveMask  mask)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_annots);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	gint32 handle = get_annotation_handle (annot);

	if (handle == -1)
		return;

	self->changed |= CHANGED_ANNOTATIONS;
	reply = call_helper (self, "SaveAnnotation",
			     g_variant_new ("(@" EV_SANDBOX_ANNOTATION_TYPE "u)",
					    _ev_sandbox_annotation_serialize (annot, handle, -1),
					    (guint32) mask),
			     "(" EV_SANDBOX_ANNOTATION_RESULT_TYPE "b)", get_query_timeout (), &error);
	if (reply == NULL)
		report_failure (self, "Sandboxed annotation could not be saved: %s", error->message);
	if (reply == NULL || !update_annotation (self, annot, reply, handle))
		set_change_lost (self, CHANGED_ANNOTATIONS);
}

static void
ev_sandbox_document_annotations_remove_annotation (EvDocumentAnnotations *document_annots,
						   EvAnnotation          *annot)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_annots);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *mapping_list;
	EvMapping *mapping;
	gint32 handle = _ev_sandbox_annotation_get_handle (annot);
	/* Removing the mapping can release the last reference to @annot */
	gint index = ev_annotation_get_page_index (annot);

	if (handle != -1) {
		self->changed |= CHANGED_ANNOTATIONS;
		reply = call_helper (self, "RemoveAnnotation", g_variant_new ("(i)", handle), "(b)",
				     get_query_timeout (), &error);
		if (reply != NULL) {
			set_modified_from_reply (self, reply);
		} else {
			report_failure (self, "Sandboxed annotation could not be removed: %s",
					error->message);
			set_change_lost (self, CHANGED_ANNOTATIONS);
		}
	}

	g_mutex_lock (&self->cache_lock);
	mapping_list = g_hash_table_lookup (self->annotations, GINT_TO_POINTER (index));
	mapping = mapping_list != NULL ? ev_mapping_list_find (mapping_list, annot) : NULL;
	if (mapping != NULL) {
		ev_mapping_list_remove (mapping_list, mapping);
		if (ev_mapping_list_length (mapping_list) == 0)
			g_hash_table_remove (self->annotations, GINT_TO_POINTER (index));
	}
	g_mutex_unlock (&self->cache_lock);
}

static EvAnnotationsOverMarkup
ev_sandbox_document_annotations_over_markup (EvDocumentAnnotations *document_annots,
					     EvAnnotation          *annot,
					     gdouble                x,
					     gdouble                y)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_annots);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GError) error = NULL;
	gint32 handle = get_annotation_handle (annot);
	guint32 result;

	if (handle == -1)
		return EV_ANNOTATION_OVER_MARKUP_UNKNOWN;

	reply = call_helper (self, "OverMarkup", g_variant_new ("(idd)", handle, x, y), "(u)",
			     get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed annotation markup failed: %s", error->message);
		return EV_ANNOTATION_OVER_MARKUP_UNKNOWN;
	}

	g_variant_get (reply, "(u)", &result);
	if (result > EV_ANNOTATION_OVER_MARKUP_NOT) {
		report_failure (self, "Sandboxed annotation markup refused: %u", result);
		return EV_ANNOTATION_OVER_MARKUP_UNKNOWN;
	}

	return result;
}

static void
ev_sandbox_document_annotations_iface_init (gpointer g_iface,
					    gpointer data)
{
	EvDocumentAnnotationsInterface *iface = g_iface;
	EvSandboxCaps caps = GPOINTER_TO_UINT (data);

	iface->get_annotations = ev_sandbox_document_annotations_get_annotations;
	iface->document_is_modified = ev_sandbox_document_annotations_document_is_modified;
	iface->save_annotation = ev_sandbox_document_annotations_save_annotation;
	if (caps & EV_SANDBOX_CAP_ANNOTATIONS_ADD)
		iface->add_annotation = ev_sandbox_document_annotations_add_annotation;
	if (caps & EV_SANDBOX_CAP_ANNOTATIONS_REMOVE)
		iface->remove_annotation = ev_sandbox_document_annotations_remove_annotation;
	if (caps & EV_SANDBOX_CAP_ANNOTATIONS_OVER_MARKUP)
		iface->over_markup = ev_sandbox_document_annotations_over_markup;
}

static EvMappingList *
ev_sandbox_document_forms_get_form_fields (EvDocumentForms *document_forms,
					   EvPage          *page)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_forms);
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) fields = NULL;
	g_autoptr(GError) error = NULL;
	EvMappingList *mapping_list;

	reply = call_helper (self, "GetFormFields", g_variant_new ("(i)", page->index),
			     "(a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE ")", get_query_timeout (), &error);
	if (reply == NULL) {
		report_failure (self, "Sandboxed form fields of page %d failed: %s",
				page->index, error->message);
		return NULL;
	}

	g_variant_get (reply, "(@a" EV_SANDBOX_FORM_FIELD_MAPPING_TYPE ")", &fields);
	mapping_list = _ev_sandbox_form_fields_parse (fields, page, self->n_pages,
						      (self->caps & EV_SANDBOX_CAP_LAYERS) != 0,
						      &error);
	if (error != NULL)
		report_failure (self, "Sandboxed form fields of page %d refused: %s",
				page->index, error->message);

	return mapping_list;
}

static gboolean
ev_sandbox_document_forms_document_is_modified (EvDocumentForms *document_forms)
{
	return get_is_modified (EV_SANDBOX_DOCUMENT (document_forms), "FormsIsModified", CHANGED_FORMS);
}

static gint32
get_form_field_handle (EvFormField *field)
{
	gint32 handle = _ev_sandbox_form_field_get_handle (field);

	if (handle == -1)
		g_warning ("Form field not from the document helper");

	return handle;
}

/* Calls @method on a form field, whose handle @parameters start with */
static GVariant *
call_form_field (EvSandboxDocument *self,
		 const gchar       *method,
		 GVariant          *parameters,
		 const gchar       *reply_type)
{
	g_autoptr(GError) error = NULL;
	GVariant *reply;

	reply = call_helper (self, method, parameters, reply_type, get_query_timeout (), &error);
	if (reply == NULL)
		report_failure (self, "Sandboxed %s failed: %s", method, error->message);

	return reply;
}

/* Calls @method, which changes the document */
static void
change_form_field (EvSandboxDocument *self,
		   const gchar       *method,
		   GVariant          *parameters)
{
	g_autoptr(GVariant) reply = NULL;

	self->changed |= CHANGED_FORMS;
	reply = call_form_field (self, method, parameters, "(b)");
	if (reply != NULL)
		set_modified_from_reply (self, reply);
	else
		set_change_lost (self, CHANGED_FORMS);
}

/* The text of a field or item, for @method */
static gchar *
get_form_field_text (EvSandboxDocument *self,
		     const gchar       *method,
		     GVariant          *parameters)
{
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) maybe = NULL;
	g_autoptr(GError) error = NULL;
	gchar *text = NULL;

	reply = call_form_field (self, method, parameters, "(as)");
	if (reply == NULL)
		return NULL;

	maybe = g_variant_get_child_value (reply, 0);
	if (!_ev_sandbox_maybe_string_parse (maybe, EV_SANDBOX_MAX_CONTENTS_LENGTH, &text, &error))
		report_failure (self, "Sandboxed %s refused: %s", method, error->message);

	return text;
}

static gchar *
ev_sandbox_document_forms_form_field_text_get_text (EvDocumentForms *document_forms,
						    EvFormField     *field)
{
	gint32 handle = get_form_field_handle (field);

	if (handle == -1)
		return NULL;

	return get_form_field_text (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldTextGetText",
				    g_variant_new ("(i)", handle));
}

static void
ev_sandbox_document_forms_form_field_text_set_text (EvDocumentForms *document_forms,
						    EvFormField     *field,
						    const gchar     *text)
{
	gint32 handle = get_form_field_handle (field);

	if (handle != -1)
		change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldTextSetText",
				   g_variant_new ("(is)", handle, text != NULL ? text : ""));
}

static gboolean
ev_sandbox_document_forms_form_field_button_get_state (EvDocumentForms *document_forms,
						       EvFormField     *field)
{
	g_autoptr(GVariant) reply = NULL;
	gint32 handle = get_form_field_handle (field);
	gboolean state = FALSE;

	if (handle == -1)
		return FALSE;

	reply = call_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldButtonGetState",
				 g_variant_new ("(i)", handle), "(b)");
	if (reply != NULL)
		g_variant_get (reply, "(b)", &state);

	return state;
}

static void
ev_sandbox_document_forms_form_field_button_set_state (EvDocumentForms *document_forms,
						       EvFormField     *field,
						       gboolean         state)
{
	gint32 handle = get_form_field_handle (field);

	if (handle != -1)
		change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldButtonSetState",
				   g_variant_new ("(ib)", handle, state));
}

static gchar *
ev_sandbox_document_forms_form_field_choice_get_item (EvDocumentForms *document_forms,
						      EvFormField     *field,
						      gint             index)
{
	gint32 handle = get_form_field_handle (field);

	if (handle == -1)
		return NULL;

	return get_form_field_text (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceGetItem",
				    g_variant_new ("(ii)", handle, index));
}

static gint
ev_sandbox_document_forms_form_field_choice_get_n_items (EvDocumentForms *document_forms,
							 EvFormField     *field)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document_forms);
	g_autoptr(GVariant) reply = NULL;
	gint32 handle = get_form_field_handle (field);
	gint32 n_items = 0;

	if (handle == -1)
		return 0;

	reply = call_form_field (self, "FormFieldChoiceGetNItems", g_variant_new ("(i)", handle), "(i)");
	if (reply == NULL)
		return 0;

	g_variant_get (reply, "(i)", &n_items);
	if (n_items < 0 || n_items > EV_SANDBOX_MAX_LIST_LENGTH) {
		report_failure (self, "Sandboxed number of items refused: %d", n_items);
		return 0;
	}

	return n_items;
}

static gboolean
ev_sandbox_document_forms_form_field_choice_is_item_selected (EvDocumentForms *document_forms,
							      EvFormField     *field,
							      gint             index)
{
	g_autoptr(GVariant) reply = NULL;
	gint32 handle = get_form_field_handle (field);
	gboolean selected = FALSE;

	if (handle == -1)
		return FALSE;

	reply = call_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceIsItemSelected",
				 g_variant_new ("(ii)", handle, index), "(b)");
	if (reply != NULL)
		g_variant_get (reply, "(b)", &selected);

	return selected;
}

static void
ev_sandbox_document_forms_form_field_choice_select_item (EvDocumentForms *document_forms,
							 EvFormField     *field,
							 gint             index)
{
	gint32 handle = get_form_field_handle (field);

	if (handle != -1)
		change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceSelectItem",
				   g_variant_new ("(ii)", handle, index));
}

static void
ev_sandbox_document_forms_form_field_choice_toggle_item (EvDocumentForms *document_forms,
							 EvFormField     *field,
							 gint             index)
{
	gint32 handle = get_form_field_handle (field);

	if (handle != -1)
		change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceToggleItem",
				   g_variant_new ("(ii)", handle, index));
}

static void
ev_sandbox_document_forms_form_field_choice_unselect_all (EvDocumentForms *document_forms,
							  EvFormField     *field)
{
	gint32 handle = get_form_field_handle (field);

	if (handle != -1)
		change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceUnselectAll",
				   g_variant_new ("(i)", handle));
}

static void
ev_sandbox_document_forms_form_field_choice_set_text (EvDocumentForms *document_forms,
						      EvFormField     *field,
						      const gchar     *text)
{
	gint32 handle = get_form_field_handle (field);

	if (handle != -1)
		change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceSetText",
				   g_variant_new ("(is)", handle, text != NULL ? text : ""));
}

static gchar *
ev_sandbox_document_forms_form_field_choice_get_text (EvDocumentForms *document_forms,
						      EvFormField     *field)
{
	gint32 handle = get_form_field_handle (field);

	if (handle == -1)
		return NULL;

	return get_form_field_text (EV_SANDBOX_DOCUMENT (document_forms), "FormFieldChoiceGetText",
				    g_variant_new ("(i)", handle));
}

static void
ev_sandbox_document_forms_reset_form (EvDocumentForms *document_forms,
				      EvLinkAction    *action)
{
	GVariantBuilder fields;
	GList *l;

	g_variant_builder_init (&fields, G_VARIANT_TYPE_STRING_ARRAY);
	for (l = ev_link_action_get_reset_fields (action); l != NULL; l = l->next)
		g_variant_builder_add (&fields, "s", l->data);

	change_form_field (EV_SANDBOX_DOCUMENT (document_forms), "ResetForm",
			   g_variant_new ("(asb)", &fields,
					  ev_link_action_get_exclude_reset_fields (action)));
}

static void
ev_sandbox_document_forms_iface_init (gpointer g_iface,
				      gpointer data)
{
	EvDocumentFormsInterface *iface = g_iface;
	EvSandboxCaps caps = GPOINTER_TO_UINT (data);

	iface->get_form_fields = ev_sandbox_document_forms_get_form_fields;
	iface->document_is_modified = ev_sandbox_document_forms_document_is_modified;
	iface->form_field_text_get_text = ev_sandbox_document_forms_form_field_text_get_text;
	iface->form_field_text_set_text = ev_sandbox_document_forms_form_field_text_set_text;
	iface->form_field_button_get_state = ev_sandbox_document_forms_form_field_button_get_state;
	iface->form_field_button_set_state = ev_sandbox_document_forms_form_field_button_set_state;
	iface->form_field_choice_get_item = ev_sandbox_document_forms_form_field_choice_get_item;
	iface->form_field_choice_get_n_items = ev_sandbox_document_forms_form_field_choice_get_n_items;
	iface->form_field_choice_is_item_selected = ev_sandbox_document_forms_form_field_choice_is_item_selected;
	iface->form_field_choice_select_item = ev_sandbox_document_forms_form_field_choice_select_item;
	iface->form_field_choice_toggle_item = ev_sandbox_document_forms_form_field_choice_toggle_item;
	iface->form_field_choice_unselect_all = ev_sandbox_document_forms_form_field_choice_unselect_all;
	iface->form_field_choice_set_text = ev_sandbox_document_forms_form_field_choice_set_text;
	iface->form_field_choice_get_text = ev_sandbox_document_forms_form_field_choice_get_text;
	if (caps & EV_SANDBOX_CAP_FORMS_RESET)
		iface->reset_form = ev_sandbox_document_forms_reset_form;
}

static const struct {
	EvSandboxCaps      cap;
	GType            (*get_type) (void);
	GInterfaceInitFunc init;
} proxy_interfaces[] = {
	{ EV_SANDBOX_CAP_SECURITY, ev_document_security_get_type, ev_sandbox_document_security_iface_init },
	{ EV_SANDBOX_CAP_TEXT, ev_document_text_get_type, ev_sandbox_document_text_iface_init },
	{ EV_SANDBOX_CAP_LINKS, ev_document_links_get_type, ev_sandbox_document_links_iface_init },
	{ EV_SANDBOX_CAP_FIND, ev_document_find_get_type, ev_sandbox_document_find_iface_init },
	{ EV_SANDBOX_CAP_SELECTION, ev_selection_get_type, ev_sandbox_document_selection_iface_init },
	{ EV_SANDBOX_CAP_ATTACHMENTS, ev_document_attachments_get_type, ev_sandbox_document_attachments_iface_init },
	{ EV_SANDBOX_CAP_IMAGES, ev_document_images_get_type, ev_sandbox_document_images_iface_init },
	{ EV_SANDBOX_CAP_LAYERS, ev_document_layers_get_type, ev_sandbox_document_layers_iface_init },
	{ EV_SANDBOX_CAP_FONTS, ev_document_fonts_get_type, ev_sandbox_document_fonts_iface_init },
	{ EV_SANDBOX_CAP_TRANSITION, ev_document_transition_get_type, ev_sandbox_document_transition_iface_init },
	{ EV_SANDBOX_CAP_FILE_EXPORTER, ev_file_exporter_get_type, ev_sandbox_document_file_exporter_iface_init },
	{ EV_SANDBOX_CAP_ANNOTATIONS, ev_document_annotations_get_type, ev_sandbox_document_annotations_iface_init },
	{ EV_SANDBOX_CAP_FORMS, ev_document_forms_get_type, ev_sandbox_document_forms_iface_init },
};

/*
 * One subtype per distinct set of capabilities, registered when first
 * needed and never unregistered (static types cannot be).
 */
static GType
get_typed_proxy_type (EvSandboxCaps caps)
{
	static GMutex lock;
	static GHashTable *types = NULL;
	g_autofree gchar *name = NULL;
	GType type;
	guint i;

	g_mutex_lock (&lock);

	if (types == NULL)
		types = g_hash_table_new (NULL, NULL);
	type = GPOINTER_TO_SIZE (g_hash_table_lookup (types, GUINT_TO_POINTER (caps)));
	if (type != 0) {
		g_mutex_unlock (&lock);
		return type;
	}

	name = g_strdup_printf ("EvSandboxDocument_%x", (guint) caps);
	type = g_type_from_name (name);
	if (type == 0) {
		const GTypeInfo info = {
			sizeof (EvSandboxDocumentClass),
			NULL, NULL, NULL, NULL, NULL,
			sizeof (EvSandboxDocument),
			0, NULL, NULL
		};

		type = g_type_register_static (EV_TYPE_SANDBOX_DOCUMENT, name, &info, 0);
		for (i = 0; i < G_N_ELEMENTS (proxy_interfaces); i++) {
			const GInterfaceInfo iface_info = {
				proxy_interfaces[i].init, NULL, GUINT_TO_POINTER (caps)
			};

			if (caps & proxy_interfaces[i].cap)
				g_type_add_interface_static (type, proxy_interfaces[i].get_type (),
							     &iface_info);
		}
	}
	g_hash_table_insert (types, GUINT_TO_POINTER (caps), GSIZE_TO_POINTER (type));

	g_mutex_unlock (&lock);

	return type;
}

static void
transfer_state (EvSandboxDocument *from,
		EvSandboxDocument *to)
{
	to->method = from->method;
	to->helper = g_steal_pointer (&from->helper);
	to->connection = g_steal_pointer (&from->connection);
	to->document_dir = g_steal_pointer (&from->document_dir);
	to->password = g_steal_pointer (&from->password);
	to->mime_type = g_steal_pointer (&from->mime_type);
	to->source_fd = from->source_fd;
	from->source_fd = -1;

	to->backend = g_steal_pointer (&from->backend);
	to->module = g_steal_pointer (&from->module);
	to->caps = from->caps;
	to->has_security = from->has_security;

	to->n_pages = from->n_pages;
	from->n_pages = 0;
	to->page_sizes = g_steal_pointer (&from->page_sizes);
	to->page_labels = g_steal_pointer (&from->page_labels);
	to->info = g_steal_pointer (&from->info);
	to->backend_name = g_steal_pointer (&from->backend_name);
	to->backend_version = g_steal_pointer (&from->backend_version);
	to->synctex = from->synctex;
	to->has_synctex = from->has_synctex;
	to->has_links = from->has_links;
	to->has_attachments = from->has_attachments;
	to->has_layers = from->has_layers;
	to->find_options = from->find_options;
	to->export_caps = from->export_caps;
	set_missing_fonts (to, g_object_get_data (G_OBJECT (from), EV_DOCUMENT_MISSING_FONTS_KEY) != NULL);
	g_mutex_lock (&from->cache_lock);
	to->text_lengths = g_steal_pointer (&from->text_lengths);
	g_mutex_unlock (&from->cache_lock);

	to->seccomp_mode = from->seccomp_mode;
	to->no_new_privs = from->no_new_privs;
	to->landlock = from->landlock;
	to->document_writable = from->document_writable;
}

/* After Load() asked for a password: the type is needed all the same */
static gboolean
fetch_backend (EvSandboxDocument *self,
	       GError           **error)
{
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GVariant) dict = NULL;
	g_autoptr(GError) local_error = NULL;

	reply = g_dbus_connection_call_sync (self->connection,
					     NULL,
					     EV_SANDBOX_OBJECT_PATH,
					     EV_SANDBOX_INTERFACE,
					     "GetBackend",
					     NULL,
					     G_VARIANT_TYPE ("(a{sv})"),
					     G_DBUS_CALL_FLAGS_NONE,
					     render_timeout_ms,
					     NULL, &local_error);
	if (reply == NULL) {
		stop_helper_after_error (self, local_error);
		g_propagate_error (error, sanitize_remote_error (g_steal_pointer (&local_error)));
		return FALSE;
	}

	g_variant_get (reply, "(@a{sv})", &dict);

	return parse_backend (self, dict, error);
}

/**
 * _ev_sandbox_document_load_typed:
 * @document: (transfer full): an unloaded proxy from _ev_sandbox_document_new()
 * @uri: (nullable): the document's URI
 * @file: (nullable): the document's file
 * @fd: the document's file descriptor, or -1; consumed
 * @mime_type: (nullable): with @fd, the type whose backend must load
 *   it, as for ev_document_factory_get_document_for_fd(); if %NULL, the
 *   helper detects the type
 * @flags: #EvDocumentLoadFlags
 * @cancellable: (nullable): a #GCancellable
 * @error: return location for a #GError
 *
 * Loads the document given by one of @uri, @file or @fd in @document,
 * then moves the helper to a new proxy whose type has the interfaces of
 * the backend that loaded it, and completes the load of that proxy
 * through the regular ev_document_load_full(), ev_document_load_gfile()
 * or ev_document_load_fd(), without loading the document a second time.
 *
 * As the factory does with backends, an encrypted document is returned
 * with %EV_DOCUMENT_ERROR_ENCRYPTED, to be loaded again after
 * ev_document_security_set_password().
 *
 * Returns: (transfer full) (nullable): the typed proxy
 */
EvDocument *
_ev_sandbox_document_load_typed (EvDocument          *document,
				 const gchar         *uri,
				 GFile               *file,
				 gint                 fd,
				 const gchar         *mime_type,
				 EvDocumentLoadFlags  flags,
				 GCancellable        *cancellable,
				 GError             **error)
{
	EvSandboxDocument *self = EV_SANDBOX_DOCUMENT (document);
	g_autoptr(GFile) uri_file = NULL;
	EvSandboxDocument *typed;
	g_autoptr(GError) backend_error = NULL;
	GError *err = NULL;
	gint fd_copy = -1;
	gboolean loaded;

	g_return_val_if_fail (G_OBJECT_TYPE (document) == EV_TYPE_SANDBOX_DOCUMENT, NULL);
	g_return_val_if_fail ((uri != NULL) + (file != NULL) + (fd != -1) == 1, NULL);

	if (uri != NULL) {
		uri_file = g_file_new_for_uri (uri);
		file = uri_file;
	}

	if (file != NULL) {
		loaded = ev_sandbox_document_load_gfile (document, file, flags, cancellable, &err);
	} else {
		/* The typed proxy's ev_document_load_fd() consumes one too */
		fd_copy = fcntl (fd, F_DUPFD_CLOEXEC, 3);
		if (fd_copy == -1) {
			int errsv = errno;

			g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errsv),
				     "%s", g_strerror (errsv));
			close (fd);
			g_object_unref (document);
			return NULL;
		}
		self->mime_type = g_strdup (mime_type);
		loaded = ev_sandbox_document_load_fd (document, fd, flags, cancellable, &err);
	}

	if (!loaded &&
	    (!g_error_matches (err, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED) ||
	     !fetch_backend (self, &backend_error))) {
		/* One error only: the failure of GetBackend() is the one to act on */
		if (backend_error != NULL) {
			g_clear_error (&err);
			g_propagate_error (error, g_steal_pointer (&backend_error));
		} else if (err != NULL) {
			g_propagate_error (error, err);
		}
		if (fd_copy != -1)
			close (fd_copy);
		g_object_unref (document);
		return NULL;
	}

	typed = g_object_new (get_typed_proxy_type (self->caps), NULL);
	transfer_state (self, typed);
	g_object_unref (document);

	if (!loaded) {
		if (fd_copy != -1)
			close (fd_copy);
		g_propagate_error (error, err);
		return EV_DOCUMENT (typed);
	}

	typed->preloaded = TRUE;
	if (uri != NULL)
		loaded = ev_document_load_full (EV_DOCUMENT (typed), uri, flags, error);
	else if (file != NULL)
		loaded = ev_document_load_gfile (EV_DOCUMENT (typed), file, flags, cancellable, error);
	else
		loaded = ev_document_load_fd (EV_DOCUMENT (typed), fd_copy, flags, cancellable, error);
	typed->preloaded = FALSE;

	if (!loaded) {
		g_object_unref (typed);
		return NULL;
	}

	return EV_DOCUMENT (typed);
}

static void
_ev_sandbox_document_init (EvSandboxDocument *self)
{
	g_mutex_init (&self->cache_lock);
	self->source_fd = -1;
	g_object_set_data (G_OBJECT (self), EV_SANDBOX_SYNCTEX_DATA_KEY,
			   (gpointer) &sandbox_synctex);
	self->named_pages = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	self->fonts_summaries = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	self->transitions = g_hash_table_new_full (NULL, NULL, NULL, page_transition_free);
	self->annotations = g_hash_table_new_full (NULL, NULL, NULL,
						   (GDestroyNotify) ev_mapping_list_unref);
}

static void
_ev_sandbox_document_class_init (EvSandboxDocumentClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	EvDocumentClass *document_class = EV_DOCUMENT_CLASS (klass);

	object_class->finalize = ev_sandbox_document_finalize;

	document_class->load = ev_sandbox_document_load;
	document_class->load_fd = ev_sandbox_document_load_fd;
	document_class->load_gfile = ev_sandbox_document_load_gfile;
	document_class->save = ev_sandbox_document_save;
	document_class->discard_save = ev_sandbox_document_discard_save;
	document_class->get_n_pages = ev_sandbox_document_get_n_pages;
	document_class->get_page_size = ev_sandbox_document_get_page_size;
	document_class->get_page_label = ev_sandbox_document_get_page_label;
	document_class->get_info = ev_sandbox_document_get_info;
	document_class->get_backend_info = ev_sandbox_document_get_backend_info;
	document_class->support_synctex = ev_sandbox_document_support_synctex;
	document_class->get_thumbnail = ev_sandbox_document_get_thumbnail;
	document_class->get_thumbnail_surface = ev_sandbox_document_get_thumbnail_surface;
	document_class->render = ev_sandbox_document_render;

	_ev_sandbox_register_error_domain ();
}

static void
cancel_handshake (GCancellable *cancellable,
		  GCancellable *handshake_cancellable)
{
	g_cancellable_cancel (handshake_cancellable);
}

/*
 * The D-Bus handshake with a timeout: a helper that starts but never
 * answers must not block the caller forever.
 *
 * The connection is created in the caller's thread-default context, not
 * in a private one: GDBus keeps that context for the life of the
 * connection and queues its idles there, "closed" among them, each with
 * a reference to the connection.  In a context that nobody iterates
 * they would keep each other alive, socket included.  Hence a timer
 * thread instead of a timeout source.
 */
static GDBusConnection *
connect_to_helper (GIOStream     *stream,
		   GCancellable  *cancellable,
		   GError       **error)
{
	g_autoptr(GCancellable) handshake_cancellable = g_cancellable_new ();
	g_autoptr(GError) local_error = NULL;
	g_autofree gchar *guid = g_dbus_generate_guid ();
	EvSandboxTimer *timer;
	GDBusConnection *connection;
	gulong cancelled_id = 0;

	if (cancellable != NULL)
		cancelled_id = g_cancellable_connect (cancellable, G_CALLBACK (cancel_handshake),
						      handshake_cancellable, NULL);

	timer = _ev_sandbox_timer_start (handshake_cancellable, handshake_timeout_ms);
	connection = g_dbus_connection_new_sync (stream, guid,
						 G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_SERVER |
						 G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_ALLOW_ANONYMOUS,
						 NULL, handshake_cancellable, &local_error);
	_ev_sandbox_timer_stop (timer);

	if (cancellable != NULL)
		g_cancellable_disconnect (cancellable, cancelled_id);

	if (connection != NULL)
		return connection;

	if (g_error_matches (local_error, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
	    (cancellable == NULL || !g_cancellable_is_cancelled (cancellable))) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
			     "The document helper did not answer within %d ms",
			     handshake_timeout_ms);
		return NULL;
	}

	g_propagate_error (error, g_steal_pointer (&local_error));
	return NULL;
}

/**
 * _ev_sandbox_document_new:
 * @method: how to isolate the helper
 * @flags: #EvSandboxFlags for the helper
 * @cancellable: (nullable): a #GCancellable
 * @error: return location for a #GError
 *
 * Starts a document helper.  Load the document with ev_document_load()
 * or ev_document_load_fd().  Must be called from a thread that lives
 * as long as the document (see _ev_sandbox_spawn()).  If the helper
 * does not complete the handshake in time, it is stopped.
 *
 * Returns: (transfer full): a new #EvDocument, or %NULL
 */
EvDocument *
_ev_sandbox_document_new (EvSandboxMethod   method,
			  EvSandboxFlags    flags,
			  GCancellable     *cancellable,
			  GError          **error)
{
	return _ev_sandbox_document_new_full (method, flags, NULL, cancellable, error);
}

/**
 * _ev_sandbox_document_new_full:
 * @method: how to isolate the helper
 * @flags: #EvSandboxFlags for the helper
 * @path: (nullable): the path of the document that will be loaded
 * @cancellable: (nullable): a #GCancellable
 * @error: return location for a #GError
 *
 * As _ev_sandbox_document_new(), for the document at @path: the helper
 * can read its directory, unless _ev_sandbox_get_document_dir() refuses
 * it.  Documents loaded later from another directory are loaded
 * without theirs.
 *
 * Returns: (transfer full): a new #EvDocument, or %NULL
 */
EvDocument *
_ev_sandbox_document_new_full (EvSandboxMethod   method,
			       EvSandboxFlags    flags,
			       const gchar      *path,
			       GCancellable     *cancellable,
			       GError          **error)
{
	g_autoptr(GSocketConnection) stream = NULL;
	g_autoptr(GSocket) socket = NULL;
	const gchar *argv[3] = { NULL, NULL, NULL };
	EvSandboxDocument *self;
	int fds[2];

	if (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == -1) {
		int errsv = errno;

		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
			     "socketpair: %s", g_strerror (errsv));
		return NULL;
	}

	self = g_object_new (EV_TYPE_SANDBOX_DOCUMENT, NULL);
	self->method = method;
	self->document_dir = _ev_sandbox_get_document_dir (path);

	argv[0] = _ev_sandbox_get_helper_path ();
	if (flags & EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK)
		argv[1] = EV_SANDBOX_REQUIRE_LANDLOCK_ARG;
	self->helper = _ev_sandbox_spawn_full (method, argv, fds[1], self->document_dir, error);
	if (self->helper == NULL) {
		close (fds[0]);
		g_object_unref (self);
		return NULL;
	}

	socket = g_socket_new_from_fd (fds[0], error);
	if (socket == NULL) {
		close (fds[0]);
		g_object_unref (self);
		return NULL;
	}

	/* If the helper fails to start, the socket is closed and the
	 * handshake fails at once; the finalizer stops a hung helper */
	stream = g_socket_connection_factory_create_connection (socket);
	self->connection = connect_to_helper (G_IO_STREAM (stream), cancellable, error);
	if (self->connection == NULL) {
		g_prefix_error (error, "Cannot start the document helper (%s): ",
				_ev_sandbox_method_to_string (method));
		g_object_unref (self);
		return NULL;
	}

	g_dbus_connection_set_exit_on_close (self->connection, FALSE);

	return EV_DOCUMENT (self);
}

/**
 * _ev_sandbox_document_check:
 * @method: how to isolate the helper
 * @error: return location for a #GError
 *
 * Starts a helper as for a document, and sends it a descriptor that it
 * must copy into one of its own: a sandbox (or an AppArmor profile) can
 * let the helper run and still refuse it the socket or the descriptors,
 * and then no document would load.
 *
 * Returns: %TRUE if the copy came back
 */
gboolean
_ev_sandbox_document_check (EvSandboxMethod   method,
			    GError          **error)
{
	g_autoptr(EvDocument) document = NULL;
	g_autoptr(GUnixFDList) fd_list = NULL;
	g_autoptr(GUnixFDList) reply_fds = NULL;
	g_autoptr(GVariant) reply = NULL;
	g_autoptr(GBytes) copy = NULL;
	g_autofree gchar *data = g_dbus_generate_guid ();
	gsize size = strlen (data);
	gint32 handle;
	gint fd;

	G_STATIC_ASSERT (32 <= EV_SANDBOX_MAX_CHECK_SIZE);

	document = _ev_sandbox_document_new (method, EV_SANDBOX_FLAGS_NONE, NULL, error);
	if (document == NULL)
		return FALSE;

	fd = _ev_sandbox_memfd_new ("ev-sandbox-check", error);
	if (fd == -1)
		return FALSE;
	if (!_ev_sandbox_memfd_write (fd, data, size, error) ||
	    !_ev_sandbox_memfd_seal (fd, error)) {
		close (fd);
		return FALSE;
	}
	fd_list = g_unix_fd_list_new_from_array (&fd, 1);

	reply = g_dbus_connection_call_with_unix_fd_list_sync (EV_SANDBOX_DOCUMENT (document)->connection,
							       NULL,
							       EV_SANDBOX_OBJECT_PATH,
							       EV_SANDBOX_INTERFACE,
							       "Check",
							       g_variant_new ("(ht)", 0, (guint64) size),
							       G_VARIANT_TYPE ("(h)"),
							       G_DBUS_CALL_FLAGS_NONE,
							       get_query_timeout (),
							       fd_list, &reply_fds,
							       NULL, error);
	if (reply == NULL)
		return FALSE;

	g_variant_get (reply, "(h)", &handle);
	fd = get_reply_fd (reply_fds, handle, error);
	if (fd == -1)
		return FALSE;
	copy = _ev_sandbox_memfd_map (fd, size, error);
	close (fd);
	if (copy == NULL)
		return FALSE;

	if (memcmp (g_bytes_get_data (copy, NULL), data, size) != 0) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
				     "The copy is not the same");
		return FALSE;
	}

	return TRUE;
}

/* For tests */
void
_ev_sandbox_document_set_timeouts (gint handshake_ms,
				   gint load_ms,
				   gint render_ms)
{
	handshake_timeout_ms = handshake_ms > 0 ? handshake_ms : HANDSHAKE_TIMEOUT_MS;
	load_timeout_ms = load_ms > 0 ? load_ms : LOAD_TIMEOUT_MS;
	render_timeout_ms = render_ms > 0 ? render_ms : RENDER_TIMEOUT_MS;
}

/* For tests: 0 for the default */
void
_ev_sandbox_document_set_max_annotations_size (guint64 size)
{
	max_annotations_size = size > 0 ? size : EV_SANDBOX_MAX_ANNOTATIONS_SIZE;
}

const gchar *
_ev_sandbox_document_get_backend (EvSandboxDocument *document)
{
	g_return_val_if_fail (EV_IS_SANDBOX_DOCUMENT (document), NULL);

	return document->backend;
}

/* The module name of the backend, as in its .evince-backend file */
const gchar *
_ev_sandbox_document_get_module (EvSandboxDocument *document)
{
	g_return_val_if_fail (EV_IS_SANDBOX_DOCUMENT (document), NULL);

	return document->module;
}

/* For tests */
GSubprocess *
_ev_sandbox_document_get_helper (EvSandboxDocument *document)
{
	g_return_val_if_fail (EV_IS_SANDBOX_DOCUMENT (document), NULL);

	return document->helper;
}

/* For tests */
GDBusConnection *
_ev_sandbox_document_get_connection (EvSandboxDocument *document)
{
	g_return_val_if_fail (EV_IS_SANDBOX_DOCUMENT (document), NULL);

	return document->connection;
}

/* For tests: the restrictions the helper reported after loading */
void
_ev_sandbox_document_get_restrictions (EvSandboxDocument *document,
				       gint              *seccomp_mode,
				       gboolean          *no_new_privs,
				       gboolean          *landlock,
				       gboolean          *document_writable)
{
	g_return_if_fail (EV_IS_SANDBOX_DOCUMENT (document));

	*seccomp_mode = document->seccomp_mode;
	*no_new_privs = document->no_new_privs;
	*landlock = document->landlock;
	*document_writable = document->document_writable;
}
