/* this file is part of evince, a gnome document viewer
 *
 *  Copyright (C) 2026 The Evince authors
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

#include <config.h>

#include "ev-print-range-private.h"

/* Issue #95: even and odd are the sheets, not the pages of the document */
static void
test_print_range_page_set (void)
{
	static const struct {
		gint     n_pages;
		gint     pages_per_sheet;
		gint     copies;
		gboolean collate;
		gint     n_even;
		gint     n_odd;
	} tests[] = {
		{ 1, 1, 1, FALSE, 0, 1 },
		{ 3, 1, 1, FALSE, 1, 2 },
		{ 4, 1, 1, FALSE, 2, 2 },
		/* All the pages are in the first sheet */
		{ 4, 4, 1, FALSE, 0, 4 },
		{ 5, 4, 1, FALSE, 1, 4 },
		/* 1 1 | 1 2 | 2 2 */
		{ 2, 2, 3, FALSE, 2, 4 },
		/* 1 2 | 1 2 | 1 2 */
		{ 2, 2, 3, TRUE, 2, 4 },
		/* The second copy is in an even sheet */
		{ 1, 1, 2, TRUE, 1, 1 },
		{ 1, 1, 2, FALSE, 1, 1 },
		/* 1 2 | 3 - | 1 2 | 3 - */
		{ 3, 2, 2, TRUE, 2, 4 },
		/* 1 1 | 2 2 | 3 3 */
		{ 3, 2, 2, FALSE, 2, 4 },
		/* 1 2 | 3 4 | 5 - | 1 2 | 3 4 | 5 - */
		{ 5, 2, 2, TRUE, 5, 5 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (tests); i++) {
		/* Every other page of the document, as in "1,3,5" */
		GtkPageRange ranges[5];
		gint         n_ranges = tests[i].n_pages;
		gint         n_pages_to_print = -1;
		gint         j;

		for (j = 0; j < n_ranges; j++)
			ranges[j].start = ranges[j].end = 2 * j;

		g_test_message ("%d pages, %d per sheet, %d copies, collate: %d",
				tests[i].n_pages, tests[i].pages_per_sheet,
				tests[i].copies, tests[i].collate);
		g_assert_cmpint (ev_print_range_clamp (ranges, &n_ranges, 10, GTK_PAGE_SET_EVEN,
						       tests[i].pages_per_sheet, tests[i].copies,
						       tests[i].collate, &n_pages_to_print),
				 ==, tests[i].n_even > 0);
		g_assert_cmpint (n_pages_to_print, ==, tests[i].n_even);
		g_assert_cmpint (n_ranges, ==, tests[i].n_pages);

		g_assert_true (ev_print_range_clamp (ranges, &n_ranges, 10, GTK_PAGE_SET_ODD,
						     tests[i].pages_per_sheet, tests[i].copies,
						     tests[i].collate, &n_pages_to_print));
		g_assert_cmpint (n_pages_to_print, ==, tests[i].n_odd);
	}
}

static void
test_print_range_drops_out_of_document_ranges (void)
{
	GtkPageRange ranges[] = {
		{ 10, 10 },
	};
	gint n_ranges = G_N_ELEMENTS (ranges);
	gint n_pages_to_print = -1;

	g_assert_false (ev_print_range_clamp (ranges,
	                                      &n_ranges,
	                                      5,
	                                      GTK_PAGE_SET_ALL,
	                                      1, 1, FALSE,
	                                      &n_pages_to_print));
	g_assert_cmpint (n_ranges, ==, 0);
	g_assert_cmpint (n_pages_to_print, ==, 0);
}

static void
test_print_range_clamps_partial_ranges (void)
{
	GtkPageRange ranges[] = {
		{ -2, 1 },
		{ 3, 8 },
	};
	gint n_ranges = G_N_ELEMENTS (ranges);
	gint n_pages_to_print = -1;

	g_assert_true (ev_print_range_clamp (ranges,
	                                     &n_ranges,
	                                     5,
	                                     GTK_PAGE_SET_ALL,
	                                     1, 1, FALSE,
	                                     &n_pages_to_print));
	g_assert_cmpint (n_ranges, ==, 2);
	g_assert_cmpint (n_pages_to_print, ==, 4);
	g_assert_cmpint (ranges[0].start, ==, 0);
	g_assert_cmpint (ranges[0].end, ==, 1);
	g_assert_cmpint (ranges[1].start, ==, 3);
	g_assert_cmpint (ranges[1].end, ==, 4);
}

int
main (int   argc,
      char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/print/range/page-set", test_print_range_page_set);
	g_test_add_func ("/print/range/drop-out-of-document-ranges", test_print_range_drops_out_of_document_ranges);
	g_test_add_func ("/print/range/clamp-partial-ranges", test_print_range_clamps_partial_ranges);

	return g_test_run ();
}
