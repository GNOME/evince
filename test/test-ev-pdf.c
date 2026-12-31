/*
 * Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>

#include "ev-test-utils.h"

#define RED   0xff0000
#define BLUE  0x0000ff
#define WHITE 0xffffff

/* test-more.pdf, see data/generate.py: page one is 200x300 points and
 * page two 300x200 */

static void
test_page_sizes (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	g_autofree gchar *path = NULL;
	gdouble width, height;
	GStatBuf buf;

	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_assert_true (ev_document_check_dimensions (document));
	g_assert_false (ev_document_is_page_size_uniform (document));

	ev_document_get_page_size (document, 0, &width, &height);
	g_assert_cmpfloat (width, ==, 200);
	g_assert_cmpfloat (height, ==, 300);
	ev_document_get_page_size (document, 1, &width, &height);
	g_assert_cmpfloat (width, ==, 300);
	g_assert_cmpfloat (height, ==, 200);
	ev_document_get_page_size (document, 1, NULL, NULL);

	ev_document_get_max_page_size (document, &width, &height);
	g_assert_cmpfloat (width, ==, 300);
	g_assert_cmpfloat (height, ==, 300);
	ev_document_get_min_page_size (document, &width, &height);
	g_assert_cmpfloat (width, ==, 200);
	g_assert_cmpfloat (height, ==, 200);

	g_assert_null (ev_document_get_title (document));
	g_assert_false (ev_document_has_synctex (document));
	g_assert_true (g_str_has_suffix (ev_document_get_uri (document), "/test-more.pdf"));

	path = g_test_build_filename (G_TEST_DIST, "data", "test-more.pdf", NULL);
	g_assert_cmpint (g_stat (path, &buf), ==, 0);
	g_assert_cmpuint (ev_document_get_size (document), ==, buf.st_size);

	g_object_unref (document);

	/* Every page of shapes.pdf has the same size */
	document = ev_test_load_document_or_fail ("shapes.pdf");
	g_assert_true (ev_document_is_page_size_uniform (document));
	ev_document_get_max_page_size (document, &width, &height);
	g_assert_cmpfloat (width, ==, 200);
	g_assert_cmpfloat (height, ==, 300);
	g_assert_cmpstr (ev_document_get_title (document), ==, "Evince test document");
	g_object_unref (document);
}

static void
test_find_page_by_label (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-page-labels.pdf");
	gint index = -1;

	g_assert_cmpint (ev_document_get_max_label_len (document), ==, 3);

	g_assert_true (ev_document_find_page_by_label (document, "II", &index));
	g_assert_cmpint (index, ==, 3);
	/* Case-insensitive matches come after the exact ones */
	g_assert_true (ev_document_find_page_by_label (document, "ii", &index));
	g_assert_cmpint (index, ==, 1);
	g_assert_true (ev_document_find_page_by_label (document, "iii", &index));
	g_assert_cmpint (index, ==, 4);
	/* Page numbers are accepted too */
	g_assert_true (ev_document_find_page_by_label (document, "3", &index));
	g_assert_cmpint (index, ==, 2);

	index = -1;
	g_assert_false (ev_document_find_page_by_label (document, "6", &index));
	g_assert_false (ev_document_find_page_by_label (document, "0", &index));
	g_assert_false (ev_document_find_page_by_label (document, "", &index));
	g_assert_false (ev_document_find_page_by_label (document, "2x", &index));
	g_assert_false (ev_document_find_page_by_label (document, "iv", &index));
	g_assert_cmpint (index, ==, -1);

	/* Values that do not fit in an int are not truncated */
	g_assert_false (ev_document_find_page_by_label (document, "-4294967295", &index));
	g_assert_false (ev_document_find_page_by_label (document, "4294967297", &index));

	g_object_unref (document);
}

static void
test_thumbnail (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("shapes.pdf");
	EvPage *page = ev_document_get_page (document, 0);
	EvRenderContext *rc = ev_render_context_new (page, 0, 0.5);
	cairo_surface_t *surface;
	GdkPixbuf *pixbuf;

	ev_document_doc_mutex_lock ();
	pixbuf = ev_document_get_thumbnail (document, rc);
	surface = ev_document_get_thumbnail_surface (document, rc);
	ev_document_doc_mutex_unlock ();

	g_assert_nonnull (pixbuf);
	g_assert_cmpint (gdk_pixbuf_get_width (pixbuf), ==, 100);
	g_assert_cmpint (gdk_pixbuf_get_height (pixbuf), ==, 150);
	g_object_unref (pixbuf);

	g_assert_nonnull (surface);
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 100);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 150);
	ev_test_assert_pixel (surface, 25, 25, RED);
	cairo_surface_destroy (surface);

	/* Rotated and with a target size */
	ev_render_context_set_rotation (rc, 90);
	ev_render_context_set_target_size (rc, 60, 40);
	ev_document_doc_mutex_lock ();
	surface = ev_document_get_thumbnail_surface (document, rc);
	ev_document_doc_mutex_unlock ();
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 60);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 40);
	cairo_surface_destroy (surface);

	g_object_unref (rc);
	g_object_unref (page);
	g_object_unref (document);
}

static void
test_backend_info (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("shapes.pdf");
	EvDocumentBackendInfo info = { NULL, NULL };

	g_assert_true (ev_document_get_backend_info (document, &info));
	g_assert_cmpstr (info.name, ==, "poppler/cairo");
	g_assert_nonnull (info.version);

	g_object_unref (document);
}

static EvLinkAction *
get_link_action (EvMappingList *list,
		 gdouble        x,
		 gdouble        y)
{
	EvLink *link = ev_mapping_list_get_data (list, x, y);

	g_assert_true (EV_IS_LINK (link));

	return ev_link_get_action (link);
}

static void
test_link_types (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentLinks *links = EV_DOCUMENT_LINKS (document);
	EvPage *page = ev_document_get_page (document, 0);
	EvMappingList *list;
	EvLinkAction *action;
	EvLinkDest *dest;

	list = ev_document_links_get_links (links, page);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 9);

	action = get_link_action (list, 40, 195);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_EXTERNAL_URI);
	g_assert_cmpstr (ev_link_action_get_uri (action), ==, "https://www.gnome.org/");

	action = get_link_action (list, 90, 195);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_LAUNCH);
	g_assert_cmpstr (ev_link_action_get_filename (action), ==, "run.sh");

	action = get_link_action (list, 140, 195);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_NAMED);
	g_assert_cmpstr (ev_link_action_get_name (action), ==, "NextPage");

	action = get_link_action (list, 40, 210);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_GOTO_REMOTE);
	g_assert_cmpstr (ev_link_action_get_filename (action), ==, "other.pdf");
	dest = ev_link_action_get_dest (action);
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_FIT);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 0);

	/* Destinations are converted to top-left coordinates of page two,
	 * which is 200 points high */
	action = get_link_action (list, 90, 210);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_GOTO_DEST);
	dest = ev_link_action_get_dest (action);
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_XYZ);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 1);
	g_assert_cmpfloat (ev_link_dest_get_left (dest, NULL), ==, 10);
	g_assert_cmpfloat (ev_link_dest_get_top (dest, NULL), ==, 50);
	g_assert_cmpfloat (ev_link_dest_get_zoom (dest, NULL), ==, 2);
	g_assert_cmpint (ev_document_links_get_dest_page (links, dest), ==, 1);
	g_assert_cmpint (ev_document_links_get_link_page (links, ev_mapping_list_get_data (list, 90, 210)),
			 ==, 1);

	dest = ev_link_action_get_dest (get_link_action (list, 140, 210));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_FITH);
	g_assert_cmpfloat (ev_link_dest_get_top (dest, NULL), ==, 100);

	dest = ev_link_action_get_dest (get_link_action (list, 40, 225));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_FITR);
	g_assert_cmpfloat (ev_link_dest_get_left (dest, NULL), ==, 10);
	g_assert_cmpfloat (ev_link_dest_get_right (dest), ==, 110);
	g_assert_cmpfloat (ev_link_dest_get_top (dest, NULL), ==, 80);
	g_assert_cmpfloat (ev_link_dest_get_bottom (dest), ==, 180);

	action = get_link_action (list, 90, 225);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_LAYERS_STATE);
	g_assert_null (ev_link_action_get_show_list (action));
	g_assert_null (ev_link_action_get_hide_list (action));
	g_assert_cmpuint (g_list_length (ev_link_action_get_toggle_list (action)), ==, 1);

	dest = ev_link_action_get_dest (get_link_action (list, 140, 225));
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_FITV);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 0);
	g_assert_cmpfloat (ev_link_dest_get_left (dest, NULL), ==, 30);

	g_assert_false (ev_document_links_has_document_links (links));
	g_assert_null (ev_document_links_get_links_model (links));

	ev_mapping_list_unref (list);
	g_object_unref (page);
	g_object_unref (document);
}

typedef struct {
	EvFormField *combo;
	EvFormField *list;
	EvFormField *multiline;
	EvFormField *password;
	EvFormField *read_only;
	EvFormField *push;
} Fields;

static EvMappingList *
get_fields (EvDocument *document,
	    Fields     *fields)
{
	EvMappingList *mapping_list;
	EvPage *page;
	GList *l;

	memset (fields, 0, sizeof (Fields));

	page = ev_document_get_page (document, 0);
	mapping_list = ev_document_forms_get_form_fields (EV_DOCUMENT_FORMS (document), page);
	g_object_unref (page);
	g_assert_nonnull (mapping_list);
	g_assert_cmpuint (ev_mapping_list_length (mapping_list), ==, 6);

	for (l = ev_mapping_list_get_list (mapping_list); l != NULL; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;

		g_assert_true (field->page != NULL);
		g_assert_cmpint (field->page->index, ==, 0);

		if (EV_IS_FORM_FIELD_CHOICE (field)) {
			if (EV_FORM_FIELD_CHOICE (field)->type == EV_FORM_FIELD_CHOICE_COMBO)
				fields->combo = field;
			else
				fields->list = field;
		} else if (EV_IS_FORM_FIELD_TEXT (field)) {
			EvFormFieldText *text = EV_FORM_FIELD_TEXT (field);

			if (text->type == EV_FORM_FIELD_TEXT_MULTILINE)
				fields->multiline = field;
			else if (text->is_password)
				fields->password = field;
			else
				fields->read_only = field;
		} else if (EV_IS_FORM_FIELD_BUTTON (field)) {
			fields->push = field;
		}
	}

	g_assert_nonnull (fields->combo);
	g_assert_nonnull (fields->list);
	g_assert_nonnull (fields->multiline);
	g_assert_nonnull (fields->password);
	g_assert_nonnull (fields->read_only);
	g_assert_nonnull (fields->push);

	return mapping_list;
}

static void
test_form_text_fields (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList *mapping_list;
	EvFormFieldText *text;
	EvMapping *mapping;
	g_autofree gchar *value = NULL;
	Fields fields;

	mapping_list = get_fields (document, &fields);

	text = EV_FORM_FIELD_TEXT (fields.multiline);
	g_assert_cmpint (text->max_len, ==, 40);
	g_assert_cmpstr (text->text, ==, "Hello");
	g_assert_false (fields.multiline->is_read_only);

	/* Field areas use top-left coordinates */
	mapping = ev_mapping_list_find (mapping_list, fields.multiline);
	g_assert_cmpfloat (mapping->area.x1, ==, 20);
	g_assert_cmpfloat (mapping->area.y1, ==, 110);
	g_assert_cmpfloat (mapping->area.x2, ==, 100);
	g_assert_cmpfloat (mapping->area.y2, ==, 130);

	g_assert_true (EV_FORM_FIELD_TEXT (fields.password)->is_password);
	g_assert_true (fields.read_only->is_read_only);
	value = ev_document_forms_form_field_text_get_text (forms, fields.read_only);
	g_assert_cmpstr (value, ==, "Fixed");

	g_assert_cmpint (EV_FORM_FIELD_BUTTON (fields.push)->type, ==, EV_FORM_FIELD_BUTTON_PUSH);

	ev_mapping_list_unref (mapping_list);
	g_object_unref (document);
}

static void
test_form_choice_fields (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList *mapping_list;
	EvFormFieldChoice *choice;
	Fields fields;
	const gchar *colours[] = { "Red", "Green", "Blue" };
	gchar *value;
	gint i;

	mapping_list = get_fields (document, &fields);

	/* An editable combo box */
	choice = EV_FORM_FIELD_CHOICE (fields.combo);
	g_assert_true (choice->is_editable);
	g_assert_false (choice->multi_select);
	g_assert_cmpint (ev_document_forms_form_field_choice_get_n_items (forms, fields.combo), ==, 3);
	for (i = 0; i < 3; i++) {
		value = ev_document_forms_form_field_choice_get_item (forms, fields.combo, i);
		g_assert_cmpstr (value, ==, colours[i]);
		g_free (value);
	}
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, fields.combo, 1));
	g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, fields.combo, 0));

	ev_document_forms_form_field_choice_select_item (forms, fields.combo, 2);
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, fields.combo, 2));
	g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, fields.combo, 1));
	g_assert_true (ev_document_forms_document_is_modified (forms));

	ev_document_forms_form_field_choice_set_text (forms, fields.combo, "Purple");
	value = ev_document_forms_form_field_choice_get_text (forms, fields.combo);
	g_assert_cmpstr (value, ==, "Purple");
	g_free (value);

	/* A list box with multiple selection */
	choice = EV_FORM_FIELD_CHOICE (fields.list);
	g_assert_true (choice->multi_select);
	g_assert_false (choice->is_editable);
	g_assert_cmpint (ev_document_forms_form_field_choice_get_n_items (forms, fields.list), ==, 3);
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, fields.list, 0));
	g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, fields.list, 1));
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, fields.list, 2));

	ev_document_forms_form_field_choice_toggle_item (forms, fields.list, 1);
	g_assert_true (ev_document_forms_form_field_choice_is_item_selected (forms, fields.list, 1));
	ev_document_forms_form_field_choice_toggle_item (forms, fields.list, 0);
	g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, fields.list, 0));

	ev_document_forms_form_field_choice_unselect_all (forms, fields.list);
	for (i = 0; i < 3; i++)
		g_assert_false (ev_document_forms_form_field_choice_is_item_selected (forms, fields.list, i));

	ev_mapping_list_unref (mapping_list);
	g_object_unref (document);
}

static void
test_form_reset (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList *mapping_list;
	EvLinkAction *action;
	GList *reset_fields;
	gchar *value;
	Fields fields;

	mapping_list = get_fields (document, &fields);

	g_assert_nonnull (fields.push->activation_link);
	action = ev_link_get_action (fields.push->activation_link);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==, EV_LINK_ACTION_TYPE_RESET_FORM);
	g_assert_false (ev_link_action_get_exclude_reset_fields (action));
	reset_fields = ev_link_action_get_reset_fields (action);
	g_assert_cmpuint (g_list_length (reset_fields), ==, 1);
	g_assert_cmpstr (reset_fields->data, ==, "comment");

	ev_document_forms_form_field_text_set_text (forms, fields.multiline, "Changed");
	ev_document_forms_form_field_text_set_text (forms, fields.password, "Kept");
	ev_document_forms_reset_form (forms, action);

	/* Only the listed field is reset; it has no default value */
	value = ev_document_forms_form_field_text_get_text (forms, fields.multiline);
	g_assert_true (value == NULL || *value == '\0');
	g_free (value);
	value = ev_document_forms_form_field_text_get_text (forms, fields.password);
	g_assert_cmpstr (value, ==, "Kept");
	g_free (value);

	ev_mapping_list_unref (mapping_list);
	g_object_unref (document);
}

static void
test_form_button_state (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-features.pdf");
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList *mapping_list;
	EvFormField *button = NULL;
	EvPage *page;
	GList *l;

	page = ev_document_get_page (document, 0);
	mapping_list = ev_document_forms_get_form_fields (forms, page);
	for (l = ev_mapping_list_get_list (mapping_list); l != NULL; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;

		if (EV_IS_FORM_FIELD_BUTTON (field))
			button = field;
	}
	g_assert_nonnull (button);

	g_assert_true (ev_document_forms_form_field_button_get_state (forms, button));
	ev_document_forms_form_field_button_set_state (forms, button, FALSE);
	g_assert_false (ev_document_forms_form_field_button_get_state (forms, button));
	g_assert_true (ev_document_forms_document_is_modified (forms));
	ev_document_forms_form_field_button_set_state (forms, button, TRUE);
	g_assert_true (ev_document_forms_form_field_button_get_state (forms, button));

	/* Pages without fields have no mapping */
	ev_mapping_list_unref (mapping_list);
	g_object_unref (page);
	g_object_unref (document);

	document = ev_test_load_document_or_fail ("shapes.pdf");
	page = ev_document_get_page (document, 0);
	g_assert_null (ev_document_forms_get_form_fields (EV_DOCUMENT_FORMS (document), page));
	g_object_unref (page);
	g_object_unref (document);
}

/* The item belongs to @model */
static EvLayerItem *
assert_layer_item (GListModel  *model,
		   guint        position,
		   const gchar *title,
		   gboolean     has_layer,
		   guint        n_children)
{
	g_autoptr (EvLayerItem) item = g_list_model_get_item (model, position);
	GListModel *children;

	g_assert_true (EV_IS_LAYER_ITEM (item));
	g_assert_cmpstr (ev_layer_item_get_title (item), ==, title);
	g_assert_cmpint (ev_layer_item_get_layer (item) != NULL, ==, has_layer);

	children = ev_layer_item_get_children (item);
	if (n_children == 0)
		g_assert_null (children);
	else
		g_assert_cmpuint (g_list_model_get_n_items (children), ==, n_children);

	return item;
}

static void
test_layers_tree (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-layers.pdf");
	EvDocumentLayers *layers = EV_DOCUMENT_LAYERS (document);
	GListModel *model, *children;
	EvLayerItem *item;
	EvLayer *option_a, *option_b;

	model = ev_document_layers_get_layers (layers);
	g_assert_true (g_list_model_get_item_type (model) == EV_TYPE_LAYER_ITEM);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 2);

	item = assert_layer_item (model, 0, "Parent", TRUE, 2);
	children = ev_layer_item_get_children (item);
	assert_layer_item (children, 0, "Child <one> & co", TRUE, 0);
	assert_layer_item (children, 1, "Child two", TRUE, 0);

	/* A title without a layer */
	item = assert_layer_item (model, 1, "Options", FALSE, 2);
	children = ev_layer_item_get_children (item);
	option_a = ev_layer_item_get_layer (assert_layer_item (children, 0, "Option A", TRUE, 0));
	option_b = ev_layer_item_get_layer (assert_layer_item (children, 1, "Option B", TRUE, 0));

	/* A radio button group */
	g_assert_cmpint (ev_layer_get_rb_group (option_a), !=, 0);
	g_assert_cmpint (ev_layer_get_rb_group (option_a), ==, ev_layer_get_rb_group (option_b));
	g_assert_true (ev_document_layers_layer_is_visible (layers, option_a));
	g_assert_false (ev_document_layers_layer_is_visible (layers, option_b));
	ev_document_layers_show_layer (layers, option_b);
	g_assert_false (ev_document_layers_layer_is_visible (layers, option_a));
	g_assert_true (ev_document_layers_layer_is_visible (layers, option_b));

	g_object_unref (model);
	g_object_unref (document);
}

static void
test_layers (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentLayers *layers = EV_DOCUMENT_LAYERS (document);
	GListModel *model;
	EvLayer *visible, *hidden;
	cairo_surface_t *surface;

	g_assert_true (EV_IS_DOCUMENT_LAYERS (document));
	g_assert_true (ev_document_layers_has_layers (layers));

	model = ev_document_layers_get_layers (layers);
	g_assert_cmpuint (g_list_model_get_n_items (model), ==, 2);
	visible = ev_layer_item_get_layer (assert_layer_item (model, 0, "Visible layer", TRUE, 0));
	hidden = ev_layer_item_get_layer (assert_layer_item (model, 1, "Hidden layer", TRUE, 0));

	g_assert_true (ev_document_layers_layer_is_visible (layers, visible));
	g_assert_false (ev_document_layers_layer_is_visible (layers, hidden));

	/* The blue square is in the visible layer, the red one in the hidden one */
	surface = ev_test_render_page (document, 0, 0, 1.0);
	ev_test_assert_pixel (surface, 40, 260, BLUE);
	ev_test_assert_pixel (surface, 100, 260, WHITE);
	cairo_surface_destroy (surface);

	ev_document_layers_show_layer (layers, hidden);
	ev_document_layers_hide_layer (layers, visible);
	g_assert_true (ev_document_layers_layer_is_visible (layers, hidden));
	g_assert_false (ev_document_layers_layer_is_visible (layers, visible));

	surface = ev_test_render_page (document, 0, 0, 1.0);
	ev_test_assert_pixel (surface, 40, 260, WHITE);
	ev_test_assert_pixel (surface, 100, 260, RED);
	cairo_surface_destroy (surface);

	g_object_unref (model);
	g_object_unref (document);

	document = ev_test_load_document_or_fail ("shapes.pdf");
	g_assert_false (ev_document_layers_has_layers (EV_DOCUMENT_LAYERS (document)));
	g_assert_null (ev_document_layers_get_layers (EV_DOCUMENT_LAYERS (document)));
	g_object_unref (document);
}

static void
test_images (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentImages *images = EV_DOCUMENT_IMAGES (document);
	EvPage *page;
	EvMappingList *list;
	EvMapping *mapping;
	EvImage *image;
	GdkPixbuf *pixbuf;
	guchar *pixels;

	g_assert_true (EV_IS_DOCUMENT_IMAGES (document));

	page = ev_document_get_page (document, 0);
	list = ev_document_images_get_image_mapping (images, page);
	g_object_unref (page);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 1);

	/* The image is drawn at x = 130..180 and, from the top, y = 50..100 */
	mapping = ev_mapping_list_nth (list, 0);
	g_assert_cmpfloat_with_epsilon (mapping->area.x1, 130, 0.5);
	g_assert_cmpfloat_with_epsilon (mapping->area.x2, 180, 0.5);
	g_assert_cmpfloat_with_epsilon (mapping->area.y1, 50, 0.5);
	g_assert_cmpfloat_with_epsilon (mapping->area.y2, 100, 0.5);

	image = mapping->data;
	g_assert_cmpint (ev_image_get_page (image), ==, 0);

	pixbuf = ev_document_images_get_image (images, image);
	g_assert_nonnull (pixbuf);
	g_assert_cmpint (gdk_pixbuf_get_width (pixbuf), ==, 2);
	g_assert_cmpint (gdk_pixbuf_get_height (pixbuf), ==, 2);
	pixels = gdk_pixbuf_get_pixels (pixbuf);
	g_assert_cmpint (pixels[0], ==, 0xff);
	g_assert_cmpint (pixels[1], ==, 0);
	g_assert_cmpint (pixels[2], ==, 0);
	g_object_unref (pixbuf);

	ev_mapping_list_unref (list);

	page = ev_document_get_page (document, 1);
	list = ev_document_images_get_image_mapping (images, page);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 0);
	ev_mapping_list_unref (list);
	g_object_unref (page);

	g_object_unref (document);
}

static void
test_transitions (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentTransition *transition = EV_DOCUMENT_TRANSITION (document);
	EvTransitionEffect *effect;
	EvTransitionEffectType type;
	EvTransitionEffectAlignment alignment;
	EvTransitionEffectDirection direction;
	gdouble duration;
	gint angle;

	g_assert_true (EV_IS_DOCUMENT_TRANSITION (document));

	g_assert_cmpfloat (ev_document_transition_get_page_duration (transition, 0), ==, 3);
	g_assert_cmpfloat (ev_document_transition_get_page_duration (transition, 1), ==, -1);

	effect = ev_document_transition_get_effect (transition, 0);
	g_assert_nonnull (effect);
	g_object_get (effect,
		      "type", &type,
		      "duration-real", &duration,
		      "angle", &angle,
		      NULL);
	g_assert_cmpint (type, ==, EV_TRANSITION_EFFECT_WIPE);
	g_assert_cmpfloat (duration, ==, 1.5);
	g_assert_cmpint (angle, ==, 90);
	g_object_unref (effect);

	effect = ev_document_transition_get_effect (transition, 1);
	g_assert_nonnull (effect);
	g_object_get (effect,
		      "type", &type,
		      "alignment", &alignment,
		      "direction", &direction,
		      "duration-real", &duration,
		      NULL);
	g_assert_cmpint (type, ==, EV_TRANSITION_EFFECT_SPLIT);
	g_assert_cmpint (alignment, ==, EV_TRANSITION_ALIGNMENT_VERTICAL);
	g_assert_cmpint (direction, ==, EV_TRANSITION_DIRECTION_OUTWARD);
	g_assert_cmpfloat (duration, ==, 2);
	g_object_unref (effect);

	g_object_unref (document);

	/* Pages without /Trans have the default effect */
	document = ev_test_load_document_or_fail ("shapes.pdf");
	effect = ev_document_transition_get_effect (EV_DOCUMENT_TRANSITION (document), 0);
	if (effect != NULL) {
		g_object_get (effect, "type", &type, NULL);
		g_assert_cmpint (type, ==, EV_TRANSITION_EFFECT_REPLACE);
		g_object_unref (effect);
	}
	g_object_unref (document);
}

static void
test_fonts (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvDocumentFonts *fonts = EV_DOCUMENT_FONTS (document);
	GListModel *model, *again;
	EvFont *font;
	const gchar *details;

	g_assert_true (EV_IS_DOCUMENT_FONTS (document));
	g_assert_null (ev_document_fonts_get_fonts (fonts));

	ev_document_fonts_scan (fonts);

	model = ev_document_fonts_get_fonts (fonts);
	g_assert_true (g_list_model_get_item_type (model) == EV_TYPE_FONT);
	g_assert_cmpuint (g_list_model_get_n_items (model), >, 0);
	font = g_list_model_get_item (model, 0);
	details = ev_font_get_details (font);
	g_assert_cmpstr (ev_font_get_name (font), ==, "Helvetica");
	g_assert_nonnull (strstr (details, "Type 1"));
	g_assert_nonnull (strstr (details, "Not embedded"));
	g_assert_nonnull (strstr (details, "Standard 14"));
	g_assert_cmpstr (ev_document_fonts_get_fonts_summary (fonts), ==,
			 "All fonts are either standard or embedded.");

	/* The fonts can be read more than once */
	again = ev_document_fonts_get_fonts (fonts);
	g_assert_cmpuint (g_list_model_get_n_items (again), ==,
			  g_list_model_get_n_items (model));

	g_object_unref (again);
	g_object_unref (font);
	g_object_unref (model);
	g_object_unref (document);
}

static void
test_text_layout (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("shapes.pdf");
	EvDocumentText *text = EV_DOCUMENT_TEXT (document);
	EvPage *page = ev_document_get_page (document, 0);
	g_autofree gchar *contents = NULL;
	EvRectangle *areas = NULL;
	guint n_areas = 0;
	cairo_region_t *region;
	PangoAttrList *attrs;
	PangoAttrIterator *attr_iter;
	gboolean found_font = FALSE;

	contents = ev_document_text_get_text (text, page);
	g_assert_true (ev_document_text_get_text_layout (text, page, &areas, &n_areas));
	g_assert_cmpuint (n_areas, ==, g_utf8_strlen (contents, -1));

	/* The first glyph is the "E" of "Evince page one", at x = 20 */
	g_assert_cmpint (contents[0], ==, 'E');
	g_assert_cmpfloat (areas[0].x1, >=, 19);
	g_assert_cmpfloat (areas[0].x1, <, areas[0].x2);
	g_assert_cmpfloat (areas[0].y1, >, 130);
	g_assert_cmpfloat (areas[0].y2, <, 160);
	g_free (areas);

	region = ev_document_text_get_text_mapping (text, page);
	g_assert_nonnull (region);
	g_assert_true (cairo_region_contains_point (region, 25, 145));
	g_assert_false (cairo_region_contains_point (region, 150, 250));
	cairo_region_destroy (region);

	attrs = ev_document_text_get_text_attrs (text, page);
	g_assert_nonnull (attrs);
	attr_iter = pango_attr_list_get_iterator (attrs);
	do {
		if (pango_attr_iterator_get (attr_iter, PANGO_ATTR_FAMILY) != NULL)
			found_font = TRUE;
	} while (pango_attr_iterator_next (attr_iter));
	pango_attr_iterator_destroy (attr_iter);
	pango_attr_list_unref (attrs);
	g_assert_true (found_font);

	g_object_unref (page);
	g_object_unref (document);
}

static void
test_selection (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("shapes.pdf");
	EvSelection *selection = EV_SELECTION (document);
	EvPage *page = ev_document_get_page (document, 0);
	EvRenderContext *rc = ev_render_context_new (page, 0, 1.0);
	/* From the start of "Evince" to the middle of "page" */
	EvRectangle points = { 21, 145, 75, 145 };
	EvRectangle word = { 30, 145, 30, 145 };
	cairo_surface_t *surface = NULL;
	cairo_region_t *region;
	GdkRGBA text_color = { 0, 0, 0, 1 };
	GdkRGBA base_color = { 0, 0, 1, 1 };
	gchar *selected;

	g_assert_true (EV_IS_SELECTION (document));

	selected = ev_selection_get_selected_text (selection, page, EV_SELECTION_STYLE_GLYPH, &points);
	g_assert_nonnull (selected);
	g_assert_true (g_str_has_prefix (selected, "Evince pa"));
	g_assert_null (strstr (selected, "one"));
	g_free (selected);

	selected = ev_selection_get_selected_text (selection, page, EV_SELECTION_STYLE_WORD, &word);
	g_assert_cmpstr (g_strstrip (selected), ==, "Evince");
	g_free (selected);

	selected = ev_selection_get_selected_text (selection, page, EV_SELECTION_STYLE_LINE, &word);
	g_assert_cmpstr (g_strstrip (selected), ==, "Evince page one");
	g_free (selected);

	ev_document_doc_mutex_lock ();
	region = ev_selection_get_selection_region (selection, rc, EV_SELECTION_STYLE_WORD, &word);
	ev_document_doc_mutex_unlock ();
	g_assert_nonnull (region);
	g_assert_false (cairo_region_is_empty (region));
	g_assert_true (cairo_region_contains_point (region, 30, 145));
	cairo_region_destroy (region);

	/* Render the page first, as EvJobRender does: poppler's cairo output
	 * device has no fill pattern until a page has been rendered, and
	 * crashes when a selection is rendered before */
	surface = ev_test_render_page (document, 0, 0, 1.0);
	cairo_surface_destroy (surface);
	surface = NULL;

	ev_document_doc_mutex_lock ();
	ev_selection_render_selection (selection, rc, &surface, &points, NULL,
				       EV_SELECTION_STYLE_GLYPH, &text_color, &base_color);
	ev_document_doc_mutex_unlock ();
	g_assert_nonnull (surface);
	g_assert_cmpint (cairo_image_surface_get_width (surface), ==, 200);
	g_assert_cmpint (cairo_image_surface_get_height (surface), ==, 300);
	cairo_surface_destroy (surface);

	g_object_unref (rc);
	g_object_unref (page);
	g_object_unref (document);
}

static void
export_document (EvDocument           *document,
		 EvFileExporterFormat  format,
		 const gchar          *filename)
{
	EvFileExporter *exporter = EV_FILE_EXPORTER (document);
	EvFileExporterContext fc;
	gint i;

	fc.format = format;
	fc.filename = filename;
	fc.first_page = 0;
	fc.last_page = ev_document_get_n_pages (document) - 1;
	fc.paper_width = 200;
	fc.paper_height = 300;
	fc.duplex = FALSE;
	fc.pages_per_sheet = 1;

	ev_document_doc_mutex_lock ();
	ev_file_exporter_begin (exporter, &fc);
	for (i = fc.first_page; i <= fc.last_page; i++) {
		EvPage *page = ev_document_get_page (document, i);
		EvRenderContext *rc = ev_render_context_new (page, 0, 1.0);

		ev_file_exporter_begin_page (exporter);
		ev_file_exporter_do_page (exporter, rc);
		ev_file_exporter_end_page (exporter);

		g_object_unref (rc);
		g_object_unref (page);
	}
	ev_file_exporter_end (exporter);
	ev_document_doc_mutex_unlock ();
}

static void
export_and_reload (EvDocument           *document,
		   EvFileExporterFormat  format,
		   const gchar          *template)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *filename = NULL;
	g_autofree gchar *uri = NULL;
	EvDocument *exported;
	gint fd;

	fd = g_file_open_tmp (template, &filename, &error);
	g_assert_no_error (error);
	close (fd);

	export_document (document, format, filename);

	uri = g_filename_to_uri (filename, NULL, NULL);
	exported = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (exported), ==, 2);
	g_object_unref (exported);
	g_unlink (filename);
}

static void
test_file_exporter (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("shapes.pdf");
	EvFileExporterCapabilities caps;

	g_assert_true (EV_IS_FILE_EXPORTER (document));
	caps = ev_file_exporter_get_capabilities (EV_FILE_EXPORTER (document));
	g_assert_true (caps & EV_FILE_EXPORTER_CAN_GENERATE_PS);
	g_assert_true (caps & EV_FILE_EXPORTER_CAN_PAGE_SET);
	g_assert_true (caps & EV_FILE_EXPORTER_CAN_GENERATE_PDF);
	g_assert_true (caps & EV_FILE_EXPORTER_CAN_NUMBER_UP);

#if EV_TEST_HAVE_PS
	export_and_reload (document, EV_FILE_FORMAT_PS, "test-ev-export-XXXXXX.ps");
#endif
	export_and_reload (document, EV_FILE_FORMAT_PDF, "test-ev-export-XXXXXX.pdf");

	g_object_unref (document);
}

static void
test_print_page (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("shapes.pdf");
	EvPage *page;
	cairo_surface_t *surface;
	cairo_t *cr;

	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("Documents in the sandbox are printed with the exporter");
		g_object_unref (document);
		return;
	}

	g_assert_true (EV_IS_DOCUMENT_PRINT (document));
	page = ev_document_get_page (document, 0);

	surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 200, 300);
	cr = cairo_create (surface);
	cairo_set_source_rgb (cr, 1, 1, 1);
	cairo_paint (cr);

	ev_document_doc_mutex_lock ();
	ev_document_print_print_page (EV_DOCUMENT_PRINT (document), page, cr);
	ev_document_doc_mutex_unlock ();
	cairo_destroy (cr);

	ev_test_assert_pixel (surface, 50, 50, RED);
	ev_test_assert_pixel (surface, 150, 250, BLUE);
	cairo_surface_destroy (surface);

	g_object_unref (page);
	g_object_unref (document);
}

static void
test_factory_gfile (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	g_autoptr(GFile) file = g_file_new_for_path (path);
	EvDocument *document;

	document = ev_document_factory_get_document_for_gfile (file, EV_DOCUMENT_LOAD_FLAG_NONE,
							       NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT (document));
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);
}

static void
test_factory_stream (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	g_autoptr(GFile) file = g_file_new_for_path (path);
	g_autoptr(GFileInputStream) stream = NULL;
	g_autoptr(GInputStream) memory = NULL;
	gchar *contents;
	gsize length;
	EvDocument *document;

	stream = g_file_read (file, NULL, &error);
	g_assert_no_error (error);
	g_assert_true (g_file_get_contents (path, &contents, &length, &error));
	memory = g_memory_input_stream_new_from_data (contents, length, g_free);

	if (ev_test_loads_in_sandbox ("shapes.pdf")) {
		ev_test_assert_stream_refused (G_INPUT_STREAM (stream));
		ev_test_assert_stream_refused (memory);
		return;
	}

	document = ev_document_factory_get_document_for_stream (G_INPUT_STREAM (stream),
								"application/pdf",
								EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);

	/* Other streams need it */
	g_assert_null (ev_document_factory_get_document_for_stream (memory, NULL,
								    EV_DOCUMENT_LOAD_FLAG_NONE,
								    NULL, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
	g_clear_error (&error);

	g_assert_null (ev_document_factory_get_document_for_stream (memory, "text/x-not-supported",
								    EV_DOCUMENT_LOAD_FLAG_NONE,
								    NULL, &error));
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
	g_clear_error (&error);

	document = ev_document_factory_get_document_for_stream (memory, "application/pdf",
								EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);
}

static void
test_factory_stream_no_mime_type (void)
{
	if (g_test_subprocess ()) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data",
								"shapes.pdf", NULL);
		g_autoptr(GFile) file = g_file_new_for_path (path);
		g_autoptr(GFileInputStream) stream = g_file_read (file, NULL, NULL);
		EvDocument *document;

		/* The MIME type of a file stream is queried; local file
		 * streams do not provide it, which must be an error */
		document = ev_document_factory_get_document_for_stream (G_INPUT_STREAM (stream),
									NULL,
									EV_DOCUMENT_LOAD_FLAG_NONE,
									NULL, &error);
		if (document != NULL) {
			g_assert_no_error (error);
			g_object_unref (document);
		} else {
			g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
		}
		return;
	}

	g_test_trap_subprocess (NULL, 0, 0);
	g_test_trap_assert_passed ();
	g_test_trap_assert_stderr_unmatched ("*CRITICAL*");
}

static void
test_factory_fd (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
	EvDocument *document;
	int fd;

	/* The file descriptor is consumed in every case */
	fd = g_open (path, O_RDONLY, 0);
	g_assert_cmpint (fd, >=, 0);
	g_assert_null (ev_document_factory_get_document_for_fd (fd, NULL, EV_DOCUMENT_LOAD_FLAG_NONE,
								NULL, &error));
	g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
	g_clear_error (&error);
	g_assert_cmpint (fcntl (fd, F_GETFD), ==, -1);

	fd = g_open (path, O_RDONLY, 0);
	document = ev_document_factory_get_document_for_fd (fd, "application/pdf",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT (document));
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);
}

static void
test_factory_encrypted (void)
{
	g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "test-password.pdf", NULL);
	g_autoptr(GFile) file = g_file_new_for_path (path);
	g_autoptr(GError) error = NULL;
	g_autoptr(GFileInputStream) stream = NULL;
	EvDocument *document;
	int fd;

	/* Like ev_document_factory_get_document(), the other factories
	 * should return the document so that a password can be set */
	document = ev_document_factory_get_document_for_gfile (file, EV_DOCUMENT_LOAD_FLAG_NONE,
							       NULL, &error);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_clear_error (&error);
	g_assert_nonnull (document);
	g_clear_object (&document);

	stream = g_file_read (file, NULL, &error);
	g_assert_no_error (error);
	if (ev_test_loads_in_sandbox ("shapes.pdf")) {
		ev_test_assert_stream_refused (G_INPUT_STREAM (stream));
	} else {
		document = ev_document_factory_get_document_for_stream (G_INPUT_STREAM (stream),
									"application/pdf",
									EV_DOCUMENT_LOAD_FLAG_NONE,
									NULL, &error);
		g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
		g_clear_error (&error);
		g_assert_nonnull (document);
		g_clear_object (&document);
	}

	fd = g_open (path, O_RDONLY, 0);
	document = ev_document_factory_get_document_for_fd (fd, "application/pdf",
							    EV_DOCUMENT_LOAD_FLAG_NONE,
							    NULL, &error);
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_ENCRYPTED);
	g_clear_error (&error);
	g_assert_nonnull (document);
	g_clear_object (&document);
}

static void
test_factory_full (void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *uri = ev_test_get_uri ("shapes.pdf");
	g_autofree gchar *unsupported = ev_test_get_uri ("README");
	EvDocument *document;

	document = ev_document_factory_get_document_full (uri, EV_DOCUMENT_LOAD_FLAG_NO_CACHE, &error);
	g_assert_no_error (error);
	g_assert_cmpint (ev_document_get_n_pages (document), ==, 2);
	g_object_unref (document);

	g_assert_null (ev_document_factory_get_document_full (unsupported, EV_DOCUMENT_LOAD_FLAG_NONE,
							      &error));
	g_assert_error (error, EV_DOCUMENT_ERROR, EV_DOCUMENT_ERROR_INVALID);
}

static void
assert_synctex_page (EvDocument *document,
		     gint        line,
		     gint        page)
{
	EvSourceLink *link = ev_source_link_new ("main.tex", line, 0);
	g_autofree EvMapping *mapping = NULL;

	mapping = ev_document_synctex_forward_search (document, link);
	g_assert_nonnull (mapping);
	g_assert_cmpint (GPOINTER_TO_INT (mapping->data), ==, page);

	ev_source_link_free (link);
}

static void
assert_synctex_line (EvDocument *document,
		     gint        page,
		     gfloat      x,
		     gfloat      y,
		     gint        line)
{
	EvSourceLink *link;

	link = ev_document_synctex_backward_search (document, page, x, y);
	g_assert_nonnull (link);
	g_assert_cmpstr (link->filename, ==, "main.tex");
	g_assert_cmpint (link->line, ==, line);

	ev_source_link_free (link);
}

/* A reference to a form as the first node of a page was freed while the
 * page still pointed to it (#2194) */
static void
test_synctex_first_ref (void)
{
	EvDocument *document;

	if (!EV_TEST_INTERNAL_SYNCTEX) {
		g_test_skip ("The system's libsynctex may not have the fix");
		return;
	}

	document = ev_test_load_document_or_fail ("test-synctex-refs.pdf");
	g_assert_true (ev_document_has_synctex (document));

	assert_synctex_page (document, 5, 0);
	assert_synctex_page (document, 2, 0);
	assert_synctex_page (document, 3, 1);

	assert_synctex_line (document, 0, 70, 20, 5);
	assert_synctex_line (document, 0, 70, 190, 2);
	assert_synctex_line (document, 1, 70, 190, 3);
	g_assert_null (ev_document_synctex_backward_search (document, 2, 70, 190));

	g_object_unref (document);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libdocument/pdf/page-sizes", test_page_sizes);
	g_test_add_func ("/libdocument/pdf/find-page-by-label", test_find_page_by_label);
	g_test_add_func ("/libdocument/pdf/thumbnail", test_thumbnail);
	g_test_add_func ("/libdocument/pdf/backend-info", test_backend_info);
	g_test_add_func ("/libdocument/pdf/link-types", test_link_types);
	g_test_add_func ("/libdocument/pdf/forms/text", test_form_text_fields);
	g_test_add_func ("/libdocument/pdf/forms/choice", test_form_choice_fields);
	g_test_add_func ("/libdocument/pdf/forms/reset", test_form_reset);
	g_test_add_func ("/libdocument/pdf/forms/button-state", test_form_button_state);
	g_test_add_func ("/libdocument/pdf/layers", test_layers);
	g_test_add_func ("/libdocument/pdf/layers-tree", test_layers_tree);
	g_test_add_func ("/libdocument/pdf/images", test_images);
	g_test_add_func ("/libdocument/pdf/transitions", test_transitions);
	g_test_add_func ("/libdocument/pdf/fonts", test_fonts);
	g_test_add_func ("/libdocument/pdf/text-layout", test_text_layout);
	g_test_add_func ("/libdocument/pdf/selection", test_selection);
	g_test_add_func ("/libdocument/pdf/file-exporter", test_file_exporter);
	g_test_add_func ("/libdocument/pdf/print-page", test_print_page);
	g_test_add_func ("/libdocument/pdf/synctex-first-ref", test_synctex_first_ref);
	g_test_add_func ("/libdocument/factory/gfile", test_factory_gfile);
	g_test_add_func ("/libdocument/factory/stream", test_factory_stream);
	g_test_add_func ("/libdocument/factory/stream-no-mime-type",
			 test_factory_stream_no_mime_type);
	g_test_add_func ("/libdocument/factory/fd", test_factory_fd);
	g_test_add_func ("/libdocument/factory/encrypted", test_factory_encrypted);
	g_test_add_func ("/libdocument/factory/full", test_factory_full);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
