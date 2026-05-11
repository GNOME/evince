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

gboolean
ev_print_range_clamp (GtkPageRange *ranges,
		      gint         *n_ranges,
		      gint          n_pages,
		      GtkPageSet    page_set,
		      gint         *n_pages_to_print)
{
	gint num_of_correct_ranges = 0;
	gint num_of_printable_pages = 0;
	gint i;

	g_return_val_if_fail (ranges != NULL, FALSE);
	g_return_val_if_fail (n_ranges != NULL, FALSE);
	g_return_val_if_fail (n_pages_to_print != NULL, FALSE);

	for (i = 0; i < *n_ranges; i++) {
		GtkPageRange range = ranges[i];
		gint range_pages;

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

		range_pages = range.end - range.start + 1;
		if (page_set == GTK_PAGE_SET_ALL) {
			num_of_printable_pages += range_pages;
		} else if (range_pages % 2 == 0) {
			num_of_printable_pages += range_pages / 2;
		} else if (page_set == GTK_PAGE_SET_EVEN) {
			num_of_printable_pages += range.start % 2 == 0 ?
				range_pages / 2 : (range_pages / 2) + 1;
		} else if (page_set == GTK_PAGE_SET_ODD) {
			num_of_printable_pages += range.start % 2 == 0 ?
				(range_pages / 2) + 1 : range_pages / 2;
		}
	}

	*n_ranges = num_of_correct_ranges;
	*n_pages_to_print = num_of_printable_pages;

	return num_of_printable_pages > 0;
}
