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

#include "config.h"

#include <unistd.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include "ev-document-factory.h"
#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails.h"

#define N_PAGES 3

#define TIMEOUT_SECONDS 10

/* Blank pages; offsets in the xref table are computed when the file
 * is written. */
static gchar *
write_pdf (void)
{
	const gchar *objects[] = {
		"<< /Type /Catalog /Pages 2 0 R >>",
		"<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>",
		"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] >>",
		"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] >>",
		"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] >>",
	};
	GString *pdf = g_string_new ("%PDF-1.4\n");
	gsize    offsets[G_N_ELEMENTS (objects)];
	gsize    xref;
	GError  *error = NULL;
	gchar   *path;
	guint    i;
	gint     fd;

	for (i = 0; i < G_N_ELEMENTS (objects); i++) {
		offsets[i] = pdf->len;
		g_string_append_printf (pdf, "%u 0 obj\n%s\nendobj\n", i + 1, objects[i]);
	}

	xref = pdf->len;
	g_string_append_printf (pdf, "xref\n0 %u\n0000000000 65535 f \n",
				(guint) G_N_ELEMENTS (objects) + 1);
	for (i = 0; i < G_N_ELEMENTS (objects); i++)
		g_string_append_printf (pdf, "%010" G_GSIZE_FORMAT " 00000 n \n", offsets[i]);
	g_string_append_printf (pdf,
				"trailer\n<< /Size %u /Root 1 0 R >>\nstartxref\n%" G_GSIZE_FORMAT "\n%%%%EOF\n",
				(guint) G_N_ELEMENTS (objects) + 1, xref);

	fd = g_file_open_tmp ("test-ev-sidebar-thumbnails-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_file_set_contents (path, pdf->str, pdf->len, &error);
	g_assert_no_error (error);
	g_string_free (pdf, TRUE);

	return path;
}

static GtkWidget *
find_icon_view (GtkWidget *widget)
{
	GList     *children, *l;
	GtkWidget *found = NULL;

	if (GTK_IS_ICON_VIEW (widget))
		return widget;
	if (!GTK_IS_CONTAINER (widget))
		return NULL;

	children = gtk_container_get_children (GTK_CONTAINER (widget));
	for (l = children; l != NULL && found == NULL; l = l->next)
		found = find_icon_view (l->data);
	g_list_free (children);

	return found;
}

static gboolean
timeout_cb (gpointer data)
{
	*(gboolean *) data = TRUE;

	return G_SOURCE_REMOVE;
}

/* Allocating the sizes takes several frames, slower under ASan */
static gboolean
wait_for_allocation (GtkWidget *widget)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out);
	while (!timed_out) {
		if (gtk_widget_get_allocated_width (widget) > 1) {
			g_source_remove (timeout_id);
			return TRUE;
		}
		g_main_context_iteration (NULL, TRUE);
	}

	return FALSE;
}

static void
process_events (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
}

/* The sidebar updates its model from idle callbacks, which may run
 * after the pending events are processed on a loaded machine */
static gint
wait_for_n_children (GtkTreeModel *tree_model,
		     gint          n_children)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;
	gint     n;

	timeout_id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out);
	while ((n = gtk_tree_model_iter_n_children (tree_model, NULL)) != n_children &&
	       !timed_out)
		g_main_context_iteration (NULL, TRUE);
	if (!timed_out)
		g_source_remove (timeout_id);

	return n;
}

/* In the dual layout with the first page alone, the sidebar adds a
 * blank thumbnail before the first page; iter_is_blank_thumbnail()
 * leaked the references it read from the model (seen with LSan) */
static void
test_blank_first_dual_mode (void)
{
	EvDocumentModel *model;
	EvDocument      *document;
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkTreeModel    *tree_model;
	GError          *error = NULL;
	gchar           *path, *uri;

	path = write_pdf ();
	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);

	document = ev_document_factory_get_document (uri, &error);
	if (document == NULL) {
		g_test_skip (error->message);
		g_clear_error (&error);
		goto out;
	}

	model = ev_document_model_new ();
	sidebar = ev_sidebar_thumbnails_new ();
	window = gtk_offscreen_window_new ();
	/* Wide enough for one column of thumbnails, not two */
	gtk_window_set_default_size (GTK_WINDOW (window), 180, 400);
	gtk_container_add (GTK_CONTAINER (window), sidebar);
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (sidebar), model);
	ev_document_model_set_document (model, document);
	gtk_widget_show_all (window);
	g_assert_true (wait_for_allocation (sidebar));
	process_events ();

	tree_model = gtk_icon_view_get_model (GTK_ICON_VIEW (find_icon_view (sidebar)));
	g_assert_cmpint (wait_for_n_children (tree_model, N_PAGES), ==, N_PAGES);

	ev_document_model_set_page_layout (model, EV_PAGE_LAYOUT_DUAL);
	g_assert_cmpint (wait_for_n_children (tree_model, N_PAGES + 1), ==, N_PAGES + 1);

	ev_document_model_set_page_layout (model, EV_PAGE_LAYOUT_SINGLE);
	g_assert_cmpint (wait_for_n_children (tree_model, N_PAGES), ==, N_PAGES);

	gtk_widget_destroy (window);
	process_events ();
	g_object_unref (model);
	g_object_unref (document);
out:
	g_unlink (path);
	g_free (uri);
	g_free (path);
}

int
main (int argc, char *argv[])
{
	int ret;

	g_test_init (&argc, &argv, NULL);

	/* 77 tells meson that the test was skipped. */
	if (!gtk_init_check (&argc, &argv)) {
		g_printerr ("No display available\n");
		return 77;
	}

	ev_init ();

	g_test_add_func ("/shell/sidebar-thumbnails/blank-first-dual-mode",
			 test_blank_first_dual_mode);

	ret = g_test_run ();
	ev_shutdown ();

	return ret;
}
