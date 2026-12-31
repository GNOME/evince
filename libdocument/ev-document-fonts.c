/* ev-document-fonts.h
 *  this file is part of evince, a gnome document_fonts viewer
 *
 * Copyright (C) 2004 Red Hat, Inc.
 *
 * Author:
 *   Marco Pesenti Gritti <mpg@redhat.com>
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

#include "config.h"

#include "ev-document-fonts.h"

G_DEFINE_INTERFACE (EvDocumentFonts, ev_document_fonts, 0)

static void
ev_document_fonts_default_init (EvDocumentFontsInterface *klass)
{
}

/**
 * ev_document_fonts_scan:
 * @document_fonts: an #EvDocumentFonts
 *
 * Looks for the fonts used in the whole document, which can take a while.
 * #EvJobFonts does it in a thread.
 */
void
ev_document_fonts_scan (EvDocumentFonts *document_fonts)
{
	EvDocumentFontsInterface *iface = EV_DOCUMENT_FONTS_GET_IFACE (document_fonts);

	iface->scan (document_fonts);
}

/**
 * ev_document_fonts_get_fonts:
 * @document_fonts: an #EvDocumentFonts
 *
 * Gets the fonts found by the last call to ev_document_fonts_scan(). The
 * list is empty if the document has no fonts.
 *
 * Returns: (transfer full) (nullable): a #GListModel of #EvFont, or %NULL
 *   if the document was not scanned
 *
 * Since: 49.0
 */
GListModel *
ev_document_fonts_get_fonts (EvDocumentFonts *document_fonts)
{
	EvDocumentFontsInterface *iface = EV_DOCUMENT_FONTS_GET_IFACE (document_fonts);

	return iface->get_fonts (document_fonts);
}

/**
 * ev_document_fonts_get_fonts_summary:
 * @document_fonts: an #EvDocumentFonts
 *
 * Gets a sentence for the user about the fonts found by the last call to
 * ev_document_fonts_scan(), such as whether any of them is missing.
 *
 * Returns: (nullable): the summary
 */
const gchar *
ev_document_fonts_get_fonts_summary (EvDocumentFonts *document_fonts)
{
	EvDocumentFontsInterface *iface = EV_DOCUMENT_FONTS_GET_IFACE (document_fonts);

        if (!iface->get_fonts_summary)
                return NULL;

	return iface->get_fonts_summary (document_fonts);
}
