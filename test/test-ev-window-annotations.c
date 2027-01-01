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

#include <config.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <unistd.h>

#include "ev-annotation-properties-dialog.h"
#include "ev-application.h"
#include "ev-init.h"
#include "ev-test-utils.h"
#include "ev-view.h"
#include "ev-window.h"

/* Two pages, both with text */
#define TEST_FILE "test-more.pdf"

static const GdkRGBA yellow = { 1., 1., 0., 1. };
static const GdkRGBA red = { 1., 0., 0., 1. };
static const GdkRGBA blue = { 0., 0., 1., 1. };

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

static void
run_main_loop (guint ms)
{
	gboolean timed_out = FALSE;

	g_timeout_add (ms, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
}

static GtkWidget *
find_nth_descendant (GtkWidget *widget,
		     GType      type,
		     guint     *n)
{
	GtkWidget *child;

	if (g_type_is_a (G_OBJECT_TYPE (widget), type) && (*n)-- == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *found = find_nth_descendant (child, type, n);

		if (found != NULL)
			return found;
	}

	return NULL;
}

static GtkWidget *
get_descendant (gpointer widget,
		GType    type,
		guint    n)
{
	GtkWidget *found = find_nth_descendant (GTK_WIDGET (widget), type, &n);

	g_assert_nonnull (found);

	return found;
}

static EvWindow *
open_window (EvDocument **document)
{
	EvWindow *window = ev_window_new ();

	/* The window keeps the document */
	*document = ev_test_load_document_or_fail (TEST_FILE);
	ev_window_open_document (window, *document, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	g_object_unref (*document);
	run_main_loop (500);

	return window;
}

static void
close_window (EvWindow *window)
{
	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop (200);
}

static EvAnnotation *
get_annotation (EvDocument *document,
		gint        page_index,
		GType       type)
{
	EvPage        *page = ev_document_get_page (document, page_index);
	EvMappingList *mapping_list;
	EvAnnotation  *annot = NULL;
	GList         *l;

	ev_document_doc_mutex_lock ();
	mapping_list = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	ev_document_doc_mutex_unlock ();
	g_object_unref (page);
	g_assert_nonnull (mapping_list);

	for (l = ev_mapping_list_get_list (mapping_list); l != NULL; l = l->next) {
		EvMapping *mapping = l->data;

		if (g_type_is_a (G_OBJECT_TYPE (mapping->data), type))
			annot = mapping->data;
	}
	g_assert_nonnull (annot);
	/* The document keeps the annotation */
	ev_mapping_list_unref (mapping_list);

	return annot;
}

/* Highlight the text of both pages */
static void
add_highlights (EvWindow *window)
{
	ev_view_select_all (EV_VIEW (get_descendant (window, EV_TYPE_VIEW, 0)));
	g_action_group_activate_action (G_ACTION_GROUP (window), "highlight-annotation", NULL);
	run_main_loop (200);
}

/* Placing a note needs a click in the page, which GTK 4 cannot synthesize:
 * do what the view does then */
static EvAnnotation *
add_note (EvWindow   *window,
	  EvDocument *document)
{
	GtkWidget    *view = get_descendant (window, EV_TYPE_VIEW, 0);
	EvPage       *page = ev_document_get_page (document, 0);
	EvAnnotation *annot = ev_annotation_text_new (page);
	EvRectangle   area = { 100, 100, 124, 124 };

	g_object_unref (page);
	ev_annotation_set_area (annot, &area);
	ev_annotation_set_rgba (annot, &yellow);
	g_object_set (annot, "opacity", 1.0, NULL);
	g_signal_emit_by_name (view, "annot-created", annot);

	ev_document_doc_mutex_lock ();
	ev_document_annotations_add_annotation (EV_DOCUMENT_ANNOTATIONS (document),
						annot, &area);
	ev_document_doc_mutex_unlock ();
	g_signal_emit_by_name (view, "annot-added", annot);
	run_main_loop (200);

	return annot;
}

static GtkWidget *
open_properties (EvWindow     *window,
		 EvAnnotation *annot)
{
	AdwDialog *dialog;

	ev_window_handle_annot_popup (window, annot);
	g_action_group_activate_action (G_ACTION_GROUP (window), "annot-properties", NULL);

	dialog = adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (window));
	g_assert_true (EV_IS_ANNOTATION_PROPERTIES_DIALOG (dialog));

	return GTK_WIDGET (dialog);
}

static GtkWidget *
find_button (GtkWidget   *widget,
	     const gchar *label)
{
	GtkWidget *child;
	GtkWidget *button = NULL;

	if (GTK_IS_BUTTON (widget) &&
	    g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && button == NULL;
	     child = gtk_widget_get_next_sibling (child))
		button = find_button (child, label);

	return button;
}

/* Clicks a button of the dialog, which closes it */
static void
click_button (EvWindow    *window,
	      const gchar *label)
{
	AdwApplicationWindow *app_window = ADW_APPLICATION_WINDOW (window);
	GtkWidget            *button;

	button = find_button (GTK_WIDGET (adw_application_window_get_visible_dialog (app_window)), label);
	g_assert_nonnull (button);
	g_signal_emit_by_name (button, "clicked");
	ev_test_wait_until (adw_application_window_get_visible_dialog (app_window) == NULL);
	g_assert_null (adw_application_window_get_visible_dialog (app_window));
	run_main_loop (200);
}

static void
dialog_set_color (GtkWidget     *dialog,
		  const GdkRGBA *color)
{
	gtk_color_dialog_button_set_rgba (GTK_COLOR_DIALOG_BUTTON (get_descendant (dialog, GTK_TYPE_COLOR_DIALOG_BUTTON, 0)),
					  color);
}

static void
dialog_set_opacity (GtkWidget *dialog,
		    gdouble    percentage)
{
	gtk_range_set_value (GTK_RANGE (get_descendant (dialog, GTK_TYPE_SCALE, 0)), percentage);
}

/* The icon of a note, or the type of a text markup; the first drop down is
 * the state of the popup */
static void
dialog_set_type (GtkWidget *dialog,
		 guint      type)
{
	gtk_drop_down_set_selected (GTK_DROP_DOWN (get_descendant (dialog, GTK_TYPE_DROP_DOWN, 1)), type);
}

static void
assert_annotation (EvAnnotation  *annot,
		   const GdkRGBA *color,
		   gdouble        opacity)
{
	GdkRGBA rgba;

	ev_annotation_get_rgba (annot, &rgba);
	g_assert_cmpfloat_with_epsilon (rgba.red, color->red, 0.01);
	g_assert_cmpfloat_with_epsilon (rgba.green, color->green, 0.01);
	g_assert_cmpfloat_with_epsilon (rgba.blue, color->blue, 0.01);
	g_assert_cmpfloat_with_epsilon (ev_annotation_markup_get_opacity (EV_ANNOTATION_MARKUP (annot)),
					opacity, 0.01);
}

static gboolean
setup (void)
{
	g_autoptr (GSettings) settings = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}

	/* The memory backend is shared by the tests */
	settings = g_settings_new ("org.gnome.Evince");
	g_settings_reset (settings, "note-color");
	g_settings_reset (settings, "note-opacity");
	g_settings_reset (settings, "note-icon");
	g_settings_reset (settings, "highlight-color");
	g_settings_reset (settings, "highlight-opacity");

	return TRUE;
}

/* Issue #176: new annotations take the properties last applied, also in
 * the windows opened later */
static void
test_annotations_highlight (void)
{
	EvWindow         *window;
	EvDocument       *document;
	EvDocument       *saved;
	GtkWidget        *dialog;
	GError           *error = NULL;
	g_autofree gchar *filename = NULL;
	g_autofree gchar *uri = NULL;
	gint              fd, i;

	if (!setup ())
		return;

	window = open_window (&document);
	add_highlights (window);
	for (i = 0; i < 2; i++)
		assert_annotation (get_annotation (document, i, EV_TYPE_ANNOTATION_TEXT_MARKUP), &yellow, 1.);

	dialog = open_properties (window, get_annotation (document, 0, EV_TYPE_ANNOTATION_TEXT_MARKUP));
	dialog_set_color (dialog, &red);
	dialog_set_opacity (dialog, 50);
	click_button (window, "_Apply");
	assert_annotation (get_annotation (document, 0, EV_TYPE_ANNOTATION_TEXT_MARKUP), &red, .5);
	/* The annotations that exist do not change */
	assert_annotation (get_annotation (document, 1, EV_TYPE_ANNOTATION_TEXT_MARKUP), &yellow, 1.);
	close_window (window);

	window = open_window (&document);
	add_highlights (window);
	for (i = 0; i < 2; i++)
		assert_annotation (get_annotation (document, i, EV_TYPE_ANNOTATION_TEXT_MARKUP), &red, .5);
	/* Notes have their own */
	assert_annotation (add_note (window, document), &yellow, 1.);

	fd = g_file_open_tmp ("test-ev-window-annotations-XXXXXX.pdf", &filename, &error);
	g_assert_no_error (error);
	close (fd);
	uri = g_filename_to_uri (filename, NULL, &error);
	g_assert_no_error (error);
	ev_document_doc_mutex_lock ();
	ev_document_save (document, uri, &error);
	ev_document_doc_mutex_unlock ();
	g_assert_no_error (error);
	close_window (window);

	saved = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	for (i = 0; i < 2; i++)
		assert_annotation (get_annotation (saved, i, EV_TYPE_ANNOTATION_TEXT_MARKUP), &red, .5);
	g_object_unref (saved);
	g_unlink (filename);
}

static void
test_annotations_note (void)
{
	EvWindow     *window;
	EvDocument   *document;
	EvAnnotation *annot;
	GtkWidget    *dialog;

	if (!setup ())
		return;

	window = open_window (&document);
	annot = add_note (window, document);
	assert_annotation (annot, &yellow, 1.);
	g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
			 EV_ANNOTATION_TEXT_ICON_NOTE);

	dialog = open_properties (window, annot);
	dialog_set_color (dialog, &blue);
	dialog_set_type (dialog, EV_ANNOTATION_TEXT_ICON_CIRCLE);
	click_button (window, "_Apply");

	annot = add_note (window, document);
	assert_annotation (annot, &blue, 1.);
	g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
			 EV_ANNOTATION_TEXT_ICON_CIRCLE);

	/* Highlights have their own */
	add_highlights (window);
	assert_annotation (get_annotation (document, 0, EV_TYPE_ANNOTATION_TEXT_MARKUP), &yellow, 1.);
	close_window (window);
}

static void
test_annotations_close_properties (void)
{
	EvWindow     *window;
	EvDocument   *document;
	EvAnnotation *annot;
	GtkWidget    *dialog;

	if (!setup ())
		return;

	window = open_window (&document);
	annot = add_note (window, document);

	dialog = open_properties (window, annot);
	dialog_set_color (dialog, &blue);
	click_button (window, "_Close");
	assert_annotation (annot, &yellow, 1.);
	close_window (window);
}

/* New text markup annotations are always highlights: they do not take the
 * color given to an underline */
static void
test_annotations_underline (void)
{
	EvWindow     *window;
	EvDocument   *document;
	EvAnnotation *annot;
	GtkWidget    *dialog;

	if (!setup ())
		return;

	window = open_window (&document);
	add_highlights (window);
	dialog = open_properties (window, get_annotation (document, 0, EV_TYPE_ANNOTATION_TEXT_MARKUP));
	dialog_set_color (dialog, &red);
	dialog_set_type (dialog, EV_ANNOTATION_TEXT_MARKUP_UNDERLINE);
	click_button (window, "_Apply");
	close_window (window);

	window = open_window (&document);
	add_highlights (window);
	annot = get_annotation (document, 0, EV_TYPE_ANNOTATION_TEXT_MARKUP);
	assert_annotation (annot, &yellow, 1.);
	g_assert_cmpint (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot)), ==,
			 EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT);
	close_window (window);
}

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	int            result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	if (ev_test_init_gtk ()) {
		/* The windows belong to the application */
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	g_test_add_func ("/shell/window/annotations/highlight",
			 test_annotations_highlight);
	g_test_add_func ("/shell/window/annotations/note",
			 test_annotations_note);
	g_test_add_func ("/shell/window/annotations/close-properties",
			 test_annotations_close_properties);
	g_test_add_func ("/shell/window/annotations/underline",
			 test_annotations_underline);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
