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

#include <gtk/gtk.h>
#include <string.h>

#include "ev-find-sidebar.h"
#include "ev-init.h"
#include "ev-jobs.h"
#include "ev-test-utils.h"

/* A document that finds the text at its last character, which goes past
 * the end of the page text, as an untrusted or buggy backend could. On
 * the second page, the text layout has more rectangles than the text has
 * characters */
#define FIND_TEXT "c&defghi"
#define AREA_SIZE 10

static const gchar *page_texts[] = { "abc", "ab" };
static const guint  page_n_areas[] = { 3, 3 };

typedef struct {
	EvDocument parent;
} TestFindDocument;

typedef struct {
	EvDocumentClass parent_class;
} TestFindDocumentClass;

GType test_find_document_get_type (void);

static void test_find_document_text_init (EvDocumentTextInterface *iface);
static void test_find_document_find_init (EvDocumentFindInterface *iface);

G_DEFINE_TYPE_WITH_CODE (TestFindDocument, test_find_document, EV_TYPE_DOCUMENT,
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_TEXT,
						test_find_document_text_init)
			 G_IMPLEMENT_INTERFACE (EV_TYPE_DOCUMENT_FIND,
						test_find_document_find_init))

static gboolean
test_find_load_stream (EvDocument          *document,
		       GInputStream        *stream,
		       EvDocumentLoadFlags  flags,
		       GCancellable        *cancellable,
		       GError             **error)
{
	return TRUE;
}

static gint
test_find_get_n_pages (EvDocument *document)
{
	return G_N_ELEMENTS (page_texts);
}

static void
test_find_get_page_size (EvDocument *document,
			 EvPage     *page,
			 double     *width,
			 double     *height)
{
	*width = 100;
	*height = 100;
}

static void
test_find_document_init (TestFindDocument *self)
{
}

static void
test_find_document_class_init (TestFindDocumentClass *klass)
{
	EvDocumentClass *document_class = EV_DOCUMENT_CLASS (klass);

	document_class->load_stream = test_find_load_stream;
	document_class->get_n_pages = test_find_get_n_pages;
	document_class->get_page_size = test_find_get_page_size;
}

static gchar *
test_find_get_text (EvDocumentText *document_text,
		    EvPage         *page)
{
	return g_strdup (page_texts[page->index]);
}

static gboolean
test_find_get_text_layout (EvDocumentText  *document_text,
			   EvPage          *page,
			   EvRectangle    **areas,
			   guint           *n_areas)
{
	guint i;

	*n_areas = page_n_areas[page->index];
	*areas = g_new (EvRectangle, *n_areas);
	for (i = 0; i < *n_areas; i++) {
		(*areas)[i].x1 = i * AREA_SIZE;
		(*areas)[i].x2 = (i + 1) * AREA_SIZE;
		(*areas)[i].y1 = 0;
		(*areas)[i].y2 = AREA_SIZE;
	}

	return TRUE;
}

static void
test_find_document_text_init (EvDocumentTextInterface *iface)
{
	iface->get_text = test_find_get_text;
	iface->get_text_layout = test_find_get_text_layout;
}

static GList *
test_find_find_text (EvDocumentFind *document_find,
		     EvPage         *page,
		     const gchar    *text,
		     EvFindOptions   options)
{
	EvFindRectangle *match = ev_find_rectangle_new ();
	guint last = page_n_areas[page->index] - 1;

	match->x1 = last * AREA_SIZE;
	match->x2 = (last + strlen (text)) * AREA_SIZE;
	match->y1 = 0;
	match->y2 = AREA_SIZE;

	return g_list_prepend (NULL, match);
}

static void
test_find_document_find_init (EvDocumentFindInterface *iface)
{
	iface->find_text = test_find_find_text;
}

static GtkWidget *
find_widget (GtkWidget *widget,
	     GType      type)
{
	GtkWidget *child, *found = NULL;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_widget (child, type);

	return found;
}

/* Whether a row shows @markup: the first label of a row has the result */
static gboolean
has_result (GtkWidget   *list_view,
	    const gchar *markup)
{
	GtkWidget *row;

	for (row = gtk_widget_get_first_child (list_view);
	     row != NULL;
	     row = gtk_widget_get_next_sibling (row)) {
		GtkWidget *label = find_widget (row, GTK_TYPE_LABEL);

		if (label != NULL && g_str_equal (gtk_label_get_label (GTK_LABEL (label)), markup))
			return TRUE;
	}

	return FALSE;
}

static void
test_find_sidebar_match_past_text (void)
{
	g_autoptr(GInputStream) stream = g_memory_input_stream_new ();
	EvDocument *document;
	EvJob      *job;
	GtkWidget  *sidebar;
	GtkWidget  *window;
	GtkWidget  *list_view;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = g_object_new (test_find_document_get_type (), NULL);
	g_assert_true (ev_document_load_stream (document, stream,
						EV_DOCUMENT_LOAD_FLAG_NONE,
						NULL, NULL));

	sidebar = ev_find_sidebar_new ();
	gtk_widget_set_vexpand (gtk_widget_get_first_child (sidebar), TRUE);
	list_view = find_widget (sidebar, GTK_TYPE_LIST_VIEW);
	window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (window), 300, 400);
	gtk_window_set_child (GTK_WINDOW (window), sidebar);
	gtk_window_present (GTK_WINDOW (window));

	job = ev_job_find_new (document, 0, G_N_ELEMENTS (page_texts),
			       FIND_TEXT, EV_FIND_DEFAULT);
	ev_find_sidebar_start (EV_FIND_SIDEBAR (sidebar), EV_JOB_FIND (job));
	while (ev_job_run (job));
	g_assert_true (ev_job_is_finished (job));

	ev_find_sidebar_update (EV_FIND_SIDEBAR (sidebar));
	while (g_main_context_iteration (NULL, FALSE));

	g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (list_view)))),
			  ==, 2);

	/* The match ends with the page text */
	ev_test_wait_until (has_result (list_view, "ab<span weight=\"bold\">c</span>"));
	g_assert_true (has_result (list_view, "ab<span weight=\"bold\">c</span>"));

	/* No surrounding text for a match beyond the text */
	ev_test_wait_until (has_result (list_view, "<b>c&amp;defghi</b>"));
	g_assert_true (has_result (list_view, "<b>c&amp;defghi</b>"));

	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (job);
	g_object_unref (document);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/find-sidebar/match-past-text",
			 test_find_sidebar_match_past_text);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
