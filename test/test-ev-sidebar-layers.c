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

#include <gtk/gtk.h>

#include "ev-document-layers.h"
#include "ev-document-model.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-sidebar-layers.h"
#include "ev-test-utils.h"

typedef struct {
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkWidget       *list_view;
	gint             changed;
} Fixture;

static void
count_cb (gint *count)
{
	(*count)++;
}

static GtkWidget *
find_label (GtkWidget   *widget,
	    const gchar *text)
{
	GtkWidget *child, *found = NULL;

	if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) &&
	    g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_label (child, text);

	return found;
}

static GListModel *
get_rows (Fixture *f)
{
	return G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (f->list_view)));
}

static void
load (Fixture     *f,
      const gchar *filename)
{
	EvDocument *document = ev_test_load_document_or_fail (filename);

	ev_document_model_set_document (f->model, document);
	g_object_unref (document);
}

/* The rows of the parent and the title start collapsed */
static void
expand_all (Fixture *f)
{
	guint i;

	g_assert_cmpuint (g_list_model_get_n_items (get_rows (f)), ==, 2);
	for (i = 0; i < g_list_model_get_n_items (get_rows (f)); i++) {
		GtkTreeListRow *row = g_list_model_get_item (get_rows (f), i);

		gtk_tree_list_row_set_expanded (row, TRUE);
		g_object_unref (row);
	}
	g_assert_cmpuint (g_list_model_get_n_items (get_rows (f)), ==, 6);
	ev_test_wait_until (find_label (f->sidebar, "Option B") != NULL);
}

static gboolean
fixture_init (Fixture *f)
{
	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display");
		return FALSE;
	}

	f->changed = 0;
	f->model = ev_document_model_new ();
	f->sidebar = g_object_new (EV_TYPE_SIDEBAR_LAYERS, "document-model", f->model, NULL);
	g_object_get (f->sidebar, "main-widget", &f->list_view, NULL);
	g_object_unref (f->list_view);
	g_signal_connect_swapped (f->sidebar, "layers_visibility_changed",
				  G_CALLBACK (count_cb), &f->changed);

	/* The list only has rows in a window */
	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 300, 400);
	gtk_window_set_child (GTK_WINDOW (f->window), f->sidebar);
	gtk_window_present (GTK_WINDOW (f->window));

	load (f, "test-layers.pdf");
	ev_test_wait_until (find_label (f->sidebar, "Options") != NULL);
	expand_all (f);

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_object_unref (f->model);

	/* No job must run while the process exits */
	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE))
		;
}

static GtkCheckButton *
get_check (Fixture     *f,
	   const gchar *title)
{
	GtkWidget *label = find_label (f->sidebar, title);

	g_assert_nonnull (label);

	return GTK_CHECK_BUTTON (gtk_widget_get_prev_sibling (label));
}

static void
assert_row (Fixture     *f,
	    const gchar *title,
	    gboolean     visible,
	    gboolean     enabled)
{
	GtkCheckButton *check = get_check (f, title);

	g_assert_true (gtk_widget_get_visible (GTK_WIDGET (check)));
	g_assert_cmpint (gtk_check_button_get_active (check), ==, visible);
	g_assert_cmpint (gtk_widget_is_sensitive (GTK_WIDGET (check)), ==, enabled);
}

static void
test_rows (void)
{
	Fixture f;

	if (!fixture_init (&f))
		return;

	/* The titles come from the document, and are shown as text */
	assert_row (&f, "Parent", TRUE, TRUE);
	assert_row (&f, "Child <one> & co", TRUE, TRUE);
	assert_row (&f, "Child two", FALSE, TRUE);
	assert_row (&f, "Option A", TRUE, TRUE);
	assert_row (&f, "Option B", FALSE, TRUE);
	g_assert_false (gtk_widget_get_visible (GTK_WIDGET (get_check (&f, "Options"))));
	g_assert_cmpint (f.changed, ==, 0);

	fixture_clear (&f);
}

static void
test_toggle (void)
{
	Fixture f;

	if (!fixture_init (&f))
		return;

	/* The layers below a hidden one cannot be changed */
	gtk_widget_activate (GTK_WIDGET (get_check (&f, "Parent")));
	g_assert_cmpint (f.changed, ==, 1);
	assert_row (&f, "Parent", FALSE, TRUE);
	assert_row (&f, "Child <one> & co", TRUE, FALSE);
	assert_row (&f, "Child two", FALSE, FALSE);
	assert_row (&f, "Option A", TRUE, TRUE);
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 1);
	g_assert_cmpint (f.changed, ==, 1);
	assert_row (&f, "Child <one> & co", TRUE, FALSE);

	/* With the row, as Enter does */
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 0);
	g_assert_cmpint (f.changed, ==, 2);
	assert_row (&f, "Parent", TRUE, TRUE);
	assert_row (&f, "Child <one> & co", TRUE, TRUE);

	/* A title has nothing to change */
	gtk_widget_activate_action (f.list_view, "list.activate-item", "u", 3);
	g_assert_cmpint (f.changed, ==, 2);

	/* Only one layer of a radio group is visible */
	gtk_widget_activate (GTK_WIDGET (get_check (&f, "Option B")));
	g_assert_cmpint (f.changed, ==, 3);
	assert_row (&f, "Option A", FALSE, TRUE);
	assert_row (&f, "Option B", TRUE, TRUE);

	fixture_clear (&f);
}

/* A link of the document can change the layers too */
static void
test_update (void)
{
	Fixture f;
	EvDocumentLayers *layers;
	GtkTreeListRow *row;
	EvLayerItem *item;

	if (!fixture_init (&f))
		return;

	layers = EV_DOCUMENT_LAYERS (ev_document_model_get_document (f.model));
	row = g_list_model_get_item (get_rows (&f), 0);
	item = gtk_tree_list_row_get_item (row);
	ev_document_layers_hide_layer (layers, ev_layer_item_get_layer (item));
	g_object_unref (item);
	g_object_unref (row);

	ev_sidebar_layers_update_layers_state (EV_SIDEBAR_LAYERS (f.sidebar));
	assert_row (&f, "Parent", FALSE, TRUE);
	assert_row (&f, "Child two", FALSE, FALSE);
	g_assert_cmpint (f.changed, ==, 0);

	fixture_clear (&f);
}

static void
test_change_document (void)
{
	Fixture f;

	if (!fixture_init (&f))
		return;

	load (&f, "test-more.pdf");
	g_assert_cmpuint (g_list_model_get_n_items (get_rows (&f)), ==, 0);
	ev_test_wait_until (find_label (f.sidebar, "Hidden layer") != NULL);
	assert_row (&f, "Visible layer", TRUE, TRUE);
	assert_row (&f, "Hidden layer", FALSE, TRUE);

	/* No layers */
	load (&f, "shapes.pdf");
	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE))
		;
	g_assert_cmpuint (g_list_model_get_n_items (get_rows (&f)), ==, 0);
	ev_sidebar_layers_update_layers_state (EV_SIDEBAR_LAYERS (f.sidebar));

	fixture_clear (&f);
}

int
main (int argc,
      char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/sidebar-layers/rows", test_rows);
	g_test_add_func ("/shell/sidebar-layers/toggle", test_toggle);
	g_test_add_func ("/shell/sidebar-layers/update", test_update);
	g_test_add_func ("/shell/sidebar-layers/change-document", test_change_document);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
