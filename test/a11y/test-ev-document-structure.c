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

static EvDocument *
load_document (const gchar *filename)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	EvDocument *document;

	path = g_test_build_filename (G_TEST_DIST, "data", filename, NULL);
	uri = g_filename_to_uri (path, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT (document));

	return document;
}

static GList *
get_page_elements (EvDocument *document,
		   gint        index)
{
	EvPage *page = ev_document_get_page (document, index);
	GList *elements;

	elements = ev_document_structure_get_page_elements (EV_DOCUMENT_STRUCTURE (document), page);
	g_object_unref (page);

	return elements;
}

static gchar *
get_page_text (EvDocument *document,
	       gint        index)
{
	EvPage *page = ev_document_get_page (document, index);
	gchar *text;

	text = ev_document_text_get_text (EV_DOCUMENT_TEXT (document), page);
	g_object_unref (page);

	return text;
}

static void
collect_elements (GList     *elements,
		  GPtrArray *flat)
{
	GList *l;

	for (l = elements; l; l = l->next) {
		g_ptr_array_add (flat, l->data);
		collect_elements (ev_structure_element_get_children (l->data), flat);
	}
}

static GPtrArray *
flatten (GList *elements)
{
	GPtrArray *flat = g_ptr_array_new ();

	collect_elements (elements, flat);

	return flat;
}

static EvStructureElement *
find_element (GPtrArray              *flat,
	      EvStructureElementKind  kind,
	      guint                   nth)
{
	guint i;

	for (i = 0; i < flat->len; i++) {
		EvStructureElement *element = g_ptr_array_index (flat, i);

		if (ev_structure_element_get_kind (element) == kind && nth-- == 0)
			return element;
	}

	return NULL;
}

static void
assert_text_range (EvStructureElement *element,
		   const gchar        *page_text,
		   const gchar        *expected)
{
	g_autofree gchar *substring = NULL;
	gint start, end;

	g_assert_true (ev_structure_element_get_text_range (element, &start, &end));
	g_assert_cmpint (start, >=, 0);
	g_assert_cmpint (end, <=, g_utf8_strlen (page_text, -1));
	substring = g_utf8_substring (page_text, start, end);
	g_assert_cmpstr (substring, ==, expected);
}

static void
test_untagged (void)
{
	EvDocument *document = load_document ("untagged.pdf");
	GList *elements;

	g_assert_true (EV_IS_DOCUMENT_STRUCTURE (document));
	g_assert_false (ev_document_structure_has_structure (EV_DOCUMENT_STRUCTURE (document)));

	elements = get_page_elements (document, 0);
	g_assert_null (elements);

	g_object_unref (document);
}

static void
test_tree (void)
{
	EvDocument *document = load_document ("tagged.pdf");
	g_autoptr(GPtrArray) flat = NULL;
	EvStructureElement *root, *element;
	GList *elements, *children;

	g_assert_true (ev_document_structure_has_structure (EV_DOCUMENT_STRUCTURE (document)));

	elements = get_page_elements (document, 0);
	g_assert_cmpuint (g_list_length (elements), ==, 1);

	root = elements->data;
	g_assert_cmpint (ev_structure_element_get_kind (root), ==, EV_STRUCTURE_ELEMENT_KIND_DOCUMENT);
	g_assert_null (ev_structure_element_get_parent (root));
	g_assert_cmpstr (ev_structure_element_get_language (root), ==, "en-US");

	children = ev_structure_element_get_children (root);
	g_assert_cmpuint (g_list_length (children), ==, 4);
	g_assert_cmpint (ev_structure_element_get_kind (g_list_nth_data (children, 0)), ==, EV_STRUCTURE_ELEMENT_KIND_HEADING);
	g_assert_cmpint (ev_structure_element_get_kind (g_list_nth_data (children, 1)), ==, EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH);
	g_assert_cmpint (ev_structure_element_get_kind (g_list_nth_data (children, 2)), ==, EV_STRUCTURE_ELEMENT_KIND_FIGURE);
	g_assert_cmpint (ev_structure_element_get_kind (g_list_nth_data (children, 3)), ==, EV_STRUCTURE_ELEMENT_KIND_SECTION);
	g_assert_true (ev_structure_element_get_parent (children->data) == root);

	flat = flatten (elements);
	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST, 0);
	g_assert_nonnull (element);
	children = ev_structure_element_get_children (element);
	g_assert_cmpuint (g_list_length (children), ==, 2);
	g_assert_cmpint (ev_structure_element_get_kind (children->data), ==, EV_STRUCTURE_ELEMENT_KIND_LIST_ITEM);

	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST_BODY, 1);
	g_assert_nonnull (element);
	g_assert_cmpstr (ev_structure_element_get_text (element), ==, "Item two");

	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LINK, 0);
	g_assert_nonnull (element);
	g_assert_cmpstr (ev_structure_element_get_text (element), ==, "Visit example");

	g_list_free_full (elements, g_object_unref);

	g_object_unref (document);
}

static void
test_headings (void)
{
	EvDocument *document = load_document ("tagged.pdf");
	g_autoptr(GPtrArray) flat0 = NULL;
	g_autoptr(GPtrArray) flat1 = NULL;
	g_autofree gchar *text0 = get_page_text (document, 0);
	g_autofree gchar *text1 = get_page_text (document, 1);
	GList *elements0 = get_page_elements (document, 0);
	GList *elements1 = get_page_elements (document, 1);
	EvStructureElement *element;
	EvRectangle area;

	flat0 = flatten (elements0);
	flat1 = flatten (elements1);

	element = find_element (flat0, EV_STRUCTURE_ELEMENT_KIND_HEADING, 0);
	g_assert_nonnull (element);
	g_assert_cmpint (ev_structure_element_get_heading_level (element), ==, 1);
	g_assert_cmpint (ev_structure_element_get_page (element), ==, 0);
	g_assert_cmpstr (ev_structure_element_get_text (element), ==, "Tagged Title");
	assert_text_range (element, text0, "Tagged Title");
	g_assert_true (ev_structure_element_get_area (element, &area));
	g_assert_cmpfloat (area.x1, >=, 19.);
	g_assert_cmpfloat (area.x2, >, area.x1);
	g_assert_cmpfloat (area.y1, <, 40.);
	g_assert_cmpfloat (area.y2, >, area.y1);

	element = find_element (flat0, EV_STRUCTURE_ELEMENT_KIND_HEADING, 1);
	g_assert_nonnull (element);
	g_assert_cmpint (ev_structure_element_get_heading_level (element), ==, 2);
	assert_text_range (element, text0, "Second Section");
	g_assert_null (find_element (flat0, EV_STRUCTURE_ELEMENT_KIND_HEADING, 2));

	element = find_element (flat1, EV_STRUCTURE_ELEMENT_KIND_HEADING, 0);
	g_assert_nonnull (element);
	g_assert_cmpint (ev_structure_element_get_heading_level (element), ==, 2);
	g_assert_cmpint (ev_structure_element_get_page (element), ==, 1);
	assert_text_range (element, text1, "Appendix");

	element = find_element (flat0, EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH, 0);
	g_assert_nonnull (element);
	assert_text_range (element, text0, "First paragraph of text.");

	g_list_free_full (elements0, g_object_unref);
	g_list_free_full (elements1, g_object_unref);

	g_object_unref (document);
}

static void
test_figure (void)
{
	EvDocument *document = load_document ("tagged.pdf");
	g_autoptr(GPtrArray) flat = NULL;
	GList *elements = get_page_elements (document, 0);
	EvStructureElement *element;
	EvRectangle area;

	flat = flatten (elements);
	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_FIGURE, 0);
	g_assert_nonnull (element);
	g_assert_cmpstr (ev_structure_element_get_alt_text (element), ==, "A red square");
	g_assert_false (ev_structure_element_get_text_range (element, NULL, NULL));

	g_assert_true (ev_structure_element_get_area (element, &area));
	g_assert_cmpfloat_with_epsilon (area.x1, 20., 0.5);
	g_assert_cmpfloat_with_epsilon (area.y1, 90., 0.5);
	g_assert_cmpfloat_with_epsilon (area.x2, 80., 0.5);
	g_assert_cmpfloat_with_epsilon (area.y2, 150., 0.5);

	g_list_free_full (elements, g_object_unref);

	g_object_unref (document);
}

static void
test_spanning_section (void)
{
	EvDocument *document = load_document ("tagged.pdf");
	g_autoptr(GPtrArray) flat = NULL;
	g_autofree gchar *text = get_page_text (document, 1);
	GList *elements = get_page_elements (document, 1);
	EvStructureElement *section, *paragraph, *cell;
	GList *children;

	flat = flatten (elements);

	/* Only the part of the section on the second page is returned */
	section = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_SECTION, 0);
	g_assert_nonnull (section);
	g_assert_cmpint (ev_structure_element_get_page (section), ==, 1);
	children = ev_structure_element_get_children (section);
	g_assert_cmpuint (g_list_length (children), ==, 1);

	paragraph = children->data;
	g_assert_cmpint (ev_structure_element_get_kind (paragraph), ==, EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH);
	assert_text_range (paragraph, text, "Second page paragraph.");

	g_assert_null (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_FIGURE, 0));
	g_assert_null (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST, 0));

	g_assert_nonnull (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_TABLE, 0));
	g_assert_nonnull (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_TABLE_ROW, 0));
	cell = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_TABLE_HEADER_CELL, 0);
	g_assert_nonnull (cell);
	assert_text_range (cell, text, "Name");
	cell = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_TABLE_DATA_CELL, 0);
	g_assert_nonnull (cell);
	assert_text_range (cell, text, "Value");

	g_list_free_full (elements, g_object_unref);

	g_object_unref (document);
}

static void
assert_no_wrong_area (EvStructureElement *figure,
		      gdouble             x1)
{
	EvRectangle area;

	if (ev_structure_element_get_area (figure, &area))
		g_assert_cmpfloat_with_epsilon (area.x1, x1, 0.5);
}

/* The reading order is not the order of the content stream */
static void
test_reading_order (void)
{
	EvDocument *document = load_document ("tagged-order.pdf");
	g_autoptr(GPtrArray) flat = NULL;
	g_autofree gchar *text = get_page_text (document, 0);
	GList *elements = get_page_elements (document, 0);
	EvStructureElement *element, *label0, *label1;
	gint start0, end0, start1, end1;

	flat = flatten (elements);

	/* The same string is found once for each element */
	label0 = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST_LABEL, 0);
	label1 = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST_LABEL, 1);
	assert_text_range (label0, text, "1.");
	assert_text_range (label1, text, "1.");
	ev_structure_element_get_text_range (label0, &start0, &end0);
	ev_structure_element_get_text_range (label1, &start1, &end1);
	g_assert_cmpint (start0, !=, start1);

	assert_text_range (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST_BODY, 0), text, "Beta");
	assert_text_range (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_LIST_BODY, 1), text, "Alpha");

	/* A range does not cover the text of other elements */
	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH, 0);
	g_assert_cmpstr (ev_structure_element_get_text (element), ==, "Gamma Delta");
	g_assert_false (ev_structure_element_get_text_range (element, NULL, NULL));
	assert_text_range (find_element (flat, EV_STRUCTURE_ELEMENT_KIND_PARAGRAPH, 1), text, "Middle");

	/* An alternate text is never given the area of another image */
	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_FIGURE, 0);
	g_assert_cmpstr (ev_structure_element_get_alt_text (element), ==, "Red square");
	assert_no_wrong_area (element, 20.);
	element = find_element (flat, EV_STRUCTURE_ELEMENT_KIND_FIGURE, 1);
	g_assert_cmpstr (ev_structure_element_get_alt_text (element), ==, "Green square");
	assert_no_wrong_area (element, 150.);

	g_list_free_full (elements, g_object_unref);

	g_object_unref (document);
}

static void
test_element (void)
{
	g_autoptr(EvStructureElement) parent = ev_structure_element_new (EV_STRUCTURE_ELEMENT_KIND_LIST);
	g_autoptr(EvStructureElement) child = ev_structure_element_new (EV_STRUCTURE_ELEMENT_KIND_LIST_ITEM);
	EvRectangle area = { 1., 2., 3., 4. };
	EvRectangle out;
	gint start, end;

	g_assert_cmpint (ev_structure_element_get_page (parent), ==, -1);
	g_assert_cmpint (ev_structure_element_get_heading_level (parent), ==, 0);
	g_assert_null (ev_structure_element_get_text (parent));
	g_assert_false (ev_structure_element_get_text_range (parent, &start, &end));
	g_assert_false (ev_structure_element_get_area (parent, &out));

	ev_structure_element_set_text_range (child, 3, 7);
	g_assert_true (ev_structure_element_get_text_range (child, &start, &end));
	g_assert_cmpint (start, ==, 3);
	g_assert_cmpint (end, ==, 7);

	ev_structure_element_set_area (child, &area);
	g_assert_true (ev_structure_element_get_area (child, &out));
	g_assert_cmpfloat (out.y2, ==, 4.);
	ev_structure_element_set_area (child, NULL);
	g_assert_false (ev_structure_element_get_area (child, &out));

	ev_structure_element_append_child (parent, child);
	g_assert_true (ev_structure_element_get_parent (child) == parent);
	g_assert_true (ev_structure_element_get_children (parent)->data == child);

	g_clear_object (&parent);
	g_assert_null (ev_structure_element_get_parent (child));
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/a11y/structure/element", test_element);
	g_test_add_func ("/a11y/structure/untagged", test_untagged);
	g_test_add_func ("/a11y/structure/tree", test_tree);
	g_test_add_func ("/a11y/structure/headings", test_headings);
	g_test_add_func ("/a11y/structure/figure", test_figure);
	g_test_add_func ("/a11y/structure/spanning-section", test_spanning_section);
	g_test_add_func ("/a11y/structure/reading-order", test_reading_order);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
