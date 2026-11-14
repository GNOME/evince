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

#include <evince-document.h>

static void
test_dest_page (void)
{
	EvLinkDest *dest = ev_link_dest_new_page (3);
	EvLinkDest *same = ev_link_dest_new_page (3);
	EvLinkDest *other = ev_link_dest_new_page (4);
	EvLinkDest *fit = ev_link_dest_new_fit (3);

	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_PAGE);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 3);
	g_assert_null (ev_link_dest_get_named_dest (dest));
	g_assert_null (ev_link_dest_get_page_label (dest));

	g_assert_true (ev_link_dest_equal (dest, dest));
	g_assert_true (ev_link_dest_equal (dest, same));
	g_assert_false (ev_link_dest_equal (dest, other));
	/* Same page, different type */
	g_assert_false (ev_link_dest_equal (dest, fit));

	g_assert_cmpint (ev_link_dest_get_dest_type (fit), ==, EV_LINK_DEST_TYPE_FIT);
	g_assert_cmpint (ev_link_dest_get_page (fit), ==, 3);

	g_object_unref (dest);
	g_object_unref (same);
	g_object_unref (other);
	g_object_unref (fit);
}

static void
test_dest_xyz (void)
{
	EvLinkDest *dest;
	EvLinkDest *same;
	EvLinkDest *other;
	gboolean change_left = FALSE;
	gboolean change_top = FALSE;
	gboolean change_zoom = FALSE;

	dest = ev_link_dest_new_xyz (1, 10.5, 20.5, 2.0, TRUE, FALSE, TRUE);
	g_assert_cmpint (ev_link_dest_get_dest_type (dest), ==, EV_LINK_DEST_TYPE_XYZ);
	g_assert_cmpint (ev_link_dest_get_page (dest), ==, 1);
	g_assert_cmpfloat (ev_link_dest_get_left (dest, &change_left), ==, 10.5);
	g_assert_cmpfloat (ev_link_dest_get_top (dest, &change_top), ==, 20.5);
	g_assert_cmpfloat (ev_link_dest_get_zoom (dest, &change_zoom), ==, 2.0);
	g_assert_true (change_left);
	g_assert_false (change_top);
	g_assert_true (change_zoom);

	/* The change flags are optional */
	g_assert_cmpfloat (ev_link_dest_get_left (dest, NULL), ==, 10.5);
	g_assert_cmpfloat (ev_link_dest_get_top (dest, NULL), ==, 20.5);
	g_assert_cmpfloat (ev_link_dest_get_zoom (dest, NULL), ==, 2.0);

	same = ev_link_dest_new_xyz (1, 10.5, 20.5, 2.0, TRUE, FALSE, TRUE);
	g_assert_true (ev_link_dest_equal (dest, same));

	/* Only the change flags differ */
	other = ev_link_dest_new_xyz (1, 10.5, 20.5, 2.0, TRUE, TRUE, TRUE);
	g_assert_false (ev_link_dest_equal (dest, other));
	g_object_unref (other);

	other = ev_link_dest_new_xyz (1, 10.5, 20.5, 3.0, TRUE, FALSE, TRUE);
	g_assert_false (ev_link_dest_equal (dest, other));
	g_object_unref (other);

	other = ev_link_dest_new_xyz (2, 10.5, 20.5, 2.0, TRUE, FALSE, TRUE);
	g_assert_false (ev_link_dest_equal (dest, other));
	g_object_unref (other);

	g_object_unref (dest);
	g_object_unref (same);
}

static void
test_dest_fit (void)
{
	EvLinkDest *fith = ev_link_dest_new_fith (0, 100, TRUE);
	EvLinkDest *fitv = ev_link_dest_new_fitv (0, 50, FALSE);
	EvLinkDest *fitr = ev_link_dest_new_fitr (2, 1, 2, 3, 4);
	EvLinkDest *other;
	gboolean change = FALSE;

	g_assert_cmpint (ev_link_dest_get_dest_type (fith), ==, EV_LINK_DEST_TYPE_FITH);
	g_assert_cmpfloat (ev_link_dest_get_top (fith, &change), ==, 100);
	g_assert_true (change);
	other = ev_link_dest_new_fith (0, 100, FALSE);
	g_assert_false (ev_link_dest_equal (fith, other));
	g_object_unref (other);
	other = ev_link_dest_new_fith (0, 100, TRUE);
	g_assert_true (ev_link_dest_equal (fith, other));
	g_object_unref (other);

	g_assert_cmpint (ev_link_dest_get_dest_type (fitv), ==, EV_LINK_DEST_TYPE_FITV);
	change = TRUE;
	g_assert_cmpfloat (ev_link_dest_get_left (fitv, &change), ==, 50);
	g_assert_false (change);
	other = ev_link_dest_new_fitv (0, 51, FALSE);
	g_assert_false (ev_link_dest_equal (fitv, other));
	g_object_unref (other);

	g_assert_cmpint (ev_link_dest_get_dest_type (fitr), ==, EV_LINK_DEST_TYPE_FITR);
	g_assert_cmpint (ev_link_dest_get_page (fitr), ==, 2);
	g_assert_cmpfloat (ev_link_dest_get_left (fitr, NULL), ==, 1);
	g_assert_cmpfloat (ev_link_dest_get_bottom (fitr), ==, 2);
	g_assert_cmpfloat (ev_link_dest_get_right (fitr), ==, 3);
	g_assert_cmpfloat (ev_link_dest_get_top (fitr, &change), ==, 4);
	/* A rectangle always changes both the left and the top */
	g_assert_true (change);
	g_assert_true (ev_link_dest_get_left (fitr, &change) == 1 && change);
	other = ev_link_dest_new_fitr (2, 1, 2, 3, 4);
	g_assert_true (ev_link_dest_equal (fitr, other));
	g_object_unref (other);
	other = ev_link_dest_new_fitr (2, 1, 2, 3, 5);
	g_assert_false (ev_link_dest_equal (fitr, other));
	g_object_unref (other);

	g_object_unref (fith);
	g_object_unref (fitv);
	g_object_unref (fitr);
}

static void
test_dest_properties (void)
{
	EvLinkDest *dest = ev_link_dest_new_fitr (2, 1, 2, 3, 4);
	EvLinkDestType type;
	gint page;
	gdouble left, bottom, right, top;

	g_object_get (dest,
		      "type", &type,
		      "page", &page,
		      "left", &left,
		      "bottom", &bottom,
		      "right", &right,
		      "top", &top,
		      NULL);
	g_assert_cmpint (type, ==, EV_LINK_DEST_TYPE_FITR);
	g_assert_cmpint (page, ==, 2);
	g_assert_cmpfloat (left, ==, 1);
	g_assert_cmpfloat (bottom, ==, 2);
	g_assert_cmpfloat (right, ==, 3);
	g_assert_cmpfloat (top, ==, 4);

	g_object_unref (dest);
}

static void
test_dest_named (void)
{
	EvLinkDest *named = ev_link_dest_new_named ("chapter");
	EvLinkDest *same = ev_link_dest_new_named ("chapter");
	EvLinkDest *other = ev_link_dest_new_named ("appendix");
	EvLinkDest *label = ev_link_dest_new_page_label ("iv");
	EvLinkDest *same_label = ev_link_dest_new_page_label ("iv");
	EvLinkDest *named_label = ev_link_dest_new_named ("iv");
	gchar *string = NULL;

	g_assert_cmpint (ev_link_dest_get_dest_type (named), ==, EV_LINK_DEST_TYPE_NAMED);
	g_assert_cmpstr (ev_link_dest_get_named_dest (named), ==, "chapter");
	g_assert_true (ev_link_dest_equal (named, same));
	g_assert_false (ev_link_dest_equal (named, other));

	g_assert_cmpint (ev_link_dest_get_dest_type (label), ==, EV_LINK_DEST_TYPE_PAGE_LABEL);
	g_assert_cmpstr (ev_link_dest_get_page_label (label), ==, "iv");
	g_assert_null (ev_link_dest_get_named_dest (label));
	g_assert_true (ev_link_dest_equal (label, same_label));
	g_assert_false (ev_link_dest_equal (label, named_label));

	/* Properties mirror the getters */
	g_object_get (named, "named", &string, NULL);
	g_assert_cmpstr (string, ==, "chapter");
	g_free (string);
	g_object_get (label, "page-label", &string, NULL);
	g_assert_cmpstr (string, ==, "iv");
	g_free (string);

	g_object_unref (named);
	g_object_unref (same);
	g_object_unref (other);
	g_object_unref (label);
	g_object_unref (same_label);
	g_object_unref (named_label);
}

static void
test_action_dest (void)
{
	EvLinkDest *dest = ev_link_dest_new_page (5);
	EvLinkAction *action = ev_link_action_new_dest (dest);
	EvLinkAction *same;
	EvLinkAction *remote;
	EvLinkAction *same_remote;
	EvLinkAction *other_remote;

	g_object_unref (dest);

	g_assert_cmpint (ev_link_action_get_action_type (action), ==,
			 EV_LINK_ACTION_TYPE_GOTO_DEST);
	g_assert_cmpint (ev_link_dest_get_page (ev_link_action_get_dest (action)), ==, 5);
	g_assert_null (ev_link_action_get_uri (action));
	g_assert_null (ev_link_action_get_filename (action));

	dest = ev_link_dest_new_page (5);
	same = ev_link_action_new_dest (dest);
	g_assert_true (ev_link_action_equal (action, same));
	g_assert_true (ev_link_action_equal (action, action));

	remote = ev_link_action_new_remote (dest, "other.pdf");
	same_remote = ev_link_action_new_remote (dest, "other.pdf");
	other_remote = ev_link_action_new_remote (dest, "another.pdf");
	g_object_unref (dest);

	g_assert_cmpint (ev_link_action_get_action_type (remote), ==,
			 EV_LINK_ACTION_TYPE_GOTO_REMOTE);
	g_assert_cmpstr (ev_link_action_get_filename (remote), ==, "other.pdf");
	g_assert_true (ev_link_action_equal (remote, same_remote));
	g_assert_false (ev_link_action_equal (remote, other_remote));
	g_assert_false (ev_link_action_equal (remote, action));

	g_object_unref (action);
	g_object_unref (same);
	g_object_unref (remote);
	g_object_unref (same_remote);
	g_object_unref (other_remote);
}

static void
test_action_uri (void)
{
	EvLinkAction *uri = ev_link_action_new_external_uri ("https://www.gnome.org/");
	EvLinkAction *same = ev_link_action_new_external_uri ("https://www.gnome.org/");
	EvLinkAction *other = ev_link_action_new_external_uri ("https://example.com/");

	g_assert_cmpint (ev_link_action_get_action_type (uri), ==,
			 EV_LINK_ACTION_TYPE_EXTERNAL_URI);
	g_assert_cmpstr (ev_link_action_get_uri (uri), ==, "https://www.gnome.org/");
	g_assert_null (ev_link_action_get_dest (uri));
	g_assert_true (ev_link_action_equal (uri, same));
	g_assert_false (ev_link_action_equal (uri, other));

	g_object_unref (uri);
	g_object_unref (same);
	g_object_unref (other);
}

static void
test_action_launch_named (void)
{
	EvLinkAction *launch = ev_link_action_new_launch ("run.sh", "--help");
	EvLinkAction *same = ev_link_action_new_launch ("run.sh", "--help");
	EvLinkAction *other = ev_link_action_new_launch ("run.sh", NULL);
	EvLinkAction *named = ev_link_action_new_named ("NextPage");
	EvLinkAction *same_named = ev_link_action_new_named ("NextPage");
	EvLinkAction *other_named = ev_link_action_new_named ("PrevPage");

	g_assert_cmpint (ev_link_action_get_action_type (launch), ==, EV_LINK_ACTION_TYPE_LAUNCH);
	g_assert_cmpstr (ev_link_action_get_filename (launch), ==, "run.sh");
	g_assert_cmpstr (ev_link_action_get_params (launch), ==, "--help");
	g_assert_true (ev_link_action_equal (launch, same));
	g_assert_false (ev_link_action_equal (launch, other));

	g_assert_cmpint (ev_link_action_get_action_type (named), ==, EV_LINK_ACTION_TYPE_NAMED);
	g_assert_cmpstr (ev_link_action_get_name (named), ==, "NextPage");
	g_assert_true (ev_link_action_equal (named, same_named));
	g_assert_false (ev_link_action_equal (named, other_named));
	g_assert_false (ev_link_action_equal (named, launch));

	g_object_unref (launch);
	g_object_unref (same);
	g_object_unref (other);
	g_object_unref (named);
	g_object_unref (same_named);
	g_object_unref (other_named);
}

static void
test_action_layers_state (void)
{
	EvLinkAction *action;
	GList *show = NULL;
	GList *hide = NULL;

	show = g_list_prepend (show, ev_layer_new (FALSE, 0));
	hide = g_list_prepend (hide, ev_layer_new (TRUE, 1));
	hide = g_list_prepend (hide, ev_layer_new (TRUE, 1));

	/* The action takes ownership of the lists */
	action = ev_link_action_new_layers_state (show, hide, NULL);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==,
			 EV_LINK_ACTION_TYPE_LAYERS_STATE);
	g_assert_true (ev_link_action_get_show_list (action) == show);
	g_assert_cmpuint (g_list_length (ev_link_action_get_hide_list (action)), ==, 2);
	g_assert_null (ev_link_action_get_toggle_list (action));
	g_assert_true (ev_layer_is_parent (EV_LAYER (hide->data)));
	g_assert_cmpint (ev_layer_get_rb_group (EV_LAYER (hide->data)), ==, 1);
	g_assert_false (ev_layer_is_parent (EV_LAYER (show->data)));

	g_object_unref (action);
}

static void
test_action_reset_form (void)
{
	EvLinkAction *action;
	GList *fields = NULL;

	fields = g_list_append (fields, g_strdup ("name"));
	fields = g_list_append (fields, g_strdup ("agree"));

	action = ev_link_action_new_reset_form (fields, TRUE);
	g_assert_cmpint (ev_link_action_get_action_type (action), ==,
			 EV_LINK_ACTION_TYPE_RESET_FORM);
	g_assert_true (ev_link_action_get_exclude_reset_fields (action));
	g_assert_cmpuint (g_list_length (ev_link_action_get_reset_fields (action)), ==, 2);
	g_assert_cmpstr (ev_link_action_get_reset_fields (action)->data, ==, "name");
	g_object_unref (action);

	action = ev_link_action_new_reset_form (NULL, FALSE);
	g_assert_false (ev_link_action_get_exclude_reset_fields (action));
	g_assert_null (ev_link_action_get_reset_fields (action));
	g_object_unref (action);
}

static void
test_link (void)
{
	EvLinkAction *action = ev_link_action_new_named ("FirstPage");
	EvLink *link = ev_link_new ("First page", action);
	EvLink *untitled = ev_link_new (NULL, NULL);
	gchar *title = NULL;
	EvLinkAction *prop_action = NULL;

	g_assert_cmpstr (ev_link_get_title (link), ==, "First page");
	g_assert_true (ev_link_get_action (link) == action);

	g_object_get (link, "title", &title, "action", &prop_action, NULL);
	g_assert_cmpstr (title, ==, "First page");
	g_assert_true (prop_action == action);
	g_free (title);
	g_object_unref (prop_action);

	/* The link holds its own reference to the action */
	g_object_unref (action);
	g_assert_true (EV_IS_LINK_ACTION (ev_link_get_action (link)));

	g_assert_null (ev_link_get_title (untitled));
	g_assert_null (ev_link_get_action (untitled));

	g_object_unref (link);
	g_object_unref (untitled);
}

static EvMapping *
new_mapping (gdouble  x1,
	     gdouble  y1,
	     gdouble  x2,
	     gdouble  y2,
	     gpointer data)
{
	EvMapping *mapping = g_new (EvMapping, 1);

	mapping->area.x1 = x1;
	mapping->area.y1 = y1;
	mapping->area.x2 = x2;
	mapping->area.y2 = y2;
	mapping->data = data;

	return mapping;
}

static gint destroyed;

static void
count_destroy (gpointer data)
{
	destroyed++;
	g_free (data);
}

static gint
compare_string (gconstpointer a,
		gconstpointer b)
{
	return g_strcmp0 (a, b);
}

static void
test_mapping_list (void)
{
	EvMappingList *list;
	EvMapping *big;
	EvMapping *small;
	EvMapping *apart;
	GList *mappings = NULL;

	big = new_mapping (0, 0, 100, 100, g_strdup ("big"));
	small = new_mapping (10, 10, 20, 20, g_strdup ("small"));
	apart = new_mapping (200, 200, 210, 220, g_strdup ("apart"));
	mappings = g_list_append (mappings, big);
	mappings = g_list_append (mappings, small);
	mappings = g_list_append (mappings, apart);

	destroyed = 0;
	list = ev_mapping_list_new (7, mappings, count_destroy);
	g_assert_cmpuint (ev_mapping_list_get_page (list), ==, 7);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 3);
	g_assert_true (ev_mapping_list_get_list (list) == mappings);
	g_assert_true (ev_mapping_list_nth (list, 1) == small);
	g_assert_null (ev_mapping_list_nth (list, 3));

	/* Overlapping areas resolve to the smallest one, edges included */
	g_assert_true (ev_mapping_list_get (list, 15, 15) == small);
	g_assert_true (ev_mapping_list_get (list, 20, 20) == small);
	g_assert_true (ev_mapping_list_get (list, 50, 50) == big);
	g_assert_true (ev_mapping_list_get (list, 0, 0) == big);
	g_assert_null (ev_mapping_list_get (list, 150, 150));
	g_assert_cmpstr (ev_mapping_list_get_data (list, 205, 210), ==, "apart");
	g_assert_null (ev_mapping_list_get_data (list, -1, 0));

	g_assert_true (ev_mapping_list_find (list, small->data) == small);
	g_assert_null (ev_mapping_list_find (list, "small"));
	g_assert_true (ev_mapping_list_find_custom (list, "apart", compare_string) == apart);
	g_assert_null (ev_mapping_list_find_custom (list, "missing", compare_string));

	ev_mapping_list_remove (list, small);
	g_assert_cmpint (destroyed, ==, 1);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	g_assert_true (ev_mapping_list_get (list, 15, 15) == big);

	g_assert_true (ev_mapping_list_ref (list) == list);
	ev_mapping_list_unref (list);
	g_assert_cmpint (destroyed, ==, 1);
	ev_mapping_list_unref (list);
	g_assert_cmpint (destroyed, ==, 3);
}

static void
test_mapping_list_equal_size (void)
{
	EvMappingList *list;
	EvMapping *wide;
	EvMapping *tall;
	EvMapping *narrow;
	GList *mappings = NULL;

	/* Same width: the lower one wins; same height: the narrower one */
	wide = new_mapping (0, 0, 40, 10, g_strdup ("wide"));
	tall = new_mapping (0, 0, 40, 30, g_strdup ("tall"));
	narrow = new_mapping (0, 0, 20, 10, g_strdup ("narrow"));
	mappings = g_list_append (mappings, tall);
	mappings = g_list_append (mappings, wide);

	list = ev_mapping_list_new (0, mappings, g_free);
	g_assert_true (ev_mapping_list_get (list, 5, 5) == wide);
	ev_mapping_list_unref (list);

	mappings = g_list_append (NULL, new_mapping (0, 0, 40, 10, g_strdup ("wide")));
	mappings = g_list_append (mappings, narrow);
	list = ev_mapping_list_new (0, mappings, g_free);
	g_assert_true (ev_mapping_list_get (list, 5, 5) == narrow);
	ev_mapping_list_unref (list);

	g_assert_null (ev_mapping_list_get_list (NULL));
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/libdocument/link-dest/page", test_dest_page);
	g_test_add_func ("/libdocument/link-dest/xyz", test_dest_xyz);
	g_test_add_func ("/libdocument/link-dest/fit", test_dest_fit);
	g_test_add_func ("/libdocument/link-dest/properties", test_dest_properties);
	g_test_add_func ("/libdocument/link-dest/named", test_dest_named);
	g_test_add_func ("/libdocument/link-action/dest", test_action_dest);
	g_test_add_func ("/libdocument/link-action/uri", test_action_uri);
	g_test_add_func ("/libdocument/link-action/launch-named", test_action_launch_named);
	g_test_add_func ("/libdocument/link-action/layers-state", test_action_layers_state);
	g_test_add_func ("/libdocument/link-action/reset-form", test_action_reset_form);
	g_test_add_func ("/libdocument/link/link", test_link);
	g_test_add_func ("/libdocument/mapping-list/mapping-list", test_mapping_list);
	g_test_add_func ("/libdocument/mapping-list/equal-size", test_mapping_list_equal_size);

	return g_test_run ();
}
