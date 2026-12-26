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

#pragma once

#include <gtk/gtk.h>

gboolean ev_print_range_clamp (GtkPageRange *ranges,
			       gint         *n_ranges,
			       gint          n_pages,
			       GtkPageSet    page_set,
			       gint          pages_per_sheet,
			       gint          copies,
			       gboolean      collate,
			       gint         *n_pages_to_print);
