/* ev-sidebar-attachments.c
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2006 Carlos Garcia Campos
 *
 * Author:
 *   Carlos Garcia Campos <carlosgc@gnome.org>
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

#include <string.h>

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <adwaita.h>

#include "ev-document-attachments.h"
#include "ev-document-misc.h"
#include "ev-jobs.h"
#include "ev-job-scheduler.h"
#include "ev-file-helpers.h"
#include "ev-sidebar-attachments.h"
#include "ev-sidebar-page.h"
#include "ev-shell-marshal.h"

enum {
	PROP_0,
	PROP_WIDGET,
	PROP_DOCUMENT_MODEL,
};

enum {
	SIGNAL_POPUP_MENU,
	N_SIGNALS
};

static guint signals[N_SIGNALS];

struct _EvSidebarAttachmentsPrivate {
	GtkWidget         *grid_view;
	GtkSelectionModel *selection;
	GListStore        *store; /* EvAttachment */
	EvJob             *job;
};

#define GET_PRIVATE(t) (ev_sidebar_attachments_get_instance_private (t))

static void ev_sidebar_attachments_page_iface_init (EvSidebarPageInterface *iface);
static void ev_sidebar_attachments_set_model (EvSidebarPage   *page,
					      EvDocumentModel *model);

G_DEFINE_TYPE_EXTENDED (EvSidebarAttachments,
                        ev_sidebar_attachments,
                        GTK_TYPE_BOX,
                        0,
                        G_ADD_PRIVATE (EvSidebarAttachments)
                        G_IMPLEMENT_INTERFACE (EV_TYPE_SIDEBAR_PAGE,
					       ev_sidebar_attachments_page_iface_init))

static void
grid_view_activate_cb (GtkGridView          *grid_view,
		       guint                 position,
		       EvSidebarAttachments *ev_attachbar)
{
	EvSidebarAttachmentsPrivate *priv = GET_PRIVATE (ev_attachbar);
	GdkDisplay *display = gtk_widget_get_display (GTK_WIDGET (ev_attachbar));
	g_autoptr (GdkAppLaunchContext) context = gdk_display_get_app_launch_context (display);
	g_autoptr (EvAttachment) attachment = NULL;
	g_autoptr (GError) error = NULL;

	gtk_selection_model_select_item (priv->selection, position, FALSE);

	attachment = g_list_model_get_item (G_LIST_MODEL (priv->store), position);
	if (!ev_attachment_open (attachment, G_APP_LAUNCH_CONTEXT (context), &error))
		g_warning ("%s", error->message);
}

static void
secondary_button_clicked_cb (GtkGestureClick		*self,
			     gint			 n_press,
			     gdouble			 x,
			     gdouble			 y,
			     EvSidebarAttachments	*ev_attachbar)
{
	EvSidebarAttachmentsPrivate *priv = GET_PRIVATE (ev_attachbar);
	GListModel  *attachments = G_LIST_MODEL (priv->store);
	GtkWidget   *cell = gtk_widget_pick (priv->grid_view, x, y, GTK_PICK_DEFAULT);
	GtkListItem *list_item;
	GList       *attach_list = NULL;
	guint        i;

	while (cell != NULL && gtk_widget_get_parent (cell) != priv->grid_view)
		cell = gtk_widget_get_parent (cell);
	/* The rubberband is also a child of the grid, without children */
	if (cell == NULL || gtk_widget_get_first_child (cell) == NULL)
		return;

	list_item = g_object_get_data (G_OBJECT (gtk_widget_get_first_child (cell)), "list-item");
	if (!gtk_list_item_get_selected (list_item))
		gtk_selection_model_select_item (priv->selection,
						 gtk_list_item_get_position (list_item),
						 TRUE);

	for (i = g_list_model_get_n_items (attachments); i > 0; i--) {
		if (gtk_selection_model_is_selected (priv->selection, i - 1))
			attach_list = g_list_prepend (attach_list,
						      g_list_model_get_item (attachments, i - 1));
	}

	g_signal_emit (ev_attachbar, signals[SIGNAL_POPUP_MENU], 0, x, y, attach_list);
}

static GdkContentProvider *
attachment_drag_prepare_cb (GtkDragSource *source,
			    gdouble        x,
			    gdouble        y,
			    GtkListItem   *list_item)
{
	EvAttachment         *attachment = gtk_list_item_get_item (list_item);
	g_autoptr (GFile)     file = NULL;
	g_autoptr (GError)    error = NULL;
	gchar                *template;
	gchar		     *tempdir;

	tempdir = ev_mkdtemp ("attachments.XXXXXX", &error);
	if (!tempdir) {
		g_warning ("%s", error->message);
		return NULL;
	}

	/* FIXMEchpe: convert to filename encoding first! */
	template = g_build_filename (tempdir, ev_attachment_get_name (attachment), NULL);
	file = g_file_new_for_path (template);
	g_free (template);
	g_free (tempdir);

	if (file == NULL || !ev_attachment_save (attachment, file, &error)) {
		g_warning ("%s", error->message);
		return NULL;
	}

	return gdk_content_provider_new_typed (G_TYPE_FILE, file);
}

/* The drag source waits a moment before it starts, and the grid would start to
 * select with the rubberband meanwhile */
static void
attachment_drag_update_cb (GtkGestureDrag *gesture,
			   gdouble         offset_x,
			   gdouble         offset_y,
			   GtkWidget      *box)
{
	if (gtk_drag_check_threshold (box, 0, 0, offset_x, offset_y))
		gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void
attachment_setup_cb (GtkSignalListItemFactory *factory,
		     GtkListItem              *list_item,
		     EvSidebarAttachments     *ev_attachbar)
{
	GtkWidget     *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget     *icon = gtk_image_new ();
	GtkWidget     *name = gtk_label_new (NULL);
	GtkDragSource *source = gtk_drag_source_new ();
	GtkGesture    *drag = gtk_gesture_drag_new ();

	gtk_image_set_icon_size (GTK_IMAGE (icon), GTK_ICON_SIZE_LARGE);

	gtk_label_set_wrap (GTK_LABEL (name), TRUE);
	gtk_label_set_wrap_mode (GTK_LABEL (name), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_max_width_chars (GTK_LABEL (name), 20);
	gtk_label_set_justify (GTK_LABEL (name), GTK_JUSTIFY_CENTER);

	g_signal_connect (source, "prepare", G_CALLBACK (attachment_drag_prepare_cb), list_item);
	gtk_widget_add_controller (box, GTK_EVENT_CONTROLLER (source));
	g_signal_connect (drag, "drag-update", G_CALLBACK (attachment_drag_update_cb), box);
	gtk_widget_add_controller (box, GTK_EVENT_CONTROLLER (drag));
	gtk_gesture_group (drag, GTK_GESTURE (source));

	gtk_box_append (GTK_BOX (box), icon);
	gtk_box_append (GTK_BOX (box), name);

	g_object_set_data (G_OBJECT (box), "list-item", list_item);
	gtk_list_item_set_child (list_item, box);
}

static void
attachment_bind_cb (GtkSignalListItemFactory *factory,
		    GtkListItem              *list_item,
		    EvSidebarAttachments     *ev_attachbar)
{
	EvAttachment     *attachment = gtk_list_item_get_item (list_item);
	GtkWidget        *box = gtk_list_item_get_child (list_item);
	GtkWidget        *icon = gtk_widget_get_first_child (box);
	GtkWidget        *name = gtk_widget_get_last_child (box);
	g_autoptr (GIcon) gicon = NULL;

	gicon = g_content_type_get_symbolic_icon (ev_attachment_get_mime_type (attachment));
	gtk_image_set_from_gicon (GTK_IMAGE (icon), gicon);
	gtk_label_set_text (GTK_LABEL (name), ev_attachment_get_name (attachment));
	gtk_widget_set_tooltip_text (box, ev_attachment_get_description (attachment));
}

static void
ev_sidebar_attachments_get_property (GObject    *object,
				     guint       prop_id,
			    	     GValue     *value,
		      	             GParamSpec *pspec)
{
	EvSidebarAttachments *ev_attachbar = EV_SIDEBAR_ATTACHMENTS (object);
	EvSidebarAttachmentsPrivate *priv = GET_PRIVATE (ev_attachbar);

	switch (prop_id) {
	        case PROP_WIDGET:
			g_value_set_object (value, priv->grid_view);
			break;
	        default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
			break;
	}
}

static void
ev_sidebar_attachments_set_property (GObject      *object,
			       guint         prop_id,
			       const GValue *value,
			       GParamSpec   *pspec)
{
	EvSidebarAttachments *sidebar_attachments = EV_SIDEBAR_ATTACHMENTS (object);

	switch (prop_id)
	{
	case PROP_DOCUMENT_MODEL:
		ev_sidebar_attachments_set_model (EV_SIDEBAR_PAGE (sidebar_attachments),
			EV_DOCUMENT_MODEL (g_value_get_object (value)));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void job_finished_callback (EvJobAttachments     *job,
				   EvSidebarAttachments *ev_attachbar);

static void
ev_sidebar_attachments_clear_job (EvSidebarAttachments *ev_attachbar)
{
	EvSidebarAttachmentsPrivate *priv = GET_PRIVATE (ev_attachbar);

	if (priv->job == NULL)
		return;

	g_signal_handlers_disconnect_by_func (priv->job,
					      job_finished_callback,
					      ev_attachbar);
	ev_job_cancel (priv->job);
	g_clear_object (&priv->job);
}

static void
ev_sidebar_attachments_dispose (GObject *object)
{
	ev_sidebar_attachments_clear_job (EV_SIDEBAR_ATTACHMENTS (object));

	G_OBJECT_CLASS (ev_sidebar_attachments_parent_class)->dispose (object);
}

static void
ev_sidebar_attachments_class_init (EvSidebarAttachmentsClass *ev_attachbar_class)
{
	GObjectClass *g_object_class = G_OBJECT_CLASS (ev_attachbar_class);
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (ev_attachbar_class);

	gtk_widget_class_set_template_from_resource (widget_class,
			"/org/gnome/evince/ui/sidebar-attachments.ui");
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarAttachments, grid_view);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarAttachments, selection);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarAttachments, store);

	gtk_widget_class_bind_template_callback (widget_class, grid_view_activate_cb);
	gtk_widget_class_bind_template_callback (widget_class, secondary_button_clicked_cb);
	gtk_widget_class_bind_template_callback (widget_class, attachment_setup_cb);
	gtk_widget_class_bind_template_callback (widget_class, attachment_bind_cb);

	g_object_class->dispose = ev_sidebar_attachments_dispose;
	g_object_class->get_property = ev_sidebar_attachments_get_property;
	g_object_class->set_property = ev_sidebar_attachments_set_property;

	/* Signals */
	signals[SIGNAL_POPUP_MENU] =
		g_signal_new ("popup",
			      G_TYPE_FROM_CLASS (g_object_class),
			      G_SIGNAL_RUN_LAST | G_SIGNAL_ACTION,
			      G_STRUCT_OFFSET (EvSidebarAttachmentsClass, popup_menu),
			      NULL, NULL,
			      ev_shell_marshal_VOID__DOUBLE_DOUBLE_POINTER,
			      G_TYPE_NONE, 3,
			      G_TYPE_DOUBLE,
			      G_TYPE_DOUBLE,
			      G_TYPE_POINTER);

	g_object_class_override_property (g_object_class, PROP_WIDGET, "main-widget");
	g_object_class_override_property (g_object_class, PROP_DOCUMENT_MODEL, "document-model");
}

static void
ev_sidebar_attachments_init (EvSidebarAttachments *ev_attachbar)
{
	g_type_ensure (EV_TYPE_ATTACHMENT);
	gtk_widget_init_template (GTK_WIDGET (ev_attachbar));
}

GtkWidget *
ev_sidebar_attachments_new (void)
{
	return GTK_WIDGET (g_object_new (EV_TYPE_SIDEBAR_ATTACHMENTS, NULL));
}

static void
job_finished_callback (EvJobAttachments     *job,
		       EvSidebarAttachments *ev_attachbar)
{
	EvSidebarAttachmentsPrivate *priv = GET_PRIVATE (ev_attachbar);
	GList *l;

	for (l = job->attachments; l != NULL; l = l->next)
		g_list_store_append (priv->store, l->data);

	g_clear_object (&priv->job);
}


static void
ev_sidebar_attachments_document_changed_cb (EvDocumentModel      *model,
					    GParamSpec           *pspec,
					    EvSidebarAttachments *ev_attachbar)
{
	EvDocument *document = ev_document_model_get_document (model);
	EvSidebarAttachmentsPrivate *priv = GET_PRIVATE (ev_attachbar);
	EvJob *job;

	ev_sidebar_attachments_clear_job (ev_attachbar);

	if (!EV_IS_DOCUMENT_ATTACHMENTS (document))
		return;

	if (!ev_document_attachments_has_attachments (EV_DOCUMENT_ATTACHMENTS (document)))
		return;

	g_list_store_remove_all (priv->store);

	job = ev_job_attachments_new (document);
	priv->job = job;
	g_signal_connect (job, "finished",
			  G_CALLBACK (job_finished_callback),
			  ev_attachbar);
	/* The priority doesn't matter for this job */
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_NONE);
}

static void
ev_sidebar_attachments_set_model (EvSidebarPage   *page,
				  EvDocumentModel *model)
{
	g_signal_connect (model, "notify::document",
			  G_CALLBACK (ev_sidebar_attachments_document_changed_cb),
			  page);
}

static gboolean
ev_sidebar_attachments_support_document (EvSidebarPage   *sidebar_page,
					 EvDocument      *document)
{
	return (EV_IS_DOCUMENT_ATTACHMENTS (document) &&
		ev_document_attachments_has_attachments (EV_DOCUMENT_ATTACHMENTS (document)));
}

static void
ev_sidebar_attachments_page_iface_init (EvSidebarPageInterface *iface)
{
	iface->support_document = ev_sidebar_attachments_support_document;
	iface->set_model = ev_sidebar_attachments_set_model;
}
