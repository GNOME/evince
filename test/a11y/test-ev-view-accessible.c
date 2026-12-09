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

#include <evince-view.h>

typedef struct {
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
} Fixture;

typedef gboolean (* Predicate) (gpointer data);

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

static gboolean
wait_for (Predicate predicate,
	  gpointer  data)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!predicate (data)) {
		if (timed_out)
			return FALSE;
		g_main_context_iteration (NULL, TRUE);
	}
	g_source_remove (timeout_id);

	return TRUE;
}

static void
process_events (void)
{
	gint i;

	for (i = 0; i < 20; i++) {
		while (gtk_events_pending ())
			gtk_main_iteration ();
		ev_job_scheduler_wait ();
	}
	while (gtk_events_pending ())
		gtk_main_iteration ();
}

static EvDocument *
load_document (const gchar *dir,
	       const gchar *filename)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	EvDocument *document;

	path = g_test_build_filename (G_TEST_DIST, dir, filename, NULL);
	uri = g_filename_to_uri (path, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);

	return document;
}

static AtkObject *
ref_page (Fixture *fixture,
	  gint     index)
{
	return atk_object_ref_accessible_child (gtk_widget_get_accessible (fixture->view), index);
}

static gboolean
has_children (gpointer data)
{
	return atk_object_get_n_accessible_children (data) > 0;
}

static gboolean
fixture_setup (Fixture     *fixture,
	       const gchar *dir,
	       const gchar *filename)
{
	GtkWidget *scrolled_window;
	AtkObject *page;
	gboolean   loaded;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return FALSE;
	}

	fixture->document = load_document (dir, filename);
	fixture->model = ev_document_model_new_with_document (fixture->document);
	fixture->window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size (GTK_WINDOW (fixture->window), 600, 800);
	scrolled_window = gtk_scrolled_window_new (NULL, NULL);
	fixture->view = ev_view_new ();
	ev_view_set_model (EV_VIEW (fixture->view), fixture->model);
	gtk_container_add (GTK_CONTAINER (scrolled_window), fixture->view);
	gtk_container_add (GTK_CONTAINER (fixture->window), scrolled_window);
	gtk_widget_show_all (fixture->window);

	page = ref_page (fixture, 0);
	loaded = wait_for (has_children, page);
	g_object_unref (page);
	g_assert_true (loaded);

	return TRUE;
}

static void
fixture_teardown (Fixture *fixture)
{
	if (fixture->window)
		gtk_widget_destroy (fixture->window);
	process_events ();
	g_clear_object (&fixture->model);
	g_clear_object (&fixture->document);
}

/* Returns the first descendant of @accessible with @role, or NULL */
static AtkObject *
ref_descendant_by_role (AtkObject *accessible,
			AtkRole    role)
{
	gint i, n;

	n = atk_object_get_n_accessible_children (accessible);
	for (i = 0; i < n; i++) {
		AtkObject *child = atk_object_ref_accessible_child (accessible, i);
		AtkObject *found;

		if (child == NULL)
			continue;
		if (atk_object_get_role (child) == role)
			return child;

		found = ref_descendant_by_role (child, role);
		g_object_unref (child);
		if (found)
			return found;
	}

	return NULL;
}

static void
test_annotation_name (void)
{
	Fixture     fixture = { 0, };
	AtkObject  *page;
	AtkObject  *annot;
	const gchar *name;

	if (!fixture_setup (&fixture, "../data", "test-features.pdf"))
		return;

	page = ref_page (&fixture, 0);
	annot = ref_descendant_by_role (page, ATK_ROLE_COMMENT);
	g_assert_nonnull (annot);

	/* The name returned earlier stays valid */
	name = atk_object_get_name (annot);
	g_assert_nonnull (name);
	g_assert_cmpstr (atk_object_get_name (annot), ==, name);

	g_object_unref (annot);
	g_object_unref (page);
	fixture_teardown (&fixture);
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);
	/* test-features.pdf has a square annotation, and the PDF backend
	 * warns about it in a thread */
	g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libview/accessible/annotation-name", test_annotation_name);

	return g_test_run ();
}
