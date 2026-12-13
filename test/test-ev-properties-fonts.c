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

#include <string.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include "ev-document-factory.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-test-utils.h"
#include "ev-properties-fonts.h"

#define TIMEOUT_SECONDS 10

/* The fonts job scans the whole document in one run, in a thread, so
 * that a document of this size takes a while. */
#define LONG_DOCUMENT_PAGES 300

/* n_pages pages, all of them using the same font. */
static gchar *
write_pdf (guint        n_pages,
	   const gchar *font)
{
	const gchar *content = "BT /F1 12 Tf 10 10 Td (x) Tj ET";
	GString *pdf = g_string_new ("%PDF-1.4\n");
	GString *kids = g_string_new (NULL);
	guint    n_objects = 4 + n_pages;
	gsize   *offsets = g_new (gsize, n_objects);
	gsize    xref;
	GError  *error = NULL;
	gchar   *path;
	guint    i;
	gint     fd;

	for (i = 0; i < n_pages; i++)
		g_string_append_printf (kids, "%u 0 R ", 5 + i);

	offsets[0] = pdf->len;
	g_string_append (pdf, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
	offsets[1] = pdf->len;
	g_string_append_printf (pdf, "2 0 obj\n<< /Type /Pages /Kids [%s] /Count %u >>\nendobj\n",
				kids->str, n_pages);
	offsets[2] = pdf->len;
	g_string_append_printf (pdf, "3 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /%s >>\nendobj\n",
				font);
	offsets[3] = pdf->len;
	g_string_append_printf (pdf, "4 0 obj\n<< /Length %u >>\nstream\n%s\nendstream\nendobj\n",
				(guint) strlen (content), content);
	for (i = 0; i < n_pages; i++) {
		offsets[4 + i] = pdf->len;
		g_string_append_printf (pdf,
					"%u 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] "
					"/Resources << /Font << /F1 3 0 R >> >> /Contents 4 0 R >>\nendobj\n",
					5 + i);
	}

	xref = pdf->len;
	g_string_append_printf (pdf, "xref\n0 %u\n0000000000 65535 f \n", n_objects + 1);
	for (i = 0; i < n_objects; i++)
		g_string_append_printf (pdf, "%010" G_GSIZE_FORMAT " 00000 n \n", offsets[i]);
	g_string_append_printf (pdf,
				"trailer\n<< /Size %u /Root 1 0 R >>\nstartxref\n%" G_GSIZE_FORMAT "\n%%%%EOF\n",
				n_objects + 1, xref);

	fd = g_file_open_tmp ("test-ev-properties-fonts-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_file_set_contents (path, pdf->str, pdf->len, &error);
	g_assert_no_error (error);

	g_string_free (pdf, TRUE);
	g_string_free (kids, TRUE);
	g_free (offsets);

	return path;
}

static EvDocument *
load_document (const gchar *path)
{
	EvDocument *document;
	GError     *error = NULL;
	gchar      *uri;

	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_free (uri);

	return document;
}

static GtkWidget *
find_widget_of_type (GtkWidget *widget,
		     GType      type)
{
	GtkWidget *child, *found = NULL;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_widget_of_type (child, type);

	return found;
}

static gboolean
timeout_cb (gpointer data)
{
	*(gboolean *) data = TRUE;

	return G_SOURCE_REMOVE;
}

/* The fonts job runs in a thread and reports to the main loop, which
 * then fills the model. */
static void
wait_for_fonts (GtkTreeView *tree_view)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out);
	while (!timed_out &&
	       gtk_tree_model_iter_n_children (gtk_tree_view_get_model (tree_view), NULL) == 0)
		g_main_context_iteration (NULL, TRUE);
	g_assert_false (timed_out);
	g_source_remove (timeout_id);

	/* Let anything else that is pending run. */
	while (g_main_context_iteration (NULL, FALSE))
		;
}

/* The properties dialog stays open when the document is reloaded, and
 * gets the new document. The model of the previous one must go away,
 * and the fonts job of the previous one must not fill the new model. */
static void
test_set_document_twice (void)
{
	EvDocument   *first, *second;
	GtkWidget    *properties;
	GtkTreeView  *tree_view;
	GtkTreeModel *model;
	gchar        *first_path, *second_path;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return;
	}

	first_path = write_pdf (LONG_DOCUMENT_PAGES, "Helvetica");
	second_path = write_pdf (1, "Courier");
	first = load_document (first_path);
	second = load_document (second_path);

	properties = g_object_ref_sink (ev_properties_fonts_new ());
	tree_view = GTK_TREE_VIEW (find_widget_of_type (properties, GTK_TYPE_TREE_VIEW));
	g_assert_nonnull (tree_view);

	ev_properties_fonts_set_document (EV_PROPERTIES_FONTS (properties), first);
	model = gtk_tree_view_get_model (tree_view);
	g_object_add_weak_pointer (G_OBJECT (model), (gpointer *) &model);

	ev_properties_fonts_set_document (EV_PROPERTIES_FONTS (properties), second);
	g_assert_null (model);

	wait_for_fonts (tree_view);
	/* One row for the only font of the second document. */
	g_assert_cmpint (gtk_tree_model_iter_n_children (gtk_tree_view_get_model (tree_view), NULL),
			 ==, 1);

	g_object_unref (properties);

	/* The cancelled job of the first document must not run while the
	 * process exits */
	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE))
		;
	g_object_unref (first);
	g_object_unref (second);
	g_unlink (first_path);
	g_unlink (second_path);
	g_free (first_path);
	g_free (second_path);
}

int
main (int argc,
      char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/properties-fonts/set-document-twice",
			 test_set_document_twice);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
