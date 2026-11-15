/* test-ev-properties-view.c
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

#include <locale.h>
#include <string.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include <evince-document.h>

#include "ev-properties-view.h"

static gchar *
write_pdf (void)
{
	const gchar *pdf =
		"%PDF-1.4\n"
		"1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
		"2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
		"3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] >>\nendobj\n";
	GString *str = g_string_new (pdf);
	GError  *error = NULL;
	gchar   *path;
	gint     fd;

	g_string_append_printf (str,
				"xref\n0 4\n0000000000 65535 f \n"
				"%010d 00000 n \n%010d 00000 n \n%010d 00000 n \n"
				"trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n%" G_GSIZE_FORMAT "\n%%%%EOF\n",
				(gint) (strstr (pdf, "1 0 obj") - pdf),
				(gint) (strstr (pdf, "2 0 obj") - pdf),
				(gint) (strstr (pdf, "3 0 obj") - pdf),
				strlen (pdf));

	fd = g_file_open_tmp ("test-ev-properties-view-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_file_set_contents (path, str->str, str->len, &error);
	g_assert_no_error (error);
	g_string_free (str, TRUE);

	return path;
}

static const gchar *
find_label_containing (GtkWidget   *widget,
		       const gchar *needle)
{
	const gchar *found = NULL;
	GList       *children, *l;

	if (GTK_IS_LABEL (widget)) {
		const gchar *text = gtk_label_get_text (GTK_LABEL (widget));

		return strstr (text, needle) != NULL ? text : NULL;
	}
	if (!GTK_IS_CONTAINER (widget))
		return NULL;

	children = gtk_container_get_children (GTK_CONTAINER (widget));
	for (l = children; l != NULL && found == NULL; l = l->next)
		found = find_label_containing (l->data, needle);
	g_list_free (children);

	return found;
}

/* GTK knows 125 × 176 mm as ISO B6 and, later in its list, as the
 * PRC 3 envelope. */
static void
test_paper_size_first_match (void)
{
	EvDocumentInfo *info;
	EvDocument     *document;
	GtkWidget      *properties;
	GError         *error = NULL;
	gchar          *path, *uri;
	const gchar    *text;

	path = write_pdf ();
	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);

	document = ev_document_factory_get_document (uri, &error);
	if (document == NULL) {
		g_test_skip (error->message);
		g_clear_error (&error);
		goto out;
	}

	info = ev_document_info_new ();
	info->fields_mask |= EV_DOCUMENT_INFO_PAPER_SIZE;
	info->paper_width = 125;
	info->paper_height = 176;

	properties = g_object_ref_sink (ev_properties_view_new (document));
	ev_properties_view_set_info (EV_PROPERTIES_VIEW (properties), info);

	text = find_label_containing (properties, ", Portrait (");
	g_assert_nonnull (text);
	g_assert_true (g_str_has_prefix (text, "B6, Portrait ("));

	gtk_widget_destroy (properties);
	g_object_unref (properties);
	ev_document_info_free (info);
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

	/* Untranslated paper names. */
	g_setenv ("LC_ALL", "C", TRUE);
	setlocale (LC_ALL, "");

	g_test_init (&argc, &argv, NULL);

	/* 77 tells meson that the test was skipped. */
	if (!gtk_init_check (&argc, &argv)) {
		g_printerr ("No display available\n");
		return 77;
	}

	ev_init ();

	g_test_add_func ("/properties/paper-size/first-match",
			 test_paper_size_first_match);

	ret = g_test_run ();
	ev_shutdown ();

	return ret;
}
