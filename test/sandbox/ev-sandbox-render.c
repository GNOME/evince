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
 * Loads a document through the sandboxed helper and renders its pages
 * to PNG files, to try documents by hand:
 *
 *   ev-sandbox-render [--scale S] [--first N] [--last N] FILE [PREFIX]
 *
 * The sandbox method comes from EV_SANDBOX, as in Evince.
 */

#include <config.h>

#include <stdlib.h>

#include <evince-document.h>
#include "ev-sandbox.h"
#include "ev-sandbox-document.h"

static gdouble scale = 1.0;
static gint first_page = 1;
static gint last_page = 0;
static gchar **files = NULL;

static const GOptionEntry entries[] = {
	{ "scale", 0, 0, G_OPTION_ARG_DOUBLE, &scale, "Scale (default 1.0)", "S" },
	{ "first", 0, 0, G_OPTION_ARG_INT, &first_page, "First page to render (default 1)", "N" },
	{ "last", 0, 0, G_OPTION_ARG_INT, &last_page, "Last page to render (default: all)", "N" },
	{ G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &files, NULL, "FILE [PREFIX]" },
	{ NULL }
};

static void
set_default_env (const gchar *name,
		 const gchar *value)
{
	if (g_getenv (name) == NULL)
		g_setenv (name, value, FALSE);
}

int
main (int argc, char *argv[])
{
	g_autoptr(GOptionContext) context = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) file = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *path = NULL;
	const gchar *prefix;
	EvSandboxMethod method;
	EvSandboxFlags flags = EV_SANDBOX_FLAGS_NONE;
	EvDocument *document;
	gint n_pages, i;
	gboolean failed = FALSE;

	context = g_option_context_new (NULL);
	g_option_context_add_main_entries (context, entries, NULL);
	if (!g_option_context_parse (context, &argc, &argv, &error)) {
		g_printerr ("%s\n", error->message);
		return EXIT_FAILURE;
	}
	if (files == NULL || files[0] == NULL || (files[1] != NULL && files[2] != NULL)) {
		g_printerr ("Usage: %s [OPTION…] FILE [PREFIX]\n", g_get_prgname ());
		return EXIT_FAILURE;
	}
	prefix = files[1] != NULL ? files[1] : "page";

	set_default_env ("EV_DOCUMENT_HELPER", EV_RENDER_HELPER);
	set_default_env ("EV_BACKENDS_DIR", EV_RENDER_BACKENDS_DIR);

	if (!ev_init ()) {
		g_printerr ("No document backends found\n");
		return EXIT_FAILURE;
	}

	if (!_ev_sandbox_select (&method, &flags, &error)) {
		g_printerr ("Not using the sandbox: %s\n",
			    error != NULL ? error->message : "EV_SANDBOX=off, or not available");
		return EXIT_FAILURE;
	}
	g_printerr ("Sandbox method: %s\n", _ev_sandbox_method_to_string (method));

	/* As the viewer: the helper sees the document's directory */
	file = g_file_new_for_commandline_arg (files[0]);
	path = g_file_get_path (file);
	document = _ev_sandbox_document_new_full (method, flags, path, NULL, &error);
	if (document == NULL) {
		g_printerr ("Cannot start the helper: %s\n", error->message);
		return EXIT_FAILURE;
	}

	uri = g_file_get_uri (file);
	document = _ev_sandbox_document_load_typed (document, uri, NULL, -1, NULL,
						    EV_DOCUMENT_LOAD_FLAG_NONE, NULL, &error);
	if (document == NULL || error != NULL) {
		g_printerr ("Cannot load %s: %s\n", files[0], error->message);
		g_clear_object (&document);
		return EXIT_FAILURE;
	}

	n_pages = ev_document_get_n_pages (document);
	g_printerr ("Backend: %s, %d pages\n",
		    _ev_sandbox_document_get_backend (EV_SANDBOX_DOCUMENT (document)),
		    n_pages);
	if (last_page <= 0 || last_page > n_pages)
		last_page = n_pages;

	for (i = MAX (first_page, 1) - 1; i < last_page; i++) {
		g_autofree gchar *png = g_strdup_printf ("%s-%d.png", prefix, i + 1);
		EvRenderContext *rc;
		cairo_surface_t *surface;
		EvPage *page;

		page = ev_document_get_page (document, i);
		rc = ev_render_context_new (page, 0, scale);
		surface = ev_document_render (document, rc);
		g_object_unref (rc);
		g_object_unref (page);

		if (surface == NULL) {
			g_printerr ("Page %d: render failed\n", i + 1);
			failed = TRUE;
			continue;
		}
		if (cairo_surface_write_to_png (surface, png) == CAIRO_STATUS_SUCCESS) {
			g_printerr ("Page %d: %s\n", i + 1, png);
		} else {
			g_printerr ("Page %d: cannot write %s\n", i + 1, png);
			failed = TRUE;
		}
		cairo_surface_destroy (surface);
	}

	g_object_unref (document);
	ev_shutdown ();

	return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
