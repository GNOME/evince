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
#include "ev-job-scheduler.h"
#include "ev-jobs.h"
#include "ev-properties-fonts.h"

struct _EvPropertiesFonts {
	GtkBox base_instance;

	GtkNoSelection *fonts_model;
	GtkWidget *fonts_summary;
	EvJob     *fonts_job;

	EvDocument *document;
};

struct _EvPropertiesFontsClass {
	GtkBoxClass base_class;
};

G_DEFINE_TYPE (EvPropertiesFonts, ev_properties_fonts, GTK_TYPE_BOX)

static void
cancel_fonts_job (EvPropertiesFonts *properties)
{
	if (properties->fonts_job != NULL) {
		g_signal_handlers_disconnect_by_data (properties->fonts_job,
						      properties);
		ev_job_cancel (properties->fonts_job);

		g_clear_object (&properties->fonts_job);
	}
}

static void
ev_properties_fonts_dispose (GObject *object)
{
	EvPropertiesFonts *properties = EV_PROPERTIES_FONTS (object);

	cancel_fonts_job (properties);

	G_OBJECT_CLASS (ev_properties_fonts_parent_class)->dispose (object);
}

static void
ev_properties_fonts_class_init (EvPropertiesFontsClass *properties_class)
{
	GObjectClass *g_object_class = G_OBJECT_CLASS (properties_class);
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (properties_class);

	g_object_class->dispose = ev_properties_fonts_dispose;

	/* The rows of the template look up its properties */
	g_type_ensure (EV_TYPE_FONT);

	gtk_widget_class_set_template_from_resource (widget_class,
				"/org/gnome/evince/ui/properties-fonts.ui");
	gtk_widget_class_bind_template_child (widget_class,
					      EvPropertiesFonts, fonts_model);
	gtk_widget_class_bind_template_child (widget_class,
					      EvPropertiesFonts, fonts_summary);
}

static void
ev_properties_fonts_init (EvPropertiesFonts *properties)
{
	gtk_widget_init_template (GTK_WIDGET (properties));
}

static void
job_fonts_finished_cb (EvJob *job, EvPropertiesFonts *properties)
{
	EvDocumentFonts *document_fonts = EV_DOCUMENT_FONTS (properties->document);
	GListModel      *fonts;
	const gchar     *font_summary;

	g_signal_handlers_disconnect_by_func (job, job_fonts_finished_cb, properties);
	g_clear_object (&properties->fonts_job);

	fonts = ev_document_fonts_get_fonts (document_fonts);
	gtk_no_selection_set_model (properties->fonts_model, fonts);
	g_clear_object (&fonts);

	font_summary = ev_document_fonts_get_fonts_summary (document_fonts);
	if (font_summary) {
		gtk_label_set_text (GTK_LABEL (properties->fonts_summary),
				    font_summary);
		/* show the label only when fonts are scanned, so the label
		 * does not take space while it is loading */
		gtk_widget_set_visible (properties->fonts_summary, TRUE);
	}
}

void
ev_properties_fonts_set_document (EvPropertiesFonts *properties,
				  EvDocument        *document)
{
	properties->document = document;

	cancel_fonts_job (properties);

	/* Do not show the fonts of the previous document */
	gtk_no_selection_set_model (properties->fonts_model, NULL);

	properties->fonts_job = ev_job_fonts_new (properties->document);
	g_signal_connect (properties->fonts_job, "finished",
			  G_CALLBACK (job_fonts_finished_cb),
			  properties);
	ev_job_scheduler_push_job (properties->fonts_job, EV_JOB_PRIORITY_NONE);
}

GtkWidget *
ev_properties_fonts_new (void)
{
	return GTK_WIDGET (g_object_new (EV_TYPE_PROPERTIES_FONTS, NULL));
}
