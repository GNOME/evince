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
 * items (page, thumbnail, pending job) and the layout of its grid. */

#include <config.h>

#include <math.h>

#include <gtk/gtk.h>

#include "ev-init.h"
#include "ev-jobs.h"
#include "ev-test-utils.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails.h"
#include "ev-sidebar-thumbnails-private.h"

#define WAIT_MS 10000

/* One column: the sidebar cannot be narrower than its grid */
#define MIN_WIDTH 180

typedef struct {
	GtkWidget       *window;
	GtkWidget       *sidebar;
	GtkWidget       *grid;
	GListModel      *items;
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
	return g_list_model_get_n_items (f->items);
}

/* The sidebar keeps the item alive */
static EvSidebarThumbnail *
get_item (Fixture *f,
	  gint     row)
{
	EvSidebarThumbnail *item = g_list_model_get_item (f->items, row);

	g_assert_nonnull (item);
	g_object_unref (item);

	return item;
}

/* A thumbnail was requested for the row: rendered or being rendered */
static gboolean
row_requested (Fixture *f,
	       gint     row)
{
	EvSidebarThumbnail *item = get_item (f, row);

	return item->texture != NULL || item->job != NULL;
}

static gboolean
row_is_blank (Fixture *f,
	      gint     row)
{
	return get_item (f, row)->page == -1;
}

static gint
selected_row (Fixture *f)
{
	guint row = gtk_single_selection_get_selected (GTK_SINGLE_SELECTION (f->items));

	return row == GTK_INVALID_LIST_POSITION ? -1 : (gint) row;
}

static gboolean
get_cell (GtkWidget       *child,
	  gint            *row,
	  graphene_rect_t *bounds)
{
	GtkWidget *cell = gtk_widget_get_first_child (child);

	if (cell == NULL ||
	    !gtk_widget_get_child_visible (child) ||
	    !gtk_widget_compute_bounds (child, gtk_widget_get_parent (child), bounds) ||
	    bounds->size.height <= 0)
		return FALSE;

	*row = gtk_list_item_get_position (g_object_get_data (G_OBJECT (cell), "list-item"));

	return TRUE;
}

static gboolean
get_visible_rows (Fixture *f,
		  gint    *first,
		  gint    *last)
{
	graphene_rect_t bounds;
	gint            row;

	*first = G_MAXINT;
	*last = -1;
	for (GtkWidget *child = gtk_widget_get_first_child (f->grid);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (get_cell (child, &row, &bounds) &&
		    bounds.origin.y < gtk_widget_get_height (f->grid) &&
		    bounds.origin.y + bounds.size.height > 0) {
			*first = MIN (*first, row);
			*last = MAX (*last, row);
		}
	}

	return *last >= 0;
}

/* Number of items on the first line that the grid shows */
static gint
n_columns (Fixture *f)
{
	graphene_rect_t bounds;
	gint            row, first, last, columns = 0;
	gfloat          y = 0;

	g_assert_true (get_visible_rows (f, &first, &last));
	for (GtkWidget *child = gtk_widget_get_first_child (f->grid);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (!get_cell (child, &row, &bounds) || row < first)
			continue;
		if (row == first)
			y = bounds.origin.y;
		if (bounds.origin.y != y)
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

/* The sidebar is as wide as @width and its grid has been laid out */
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
		if (!row_is_blank (f, i) && get_item (f, i)->texture == NULL)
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
find_grid (Fixture *f)
{
	g_object_get (f->sidebar, "main-widget", &f->grid, NULL);
	g_assert_true (GTK_IS_GRID_VIEW (f->grid));
	g_object_unref (f->grid);
	f->items = G_LIST_MODEL (gtk_grid_view_get_model (GTK_GRID_VIEW (f->grid)));
}

static void
fixture_set_up (Fixture      *f,
		const gchar  *filename,
		EvPageLayout  layout,
		gboolean      odd_left,
		gint          width)
{
	GtkCssProvider *provider;

	f->document = ev_test_load_document_or_fail (filename);
	f->model = ev_document_model_new ();
	ev_document_model_set_page_layout (f->model, layout);
	ev_document_model_set_dual_page_odd_pages_left (f->model, odd_left);

	/* The frame of the thumbnails is in the style sheet */
	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_resource (provider, "/org/gnome/evince/style.css");
	gtk_style_context_add_provider_for_display (gdk_display_get_default (),
						    GTK_STYLE_PROVIDER (provider),
						    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref (provider);

	f->sidebar = g_object_ref_sink (ev_sidebar_thumbnails_new ());
	gtk_widget_set_halign (f->sidebar, GTK_ALIGN_START);
	gtk_widget_set_size_request (f->sidebar, width, -1);
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (f->sidebar), f->model);

	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 900, 500);
	gtk_window_set_child (GTK_WINDOW (f->window), f->sidebar);

	ev_document_model_set_document (f->model, f->document);

	find_grid (f);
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

/* Widths at which the grid has 1, 2 and 3 columns, found by trying: the
 * sidebar measures the cells */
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
	g_assert_true (gtk_widget_activate_action (f->grid, "list.select-item", "(ubb)",
						   row, FALSE, FALSE));
}

static void
count_page_changed_cb (EvDocumentModel *model,
		       gint             old_page,
		       gint             new_page,
		       gint            *count)
{
	(*count)++;
}

static gboolean
row_is_visible (gpointer data)
{
	gpointer *args = data;
	gint      row = GPOINTER_TO_INT (args[1]);
	gint      first, last;

	return get_visible_rows (args[0], &first, &last) &&
	       first <= row && row <= last;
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
	g_assert_true (wait_for (row_is_selected, args));
	g_assert_true (wait_for (row_is_visible, args));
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

static void
record_value_cb (GtkAdjustment *adjustment,
		 GArray        *values)
{
	gdouble value = gtk_adjustment_get_value (adjustment);

	g_array_append_val (values, value);
}

static gboolean
is_still (gpointer data)
{
	GArray *values = data;
	guint   len = values->len;

	for (guint i = 0; i < 4; i++)
		settle ();

	return len > 0 && values->len == len;
}

static void
check_animated_scroll (Fixture *f,
		       gint     row)
{
	g_autoptr (GArray) values = g_array_new (FALSE, FALSE, sizeof (gdouble));
	gulong   id;
	gint     first, last;
	gdouble  start = gtk_adjustment_get_value (f->vadjustment);
	gdouble  end, step;
	guint    n_between = 0;

	id = g_signal_connect (f->vadjustment, "value-changed",
			       G_CALLBACK (record_value_cb), values);
	ev_document_model_set_page (f->model, row);
	g_assert_true (wait_for (is_still, values));
	g_signal_handler_disconnect (f->vadjustment, id);

	end = gtk_adjustment_get_value (f->vadjustment);
	for (guint i = 0; i < values->len; i++) {
		gdouble value = g_array_index (values, gdouble, i);

		if (value > MIN (start, end) + 1 && value < MAX (start, end) - 1)
			n_between++;
	}
	g_assert_cmpuint (n_between, >=, 2);

	/* It does not jump at the end */
	step = values->len < 2 ? 0 :
		end - g_array_index (values, gdouble, values->len - 2);
	g_assert_cmpfloat (ABS (step), <, ABS (end - start) / 4);

	g_assert_true (get_visible_rows (f, &first, &last));
	g_assert_cmpint (first, <=, row);
	g_assert_cmpint (last, >=, row);
}

/* The sidebar moves smoothly to a page that is near, and jumps to the ones
 * that are far */
static void
test_scroll_animated (void)
{
	Fixture  f;
	gint     first, last;
	gboolean animations;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	g_object_get (gtk_settings_get_default (), "gtk-enable-animations", &animations, NULL);
	g_object_set (gtk_settings_get_default (), "gtk-enable-animations", TRUE, NULL);

	for (gint width = 300; width <= 500; width += 200) {
		fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, width);

		/* Out of sight, down and up */
		g_assert_true (get_visible_rows (&f, &first, &last));
		check_animated_scroll (&f, last + 1);
		check_animated_scroll (&f, 0);

		fixture_tear_down (&f);
	}

	g_object_set (gtk_settings_get_default (), "gtk-enable-animations", animations, NULL);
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

	/* Rows are the pages shifted by one. The blank cell, narrower than
	 * the others, is in sight when the scroll starts */
	ev_document_model_set_page (f.model, 0);
	settle ();
	ev_document_model_set_page (f.model, 6);
	g_assert_cmpint (selected_row (&f), ==, 7);

	select_row (&f, 10);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 9);

	/* The blank cell cannot be selected */
	select_row (&f, 0);
	g_assert_cmpint (selected_row (&f), ==, -1);
	g_assert_cmpint (ev_document_model_get_page (f.model), ==, 9);

	/* The page numbers of the cells are still the page labels */
	g_assert_cmpstr (get_item (&f, 1)->label, ==, "1");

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

typedef struct {
	Fixture *f;
	gint     row;
} RowArg;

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
	settle ();
	g_assert_true (get_visible_rows (&f, &first, &last));
	g_assert_cmpint (last, ==, rows - 1);
	wait_for_thumbnails (&f);

	get_rendered_rows (&f, &first, &last);
	bottom_first = first;
	g_assert_cmpint (bottom_first, >, top_last + 1);
	/* Nothing between the top and the bottom */
	for (gint i = top_last + 1; i < bottom_first; i++)
		g_assert_false (row_requested (&f, i));

	fixture_tear_down (&f);
}

/* The thumbnails out of sight are kept, not to render them again when the
 * user goes back to them */
static void
test_thumbnails_kept (void)
{
	Fixture     f;
	GdkTexture *texture;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);
	wait_for_thumbnails (&f);
	texture = g_object_ref (get_item (&f, 0)->texture);

	gtk_adjustment_set_value (f.vadjustment, gtk_adjustment_get_upper (f.vadjustment));
	settle ();
	wait_for_thumbnails (&f);
	g_assert_true (get_item (&f, 0)->texture == texture);

	gtk_adjustment_set_value (f.vadjustment, 0);
	settle ();
	g_assert_true (get_item (&f, 0)->texture == texture);
	g_object_unref (texture);

	fixture_tear_down (&f);
}

/* Over the limit of memory, the farthest thumbnails are dropped, but never
 * the ones near the visible rows */
static void
test_thumbnails_memory_limit (void)
{
	Fixture f;
	gint    first, last;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);
	wait_for_thumbnails (&f);
	ev_sidebar_thumbnails_set_memory_limit (EV_SIDEBAR_THUMBNAILS (f.sidebar), 1);

	gtk_adjustment_set_value (f.vadjustment, gtk_adjustment_get_upper (f.vadjustment));
	settle ();
	wait_for_thumbnails (&f);
	get_rendered_rows (&f, &first, &last);
	g_assert_cmpint (first, >, 0);
	for (gint i = 0; i < n_rows (&f); i++)
		g_assert_true ((get_item (&f, i)->texture != NULL) == (i >= first));

	fixture_tear_down (&f);
}

static gboolean
is_last_row_pending (gpointer data)
{
	Fixture *f = data;

	return get_item (f, n_rows (f) - 1)->job != NULL;
}

/* The sidebar cancels its jobs and stops listening to the model when it
 * is destroyed: they would run on the freed sidebar */
static void
test_jobs_cancelled_on_dispose (void)
{
	Fixture f;
	EvJob  *job;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);

	/* Get one of the jobs for the pages at the bottom */
	gtk_adjustment_set_value (f.vadjustment, gtk_adjustment_get_upper (f.vadjustment));
	g_assert_true (wait_for (is_last_row_pending, &f));
	job = g_object_ref (get_item (&f, n_rows (&f) - 1)->job);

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
	find_grid (&f);

	settle ();
	g_assert_cmpint (n_rows (&f), ==, 40);
	for (gint i = 0; i < 40; i++)
		g_assert_false (row_requested (&f, i));

	g_object_unref (f.sidebar);
	g_object_unref (f.model);
	g_object_unref (f.document);
	settle ();
}

static gdouble
get_surface_scale (Fixture *f)
{
	return gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (f->window)));
}

/* 5. The visible thumbnails are rendered again when the colours change. The
 * zoom of the view is not related */
static void
test_reload_renders_visible_again (void)
{
	Fixture     f;
	GdkTexture *texture;
	gint        first, last;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 300);
	ev_document_model_set_page (f.model, 20);
	settle ();
	wait_for_thumbnails (&f);

	texture = get_item (&f, 20)->texture;
	ev_document_model_set_scale (f.model, 2.0);
	settle ();
	g_assert_true (get_item (&f, 20)->texture == texture);

	ev_document_model_set_inverted_colors (f.model, TRUE);
	for (gint i = 0; i < 40; i++)
		g_assert_false (row_requested (&f, i));

	settle ();
	wait_for_thumbnails (&f);
	g_assert_cmpint (selected_row (&f), ==, 20);
	g_assert_true (get_visible_rows (&f, &first, &last));
	g_assert_cmpint (first, <=, 20);
	g_assert_cmpint (last, >=, 20);

	fixture_tear_down (&f);
}

/* A page takes the same space before and after it is rendered, and each
 * pixel of its thumbnail is a pixel of the display */
static void
assert_thumbnails_sharp (Fixture *f)
{
	gdouble scale = get_surface_scale (f);
	gint    border = MAX (floor (scale), 1);
	gint    first, last;
	gint64  end = g_get_monotonic_time () + WAIT_MS * 1000;

	g_test_message ("Scale %g", scale);
	wait_for_thumbnails (f);
	get_rendered_rows (f, &first, &last);
	for (gint i = first; i <= last; i++) {
		EvSidebarThumbnail *item = get_item (f, i);
		gint                height = gdk_texture_get_height (item->texture);

		g_assert_cmpint (height, ==, round (EV_SIDEBAR_THUMBNAIL_SIZE * scale) + 2 * border);
		g_assert_cmpint (gdk_texture_get_height (item->loading_icon), ==, height);
		g_assert_cmpint (gdk_texture_get_width (item->loading_icon), ==,
				 gdk_texture_get_width (item->texture));
	}

	/* The shown ones, and nothing else */
	g_assert_true (get_visible_rows (f, &first, &last));
	while (ev_test_count_unscaled_textures (f->grid) < (guint) (last - first + 1) &&
	       g_get_monotonic_time () < end)
		settle ();
	g_assert_cmpuint (ev_test_count_unscaled_textures (f->grid), >=, last - first + 1);
}

static gboolean
is_scale_new (gpointer data)
{
	gpointer *args = data;

	return fabs (get_surface_scale (args[0]) - *(gdouble *) args[1]) > 0.01;
}

/* 6. The thumbnails are rendered at the scale of the surface, also when it
 * is fractional, and when it changes */
static void
test_thumbnails_at_surface_scale (void)
{
	Fixture f;
	gdouble scale, old_scale;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	fixture_set_up (&f, "test-many-pages.pdf", EV_PAGE_LAYOUT_SINGLE, TRUE, 401);
	assert_thumbnails_sharp (&f);

	/* One logical pixel can be a fraction of a device pixel */
	gtk_adjustment_set_value (f.vadjustment, 1);
	settle ();
	assert_thumbnails_sharp (&f);

	scale = get_surface_scale (&f);
	if (scale != floor (scale)) {
		gpointer args[2] = { &f, &scale };

		old_scale = ev_test_change_monitor_scale (0);
		g_assert_cmpfloat (old_scale, !=, 0);
		g_assert_true (wait_for (is_scale_new, args));
		settle ();
		assert_thumbnails_sharp (&f);
		ev_test_change_monitor_scale (old_scale);
	}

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
	g_test_add_func ("/shell/sidebar-thumbnails/scroll-animated",
			 test_scroll_animated);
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
	g_test_add_func ("/shell/sidebar-thumbnails/kept",
			 test_thumbnails_kept);
	g_test_add_func ("/shell/sidebar-thumbnails/memory-limit",
			 test_thumbnails_memory_limit);
	g_test_add_func ("/shell/sidebar-thumbnails/jobs/cancelled-on-dispose",
			 test_jobs_cancelled_on_dispose);
	g_test_add_func ("/shell/sidebar-thumbnails/jobs/none-when-not-mapped",
			 test_no_jobs_when_not_mapped);
	g_test_add_func ("/shell/sidebar-thumbnails/reload",
			 test_reload_renders_visible_again);
	g_test_add_func ("/shell/sidebar-thumbnails/surface-scale",
			 test_thumbnails_at_surface_scale);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
