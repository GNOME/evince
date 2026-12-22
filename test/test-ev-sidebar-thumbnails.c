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

/* How the thumbnail sidebar behaves, seen from outside: the rows of its
 * list store (page, thumbnail set, pending job) and the layout of its
 * icon view. They pin the behaviour of the GtkIconView implementation,
 * so a port to another widget can be compared against it. */

#include <config.h>

#include <gtk/gtk.h>

#include "ev-init.h"
#include "ev-jobs.h"
#include "ev-test-utils.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails.h"

/* Columns of the list store, as in ev-sidebar-thumbnails.c */
enum {
	COLUMN_PAGE_STRING,
	COLUMN_SURFACE,
	COLUMN_THUMBNAIL_SET,
	COLUMN_JOB,
};

#define WAIT_MS 10000

/* The sidebar cannot be narrower than its icon view (131 pixels) */
#define MIN_WIDTH 140

typedef struct {
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkIconView     *icon_view;
	GtkTreeModel    *store;
	GtkAdjustment   *vadjustment;
	EvDocument      *document;
	EvDocumentModel *model;
} Fixture;

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

/* Runs the main loop until @func returns TRUE; fails after WAIT_MS */
static gboolean
wait_for (gboolean (*func) (gpointer), gpointer data)
{
	gboolean timed_out = FALSE;
	guint    id = g_timeout_add (WAIT_MS, timeout_cb, &timed_out);
	gboolean result;

	while (!(result = func (data)) && !timed_out)
		g_main_context_iteration (NULL, TRUE);

	if (result)
		g_source_remove (id);

	return result;
}

/* Lets pending idle sources and a few frames run */
static void
settle (void)
{
	for (guint i = 0; i < 8; i++) {
		gboolean timed_out = FALSE;
		guint    id = g_timeout_add (10, timeout_cb, &timed_out);

		while (!timed_out)
			g_main_context_iteration (NULL, TRUE);
		(void) id;
	}
}

static GtkIconView *
find_icon_view (GtkWidget *widget)
{
	if (GTK_IS_ICON_VIEW (widget))
		return GTK_ICON_VIEW (widget);

	for (GtkWidget *child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkIconView *found = find_icon_view (child);

		if (found != NULL)
			return found;
	}

	return NULL;
}

static GtkScrolledWindow *
find_scrolled_window (GtkWidget *widget)
{
	if (GTK_IS_SCROLLED_WINDOW (widget))
		return GTK_SCROLLED_WINDOW (widget);

	for (GtkWidget *child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkScrolledWindow *found = find_scrolled_window (child);

		if (found != NULL)
			return found;
	}

	return NULL;
}

static gint
n_rows (Fixture *f)
{
	return gtk_tree_model_iter_n_children (f->store, NULL);
}

/* Whether the row has its thumbnail, and whether a job is pending */
static void
get_row_state (Fixture  *f,
	       gint      row,
	       gboolean *thumbnail_set,
	       gboolean *has_job,
	       gboolean *has_pixbuf)
{
	GtkTreeIter iter;
	GdkPixbuf  *pixbuf = NULL;
	GObject    *job = NULL;
	gboolean    set = FALSE;

	g_assert_true (gtk_tree_model_iter_nth_child (f->store, &iter, NULL, row));
	gtk_tree_model_get (f->store, &iter,
			    COLUMN_SURFACE, &pixbuf,
			    COLUMN_THUMBNAIL_SET, &set,
			    COLUMN_JOB, &job,
			    -1);

	if (thumbnail_set != NULL)
		*thumbnail_set = set;
	if (has_job != NULL)
		*has_job = job != NULL;
	if (has_pixbuf != NULL)
		*has_pixbuf = pixbuf != NULL;

	g_clear_object (&pixbuf);
	g_clear_object (&job);
}

/* A thumbnail was requested for the row: rendered or being rendered */
static gboolean
row_requested (Fixture *f,
	       gint     row)
{
	gboolean set, job;

	get_row_state (f, row, &set, &job, NULL);

	return set || job;
}

typedef struct {
	Fixture *f;
	gint     row;
} RowArg;

static gboolean
row_is_set (gpointer data)
{
	RowArg   *arg = data;
	gboolean  set;

	get_row_state (arg->f, arg->row, &set, NULL, NULL);

	return set;
}

static gboolean
row_is_blank (Fixture *f,
	      gint     row)
{
	gboolean set, job, pixbuf;

	get_row_state (f, row, &set, &job, &pixbuf);

	return set && !job && !pixbuf;
}

static gint
selected_row (Fixture *f)
{
	GList *selected = gtk_icon_view_get_selected_items (f->icon_view);
	gint   row = -1;

	if (selected != NULL) {
		g_assert_null (selected->next);
		row = gtk_tree_path_get_indices (selected->data)[0];
	}
	g_list_free_full (selected, (GDestroyNotify) gtk_tree_path_free);

	return row;
}

static gboolean
get_visible_rows (Fixture *f,
		  gint    *first,
		  gint    *last)
{
	GtkTreePath *start, *end;

	if (!gtk_icon_view_get_visible_range (f->icon_view, &start, &end))
		return FALSE;

	*first = gtk_tree_path_get_indices (start)[0];
	*last = gtk_tree_path_get_indices (end)[0];
	gtk_tree_path_free (start);
	gtk_tree_path_free (end);

	return TRUE;
}

/* Number of items on the first line of the icon view */
static gint
n_columns (Fixture *f)
{
	GdkRectangle first, rect;
	gint         columns = 0;
	gint         rows = n_rows (f);

	for (gint i = 0; i < rows; i++) {
		GtkTreePath *path = gtk_tree_path_new_from_indices (i, -1);
		gboolean     ok = gtk_icon_view_get_cell_rect (f->icon_view, path, NULL, &rect);

		gtk_tree_path_free (path);
		if (!ok)
			return 0;
		if (i == 0)
			first = rect;
		if (rect.y != first.y)
			break;
		columns++;
	}

	return columns;
}

static gboolean
sidebar_has_width (gpointer data)
{
	Fixture *f = data;
	gint     requested;

	gtk_widget_get_size_request (f->sidebar, &requested, NULL);

	return gtk_widget_get_width (f->sidebar) == requested;
}

/* The sidebar is as wide as @width and its icon view has been laid out */
static void
set_sidebar_width (Fixture *f,
		   gint     width)
{
	gtk_widget_set_size_request (f->sidebar, width, -1);
	g_assert_true (wait_for (sidebar_has_width, f));
	settle ();
}

static gboolean
is_visible_range_set (gpointer data)
{
	gint first, last;

	return get_visible_rows (data, &first, &last);
}

/* The rows the sidebar renders: the visible ones plus as many before
 * and after them */
static void
get_rendered_rows (Fixture *f,
		   gint    *first,
		   gint    *last)
{
	gint visible_first, visible_last, n;

	g_assert_true (get_visible_rows (f, &visible_first, &visible_last));
	n = visible_last - visible_first + 1;
	*first = MAX (0, visible_first - n);
	*last = MIN (n_rows (f) - 1, visible_last + n);
}

static gboolean
is_rendered_range_done (gpointer data)
{
	Fixture *f = data;
	gint     first, last;

	if (!get_visible_rows (f, &first, &last))
		return FALSE;

	get_rendered_rows (f, &first, &last);
	for (gint i = first; i <= last; i++) {
		gboolean set;

		get_row_state (f, i, &set, NULL, NULL);
		if (!set)
			return FALSE;
	}

	return TRUE;
}

static void
wait_for_thumbnails (Fixture *f)
{
	g_assert_true (wait_for (is_rendered_range_done, f));
	settle ();
}

static void
fixture_set_up (Fixture      *f,
		const gchar  *filename,
		EvPageLayout  layout,
		gboolean      odd_left,
		gint          width)
{
	f->document = ev_test_load_document_or_fail (filename);
	f->model = ev_document_model_new ();
	ev_document_model_set_page_layout (f->model, layout);
	ev_document_model_set_dual_page_odd_pages_left (f->model, odd_left);

	f->sidebar = g_object_ref_sink (ev_sidebar_thumbnails_new ());
	gtk_widget_set_halign (f->sidebar, GTK_ALIGN_START);
	gtk_widget_set_size_request (f->sidebar, width, -1);
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (f->sidebar), f->model);

	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 900, 500);
	gtk_window_set_child (GTK_WINDOW (f->window), f->sidebar);

	ev_document_model_set_document (f->model, f->document);

	f->icon_view = find_icon_view (f->sidebar);
	g_assert_nonnull (f->icon_view);
	f->store = gtk_icon_view_get_model (f->icon_view);
	f->vadjustment = gtk_scrolled_window_get_vadjustment (find_scrolled_window (f->sidebar));

	gtk_window_present (GTK_WINDOW (f->window));
	g_assert_true (wait_for (sidebar_has_width, f));
	g_assert_true (wait_for (is_visible_range_set, f));
	wait_for_thumbnails (f);
}

static void
fixture_tear_down (Fixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_object_unref (f->sidebar);
	g_object_unref (f->model);
	g_object_unref (f->document);
	settle ();
}

/* Widths at which the icon view has 1, 2 and 3 columns, found by
 * trying: the sidebar derives them from the style of the icon view */
static gint columns_width[4];

static void
find_column_widths (void)
{
	Fixture f;

	if (columns_width[1] != 0)
		return;

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, MIN_WIDTH);
	g_assert_cmpint (n_columns (&f), ==, 1);
	columns_width[1] = MIN_WIDTH;

	/* The columns grow with the width: bisect the first width of
	 * each count */
	for (gint columns = 2; columns <= 3; columns++) {
		gint low = columns_width[columns - 1];
		gint high = 700;

		set_sidebar_width (&f, high);
		g_assert_cmpint (n_columns (&f), >=, columns);

		while (high - low > 1) {
			gint middle = (low + high) / 2;

			set_sidebar_width (&f, middle);
			if (n_columns (&f) >= columns)
				high = middle;
			else
				low = middle;
		}
		columns_width[columns] = high;
	}

	fixture_tear_down (&f);
}

static gboolean
page_is (gpointer data)
{
	gpointer *args = data;

	return ev_document_model_get_page (args[0]) == GPOINTER_TO_INT (args[1]);
}

static gboolean
row_is_selected (gpointer data)
{
	gpointer *args = data;

	return selected_row (args[0]) == GPOINTER_TO_INT (args[1]);
}

static void
select_row (Fixture *f,
	    gint     row)
{
	GtkTreePath *path = gtk_tree_path_new_from_indices (row, -1);

	gtk_icon_view_select_path (f->icon_view, path);
	gtk_tree_path_free (path);
}

static void
count_page_changed_cb (EvDocumentModel *model,
		       gint             old_page,
		       gint             new_page,
		       gint            *count)
{
	(*count)++;
}

/* 1. The selection follows the current page, and the page follows the
 * selection */
static void
test_selection_follows_page (void)
{
	Fixture  f;
	gint     changes = 0;
	gpointer args[2];

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);

	/* The first page is current when the document is loaded */
	g_assert_cmpint (selected_row (&f), ==, 0);

	g_signal_connect (f.model, "page-changed", G_CALLBACK (count_page_changed_cb), &changes);

	ev_document_model_set_page (f.model, 5);
	g_assert_cmpint (selected_row (&f), ==, 5);
	g_assert_cmpint (changes, ==, 1);

	ev_document_model_set_page (f.model, 30);
	g_assert_cmpint (selected_row (&f), ==, 30);
	/* The selected thumbnail is scrolled into view */
	args[0] = &f;
	args[1] = GINT_TO_POINTER (30);
	settle ();
	g_assert_true (wait_for (row_is_selected, args));
	g_assert_true (gtk_adjustment_get_value (f.vadjustment) > 0);
	g_assert_cmpint (changes, ==, 2);

	/* Selecting a thumbnail changes the page, once */
	select_row (&f, 12);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 12);
	g_assert_cmpint (selected_row (&f), ==, 12);
	g_assert_cmpint (changes, ==, 3);

	args[0] = f.model;
	args[1] = GINT_TO_POINTER (12);
	g_assert_true (wait_for (page_is, args));

	fixture_tear_down (&f);
}

/* 2. In dual mode with the odd pages on the right, a blank cell before
 * page one pairs the columns as the view does (issue #30) */
static void
test_blank_first_page_dual (void)
{
	Fixture f;
	gint    rows;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	/* Dual mode with the odd pages on the left: no blank cell, then
	 * the preference toggles it */
	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_DUAL, TRUE,
			columns_width[2]);
	rows = n_rows (&f);
	g_assert_cmpint (rows, ==, 40);
	g_assert_cmpint (n_columns (&f), ==, 2);
	g_assert_false (row_is_blank (&f, 0));

	ev_document_model_set_page (f.model, 3);
	g_assert_cmpint (selected_row (&f), ==, 3);

	ev_document_model_set_dual_page_odd_pages_left (f.model, FALSE);
	g_assert_cmpint (n_rows (&f), ==, rows + 1);
	g_assert_true (row_is_blank (&f, 0));
	g_assert_false (row_is_blank (&f, 1));
	settle ();
	g_assert_cmpint (n_columns (&f), ==, 2);
	/* The selection moved with the page */
	g_assert_cmpint (selected_row (&f), ==, 4);

	/* Rows are the pages shifted by one */
	ev_document_model_set_page (f.model, 6);
	g_assert_cmpint (selected_row (&f), ==, 7);

	select_row (&f, 10);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 9);

	/* The blank cell cannot be selected */
	select_row (&f, 0);
	g_assert_cmpint (selected_row (&f), ==, -1);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 9);

	/* The page numbers of the cells are still the page labels */
	{
		GtkTreeIter iter;
		gchar      *text;

		g_assert_true (gtk_tree_model_iter_nth_child (f.store, &iter, NULL, 1));
		gtk_tree_model_get (f.store, &iter, COLUMN_PAGE_STRING, &text, -1);
		g_assert_cmpstr (text, ==, "<i>1</i>");
		g_free (text);
	}

	/* Also after the thumbnails are rendered again */
	ev_document_model_set_inverted_colors (f.model, TRUE);
	settle ();
	g_assert_cmpint (n_rows (&f), ==, rows + 1);
	g_assert_true (row_is_blank (&f, 0));
	g_assert_cmpint (selected_row (&f), ==, 10);

	ev_document_model_set_dual_page_odd_pages_left (f.model, TRUE);
	g_assert_cmpint (n_rows (&f), ==, rows);
	g_assert_false (row_is_blank (&f, 0));

	fixture_tear_down (&f);
}

static void
test_blank_first_page_not_in_single_layout (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE,
			columns_width[2]);

	ev_document_model_set_dual_page_odd_pages_left (f.model, FALSE);
	g_assert_cmpint (n_rows (&f), ==, 40);
	g_assert_false (row_is_blank (&f, 0));

	fixture_tear_down (&f);
}

/* The blank cell is only added when the sidebar is one or two columns
 * wide; with three or more the user has a custom layout */
static void
test_blank_first_page_columns (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	for (gint columns = 1; columns <= 3; columns++) {
		fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_DUAL, TRUE,
				columns_width[columns]);
		g_assert_cmpint (n_columns (&f), ==, columns);

		ev_document_model_set_dual_page_odd_pages_left (f.model, FALSE);
		g_assert_cmpint (n_rows (&f), ==, columns < 3 ? 41 : 40);
		g_assert_true (row_is_blank (&f, 0) == (columns < 3));

		fixture_tear_down (&f);
	}
}

/* 3. The number of columns follows the width of the sidebar */
static void
test_columns_follow_width (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE,
			columns_width[1]);
	g_assert_cmpint (n_columns (&f), ==, 1);

	set_sidebar_width (&f, columns_width[2]);
	g_assert_cmpint (n_columns (&f), ==, 2);
	set_sidebar_width (&f, columns_width[2] + 4);
	g_assert_cmpint (n_columns (&f), ==, 2);

	set_sidebar_width (&f, columns_width[3]);
	g_assert_cmpint (n_columns (&f), ==, 3);

	set_sidebar_width (&f, columns_width[2] - 2);
	g_assert_cmpint (n_columns (&f), ==, 1);

	/* The selected thumbnail stays selected when the columns change */
	ev_document_model_set_page (f.model, 9);
	set_sidebar_width (&f, columns_width[2]);
	g_assert_cmpint (selected_row (&f), ==, 9);

	fixture_tear_down (&f);
}

/* Turning dual mode on adds the blank cell */
static void
test_blank_first_page_follows_layout (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, FALSE,
			columns_width[2]);
	g_assert_cmpint (n_rows (&f), ==, 40);

	ev_document_model_set_page_layout (f.model, EV_PAGE_LAYOUT_DUAL);
	settle ();
	g_assert_cmpint (n_rows (&f), ==, 41);
	g_assert_true (row_is_blank (&f, 0));

	fixture_tear_down (&f);
}

static gboolean
is_row_visible (gpointer data)
{
	RowArg *arg = data;
	gint    first, last;

	return get_visible_rows (arg->f, &first, &last) &&
		arg->row >= first && arg->row <= last;
}

/* The current page stays visible when the columns change */
static void
test_current_page_visible_after_resize (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE,
			columns_width[3]);
	ev_document_model_set_page (f.model, 20);
	settle ();

	set_sidebar_width (&f, columns_width[1]);
	g_assert_cmpint (n_columns (&f), ==, 1);
	/* The scroll may be animated */
	g_assert_true (wait_for (is_row_visible, &(RowArg) { &f, 20 }));

	fixture_tear_down (&f);
}

static void
test_blank_first_page_follows_width (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	find_column_widths ();

	/* Dual mode, odd pages on the right, but a sidebar of three columns:
	 * no blank cell. Narrowing it to two columns adds it */
	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_DUAL, FALSE,
			columns_width[3]);
	g_assert_cmpint (n_rows (&f), ==, 40);

	set_sidebar_width (&f, columns_width[2]);
	g_assert_cmpint (n_columns (&f), ==, 2);
	g_assert_cmpint (n_rows (&f), ==, 41);
	g_assert_true (row_is_blank (&f, 0));

	fixture_tear_down (&f);
}

/* 4. Only the visible thumbnails and as many before and after them get
 * a render job */
static void
test_jobs_only_near_visible_rows (void)
{
	Fixture f;
	gint    first, last, top_last, bottom_first;
	gint    rows;
	gdouble upper, page_size;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);
	rows = n_rows (&f);
	g_assert_cmpint (rows, ==, 40);

	/* At the top: the visible rows and as many after them, none before */
	g_assert_true (get_visible_rows (&f, &first, &last));
	g_assert_cmpint (first, ==, 0);
	get_rendered_rows (&f, &first, &last);
	g_assert_cmpint (first, ==, 0);
	g_assert_cmpint (last, <, rows - 1);
	for (gint i = 0; i < rows; i++)
		g_assert_true (row_requested (&f, i) == (i <= last));
	top_last = last;

	/* Scrolled to the bottom */
	upper = gtk_adjustment_get_upper (f.vadjustment);
	page_size = gtk_adjustment_get_page_size (f.vadjustment);
	gtk_adjustment_set_value (f.vadjustment, upper - page_size);
	g_assert_true (get_visible_rows (&f, &first, &last));
	g_assert_cmpint (last, ==, rows - 1);
	wait_for_thumbnails (&f);

	get_rendered_rows (&f, &first, &last);
	bottom_first = first;
	g_assert_cmpint (bottom_first, >, top_last + 1);
	for (gint i = 0; i < rows; i++) {
		/* The rows of the top keep their thumbnails, the ones in
		 * between never got a job */
		gboolean expected = i <= top_last || i >= bottom_first;

		g_assert_true (row_requested (&f, i) == expected);
	}

	fixture_tear_down (&f);
}

/* The sidebar cancels its jobs and stops listening to the model when it
 * is destroyed: they would run on the freed sidebar */
static void
test_jobs_cancelled_on_dispose (void)
{
	Fixture f;
	EvJob  *job = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);

	/* Get one of the jobs for the pages at the bottom */
	gtk_adjustment_set_value (f.vadjustment, gtk_adjustment_get_upper (f.vadjustment));
	while (job == NULL) {
		GtkTreeIter iter;

		g_assert_true (gtk_tree_model_iter_nth_child (f.store, &iter, NULL, n_rows (&f) - 1));
		gtk_tree_model_get (f.store, &iter, COLUMN_JOB, &job, -1);
		if (job == NULL)
			g_main_context_iteration (NULL, FALSE);
	}

	gtk_window_destroy (GTK_WINDOW (f.window));
	g_object_unref (f.sidebar);

	g_assert_true (g_cancellable_is_cancelled (job->cancellable));
	g_object_unref (job);

	ev_document_model_set_page (f.model, 5);
	ev_document_model_set_inverted_colors (f.model, TRUE);
	settle ();

	g_object_unref (f.model);
	g_object_unref (f.document);
}

/* No job at all while the sidebar is not shown */
static void
test_no_jobs_when_not_mapped (void)
{
	Fixture f;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	f.document = ev_test_load_document_or_fail ("test-many-pages.pdf");
	f.model = ev_document_model_new ();
	f.sidebar = g_object_ref_sink (ev_sidebar_thumbnails_new ());
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (f.sidebar), f.model);
	ev_document_model_set_document (f.model, f.document);
	f.icon_view = find_icon_view (f.sidebar);
	f.store = gtk_icon_view_get_model (f.icon_view);

	settle ();
	g_assert_cmpint (n_rows (&f), ==, 40);
	for (gint i = 0; i < 40; i++)
		g_assert_false (row_requested (&f, i));

	g_object_unref (f.sidebar);
	g_object_unref (f.model);
	g_object_unref (f.document);
	settle ();
}

static void
get_row_pixbuf_size (Fixture *f,
		     gint     row,
		     gint    *width,
		     gint    *height)
{
	GtkTreeIter iter;
	GdkPixbuf  *pixbuf;

	g_assert_true (gtk_tree_model_iter_nth_child (f->store, &iter, NULL, row));
	gtk_tree_model_get (f->store, &iter, COLUMN_SURFACE, &pixbuf, -1);
	g_assert_nonnull (pixbuf);
	*width = gdk_pixbuf_get_width (pixbuf);
	*height = gdk_pixbuf_get_height (pixbuf);
	g_object_unref (pixbuf);
}

/* 5. A change of the scale factor of the display starts again: every
 * row loses its thumbnail and the visible ones are rendered again, at
 * the same size in logical pixels. The zoom of the view is not related */
static void
test_scale_factor_change_renders_again (void)
{
	Fixture f;
	gint    width, height, new_width, new_height;
	gint    first, last;
	gboolean requested[40];

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);
	get_row_pixbuf_size (&f, 0, &width, &height);
	for (gint i = 0; i < 40; i++)
		requested[i] = row_requested (&f, i);

	/* The zoom of the view does not touch the thumbnails */
	ev_document_model_set_scale (f.model, 2.0);
	settle ();
	for (gint i = 0; i < 40; i++)
		g_assert_true (row_requested (&f, i) == requested[i]);
	get_row_pixbuf_size (&f, 0, &new_width, &new_height);
	g_assert_cmpint (new_width, ==, width);
	g_assert_cmpint (new_height, ==, height);

	/* A new scale factor of the sidebar */
	g_object_notify (G_OBJECT (f.sidebar), "scale-factor");
	for (gint i = 0; i < 40; i++)
		g_assert_false (row_requested (&f, i));

	/* The current page is rendered again, at the same size */
	g_assert_true (wait_for (row_is_set, &(RowArg) { &f, 0 }));
	settle ();
	g_assert_true (row_requested (&f, 0));
	get_row_pixbuf_size (&f, 0, &new_width, &new_height);
	g_assert_cmpint (new_width, ==, width);
	g_assert_cmpint (new_height, ==, height);

	/* The current page is selected again */
	g_assert_cmpint (selected_row (&f), ==, 0);

	/* The visible thumbnails, as before the change */
	get_rendered_rows (&f, &first, &last);
	for (gint i = first; i <= last; i++)
		g_assert_true (row_requested (&f, i));

	fixture_tear_down (&f);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/shell/sidebar-thumbnails/selection-follows-page",
			 test_selection_follows_page);
	g_test_add_func ("/shell/sidebar-thumbnails/blank-first-page/dual",
			 test_blank_first_page_dual);
	g_test_add_func ("/shell/sidebar-thumbnails/blank-first-page/single-layout",
			 test_blank_first_page_not_in_single_layout);
	g_test_add_func ("/shell/sidebar-thumbnails/blank-first-page/columns",
			 test_blank_first_page_columns);
	g_test_add_func ("/shell/sidebar-thumbnails/blank-first-page/follows-layout",
			 test_blank_first_page_follows_layout);
	g_test_add_func ("/shell/sidebar-thumbnails/blank-first-page/follows-width",
			 test_blank_first_page_follows_width);
	g_test_add_func ("/shell/sidebar-thumbnails/columns-follow-width",
			 test_columns_follow_width);
	g_test_add_func ("/shell/sidebar-thumbnails/current-page-visible-after-resize",
			 test_current_page_visible_after_resize);
	g_test_add_func ("/shell/sidebar-thumbnails/jobs/only-near-visible-rows",
			 test_jobs_only_near_visible_rows);
	g_test_add_func ("/shell/sidebar-thumbnails/jobs/cancelled-on-dispose",
			 test_jobs_cancelled_on_dispose);
	g_test_add_func ("/shell/sidebar-thumbnails/jobs/none-when-not-mapped",
			 test_no_jobs_when_not_mapped);
	g_test_add_func ("/shell/sidebar-thumbnails/scale-factor-change",
			 test_scale_factor_change_renders_again);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
