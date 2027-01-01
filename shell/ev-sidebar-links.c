/* this file is part of evince, a gnome document viewer
 *
 *  Copyright (C) 2004 Red Hat, Inc.
 *
 *  Author:
 *    Jonathan Blandford <jrb@alum.mit.edu>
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

#include <gtk/gtk.h>

#include "ev-document-links.h"
#include "ev-job-scheduler.h"
#include "ev-sidebar-links.h"
#include "ev-sidebar-page.h"
#include "ev-window.h"

struct _EvSidebarLinksPrivate {
	GtkWidget *list_view;
	GtkSingleSelection *selection;
	GActionGroup *group;

	/* Keep this id around for blocking */
	gulong page_changed_id;

	/* The rows are being changed, but not by the user */
	gboolean updating;

	EvJob *job;
	GListModel *model;
	EvDocument *document;
	EvDocumentModel *doc_model;

	GTree *page_link_tree;

	GtkWidget  *popup;
};

enum {
	PROP_0,
	PROP_MODEL,
	PROP_WIDGET,
	PROP_DOCUMENT_MODEL,
};

enum {
	LINK_ACTIVATED,
	N_SIGNALS
};

static void job_finished_callback 			(EvJobLinks     *job,
				    		         EvSidebarLinks *sidebar_links);
static void ev_sidebar_links_set_current_page           (EvSidebarLinks *sidebar_links,
							 gint            current_page);
static void ev_sidebar_links_page_iface_init 		(EvSidebarPageInterface *iface);
static gboolean ev_sidebar_links_support_document	(EvSidebarPage  *sidebar_page,
						         EvDocument     *document);
static void ev_sidebar_links_set_model			(EvSidebarPage   *sidebar_page,
							 EvDocumentModel *model);

static guint signals[N_SIGNALS];

G_DEFINE_TYPE_EXTENDED (EvSidebarLinks,
                        ev_sidebar_links,
                        GTK_TYPE_BOX,
                        0,
                        G_ADD_PRIVATE (EvSidebarLinks)
                        G_IMPLEMENT_INTERFACE (EV_TYPE_SIDEBAR_PAGE,
					       ev_sidebar_links_page_iface_init))


static void
ev_sidebar_links_set_property (GObject      *object,
			       guint         prop_id,
			       const GValue *value,
			       GParamSpec   *pspec)
{
	EvSidebarLinks *ev_sidebar_links = EV_SIDEBAR_LINKS (object);

	switch (prop_id)
	{
	case PROP_DOCUMENT_MODEL:
		ev_sidebar_links_set_model (EV_SIDEBAR_PAGE (ev_sidebar_links),
			EV_DOCUMENT_MODEL (g_value_get_object (value)));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
ev_sidebar_links_get_property (GObject    *object,
			       guint       prop_id,
			       GValue     *value,
			       GParamSpec *pspec)
{
	EvSidebarLinks *ev_sidebar_links;

	ev_sidebar_links = EV_SIDEBAR_LINKS (object);

	switch (prop_id)
	{
	case PROP_MODEL:
		g_value_set_object (value, ev_sidebar_links->priv->model);
		break;
	case PROP_WIDGET:
		g_value_set_object (value, ev_sidebar_links->priv->list_view);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
ev_sidebar_links_dispose (GObject *object)
{
	EvSidebarLinks *sidebar = EV_SIDEBAR_LINKS (object);

	if (sidebar->priv->job) {
		g_signal_handlers_disconnect_by_func (sidebar->priv->job,
						      job_finished_callback, sidebar);
		ev_job_cancel (sidebar->priv->job);
		g_clear_object (&sidebar->priv->job);
	}

	g_clear_object (&sidebar->priv->model);
	g_clear_pointer (&sidebar->priv->page_link_tree, g_tree_unref);

	if (sidebar->priv->document) {
		g_clear_object (&sidebar->priv->document);
		sidebar->priv->doc_model = NULL;
	}

	G_OBJECT_CLASS (ev_sidebar_links_parent_class)->dispose (object);
}

static void
ev_sidebar_links_map (GtkWidget *widget)
{
	EvSidebarLinks *links;

	links = EV_SIDEBAR_LINKS (widget);

	GTK_WIDGET_CLASS (ev_sidebar_links_parent_class)->map (widget);

	if (links->priv->model) {
		ev_sidebar_links_set_current_page (links,
						   ev_document_model_get_page (links->priv->doc_model));
	}
}

static void
ev_sidebar_links_set_action_enabled (EvSidebarLinks *ev_sidebar_links,
				     const char     *name,
				     gboolean        enabled)
{
	GAction *action = g_action_map_lookup_action (
			G_ACTION_MAP (ev_sidebar_links->priv->group), name);
	g_simple_action_set_enabled (G_SIMPLE_ACTION (action), enabled);
}

static EvMetadata *
get_metadata (EvSidebarLinks *sidebar_links)
{
	GtkNative *window = gtk_widget_get_native (GTK_WIDGET (sidebar_links));

	return EV_IS_WINDOW (window) ? ev_window_get_metadata (EV_WINDOW (window)) : NULL;
}

/* Metadata key 'index-expand' is a string with the paths of the rows that the user
 * has explicitly expanded, except those already marked expanded by the pdf producer
 * data. A path has the position of the row and the ones above it, as in "0:2:1".
 * The string is like "|path1|path2|path3|" (starting and ending in pipe).
 * A case with only one element would be "|path1|". Case with no elements would be
 * the empty string "".
 *
 * Metadata key 'index-collapse' is a string containing the paths of the rows that the
 * pdf producer data had them marked as expanded but the user has explicitly collapsed
 * them. The string format is the same as in 'index-expand'. */
static GHashTable *
load_paths (EvMetadata  *metadata,
	    const gchar *key)
{
	GHashTable *paths = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	g_auto (GStrv) tokens = NULL;
	gchar *value;
	guint i;

	if (metadata == NULL || !ev_metadata_get_string (metadata, key, &value))
		return paths;

	tokens = g_strsplit (value, "|", -1);
	for (i = 0; tokens[i] != NULL; i++) {
		if (*tokens[i] != '\0')
			g_hash_table_add (paths, g_strdup (tokens[i]));
	}

	return paths;
}

static void
save_paths (EvMetadata  *metadata,
	    const gchar *key,
	    GHashTable  *paths)
{
	g_autoptr (GString) value = g_string_new (NULL);
	GHashTableIter iter;
	gpointer path;

	if (metadata == NULL)
		return;

	g_hash_table_iter_init (&iter, paths);
	while (g_hash_table_iter_next (&iter, &path, NULL))
		g_string_append_printf (value, "|%s", (const gchar *) path);
	if (value->len > 0)
		g_string_append_c (value, '|');

	ev_metadata_set_string (metadata, key, value->str);
}

static gchar *
build_path (const gchar *parent,
	    guint        position)
{
	return parent != NULL ?
		g_strdup_printf ("%s:%u", parent, position) :
		g_strdup_printf ("%u", position);
}

/* The items at the same level as the one of @row, and its position in them */
static GListModel *
get_siblings (EvSidebarLinks *sidebar_links,
	      GtkTreeListRow *row,
	      guint          *position)
{
	g_autoptr (GtkTreeListRow) parent = gtk_tree_list_row_get_parent (row);
	g_autoptr (EvOutlineItem) item = gtk_tree_list_row_get_item (row);
	GListModel *siblings = sidebar_links->priv->model;
	guint i;

	if (parent != NULL) {
		g_autoptr (EvOutlineItem) parent_item = gtk_tree_list_row_get_item (parent);

		siblings = ev_outline_item_get_children (parent_item);
	}

	for (i = 0; i < g_list_model_get_n_items (siblings); i++) {
		g_autoptr (EvOutlineItem) sibling = g_list_model_get_item (siblings, i);

		if (sibling == item)
			break;
	}
	*position = i;

	return siblings;
}

static gchar *
get_path (EvSidebarLinks *sidebar_links,
	  GtkTreeListRow *row)
{
	g_autoptr (GtkTreeListRow) parent = gtk_tree_list_row_get_parent (row);
	g_autofree gchar *parent_path = NULL;
	guint position;

	if (parent != NULL)
		parent_path = get_path (sidebar_links, parent);
	get_siblings (sidebar_links, row, &position);

	return build_path (parent_path, position);
}

/* The row at @position below @parent, or at the first level if it is %NULL.
 * Returns %NULL if there is none, or if @parent is collapsed */
static GtkTreeListRow *
get_child_row (EvSidebarLinks *sidebar_links,
	       GtkTreeListRow *parent,
	       guint           position)
{
	GListModel *rows = gtk_single_selection_get_model (sidebar_links->priv->selection);

	if (rows == NULL)
		return NULL;

	return parent != NULL ?
		gtk_tree_list_row_get_child_row (parent, position) :
		gtk_tree_list_model_get_child_row (GTK_TREE_LIST_MODEL (rows), position);
}

/* The row at @path. If a row above it is collapsed, expands it if @expand is
 * %TRUE, or returns it otherwise */
static GtkTreeListRow *
get_row (EvSidebarLinks *sidebar_links,
	 const gchar    *path,
	 gboolean        expand)
{
	g_auto (GStrv) positions = g_strsplit (path, ":", -1);
	GtkTreeListRow *row = NULL;
	guint i;

	for (i = 0; positions[i] != NULL; i++) {
		GtkTreeListRow *child;

		if (row != NULL && expand)
			gtk_tree_list_row_set_expanded (row, TRUE);

		child = get_child_row (sidebar_links, row,
				       g_ascii_strtoull (positions[i], NULL, 10));
		if (child == NULL)
			break;

		g_clear_object (&row);
		row = child;
	}

	return row;
}

typedef void (* RowFunc) (GtkTreeListRow *row,
			  EvOutlineItem  *item,
			  const gchar    *path,
			  gpointer        data);

/* Calls @func for each row below @parent that has children, also for the ones
 * below the rows that @func expands. The changes are not from the user, so they
 * are not saved in the metadata */
static void
foreach_parent_row (EvSidebarLinks *sidebar_links,
		    GtkTreeListRow *parent,
		    const gchar    *parent_path,
		    RowFunc         func,
		    gpointer        data)
{
	GtkTreeListRow *row;
	gboolean updating = sidebar_links->priv->updating;
	guint i;

	sidebar_links->priv->updating = TRUE;
	for (i = 0; (row = get_child_row (sidebar_links, parent, i)) != NULL; i++) {
		if (gtk_tree_list_row_is_expandable (row)) {
			g_autoptr (EvOutlineItem) item = gtk_tree_list_row_get_item (row);
			g_autofree gchar *path = build_path (parent_path, i);

			func (row, item, path, data);
			foreach_parent_row (sidebar_links, row, path, func, data);
		}
		g_object_unref (row);
	}
	sidebar_links->priv->updating = updating;
}

static GtkTreeListRow *
get_selected_row (EvSidebarLinks *sidebar_links)
{
	return gtk_single_selection_get_selected_item (sidebar_links->priv->selection);
}

static void
selection_changed_callback (GtkSingleSelection *selection,
			    GParamSpec         *pspec,
			    EvSidebarLinks     *ev_sidebar_links)
{
	EvSidebarLinksPrivate *priv = ev_sidebar_links->priv;
	GtkTreeListRow *row = get_selected_row (ev_sidebar_links);
	g_autoptr (EvOutlineItem) item = NULL;
	EvLink *link;

	if (priv->updating || row == NULL)
		return;

	item = gtk_tree_list_row_get_item (row);
	link = ev_outline_item_get_link (item);
	if (link == NULL)
		return;

	g_signal_handler_block (priv->doc_model, priv->page_changed_id);
	g_signal_emit (ev_sidebar_links, signals[LINK_ACTIVATED], 0, link);
	g_signal_handler_unblock (priv->doc_model, priv->page_changed_id);
}

static void
ev_links_popup_cmd_search_outline (GSimpleAction *action,
				   GVariant      *parameter,
				   gpointer       ev_sidebar_links)
{
	GtkNative *window;

	window = gtk_widget_get_native (GTK_WIDGET (ev_sidebar_links));
	if (EV_IS_WINDOW (window)) {
		ev_window_start_page_selector_search (EV_WINDOW (window));
	}
}

static void
ev_links_popup_cmd_print_section (GSimpleAction *action,
				  GVariant      *parameter,
				  gpointer       ev_sidebar_links)
{
	EvSidebarLinks *sidebar = EV_SIDEBAR_LINKS (ev_sidebar_links);
	EvDocument *document = sidebar->priv->document;
	EvDocumentLinks *document_links = EV_DOCUMENT_LINKS (document);
	GtkTreeListRow *row = get_selected_row (sidebar);
	GtkNative *window;
	GListModel *siblings;
	g_autoptr (EvOutlineItem) item = NULL;
	g_autoptr (EvOutlineItem) next = NULL;
	EvLink *link;
	int first_page, last_page = -1;
	guint position;

	if (row == NULL)
		return;

	item = gtk_tree_list_row_get_item (row);
	link = ev_outline_item_get_link (item);
	if (link == NULL)
		return;

	first_page = ev_document_links_get_link_page (document_links, link);
	if (first_page == -1)
		return;

	first_page++;

	siblings = get_siblings (sidebar, row, &position);
	next = g_list_model_get_item (siblings, position + 1);
	link = next != NULL ? ev_outline_item_get_link (next) : NULL;
	if (link != NULL)
		last_page = ev_document_links_get_link_page (document_links, link);

	if (last_page == -1)
		last_page = ev_document_get_n_pages (document);

	window = gtk_widget_get_native (GTK_WIDGET (sidebar));
	if (EV_IS_WINDOW (window)) {
		ev_window_print_range (EV_WINDOW (window), first_page, last_page);
	}
}

static void
check_menu_sensitivity (EvSidebarLinks *sidebar,
			GtkTreeListRow *selected_row)
{
	GtkTreeListRow *row;
	gboolean has_children = FALSE;
	gboolean all_collapsed = TRUE;
	guint i;

	for (i = 0; (row = get_child_row (sidebar, NULL, i)) != NULL; i++) {
		if (gtk_tree_list_row_is_expandable (row))
			has_children = TRUE;
		if (gtk_tree_list_row_get_expanded (row))
			all_collapsed = FALSE;
		g_object_unref (row);
	}

	ev_sidebar_links_set_action_enabled (sidebar, "collapse-all", !all_collapsed);
	ev_sidebar_links_set_action_enabled (sidebar, "expand-all", has_children);
	ev_sidebar_links_set_action_enabled (sidebar, "print-section", selected_row != NULL);
	/* Enable 'Expand under this' only when 'this' element has any child */
	ev_sidebar_links_set_action_enabled (sidebar, "expand-element",
					     selected_row != NULL &&
					     gtk_tree_list_row_is_expandable (selected_row));
}

static void
button_press_cb (GtkGestureClick	*self,
		 gint 			 n_press,
		 gdouble		 x,
		 gdouble		 y,
		 gpointer		 user_data)
{
	EvSidebarLinks *sidebar_links = EV_SIDEBAR_LINKS (user_data);
	EvSidebarLinksPrivate *priv = sidebar_links->priv;
	GtkWidget *widget, *expander;
	GtkTreeListRow *row;

	widget = gtk_widget_pick (priv->list_view, x, y, GTK_PICK_DEFAULT);
	if (widget == NULL || widget == priv->list_view)
		return;

	/* The padding of a row is outside its expander */
	expander = gtk_widget_get_ancestor (widget, GTK_TYPE_TREE_EXPANDER);
	if (expander == NULL)
		expander = gtk_widget_get_first_child (widget);

	row = gtk_tree_expander_get_list_row (GTK_TREE_EXPANDER (expander));
	check_menu_sensitivity (sidebar_links,
				row == get_selected_row (sidebar_links) ? row : NULL);

	gtk_popover_set_pointing_to (GTK_POPOVER (priv->popup), &(const GdkRectangle){ x, y, 0, 0 });
	gtk_popover_popup (GTK_POPOVER (priv->popup));
}

/* Saves the rows that the user expands and collapses */
static void
row_expanded_cb (GtkTreeListRow *row,
		 GParamSpec     *pspec,
		 EvSidebarLinks *sidebar_links)
{
	EvMetadata *metadata = get_metadata (sidebar_links);
	g_autoptr (EvOutlineItem) item = NULL;
	g_autoptr (GHashTable) expanded = NULL;
	g_autoptr (GHashTable) collapsed = NULL;
	g_autofree gchar *path = NULL;

	/* The rows below a collapsed one are gone, so they are not expandable */
	if (sidebar_links->priv->updating || metadata == NULL ||
	    !gtk_tree_list_row_is_expandable (row))
		return;

	item = gtk_tree_list_row_get_item (row);
	path = get_path (sidebar_links, row);
	expanded = load_paths (metadata, "index-expand");
	collapsed = load_paths (metadata, "index-collapse");

	if (gtk_tree_list_row_get_expanded (row)) {
		g_hash_table_remove (collapsed, path);
		/* if it's already marked "expand" by the pdf producer, we'll use that
		 * and so no need to add it to 'index_expand' */
		if (!ev_outline_item_get_expand (item))
			g_hash_table_add (expanded, g_steal_pointer (&path));
	} else {
		g_autofree gchar *prefix = g_strconcat (path, ":", NULL);
		GHashTableIter iter;
		gpointer key;

		/* The rows below it are collapsed too */
		g_hash_table_remove (expanded, path);
		g_hash_table_iter_init (&iter, expanded);
		while (g_hash_table_iter_next (&iter, &key, NULL)) {
			if (g_str_has_prefix (key, prefix))
				g_hash_table_iter_remove (&iter);
		}

		if (ev_outline_item_get_expand (item))
			g_hash_table_add (collapsed, g_steal_pointer (&path));
	}

	save_paths (metadata, "index-expand", expanded);
	save_paths (metadata, "index-collapse", collapsed);
}

static void
collapse_automatic_row (GtkTreeListRow *row,
			EvOutlineItem  *item,
			const gchar    *path,
			gpointer        expanded)
{
	if (!ev_outline_item_get_expand (item) && !g_hash_table_contains (expanded, path))
		gtk_tree_list_row_set_expanded (row, FALSE);
}

/* This function collapses all rows except those marked EXPAND
 * by the pdf producer and those expanded explicitly by the user (which
 * are stored in metadata "index-expand" key).
 *
 * The final purpose is to close all rows that were automatically expanded
 * by ev_sidebar_links_set_current_page() function (which automatically
 * expands rows according to current page in view). */
static void
collapse_automatic_rows (EvSidebarLinks *sidebar_links)
{
	g_autoptr (GHashTable) expanded = load_paths (get_metadata (sidebar_links), "index-expand");

	foreach_parent_row (sidebar_links, NULL, NULL, collapse_automatic_row, expanded);
}

static void
collapse_row (GtkTreeListRow *row,
	      EvOutlineItem  *item,
	      const gchar    *path,
	      gpointer        data)
{
	gtk_tree_list_row_set_expanded (row, FALSE);
}

/* Adds the paths of the items that the pdf producer marked as expanded */
static void
add_expand_paths (GListModel  *model,
		  const gchar *parent_path,
		  GHashTable  *paths)
{
	guint i;

	for (i = 0; i < g_list_model_get_n_items (model); i++) {
		g_autoptr (EvOutlineItem) item = g_list_model_get_item (model, i);
		GListModel *children = ev_outline_item_get_children (item);
		g_autofree gchar *path = NULL;

		if (children == NULL)
			continue;

		path = build_path (parent_path, i);
		add_expand_paths (children, path, paths);
		if (ev_outline_item_get_expand (item))
			g_hash_table_add (paths, g_steal_pointer (&path));
	}
}

static void
ev_links_popup_cmd_collapse_all (GSimpleAction *action,
				 GVariant      *parameter,
				 gpointer       user_data)
{
	EvSidebarLinks *sidebar_links = EV_SIDEBAR_LINKS (user_data);
	EvMetadata *metadata = get_metadata (sidebar_links);
	g_autoptr (GHashTable) paths = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

	foreach_parent_row (sidebar_links, NULL, NULL, collapse_row, NULL);

	if (metadata != NULL)
		ev_metadata_set_string (metadata, "index-expand", "");
	add_expand_paths (sidebar_links->priv->model, NULL, paths);
	save_paths (metadata, "index-collapse", paths);
}

static void
expand_row (GtkTreeListRow *row,
	    EvOutlineItem  *item,
	    const gchar    *path,
	    gpointer        expanded)
{
	gtk_tree_list_row_set_expanded (row, TRUE);
	if (!ev_outline_item_get_expand (item))
		g_hash_table_add (expanded, g_strdup (path));
}

static void
ev_links_popup_cmd_expand_all (GSimpleAction *action,
			       GVariant      *parameter,
			       gpointer       user_data)
{
	EvSidebarLinks *sidebar_links = EV_SIDEBAR_LINKS (user_data);
	EvMetadata *metadata = get_metadata (sidebar_links);
	g_autoptr (GHashTable) paths = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

	foreach_parent_row (sidebar_links, NULL, NULL, expand_row, paths);

	if (metadata != NULL)
		ev_metadata_set_string (metadata, "index-collapse", "");
	save_paths (metadata, "index-expand", paths);
}

static void
ev_links_popup_cmd_expand_element (GSimpleAction *action,
				   GVariant      *parameter,
				   gpointer       user_data)
{
	EvSidebarLinks *sidebar_links = EV_SIDEBAR_LINKS (user_data);
	EvMetadata *metadata = get_metadata (sidebar_links);
	GtkTreeListRow *row = get_selected_row (sidebar_links);
	g_autoptr (GHashTable) paths = NULL;
	g_autofree gchar *path = NULL;

	if (row == NULL)
		return;

	gtk_tree_list_row_set_expanded (row, TRUE);

	path = get_path (sidebar_links, row);
	paths = load_paths (metadata, "index-expand");
	foreach_parent_row (sidebar_links, row, path, expand_row, paths);
	save_paths (metadata, "index-expand", paths);
}

static GActionGroup *
create_links_action_group (EvSidebarLinks *ev_sidebar_links) {
	const GActionEntry popup_entries[] = {
		{ "search-outline", ev_links_popup_cmd_search_outline },
		{ "print-section", ev_links_popup_cmd_print_section },
		{ "collapse-all", ev_links_popup_cmd_collapse_all },
		{ "expand-all", ev_links_popup_cmd_expand_all },
		{ "expand-element", ev_links_popup_cmd_expand_element },
	};
	GSimpleActionGroup *group;

	group = g_simple_action_group_new ();
	g_action_map_add_action_entries (G_ACTION_MAP (group),
					 popup_entries,
					 G_N_ELEMENTS (popup_entries),
					 ev_sidebar_links);

	return G_ACTION_GROUP (group);
}

/* Double click and Enter */
static void
row_activated_callback (GtkListView *list_view,
			guint        position,
			gpointer     user_data)
{
	g_autoptr (GtkTreeListRow) row = NULL;

	row = g_list_model_get_item (G_LIST_MODEL (gtk_list_view_get_model (list_view)), position);
	gtk_tree_list_row_set_expanded (row, !gtk_tree_list_row_get_expanded (row));
}

static void
row_setup_cb (GtkSignalListItemFactory *factory,
	      GtkListItem              *list_item,
	      EvSidebarLinks           *sidebar_links)
{
	GtkWidget *expander = gtk_tree_expander_new ();
	GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget *title = gtk_label_new (NULL);
	GtkWidget *page_label = gtk_label_new (NULL);
	g_autoptr (PangoAttrList) attrs = pango_attr_list_new ();

	gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
	gtk_label_set_xalign (GTK_LABEL (title), 0.0);
	gtk_widget_set_hexpand (title, TRUE);

	pango_attr_list_insert (attrs, pango_attr_style_new (PANGO_STYLE_ITALIC));
	gtk_label_set_attributes (GTK_LABEL (page_label), attrs);
	gtk_label_set_ellipsize (GTK_LABEL (page_label), PANGO_ELLIPSIZE_MIDDLE);
	gtk_label_set_width_chars (GTK_LABEL (page_label), 7);
	gtk_label_set_xalign (GTK_LABEL (page_label), 1.0);

	gtk_box_append (GTK_BOX (box), title);
	gtk_box_append (GTK_BOX (box), page_label);
	gtk_tree_expander_set_child (GTK_TREE_EXPANDER (expander), box);
	gtk_accessible_update_relation (GTK_ACCESSIBLE (expander),
					GTK_ACCESSIBLE_RELATION_LABELLED_BY, title, page_label, NULL,
					-1);

	/* The expander has the focus, to expand the row with the keyboard */
	gtk_list_item_set_focusable (list_item, FALSE);
	gtk_list_item_set_child (list_item, expander);
}

static void
row_bind_cb (GtkSignalListItemFactory *factory,
	     GtkListItem              *list_item,
	     EvSidebarLinks           *sidebar_links)
{
	GtkTreeExpander *expander = GTK_TREE_EXPANDER (gtk_list_item_get_child (list_item));
	GtkTreeListRow *row = gtk_list_item_get_item (list_item);
	g_autoptr (EvOutlineItem) item = gtk_tree_list_row_get_item (row);
	GtkWidget *title = gtk_widget_get_first_child (gtk_tree_expander_get_child (expander));
	GtkWidget *page_label = gtk_widget_get_next_sibling (title);

	gtk_tree_expander_set_list_row (expander, row);
	gtk_label_set_text (GTK_LABEL (title), ev_outline_item_get_title (item));
	gtk_widget_set_tooltip_text (GTK_WIDGET (expander), ev_outline_item_get_title (item));
	gtk_label_set_text (GTK_LABEL (page_label), ev_outline_item_get_page_label (item));

	g_signal_connect (row, "notify::expanded",
			  G_CALLBACK (row_expanded_cb), sidebar_links);
}

static void
row_unbind_cb (GtkSignalListItemFactory *factory,
	       GtkListItem              *list_item,
	       EvSidebarLinks           *sidebar_links)
{
	GtkTreeExpander *expander = GTK_TREE_EXPANDER (gtk_list_item_get_child (list_item));

	g_signal_handlers_disconnect_by_func (gtk_list_item_get_item (list_item),
					      row_expanded_cb, sidebar_links);
	gtk_tree_expander_set_list_row (expander, NULL);
}

static void
ev_sidebar_links_init (EvSidebarLinks *ev_sidebar_links)
{
	EvSidebarLinksPrivate *priv;

	priv = ev_sidebar_links_get_instance_private (ev_sidebar_links);
	ev_sidebar_links->priv = priv;

	gtk_widget_init_template (GTK_WIDGET (ev_sidebar_links));

	priv->group = create_links_action_group (ev_sidebar_links);
	gtk_widget_insert_action_group (priv->popup, "links", priv->group);
}

static void
ev_sidebar_links_class_init (EvSidebarLinksClass *ev_sidebar_links_class)
{
	GObjectClass   *g_object_class;
	GtkWidgetClass *widget_class;

	g_object_class = G_OBJECT_CLASS (ev_sidebar_links_class);
	widget_class = GTK_WIDGET_CLASS (ev_sidebar_links_class);

	g_object_class->set_property = ev_sidebar_links_set_property;
	g_object_class->get_property = ev_sidebar_links_get_property;
	g_object_class->dispose = ev_sidebar_links_dispose;

	widget_class->map = ev_sidebar_links_map;

	gtk_widget_class_set_template_from_resource (widget_class,
			"/org/gnome/evince/ui/sidebar-links.ui");
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarLinks, list_view);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarLinks, selection);
	gtk_widget_class_bind_template_child_private (widget_class, EvSidebarLinks, popup);

	gtk_widget_class_bind_template_callback (widget_class, button_press_cb);
	gtk_widget_class_bind_template_callback (widget_class, row_activated_callback);
	gtk_widget_class_bind_template_callback (widget_class, row_bind_cb);
	gtk_widget_class_bind_template_callback (widget_class, row_setup_cb);
	gtk_widget_class_bind_template_callback (widget_class, row_unbind_cb);
	gtk_widget_class_bind_template_callback (widget_class, selection_changed_callback);

	signals[LINK_ACTIVATED] = g_signal_new ("link-activated",
			 G_TYPE_FROM_CLASS (g_object_class),
		         G_SIGNAL_RUN_LAST | G_SIGNAL_ACTION,
		         G_STRUCT_OFFSET (EvSidebarLinksClass, link_activated),
		         NULL, NULL,
		         g_cclosure_marshal_VOID__OBJECT,
		         G_TYPE_NONE, 1, G_TYPE_OBJECT);

	g_object_class_install_property (g_object_class,
					 PROP_MODEL,
					 g_param_spec_object ("model",
							      "Model",
							      "Current Model",
							      G_TYPE_LIST_MODEL,
							      G_PARAM_READABLE |
							      G_PARAM_STATIC_STRINGS));

	g_object_class_override_property (g_object_class, PROP_WIDGET, "main-widget");
	g_object_class_override_property (g_object_class, PROP_DOCUMENT_MODEL, "document-model");
}

/* Public Functions */

GtkWidget *
ev_sidebar_links_new (void)
{
	return GTK_WIDGET (g_object_new (EV_TYPE_SIDEBAR_LINKS, NULL));
}

typedef struct EvSidebarLinkPageSearch {
	gint page;
	gint best_existing;
} EvSidebarLinkPageSearch;

static gint
page_link_tree_search_best_page (gpointer page_ptr, EvSidebarLinkPageSearch* data)
{
	gint page = GPOINTER_TO_INT (page_ptr);

	if (page <= data->page && page > data->best_existing)
		data->best_existing = page;

	return data->page - page;
}

static gboolean
row_is_visible (EvSidebarLinks *sidebar_links,
		GtkTreeListRow *row)
{
	GtkWidget *list_view = sidebar_links->priv->list_view;
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (list_view);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *expander = gtk_widget_get_first_child (child);
		graphene_rect_t bounds;

		if (GTK_IS_TREE_EXPANDER (expander) &&
		    gtk_tree_expander_get_list_row (GTK_TREE_EXPANDER (expander)) == row)
			/* A new row has no size until the next frame */
			return gtk_widget_get_height (child) > 0 &&
				gtk_widget_compute_bounds (child, list_view, &bounds) &&
				bounds.origin.y < gtk_widget_get_height (list_view) &&
				bounds.origin.y + bounds.size.height > 0;
	}

	return FALSE;
}

static void
ev_sidebar_links_set_current_page (EvSidebarLinks *sidebar_links,
				   gint            current_page)
{
	EvSidebarLinksPrivate *priv = sidebar_links->priv;
	g_autoptr (GtkTreeListRow) shown_row = NULL;
	g_autoptr (GtkTreeListRow) row = NULL;
	EvSidebarLinkPageSearch search_data;
	const gchar *path;

	/* Widget is not currently visible, or the outline is being loaded */
	if (!gtk_widget_is_visible (GTK_WIDGET (sidebar_links)) ||
	    gtk_single_selection_get_model (priv->selection) == NULL)
		return;

	search_data.page = current_page;
	search_data.best_existing = G_MININT;

	path = g_tree_search (priv->page_link_tree, (GCompareFunc) page_link_tree_search_best_page, &search_data);
	/* No direct hit, try a lookup on the best match. */
	if (!path)
		path = g_tree_lookup (priv->page_link_tree, GINT_TO_POINTER (search_data.best_existing));

	/* Still no hit, give up. */
	if (!path)
		return;

	priv->updating = TRUE;

	/* To mimic previous auto-expand behaviour, let's collapse at the moment when path is 'not
	 * visible', and thus will be revealed */
	shown_row = get_row (sidebar_links, path, FALSE);
	if (!row_is_visible (sidebar_links, shown_row))
		collapse_automatic_rows (sidebar_links);

	row = get_row (sidebar_links, path, TRUE);
	gtk_tree_list_row_set_expanded (row, TRUE);
	gtk_list_view_scroll_to (GTK_LIST_VIEW (priv->list_view),
				 gtk_tree_list_row_get_position (row),
				 GTK_LIST_SCROLL_SELECT | GTK_LIST_SCROLL_FOCUS,
				 NULL);

	priv->updating = FALSE;
}

static void
update_page_callback (EvSidebarLinks *sidebar_links,
		      gint            old_page,
		      gint            new_page)
{
	ev_sidebar_links_set_current_page (sidebar_links, new_page);
}

typedef struct {
	GHashTable *expanded;
	GHashTable *collapsed;
} OpenRowsData;

static void
open_row (GtkTreeListRow *row,
	  EvOutlineItem  *item,
	  const gchar    *path,
	  gpointer        user_data)
{
	OpenRowsData *data = user_data;

	if (ev_outline_item_get_expand (item) ?
	    !g_hash_table_contains (data->collapsed, path) :
	    g_hash_table_contains (data->expanded, path))
		gtk_tree_list_row_set_expanded (row, TRUE);
}

static void
expand_open_links (EvSidebarLinks *sidebar_links)
{
	EvMetadata *metadata = get_metadata (sidebar_links);
	g_autoptr (GHashTable) saved = load_paths (metadata, "index-expand");
	g_autoptr (GHashTable) expanded = load_paths (metadata, "index-expand");
	g_autoptr (GHashTable) collapsed = load_paths (metadata, "index-collapse");
	OpenRowsData data = { expanded, collapsed };
	GHashTableIter iter;
	gpointer key;

	/* A row above an expanded one is not saved if it was expanded to show
	 * the current page */
	g_hash_table_iter_init (&iter, saved);
	while (g_hash_table_iter_next (&iter, &key, NULL)) {
		const gchar *path = key;
		const gchar *end;

		for (end = strchr (path, ':'); end != NULL; end = strchr (end + 1, ':'))
			g_hash_table_add (expanded, g_strndup (path, end - path));
	}

	foreach_parent_row (sidebar_links, NULL, NULL, open_row, &data);
}

static gint
page_link_tree_sort (gconstpointer a, gconstpointer b, void *data)
{
	gint a_int = GPOINTER_TO_INT (a);
	gint b_int = GPOINTER_TO_INT (b);

	return (a_int < b_int) ? -1 : (a_int > b_int);
}

static void
fill_page_link_tree (EvSidebarLinks *sidebar_links,
		     GListModel     *model,
		     const gchar    *parent_path)
{
	EvSidebarLinksPrivate *priv = sidebar_links->priv;
	guint i;

	for (i = 0; i < g_list_model_get_n_items (model); i++) {
		g_autoptr (EvOutlineItem) item = g_list_model_get_item (model, i);
		EvLink     *link = ev_outline_item_get_link (item);
		GListModel *children = ev_outline_item_get_children (item);
		g_autofree gchar *path = build_path (parent_path, i);

		if (link != NULL) {
			gint page = ev_document_links_get_link_page (EV_DOCUMENT_LINKS (priv->document), link);

			/* Only save the first link we find per page. */
			if (!g_tree_lookup (priv->page_link_tree, GINT_TO_POINTER (page)))
				g_tree_insert (priv->page_link_tree, GINT_TO_POINTER (page), g_strdup (path));
		}

		if (children != NULL)
			fill_page_link_tree (sidebar_links, children, path);
	}
}

static GListModel *
create_child_model (gpointer item,
		    gpointer user_data)
{
	GListModel *children = ev_outline_item_get_children (EV_OUTLINE_ITEM (item));

	/* An empty list would have an expander */
	if (children == NULL || g_list_model_get_n_items (children) == 0)
		return NULL;

	return g_object_ref (children);
}

static void
ev_sidebar_links_set_links_model (EvSidebarLinks *sidebar_links,
				  GListModel     *model)
{
	EvSidebarLinksPrivate *priv = sidebar_links->priv;
	g_autoptr (GtkTreeListModel) rows = NULL;

	g_set_object (&priv->model, model);

	/* Rebuild the binary search tree for finding links on pages. */
	g_clear_pointer (&priv->page_link_tree, g_tree_unref);
	priv->page_link_tree = g_tree_new_full (page_link_tree_sort, NULL, NULL, g_free);
	fill_page_link_tree (sidebar_links, model, NULL);

	rows = gtk_tree_list_model_new (g_object_ref (model),
					FALSE, FALSE,
					create_child_model, NULL, NULL);
	gtk_single_selection_set_model (priv->selection, G_LIST_MODEL (rows));

	g_object_notify (G_OBJECT (sidebar_links), "model");
}

static void
job_finished_callback (EvJobLinks     *job,
		       EvSidebarLinks *sidebar_links)
{
	EvSidebarLinksPrivate *priv = sidebar_links->priv;
	GListModel *model = ev_job_links_get_model (job);

	if (model != NULL) {
		ev_sidebar_links_set_links_model (sidebar_links, model);
		expand_open_links (sidebar_links);
		ev_sidebar_links_set_current_page (sidebar_links,
						   ev_document_model_get_page (priv->doc_model));
	}

	g_clear_object (&priv->job);
}

static void
ev_sidebar_links_document_changed_cb (EvDocumentModel *model,
				      GParamSpec      *pspec,
				      EvSidebarLinks  *sidebar_links)
{
	EvDocument *document = ev_document_model_get_document (model);
	EvSidebarLinksPrivate *priv = sidebar_links->priv;

	if (!EV_IS_DOCUMENT_LINKS (document))
		return;

	if (!ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document)))
		return;

	if (priv->document) {
		gtk_single_selection_set_model (priv->selection, NULL);
		g_object_unref (priv->document);
	}

	priv->document = g_object_ref (document);

	if (priv->job) {
		g_signal_handlers_disconnect_by_func (priv->job,
						      job_finished_callback,
						      sidebar_links);
		g_object_unref (priv->job);
	}

	priv->job = ev_job_links_new (document);
	g_signal_connect (priv->job,
			  "finished",
			  G_CALLBACK (job_finished_callback),
			  sidebar_links);
	/* The priority doesn't matter for this job */
	ev_job_scheduler_push_job (priv->job, EV_JOB_PRIORITY_NONE);
}

static void
ev_sidebar_links_set_model (EvSidebarPage   *sidebar_page,
			    EvDocumentModel *model)
{
	EvSidebarLinks *sidebar_links = EV_SIDEBAR_LINKS (sidebar_page);
	EvSidebarLinksPrivate *priv = sidebar_links->priv;

	if (priv->doc_model == model)
		return;

	priv->doc_model = model;
	g_signal_connect (model, "notify::document",
			  G_CALLBACK (ev_sidebar_links_document_changed_cb),
			  sidebar_page);
	priv->page_changed_id =
		g_signal_connect_object (model, "page-changed",
					 G_CALLBACK (update_page_callback),
					 sidebar_page, G_CONNECT_SWAPPED);
}

static gboolean
ev_sidebar_links_support_document (EvSidebarPage  *sidebar_page,
				   EvDocument *document)
{
	return (EV_IS_DOCUMENT_LINKS (document) &&
		    ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document)));
}

static void
ev_sidebar_links_page_iface_init (EvSidebarPageInterface *iface)
{
	iface->support_document = ev_sidebar_links_support_document;
	iface->set_model = ev_sidebar_links_set_model;
}
