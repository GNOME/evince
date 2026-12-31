/* ev-sidebar-layers.c
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2008 Carlos Garcia Campos  <carlosgc@gnome.org>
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

#include "ev-document-layers.h"
#include "ev-sidebar-page.h"
#include "ev-jobs.h"
#include "ev-job-scheduler.h"
#include "ev-sidebar-layers.h"

struct _EvSidebarLayersPrivate {
	GtkWidget      *list_view;
	GtkNoSelection *model;
	GPtrArray      *rows; /* GtkTreeExpander, the rows in use */

	EvDocument     *document;
	EvJob          *job;
};

enum {
	PROP_0,
	PROP_WIDGET,
	PROP_DOCUMENT_MODEL,
};

enum {
	LAYERS_VISIBILITY_CHANGED,
	N_SIGNALS
};

static void ev_sidebar_layers_page_iface_init (EvSidebarPageInterface *iface);
static void job_finished_callback             (EvJobLayers            *job,
					       EvSidebarLayers        *sidebar_layers);
static void ev_sidebar_layers_set_model (EvSidebarPage   *sidebar_page,
					 EvDocumentModel *model);

static guint signals[N_SIGNALS];

G_DEFINE_TYPE_EXTENDED (EvSidebarLayers,
                        ev_sidebar_layers,
                        GTK_TYPE_BOX,
                        0,
                        G_ADD_PRIVATE (EvSidebarLayers)
                        G_IMPLEMENT_INTERFACE (EV_TYPE_SIDEBAR_PAGE,
					       ev_sidebar_layers_page_iface_init))

static void
ev_sidebar_layers_dispose (GObject *object)
{
	EvSidebarLayers *sidebar = EV_SIDEBAR_LAYERS (object);

	if (sidebar->priv->job) {
		g_signal_handlers_disconnect_by_func (sidebar->priv->job,
						      job_finished_callback,
						      sidebar);
		ev_job_cancel (sidebar->priv->job);
		g_clear_object (&sidebar->priv->job);
	}

	g_clear_object (&sidebar->priv->document);

	G_OBJECT_CLASS (ev_sidebar_layers_parent_class)->dispose (object);
}

static void
ev_sidebar_layers_finalize (GObject *object)
{
	g_ptr_array_unref (EV_SIDEBAR_LAYERS (object)->priv->rows);

	G_OBJECT_CLASS (ev_sidebar_layers_parent_class)->finalize (object);
}

static void
ev_sidebar_layers_get_property (GObject    *object,
				guint       prop_id,
				GValue     *value,
				GParamSpec *pspec)
{
	EvSidebarLayers *ev_sidebar_layers;

	ev_sidebar_layers = EV_SIDEBAR_LAYERS (object);

	switch (prop_id) {
	        case PROP_WIDGET:
			g_value_set_object (value, ev_sidebar_layers->priv->list_view);
			break;
	        default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
			break;
	}
}

static void
ev_sidebar_layers_set_property (GObject      *object,
			       guint         prop_id,
			       const GValue *value,
			       GParamSpec   *pspec)
{
	EvSidebarLayers *sidebar_layers = EV_SIDEBAR_LAYERS (object);

	switch (prop_id)
	{
	case PROP_DOCUMENT_MODEL:
		ev_sidebar_layers_set_model (EV_SIDEBAR_PAGE (sidebar_layers),
			EV_DOCUMENT_MODEL (g_value_get_object (value)));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static gboolean
layer_is_visible (EvSidebarLayers *ev_layers,
		  EvLayer         *layer)
{
	return ev_document_layers_layer_is_visible (EV_DOCUMENT_LAYERS (ev_layers->priv->document),
						    layer);
}

/* The layers below a hidden one cannot be changed */
static gboolean
row_is_enabled (EvSidebarLayers *ev_layers,
		GtkTreeListRow  *row)
{
	g_autoptr (GtkTreeListRow) parent = gtk_tree_list_row_get_parent (row);
	g_autoptr (EvLayerItem) item = NULL;
	EvLayer *layer;

	if (parent == NULL)
		return TRUE;

	item = gtk_tree_list_row_get_item (parent);
	layer = ev_layer_item_get_layer (item);
	if (layer != NULL && !layer_is_visible (ev_layers, layer))
		return FALSE;

	return row_is_enabled (ev_layers, parent);
}

static void
update_row (GtkTreeExpander *expander,
	    EvSidebarLayers *ev_layers)
{
	g_autoptr (EvLayerItem) item = gtk_tree_expander_get_item (expander);
	GtkWidget *box = gtk_tree_expander_get_child (expander);
	GtkWidget *check = gtk_widget_get_first_child (box);
	EvLayer   *layer = ev_layer_item_get_layer (item);

	gtk_widget_set_visible (check, layer != NULL);
	if (layer != NULL)
		gtk_check_button_set_active (GTK_CHECK_BUTTON (check),
					     layer_is_visible (ev_layers, layer));
	gtk_widget_set_sensitive (box, row_is_enabled (ev_layers,
						       gtk_tree_expander_get_list_row (expander)));
}

void
ev_sidebar_layers_update_layers_state (EvSidebarLayers *sidebar_layers)
{
	g_ptr_array_foreach (sidebar_layers->priv->rows, (GFunc) update_row, sidebar_layers);
}

static void
toggle_layer (EvSidebarLayers *ev_layers,
	      EvLayer         *layer)
{
	EvDocumentLayers *document_layers = EV_DOCUMENT_LAYERS (ev_layers->priv->document);

	if (layer_is_visible (ev_layers, layer))
		ev_document_layers_hide_layer (document_layers, layer);
	else
		ev_document_layers_show_layer (document_layers, layer);

	/* It can change other layers: the ones below it, and its radio group */
	ev_sidebar_layers_update_layers_state (ev_layers);

	g_signal_emit (ev_layers, signals[LAYERS_VISIBILITY_CHANGED], 0);
}

static void
check_toggled_cb (GtkCheckButton  *check,
		  EvSidebarLayers *ev_layers)
{
	GtkWidget *expander = gtk_widget_get_ancestor (GTK_WIDGET (check), GTK_TYPE_TREE_EXPANDER);
	g_autoptr (EvLayerItem) item = gtk_tree_expander_get_item (GTK_TREE_EXPANDER (expander));
	EvLayer *layer = ev_layer_item_get_layer (item);

	/* update_row() also changes the button */
	if (gtk_check_button_get_active (check) != layer_is_visible (ev_layers, layer))
		toggle_layer (ev_layers, layer);
}

static void
row_activated_cb (GtkListView     *list_view,
		  guint            position,
		  EvSidebarLayers *ev_layers)
{
	g_autoptr (GtkTreeListRow) row = NULL;
	g_autoptr (EvLayerItem) item = NULL;
	EvLayer *layer;

	row = g_list_model_get_item (G_LIST_MODEL (ev_layers->priv->model), position);
	item = gtk_tree_list_row_get_item (row);
	layer = ev_layer_item_get_layer (item);

	if (layer != NULL && row_is_enabled (ev_layers, row))
		toggle_layer (ev_layers, layer);
}

static void
row_setup_cb (GtkSignalListItemFactory *factory,
	      GtkListItem              *list_item,
	      EvSidebarLayers          *ev_layers)
{
	GtkWidget *expander = gtk_tree_expander_new ();
	GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget *check = gtk_check_button_new ();
	GtkWidget *label = gtk_label_new (NULL);

	gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
	gtk_label_set_xalign (GTK_LABEL (label), 0.0);
	gtk_accessible_update_relation (GTK_ACCESSIBLE (check),
					GTK_ACCESSIBLE_RELATION_LABELLED_BY, label, NULL,
					-1);
	g_signal_connect (check, "toggled",
			  G_CALLBACK (check_toggled_cb), ev_layers);

	gtk_box_append (GTK_BOX (box), check);
	gtk_box_append (GTK_BOX (box), label);
	gtk_tree_expander_set_child (GTK_TREE_EXPANDER (expander), box);
	gtk_list_item_set_child (list_item, expander);
}

static void
row_bind_cb (GtkSignalListItemFactory *factory,
	     GtkListItem              *list_item,
	     EvSidebarLayers          *ev_layers)
{
	GtkTreeExpander *expander = GTK_TREE_EXPANDER (gtk_list_item_get_child (list_item));
	GtkWidget *label = gtk_widget_get_last_child (gtk_tree_expander_get_child (expander));
	g_autoptr (EvLayerItem) item = NULL;

	gtk_tree_expander_set_list_row (expander, gtk_list_item_get_item (list_item));
	item = gtk_tree_expander_get_item (expander);
	gtk_label_set_text (GTK_LABEL (label), ev_layer_item_get_title (item));

	update_row (expander, ev_layers);
	g_ptr_array_add (ev_layers->priv->rows, expander);
}

static void
row_unbind_cb (GtkSignalListItemFactory *factory,
	       GtkListItem              *list_item,
	       EvSidebarLayers          *ev_layers)
{
	GtkTreeExpander *expander = GTK_TREE_EXPANDER (gtk_list_item_get_child (list_item));

	g_ptr_array_remove_fast (ev_layers->priv->rows, expander);
	gtk_tree_expander_set_list_row (expander, NULL);
}

static void
ev_sidebar_layers_init (EvSidebarLayers *ev_layers)
{
	GtkWidget          *swindow;
	GtkListItemFactory *factory;

	ev_layers->priv = ev_sidebar_layers_get_instance_private (ev_layers);
	ev_layers->priv->rows = g_ptr_array_new ();

	swindow = gtk_scrolled_window_new ();
	gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (swindow),
					GTK_POLICY_NEVER,
					GTK_POLICY_AUTOMATIC);
	gtk_widget_set_vexpand (swindow, TRUE);
	gtk_widget_set_hexpand (swindow, TRUE);

	/* Layers list */
	factory = gtk_signal_list_item_factory_new ();
	g_signal_connect (factory, "setup", G_CALLBACK (row_setup_cb), ev_layers);
	g_signal_connect (factory, "bind", G_CALLBACK (row_bind_cb), ev_layers);
	g_signal_connect (factory, "unbind", G_CALLBACK (row_unbind_cb), ev_layers);

	ev_layers->priv->model = gtk_no_selection_new (NULL);
	ev_layers->priv->list_view =
		gtk_list_view_new (GTK_SELECTION_MODEL (ev_layers->priv->model), factory);
	g_signal_connect (ev_layers->priv->list_view, "activate",
			  G_CALLBACK (row_activated_cb), ev_layers);

	gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (swindow),
				       ev_layers->priv->list_view);

        gtk_box_prepend (GTK_BOX (ev_layers), swindow);
}

static void
ev_sidebar_layers_class_init (EvSidebarLayersClass *ev_layers_class)
{
	GObjectClass *g_object_class = G_OBJECT_CLASS (ev_layers_class);

	g_object_class->get_property = ev_sidebar_layers_get_property;
	g_object_class->set_property = ev_sidebar_layers_set_property;
	g_object_class->dispose = ev_sidebar_layers_dispose;
	g_object_class->finalize = ev_sidebar_layers_finalize;

	g_object_class_override_property (g_object_class, PROP_WIDGET, "main-widget");
	g_object_class_override_property (g_object_class, PROP_DOCUMENT_MODEL, "document-model");

	signals[LAYERS_VISIBILITY_CHANGED] =
		g_signal_new ("layers_visibility_changed",
			      G_TYPE_FROM_CLASS (g_object_class),
			      G_SIGNAL_RUN_LAST | G_SIGNAL_ACTION,
			      G_STRUCT_OFFSET (EvSidebarLayersClass, layers_visibility_changed),
			      NULL, NULL,
			      g_cclosure_marshal_VOID__VOID,
			      G_TYPE_NONE, 0, G_TYPE_NONE);
}

GtkWidget *
ev_sidebar_layers_new (void)
{
	return GTK_WIDGET (g_object_new (EV_TYPE_SIDEBAR_LAYERS,
				   "orientation", GTK_ORIENTATION_VERTICAL,
                                         NULL));
}

static GListModel *
create_child_model (gpointer item,
		    gpointer user_data)
{
	GListModel *children = ev_layer_item_get_children (EV_LAYER_ITEM (item));

	return children != NULL ? g_object_ref (children) : NULL;
}

static void
job_finished_callback (EvJobLayers     *job,
		       EvSidebarLayers *sidebar_layers)
{
	EvSidebarLayersPrivate *priv = sidebar_layers->priv;
	GListModel *layers = ev_job_layers_get_model (job);

	if (layers != NULL) {
		g_autoptr (GtkTreeListModel) tree = NULL;

		tree = gtk_tree_list_model_new (g_object_ref (layers),
						FALSE, FALSE,
						create_child_model, NULL, NULL);
		gtk_no_selection_set_model (priv->model, G_LIST_MODEL (tree));
	}

	g_clear_object (&priv->job);
}

static void
ev_sidebar_layers_document_changed_cb (EvDocumentModel *model,
				       GParamSpec      *pspec,
				       EvSidebarLayers *sidebar_layers)
{
	EvDocument *document = ev_document_model_get_document (model);
	EvSidebarLayersPrivate *priv = sidebar_layers->priv;

	if (!EV_IS_DOCUMENT_LAYERS (document))
		return;

	if (priv->document) {
		gtk_no_selection_set_model (priv->model, NULL);
		g_object_unref (priv->document);
	}

	priv->document = g_object_ref (document);

	if (priv->job) {
		g_signal_handlers_disconnect_by_func (priv->job,
						      job_finished_callback,
						      sidebar_layers);
		g_object_unref (priv->job);
	}

	priv->job = ev_job_layers_new (document);
	g_signal_connect (priv->job, "finished",
			  G_CALLBACK (job_finished_callback),
			  sidebar_layers);
	/* The priority doesn't matter for this job */
	ev_job_scheduler_push_job (priv->job, EV_JOB_PRIORITY_NONE);
}

static void
ev_sidebar_layers_set_model (EvSidebarPage   *sidebar_page,
			     EvDocumentModel *model)
{
	g_signal_connect (model, "notify::document",
			  G_CALLBACK (ev_sidebar_layers_document_changed_cb),
			  sidebar_page);
}

static gboolean
ev_sidebar_layers_support_document (EvSidebarPage *sidebar_page,
				    EvDocument    *document)
{
	return (EV_IS_DOCUMENT_LAYERS (document) &&
		ev_document_layers_has_layers (EV_DOCUMENT_LAYERS (document)));
}

static void
ev_sidebar_layers_page_iface_init (EvSidebarPageInterface *iface)
{
	iface->support_document = ev_sidebar_layers_support_document;
	iface->set_model = ev_sidebar_layers_set_model;
}
