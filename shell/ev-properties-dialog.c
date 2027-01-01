/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8; c-indent-level: 8 -*- */
/* this file is part of evince, a gnome document viewer
 *
 *  Copyright (C) 2005 Red Hat, Inc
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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <glib/gi18n.h>
#include <gtk/gtk.h>

#include "ev-document-fonts.h"
#include "ev-properties-dialog.h"
#include "ev-properties-fonts.h"
#include "ev-properties-view.h"
#include "ev-properties-license.h"

struct _EvPropertiesDialog {
	GtkWindow base_instance;

	EvDocument *document;
	GtkWidget *notebook;
	GtkWidget *general_page;
	GtkWidget *fonts_page;
	GtkWidget *license_page;
};

struct _EvPropertiesDialogClass {
	GtkWindowClass base_class;
};

G_DEFINE_TYPE (EvPropertiesDialog, ev_properties_dialog, GTK_TYPE_WINDOW)

static void
ev_properties_dialog_class_init (EvPropertiesDialogClass *properties_class)
{
	gtk_widget_class_add_binding_action (GTK_WIDGET_CLASS (properties_class),
					     GDK_KEY_Escape, 0,
					     "window.close", NULL);
}

static void
ev_properties_dialog_init (EvPropertiesDialog *properties)
{
	GtkWindow *window = GTK_WINDOW (properties);

	gtk_window_set_title (window, _("Properties"));
	gtk_window_set_destroy_with_parent (window, TRUE);
	gtk_window_set_titlebar (window, gtk_header_bar_new ());

	properties->notebook = gtk_notebook_new ();
	gtk_notebook_set_show_border (GTK_NOTEBOOK (properties->notebook), FALSE);
	gtk_window_set_child (window, properties->notebook);
}

void
ev_properties_dialog_set_document (EvPropertiesDialog *properties,
			           EvDocument         *document)
{
	GtkWidget *label;
	const EvDocumentInfo *info;

	properties->document = document;

	info = ev_document_get_info (document);

	if (properties->general_page == NULL) {
		GtkWidget *swindow = gtk_scrolled_window_new ();

		label = gtk_label_new (_("General"));
		properties->general_page = ev_properties_view_new (document);
		gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (swindow),
						GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
		gtk_scrolled_window_set_propagate_natural_width (GTK_SCROLLED_WINDOW (swindow), TRUE);
		gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (swindow), TRUE);
		gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (swindow),
					       properties->general_page);
		gtk_notebook_append_page (GTK_NOTEBOOK (properties->notebook),
					  swindow, label);
	}
	ev_properties_view_set_info (EV_PROPERTIES_VIEW (properties->general_page), info);

	if (EV_IS_DOCUMENT_FONTS (document)) {
		if (properties->fonts_page == NULL) {
			label = gtk_label_new (_("Fonts"));
			properties->fonts_page = ev_properties_fonts_new ();
			gtk_notebook_append_page (GTK_NOTEBOOK (properties->notebook),
						  properties->fonts_page, label);
		}

		ev_properties_fonts_set_document
			(EV_PROPERTIES_FONTS (properties->fonts_page), document);
	}

	if (info->fields_mask & EV_DOCUMENT_INFO_LICENSE && info->license) {
		if (properties->license_page == NULL) {
			label = gtk_label_new (_("Document License"));
			properties->license_page = ev_properties_license_new ();
			gtk_notebook_append_page (GTK_NOTEBOOK (properties->notebook),
						  properties->license_page, label);
		}

		ev_properties_license_set_license
			(EV_PROPERTIES_LICENSE (properties->license_page), info->license);
	}
}

GtkWidget *
ev_properties_dialog_new (void)
{
	return GTK_WIDGET (g_object_new (EV_TYPE_PROPERTIES_DIALOG, NULL));
}
