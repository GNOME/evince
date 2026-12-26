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

/* The pages in the even sheets, when the first page is in the first sheet */
static gint
count_pages_in_even_sheets (gint n_pages,
			    gint pages_per_sheet)
{
	gint pages_per_pair = 2 * pages_per_sheet;

	return n_pages / pages_per_pair * pages_per_sheet +
		MAX (0, n_pages % pages_per_pair - pages_per_sheet);
}

/* Even and odd are the printed sheets, counted from the first copy to the
 * last, as GTK does, and not the pages of the document */
static gint
count_pages_to_print (gint       n_pages,
		      GtkPageSet page_set,
		      gint       pages_per_sheet,
		      gint       copies,
		      gboolean   collate)
{
	gint n_even;

	if (page_set == GTK_PAGE_SET_ALL)
		return n_pages * copies;

	if (collate) {
		gint n_sheets = (n_pages + pages_per_sheet - 1) / pages_per_sheet;

		/* Each copy starts in a new sheet, which is an even one for
		 * every other copy if they have an odd number of sheets */
		n_even = count_pages_in_even_sheets (n_pages, pages_per_sheet);
		if (n_sheets % 2 == 0)
			n_even *= copies;
		else
			n_even = (copies - copies / 2) * n_even +
				copies / 2 * (n_pages - n_even);
	} else {
		n_even = count_pages_in_even_sheets (n_pages * copies, pages_per_sheet);
	}

	return page_set == GTK_PAGE_SET_EVEN ? n_even : n_pages * copies - n_even;
}

gboolean
ev_print_range_clamp (GtkPageRange *ranges,
		      gint         *n_ranges,
		      gint          n_pages,
		      GtkPageSet    page_set,
		      gint          pages_per_sheet,
		      gint          copies,
		      gboolean      collate,
		      gint         *n_pages_to_print)
{
	gint num_of_correct_ranges = 0;
	gint num_of_selected_pages = 0;
	gint i;

	g_return_val_if_fail (ranges != NULL, FALSE);
	g_return_val_if_fail (n_ranges != NULL, FALSE);
	g_return_val_if_fail (n_pages_to_print != NULL, FALSE);

	for (i = 0; i < *n_ranges; i++) {
		GtkPageRange range = ranges[i];

		if (range.start < 0)
			range.start = 0;
		if (range.end >= n_pages)
			range.end = n_pages - 1;

		if (range.start >= n_pages ||
		    range.end < 0 ||
		    range.start > range.end)
			continue;

		ranges[num_of_correct_ranges] = range;
		num_of_correct_ranges++;
		num_of_selected_pages += range.end - range.start + 1;
	}

	*n_ranges = num_of_correct_ranges;
	*n_pages_to_print = count_pages_to_print (num_of_selected_pages, page_set,
						  pages_per_sheet, copies, collate);

	return *n_pages_to_print > 0;
}
