/* test-ev-annotation-window.c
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

#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include <evince-document.h>

#include "ev-annotation-window.h"
#include "ev-stock-icons.h"

static gboolean
has_notify_handler (EvAnnotation *annot,
		    const gchar  *property)
{
	return g_signal_has_handler_pending (annot,
					     g_signal_lookup ("notify", G_TYPE_OBJECT),
					     g_quark_from_string (property),
					     FALSE);
}

static EvAnnotation *
new_annotation (void)
{
	EvRectangle   popup = { 10, 10, 210, 110 };
	EvAnnotation *annot;
	EvPage       *page;

	page = ev_page_new (0);
	annot = ev_annotation_text_new (page);
	g_object_unref (page);
	ev_annotation_set_contents (annot, "contents");
	ev_annotation_markup_set_label (EV_ANNOTATION_MARKUP (annot), "label");
	ev_annotation_markup_set_rectangle (EV_ANNOTATION_MARKUP (annot), &popup);

	return annot;
}

/* The annotation outlives its window. */
static void
test_dispose_disconnects (void)
{
	EvAnnotation *annot = new_annotation ();
	GtkWidget    *parent = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	GtkWidget    *window;

	window = ev_annotation_window_new (annot, GTK_WINDOW (parent));
	g_assert_true (has_notify_handler (annot, "label"));

	gtk_widget_destroy (window);
	g_assert_false (has_notify_handler (annot, "label"));
	g_assert_false (has_notify_handler (annot, "rgba"));
	g_assert_false (has_notify_handler (annot, "opacity"));

	/* With the handlers still connected this runs them on the
	 * finalized window. */
	ev_annotation_markup_set_label (EV_ANNOTATION_MARKUP (annot), "new label");

	gtk_widget_destroy (parent);
	g_object_unref (annot);
}

/* The resize icons are Evince's own, and may not be found, e.g. when
 * running from the build tree. */
static void
test_missing_resize_icons (void)
{
	GtkIconTheme *icon_theme = gtk_icon_theme_get_default ();
	EvAnnotation *annot = new_annotation ();
	GtkWidget    *parent = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	GtkWidget    *window;
	gchar       **path;
	gint          n_path;
	gchar        *empty, *hicolor, *index;
	GError       *error = NULL;

	/* An empty hicolor theme, so GTK does not warn that it is missing */
	empty = g_dir_make_tmp ("test-ev-annotation-window-XXXXXX", &error);
	g_assert_no_error (error);
	hicolor = g_build_filename (empty, "hicolor", NULL);
	g_assert_cmpint (g_mkdir (hicolor, 0700), ==, 0);
	index = g_build_filename (hicolor, "index.theme", NULL);
	g_file_set_contents (index, "[Icon Theme]\nName=Hicolor\nDirectories=\n", -1, &error);
	g_assert_no_error (error);

	gtk_icon_theme_get_search_path (icon_theme, &path, &n_path);
	gtk_icon_theme_set_search_path (icon_theme, (const gchar **) &empty, 1);

	window = ev_annotation_window_new (annot, GTK_WINDOW (parent));
	g_assert_nonnull (window);

	gtk_widget_destroy (window);
	gtk_widget_destroy (parent);
	g_object_unref (annot);

	gtk_icon_theme_set_search_path (icon_theme, (const gchar **) path, n_path);
	g_strfreev (path);
	g_unlink (index);
	g_rmdir (hicolor);
	g_rmdir (empty);
	g_free (index);
	g_free (hicolor);
	g_free (empty);
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	/* 77 tells meson that the test was skipped. */
	if (!gtk_init_check (&argc, &argv)) {
		g_printerr ("No display available\n");
		return 77;
	}

	ev_stock_icons_init ();

	g_test_add_func ("/libview/annotation-window/dispose-disconnects",
			 test_dispose_disconnects);
	g_test_add_func ("/libview/annotation-window/missing-resize-icons",
			 test_missing_resize_icons);

	return g_test_run ();
}
