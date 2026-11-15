/* test-ev-sidebar-layers.c
 *  this file is part of evince, a gnome document viewer
 *
 * Evince is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Evince is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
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
#include "ev-document-layers.h"
#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-sidebar-layers.h"
#include "ev-sidebar-page.h"

#define TIMEOUT_SECONDS 10

/* One optional content group, shown in the layers list. */
static gchar *
write_pdf (void)
{
	const gchar *objects[] = {
		"<< /Type /Catalog /Pages 2 0 R "
		"/OCProperties << /OCGs [4 0 R] /D << /ON [4 0 R] /Order [4 0 R] >> >> >>",
		"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
		"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] >>",
		"<< /Type /OCG /Name (Layer) >>",
	};
	GString *pdf = g_string_new ("%PDF-1.5\n");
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

	fd = g_file_open_tmp ("test-ev-sidebar-layers-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_file_set_contents (path, pdf->str, pdf->len, &error);
	g_assert_no_error (error);
	g_string_free (pdf, TRUE);

	return path;
}

static GtkWidget *
find_tree_view (GtkWidget *widget)
{
	GList     *children, *l;
	GtkWidget *found = NULL;

	if (GTK_IS_TREE_VIEW (widget))
		return widget;
	if (!GTK_IS_CONTAINER (widget))
		return NULL;

	children = gtk_container_get_children (GTK_CONTAINER (widget));
	for (l = children; l != NULL && found == NULL; l = l->next)
		found = find_tree_view (l->data);
	g_list_free (children);

	return found;
}

static gboolean
timeout_cb (gpointer data)
{
	*(gboolean *) data = TRUE;

	return G_SOURCE_REMOVE;
}

/* Returns the layer of the first row, without a reference. */
static EvLayer *
wait_for_layer (GtkTreeView *tree_view)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out);
	while (!timed_out) {
		GtkTreeModel *model = gtk_tree_view_get_model (tree_view);
		GtkTreeIter   iter;
		EvLayer      *layer = NULL;

		if (model != NULL && gtk_tree_model_get_iter_first (model, &iter))
			gtk_tree_model_get (model, &iter,
					    EV_DOCUMENT_LAYERS_COLUMN_LAYER, &layer,
					    -1);
		if (layer != NULL) {
			g_source_remove (timeout_id);
			g_object_unref (layer);
			return layer;
		}
		g_main_context_iteration (NULL, TRUE);
	}

	return NULL;
}

static GtkCellRenderer *
find_visibility_renderer (GtkTreeView *tree_view)
{
	GtkCellRenderer *found = NULL;
	GList           *cells, *l;

	cells = gtk_cell_layout_get_cells (GTK_CELL_LAYOUT (gtk_tree_view_get_column (tree_view, 0)));
	for (l = cells; l != NULL && found == NULL; l = l->next) {
		if (g_signal_lookup ("clicked", G_OBJECT_TYPE (l->data)) != 0)
			found = l->data;
	}
	g_list_free (cells);

	return found;
}

static guint
ref_count (gpointer object)
{
	return g_atomic_int_get (&G_OBJECT (object)->ref_count);
}

/* Reading the layer from the model must not keep a reference. */
static void
test_layer_refs (void)
{
	EvDocumentModel *model;
	EvDocument      *document;
	GtkCellRenderer *renderer;
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkWidget       *tree_view;
	EvLayer         *layer;
	GError          *error = NULL;
	gchar           *path, *uri;
	guint            refs;

	path = write_pdf ();
	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);

	document = ev_document_factory_get_document (uri, &error);
	if (document == NULL) {
		g_test_skip (error->message);
		g_clear_error (&error);
		goto out;
	}
	if (!EV_IS_DOCUMENT_LAYERS (document) ||
	    !ev_document_layers_has_layers (EV_DOCUMENT_LAYERS (document))) {
		g_test_skip ("The document has no layers");
		g_object_unref (document);
		goto out;
	}

	model = ev_document_model_new ();
	sidebar = ev_sidebar_layers_new ();
	window = gtk_offscreen_window_new ();
	gtk_container_add (GTK_CONTAINER (window), sidebar);
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (sidebar), model);
	ev_document_model_set_document (model, document);

	tree_view = find_tree_view (sidebar);
	g_assert_nonnull (tree_view);
	layer = wait_for_layer (GTK_TREE_VIEW (tree_view));
	g_assert_nonnull (layer);
	refs = ref_count (layer);

	ev_sidebar_layers_update_layers_state (EV_SIDEBAR_LAYERS (sidebar));
	g_assert_cmpuint (ref_count (layer), ==, refs);

	renderer = find_visibility_renderer (GTK_TREE_VIEW (tree_view));
	g_assert_nonnull (renderer);
	/* Hide the layer, then show it again. */
	g_signal_emit_by_name (renderer, "clicked", "0", 0);
	g_signal_emit_by_name (renderer, "clicked", "0", 0);
	g_assert_cmpuint (ref_count (layer), ==, refs);

	gtk_widget_destroy (window);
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

	g_test_add_func ("/shell/sidebar-layers/layer-refs",
			 test_layer_refs);

	ret = g_test_run ();
	ev_shutdown ();

	return ret;
}
