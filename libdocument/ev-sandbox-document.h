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

/* Private API: not installed, not part of libevdocument's ABI. */

#pragma once

#include "ev-document.h"
#include "ev-sandbox.h"

G_BEGIN_DECLS

#define EV_TYPE_SANDBOX_DOCUMENT    (_ev_sandbox_document_get_type ())
#define EV_SANDBOX_DOCUMENT(o)      (G_TYPE_CHECK_INSTANCE_CAST ((o), EV_TYPE_SANDBOX_DOCUMENT, EvSandboxDocument))
#define EV_IS_SANDBOX_DOCUMENT(o)   (G_TYPE_CHECK_INSTANCE_TYPE ((o), EV_TYPE_SANDBOX_DOCUMENT))

typedef struct _EvSandboxDocument      EvSandboxDocument;
typedef struct _EvSandboxDocumentClass EvSandboxDocumentClass;

/*
 * Object data of sandboxed documents: ev_document_has_synctex() and the
 * SyncTeX searches go through it to the helper, which parses the
 * SyncTeX file instead of the viewer.  Object data, not a type check,
 * as the helper and the tests link a copy of the sandbox code.
 */
#define EV_SANDBOX_SYNCTEX_DATA_KEY "ev-sandbox-synctex"

typedef struct {
	gboolean      (* has_synctex)     (EvDocument   *document);
	EvSourceLink *(* backward_search) (EvDocument   *document,
					   gint          page_index,
					   gfloat        x,
					   gfloat        y);
	EvMapping    *(* forward_search)  (EvDocument   *document,
					   EvSourceLink *link);
} EvSandboxSynctex;

GType       _ev_sandbox_document_get_type    (void) G_GNUC_CONST;
EvDocument *_ev_sandbox_document_new         (EvSandboxMethod    method,
					      EvSandboxFlags     flags,
					      GCancellable      *cancellable,
					      GError           **error);
EvDocument *_ev_sandbox_document_new_full    (EvSandboxMethod    method,
					      EvSandboxFlags     flags,
					      const gchar       *path,
					      GCancellable      *cancellable,
					      GError           **error);
EvDocument *_ev_sandbox_document_load_typed  (EvDocument          *document,
					      const gchar         *uri,
					      GFile               *file,
					      gint                 fd,
					      const gchar         *mime_type,
					      EvDocumentLoadFlags  flags,
					      GCancellable        *cancellable,
					      GError             **error);
gboolean    _ev_sandbox_document_check       (EvSandboxMethod    method,
					      GError           **error);
const gchar *_ev_sandbox_document_get_backend (EvSandboxDocument *document);
const gchar *_ev_sandbox_document_get_module  (EvSandboxDocument *document);
GSubprocess *_ev_sandbox_document_get_helper  (EvSandboxDocument *document);
GDBusConnection *_ev_sandbox_document_get_connection (EvSandboxDocument *document);
void        _ev_sandbox_document_get_restrictions (EvSandboxDocument *document,
						   gint              *seccomp_mode,
						   gboolean          *no_new_privs,
						   gboolean          *landlock,
						   gboolean          *document_writable);

void        _ev_sandbox_document_set_timeouts (gint handshake_ms,
					       gint load_ms,
					       gint render_ms);
void        _ev_sandbox_document_set_max_annotations_size (guint64 size);

G_END_DECLS
