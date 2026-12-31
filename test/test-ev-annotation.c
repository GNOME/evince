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

#include <string.h>

#include "ev-test-utils.h"

static void
notify_cb (GObject    *object,
	   GParamSpec *pspec,
	   GString    *log)
{
	g_string_append_printf (log, "%s;", pspec->name);
}

static GString *
log_notify (gpointer object)
{
	GString *log = g_string_new (NULL);

	g_signal_connect (object, "notify", G_CALLBACK (notify_cb), log);

	return log;
}

static void
assert_notified (GString     *log,
		 const gchar *expected)
{
	g_assert_cmpstr (log->str, ==, expected);
	g_string_truncate (log, 0);
}

static void
test_annotation_base (void)
{
	EvPage *page = ev_page_new (2);
	EvAnnotation *annot = ev_annotation_text_new (page);
	EvAnnotation *other = ev_annotation_text_new (page);
	GString *log = log_notify (annot);
	EvRectangle area = { 10, 20, 30, 40 };
	EvRectangle got;
	GdkRGBA rgba = { 1, 0, 0, 1 };
	GdkRGBA got_rgba;

	g_assert_cmpint (ev_annotation_get_annotation_type (annot), ==, EV_ANNOTATION_TYPE_TEXT);
	g_assert_true (ev_annotation_get_page (annot) == page);
	g_assert_cmpuint (ev_annotation_get_page_index (annot), ==, 2);
	g_assert_null (ev_annotation_get_contents (annot));
	g_assert_null (ev_annotation_get_name (annot));
	g_assert_null (ev_annotation_get_modified (annot));

	/* Setters return whether the value changed and notify only then */
	g_assert_true (ev_annotation_set_contents (annot, "Hello"));
	g_assert_false (ev_annotation_set_contents (annot, "Hello"));
	g_assert_cmpstr (ev_annotation_get_contents (annot), ==, "Hello");
	assert_notified (log, "contents;");
	g_assert_true (ev_annotation_set_contents (annot, NULL));
	g_assert_null (ev_annotation_get_contents (annot));
	assert_notified (log, "contents;");

	g_assert_true (ev_annotation_set_name (annot, "annot-1"));
	g_assert_false (ev_annotation_set_name (annot, "annot-1"));
	assert_notified (log, "name;");

	g_assert_true (ev_annotation_set_modified (annot, "yesterday"));
	g_assert_cmpstr (ev_annotation_get_modified (annot), ==, "yesterday");
	assert_notified (log, "modified;");
	g_assert_true (ev_annotation_set_modified_from_time_t (annot, 1767225600));
	g_assert_false (ev_annotation_set_modified_from_time_t (annot, 1767225600));
	g_assert_nonnull (strstr (ev_annotation_get_modified (annot), "2026"));
	assert_notified (log, "modified;");

	/* The first area is set without notification */
	g_assert_true (ev_annotation_set_area (annot, &area));
	assert_notified (log, "");
	g_assert_false (ev_annotation_set_area (annot, &area));
	ev_annotation_get_area (annot, &got);
	g_assert_cmpfloat (got.x1, ==, 10);
	g_assert_cmpfloat (got.y2, ==, 40);
	area.x2 = 50;
	g_assert_true (ev_annotation_set_area (annot, &area));
	assert_notified (log, "area;");

	ev_annotation_set_rgba (annot, &rgba);
	g_assert_false (ev_annotation_set_rgba (annot, &rgba));
	ev_annotation_get_rgba (annot, &got_rgba);
	g_assert_true (gdk_rgba_equal (&rgba, &got_rgba));
	assert_notified (log, "rgba;");

	/* Annotations are equal when they have the same name */
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	g_assert_true (ev_annotation_equal (annot, annot));
	g_assert_false (ev_annotation_equal (annot, other));
	ev_annotation_set_name (other, "annot-1");
	g_assert_true (ev_annotation_equal (annot, other));
G_GNUC_END_IGNORE_DEPRECATIONS

	g_signal_handlers_disconnect_by_data (annot, log);
	g_string_free (log, TRUE);
	g_object_unref (annot);
	g_object_unref (other);
	g_object_unref (page);
}

static void
test_annotation_color (void)
{
	EvPage *page = ev_page_new (0);
	EvAnnotation *annot = ev_annotation_text_new (page);
	GdkRGBA rgba = { 0, 0, 1, 1 };
	GdkRGBA green = { 0, 1, 0, 1 };
	GdkRGBA got;

	ev_annotation_set_rgba (annot, &rgba);
	ev_annotation_get_rgba (annot, &got);
	g_assert_cmpfloat (got.red, ==, 0);
	g_assert_cmpfloat (got.blue, ==, 1);

	g_assert_true (ev_annotation_set_rgba (annot, &green));
	g_assert_false (ev_annotation_set_rgba (annot, &green));
	ev_annotation_get_rgba (annot, &got);
	g_assert_cmpfloat (got.red, ==, 0);
	g_assert_cmpfloat (got.green, ==, 1);
	g_assert_cmpfloat (got.blue, ==, 0);
	g_assert_cmpfloat (got.alpha, ==, 1);

	g_object_unref (annot);
	g_object_unref (page);
}

static void
test_annotation_properties (void)
{
	EvPage *page = ev_page_new (1);
	EvAnnotation *annot;
	g_autofree gchar *contents = NULL;
	g_autofree gchar *name = NULL;
	GdkRGBA rgba = { 0, 1, 0, 1 };
	GdkRGBA *got_rgba = NULL;
	EvRectangle area = { 1, 2, 3, 4 };
	EvRectangle *got_area = NULL;

	annot = g_object_new (EV_TYPE_ANNOTATION_TEXT,
			      "page", page,
			      "contents", "Text",
			      "name", "props",
			      "rgba", &rgba,
			      "area", &area,
			      NULL);
	g_object_get (annot,
		      "contents", &contents,
		      "name", &name,
		      "rgba", &got_rgba,
		      "area", &got_area,
		      NULL);
	g_assert_cmpstr (contents, ==, "Text");
	g_assert_cmpstr (name, ==, "props");
	g_assert_true (gdk_rgba_equal (got_rgba, &rgba));
	g_assert_cmpfloat (got_area->x2, ==, 3);
	g_assert_true (ev_annotation_get_page (annot) == page);

	gdk_rgba_free (got_rgba);
	ev_rectangle_free (got_area);
	g_object_unref (annot);
	g_object_unref (page);
}

static void
test_annotation_markup (void)
{
	EvPage *page = ev_page_new (0);
	EvAnnotation *annot = ev_annotation_text_new (page);
	EvAnnotationMarkup *markup = EV_ANNOTATION_MARKUP (annot);
	GString *log = log_notify (annot);
	EvRectangle rect = { 5, 6, 105, 106 };
	EvRectangle got;

	g_assert_true (EV_IS_ANNOTATION_MARKUP (annot));
	g_assert_null (ev_annotation_markup_get_label (markup));

	g_assert_true (ev_annotation_markup_set_label (markup, "Author"));
	g_assert_false (ev_annotation_markup_set_label (markup, "Author"));
	g_assert_cmpstr (ev_annotation_markup_get_label (markup), ==, "Author");
	assert_notified (log, "label;");

	g_assert_true (ev_annotation_markup_set_opacity (markup, 0.5));
	g_assert_false (ev_annotation_markup_set_opacity (markup, 0.5));
	g_assert_cmpfloat (ev_annotation_markup_get_opacity (markup), ==, 0.5);
	assert_notified (log, "opacity;");

	g_assert_true (ev_annotation_markup_has_popup (markup));
	g_assert_false (ev_annotation_markup_set_has_popup (markup, TRUE));
	g_assert_true (ev_annotation_markup_set_has_popup (markup, FALSE));
	g_assert_false (ev_annotation_markup_has_popup (markup));
	g_assert_true (ev_annotation_markup_set_has_popup (markup, TRUE));
	assert_notified (log, "has-popup;has-popup;");

	g_assert_true (ev_annotation_markup_set_rectangle (markup, &rect));
	g_assert_false (ev_annotation_markup_set_rectangle (markup, &rect));
	ev_annotation_markup_get_rectangle (markup, &got);
	g_assert_cmpfloat (got.x1, ==, 5);
	g_assert_cmpfloat (got.y2, ==, 106);
	assert_notified (log, "rectangle;");

	g_assert_true (ev_annotation_markup_set_popup_is_open (markup, TRUE));
	g_assert_false (ev_annotation_markup_set_popup_is_open (markup, TRUE));
	g_assert_true (ev_annotation_markup_get_popup_is_open (markup));
	assert_notified (log, "popup-is-open;");

	g_object_set (annot, "can-have-popup", TRUE, NULL);
	g_assert_true (ev_annotation_markup_can_have_popup (markup));

	/* Text annotations */
	g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
			 EV_ANNOTATION_TEXT_ICON_NOTE);
	g_assert_true (ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (annot),
						    EV_ANNOTATION_TEXT_ICON_KEY));
	g_assert_false (ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (annot),
						     EV_ANNOTATION_TEXT_ICON_KEY));
	g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
			 EV_ANNOTATION_TEXT_ICON_KEY);
	g_assert_false (ev_annotation_text_get_is_open (EV_ANNOTATION_TEXT (annot)));
	g_assert_true (ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (annot), TRUE));
	g_assert_false (ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (annot), TRUE));
	g_assert_true (ev_annotation_text_get_is_open (EV_ANNOTATION_TEXT (annot)));
	assert_notified (log, "can-have-popup;icon;is-open;");
	g_assert_true (ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (annot), FALSE));
	g_assert_false (ev_annotation_text_get_is_open (EV_ANNOTATION_TEXT (annot)));

	g_signal_handlers_disconnect_by_data (annot, log);
	g_string_free (log, TRUE);
	g_object_unref (annot);
	g_object_unref (page);
}

static void
test_annotation_markup_defaults (void)
{
	EvPage *page = ev_page_new (0);
	EvAnnotation *annot = ev_annotation_text_new (page);
	GParamSpec *pspec;
	gdouble opacity = ev_annotation_markup_get_opacity (EV_ANNOTATION_MARKUP (annot));
	gboolean has_popup = ev_annotation_markup_has_popup (EV_ANNOTATION_MARKUP (annot));

	pspec = g_object_class_find_property (G_OBJECT_GET_CLASS (annot), "opacity");
	g_assert_nonnull (pspec);

	g_assert_cmpfloat (opacity, ==, G_PARAM_SPEC_DOUBLE (pspec)->default_value);
	g_assert_true (has_popup);

	g_object_unref (annot);
	g_object_unref (page);
}

static void
test_annotation_text_markup (void)
{
	EvPage *page = ev_page_new (0);
	EvAnnotation *annots[4];
	const EvAnnotationTextMarkupType types[] = {
		EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT,
		EV_ANNOTATION_TEXT_MARKUP_STRIKE_OUT,
		EV_ANNOTATION_TEXT_MARKUP_UNDERLINE,
		EV_ANNOTATION_TEXT_MARKUP_SQUIGGLY,
	};
	GString *log;
	guint i;

	annots[0] = ev_annotation_text_markup_highlight_new (page);
	annots[1] = ev_annotation_text_markup_strike_out_new (page);
	annots[2] = ev_annotation_text_markup_underline_new (page);
	annots[3] = ev_annotation_text_markup_squiggly_new (page);

	for (i = 0; i < G_N_ELEMENTS (annots); i++) {
		g_assert_cmpint (ev_annotation_get_annotation_type (annots[i]), ==,
				 EV_ANNOTATION_TYPE_TEXT_MARKUP);
		g_assert_true (EV_IS_ANNOTATION_MARKUP (annots[i]));
		g_assert_cmpint (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annots[i])),
				 ==, types[i]);
	}

	log = log_notify (annots[0]);
	g_assert_true (ev_annotation_text_markup_set_markup_type (EV_ANNOTATION_TEXT_MARKUP (annots[0]),
								  EV_ANNOTATION_TEXT_MARKUP_UNDERLINE));
	g_assert_false (ev_annotation_text_markup_set_markup_type (EV_ANNOTATION_TEXT_MARKUP (annots[0]),
								   EV_ANNOTATION_TEXT_MARKUP_UNDERLINE));
	assert_notified (log, "type;");
	g_signal_handlers_disconnect_by_data (annots[0], log);
	g_string_free (log, TRUE);

	for (i = 0; i < G_N_ELEMENTS (annots); i++)
		g_object_unref (annots[i]);
	g_object_unref (page);
}

static void
test_annotation_attachment (void)
{
	EvPage *page = ev_page_new (0);
	EvAttachment *attachment;
	EvAttachment *other;
	EvAnnotation *annot;
	GString *log;

	attachment = ev_attachment_new ("a.txt", "First", NULL, NULL, 3, g_strdup ("abc"));
	other = ev_attachment_new ("b.txt", "Second", NULL, NULL, 3, g_strdup ("def"));

	annot = ev_annotation_attachment_new (page, attachment);
	g_assert_cmpint (ev_annotation_get_annotation_type (annot), ==,
			 EV_ANNOTATION_TYPE_ATTACHMENT);
	g_assert_true (EV_IS_ANNOTATION_MARKUP (annot));
	g_assert_true (ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (annot)) ==
		       attachment);

	log = log_notify (annot);
	g_assert_false (ev_annotation_attachment_set_attachment (EV_ANNOTATION_ATTACHMENT (annot),
								 attachment));
	g_assert_true (ev_annotation_attachment_set_attachment (EV_ANNOTATION_ATTACHMENT (annot),
								other));
	g_assert_true (ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (annot)) ==
		       other);
	assert_notified (log, "attachment;");
	g_signal_handlers_disconnect_by_data (annot, log);
	g_string_free (log, TRUE);

	g_object_unref (annot);
	g_object_unref (attachment);
	g_object_unref (other);
	g_object_unref (page);
}

static void
test_attachment (void)
{
	const gchar data[] = "%PDF-1.4\n";
	g_autoptr(GError) error = NULL;
	g_autoptr(GFileIOStream) stream = NULL;
	g_autoptr(GFile) file = NULL;
	g_autoptr(GFile) bad = NULL;
	g_autofree gchar *contents = NULL;
	g_autofree gchar *mime_type = NULL;
	g_autoptr(GDateTime) mtime = g_date_time_new_from_unix_utc (1767225600);
	g_autoptr(GDateTime) ctime = g_date_time_new_from_unix_utc (1767139200);
	EvAttachment *attachment;
	gsize length;

	attachment = ev_attachment_new ("doc.pdf", "A document", mtime, ctime,
					strlen (data), g_strdup (data));
	g_assert_cmpstr (ev_attachment_get_name (attachment), ==, "doc.pdf");
	g_assert_cmpstr (ev_attachment_get_description (attachment), ==, "A document");
	g_assert_true (ev_attachment_get_modification_datetime (attachment) == mtime);
	g_assert_true (ev_attachment_get_creation_datetime (attachment) == ctime);
	mime_type = g_content_type_get_mime_type (ev_attachment_get_mime_type (attachment));
	g_assert_cmpstr (mime_type, ==, "application/pdf");

	file = g_file_new_tmp ("test-ev-attachment-XXXXXX", &stream, &error);
	g_assert_no_error (error);
	g_assert_true (ev_attachment_save (attachment, file, &error));
	g_assert_no_error (error);
	g_assert_true (g_file_load_contents (file, NULL, &contents, &length, NULL, &error));
	g_assert_no_error (error);
	g_assert_cmpmem (contents, length, data, strlen (data));
	g_file_delete (file, NULL, NULL);

	/* Saving into a directory that does not exist fails */
	bad = g_file_new_for_path ("/nonexistent-evince-test-dir/file.pdf");
	g_assert_false (ev_attachment_save (attachment, bad, &error));
	g_assert_error (error, EV_ATTACHMENT_ERROR, G_IO_ERROR_NOT_FOUND);

	g_object_unref (attachment);
}

/* PDF annotations, on a copy of test-features.pdf */

typedef struct {
	gchar      *uri;
	EvDocument *document;
} Fixture;

static EvDocument *
load_uri (const gchar *uri)
{
	g_autoptr(GError) error = NULL;
	EvDocument *document;

	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	g_assert_true (EV_IS_DOCUMENT (document));

	return document;
}

static void
fixture_set_up (Fixture       *fixture,
		gconstpointer  data)
{
	const gchar *filename = data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) source = NULL;
	g_autoptr(GFile) copy = NULL;
	g_autoptr(GFileIOStream) stream = NULL;
	g_autofree gchar *path = NULL;

	path = g_test_build_filename (G_TEST_DIST, "data", filename, NULL);
	source = g_file_new_for_path (path);
	copy = g_file_new_tmp ("test-ev-annotation-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	g_assert_true (g_file_copy (source, copy, G_FILE_COPY_OVERWRITE,
				    NULL, NULL, NULL, &error));
	g_assert_no_error (error);

	fixture->uri = g_file_get_uri (copy);
	fixture->document = load_uri (fixture->uri);
}

static void
fixture_tear_down (Fixture       *fixture,
		   gconstpointer  data)
{
	g_autoptr(GFile) file = g_file_new_for_uri (fixture->uri);

	g_clear_object (&fixture->document);
	g_file_delete (file, NULL, NULL);
	g_free (fixture->uri);
}

static EvMappingList *
get_annotations (EvDocument *document,
		 gint        index)
{
	EvMappingList *list;
	EvPage *page;

	page = ev_document_get_page (document, index);
	list = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	g_object_unref (page);

	return list;
}

static EvMappingList *
get_features_annotations (EvDocument *document)
{
	EvMappingList *list;

	/* The square annotation is not implemented, see ev-poppler.c;
	 * in the sandbox, the helper prints the warning */
	if (!ev_test_document_is_sandboxed (document))
		g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
				       "Unimplemented annotation: POPPLER_ANNOT_SQUARE*");
	list = get_annotations (document, 0);
	g_test_assert_expected_messages ();

	return list;
}

static EvAnnotation *
find_annotation_with_contents (EvMappingList *list,
			       const gchar   *contents)
{
	GList *l;

	for (l = ev_mapping_list_get_list (list); l != NULL; l = l->next) {
		EvAnnotation *annot = ((EvMapping *) l->data)->data;

		if (g_strcmp0 (ev_annotation_get_contents (annot), contents) == 0)
			return annot;
	}

	return NULL;
}

/* Saves into a new file, as EvWindow does, since poppler cannot write
 * over the file it reads from */
static void
save_and_reload (Fixture *fixture)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) old = g_file_new_for_uri (fixture->uri);
	g_autoptr(GFile) copy = NULL;
	g_autoptr(GFileIOStream) stream = NULL;

	copy = g_file_new_tmp ("test-ev-annotation-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	g_free (fixture->uri);
	fixture->uri = g_file_get_uri (copy);

	g_assert_true (ev_document_save (fixture->document, fixture->uri, &error));
	g_assert_no_error (error);
	g_assert_false (ev_document_annotations_document_is_modified (EV_DOCUMENT_ANNOTATIONS (fixture->document)));
	g_assert_false (ev_document_get_modified (fixture->document));

	g_object_unref (fixture->document);
	g_file_delete (old, NULL, NULL);
	fixture->document = load_uri (fixture->uri);
}

static void
test_pdf_add_annotation (Fixture       *fixture,
			 gconstpointer  data)
{
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (fixture->document);
	EvMappingList *list;
	EvAnnotation *annot;
	EvPage *page;
	EvRectangle area = { 20, 100, 44, 124 };
	EvRectangle popup = { 44, 124, 144, 224 };
	GdkRGBA rgba = { 0, 0, 1, 1 };
	GdkRGBA got;
	EvMapping *mapping;

	g_assert_true (ev_document_annotations_can_add_annotation (annots));
	g_assert_true (ev_document_annotations_can_remove_annotation (annots));
	g_assert_false (ev_document_annotations_document_is_modified (annots));

	list = get_features_annotations (fixture->document);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 1);

	page = ev_document_get_page (fixture->document, 0);
	annot = ev_annotation_text_new (page);
	g_object_unref (page);
	ev_annotation_set_area (annot, &area);
	ev_annotation_set_rgba (annot, &rgba);
	ev_annotation_set_contents (annot, "Added by the test");
	ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (annot), EV_ANNOTATION_TEXT_ICON_KEY);
	g_object_set (annot,
		      "label", "Tester",
		      "opacity", 1.0,
		      "has-popup", TRUE,
		      "rectangle", &popup,
		      NULL);

	/* The document takes the reference */
	ev_document_annotations_add_annotation (annots, annot, NULL);
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	g_assert_true (ev_document_get_modified (fixture->document));
	g_assert_nonnull (ev_annotation_get_name (annot));

	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	mapping = ev_mapping_list_get (list, 30, 110);
	g_assert_nonnull (mapping);
	g_assert_true (mapping->data == annot);

	/* The mapping follows changes of the area */
	area.x1 += 100;
	area.x2 += 100;
	ev_annotation_set_area (annot, &area);
	g_assert_true (ev_mapping_list_get_data (list, 130, 110) == annot);
	g_assert_null (ev_mapping_list_get_data (list, 30, 110));
	/* Adding only stores the colour, icon, label and popup; the
	 * contents are saved separately, as EvView does */
	ev_document_annotations_save_annotation (annots, annot,
						 EV_ANNOTATIONS_SAVE_AREA |
						 EV_ANNOTATIONS_SAVE_CONTENTS);

	ev_mapping_list_unref (list);
	save_and_reload (fixture);

	list = get_features_annotations (fixture->document);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 2);
	annot = find_annotation_with_contents (list, "Added by the test");
	g_assert_nonnull (annot);
	g_assert_true (EV_IS_ANNOTATION_TEXT (annot));
	g_assert_cmpstr (ev_annotation_markup_get_label (EV_ANNOTATION_MARKUP (annot)), ==, "Tester");
	g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
			 EV_ANNOTATION_TEXT_ICON_KEY);
	g_assert_true (ev_annotation_markup_has_popup (EV_ANNOTATION_MARKUP (annot)));
	ev_annotation_get_rgba (annot, &got);
	g_assert_cmpfloat_with_epsilon (got.red, 0, 0.01);
	g_assert_cmpfloat_with_epsilon (got.blue, 1, 0.01);
	ev_annotation_get_area (annot, &area);
	g_assert_cmpfloat_with_epsilon (area.x1, 120, 0.01);
	g_assert_cmpfloat_with_epsilon (area.y1, 100, 0.01);
	g_assert_true (find_annotation_with_contents (list, "A sticky note") != NULL);

	ev_mapping_list_unref (list);
}

static void
test_pdf_modify_annotation (Fixture       *fixture,
			    gconstpointer  data)
{
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (fixture->document);
	EvMappingList *list;
	EvAnnotation *annot;
	EvAnnotationMarkup *markup;
	GdkRGBA rgba = { 0, 1, 0, 1 };
	GdkRGBA got;

	list = get_features_annotations (fixture->document);
	annot = find_annotation_with_contents (list, "A sticky note");
	g_assert_nonnull (annot);
	markup = EV_ANNOTATION_MARKUP (annot);

	ev_annotation_set_contents (annot, "Changed note");
	ev_annotation_set_rgba (annot, &rgba);
	ev_annotation_markup_set_label (markup, "Changed label");
	ev_annotation_markup_set_opacity (markup, 0.5);
	ev_annotation_text_set_is_open (EV_ANNOTATION_TEXT (annot), TRUE);
	ev_annotation_text_set_icon (EV_ANNOTATION_TEXT (annot), EV_ANNOTATION_TEXT_ICON_HELP);
	ev_document_annotations_save_annotation (annots, annot,
						 EV_ANNOTATIONS_SAVE_CONTENTS |
						 EV_ANNOTATIONS_SAVE_COLOR |
						 EV_ANNOTATIONS_SAVE_LABEL |
						 EV_ANNOTATIONS_SAVE_OPACITY |
						 EV_ANNOTATIONS_SAVE_TEXT_IS_OPEN |
						 EV_ANNOTATIONS_SAVE_TEXT_ICON);
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	ev_mapping_list_unref (list);

	save_and_reload (fixture);

	list = get_features_annotations (fixture->document);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 1);
	annot = find_annotation_with_contents (list, "Changed note");
	g_assert_nonnull (annot);
	markup = EV_ANNOTATION_MARKUP (annot);
	g_assert_cmpstr (ev_annotation_markup_get_label (markup), ==, "Changed label");
	g_assert_cmpfloat_with_epsilon (ev_annotation_markup_get_opacity (markup), 0.5, 0.01);
	g_assert_true (ev_annotation_text_get_is_open (EV_ANNOTATION_TEXT (annot)));
	g_assert_cmpint (ev_annotation_text_get_icon (EV_ANNOTATION_TEXT (annot)), ==,
			 EV_ANNOTATION_TEXT_ICON_HELP);
	ev_annotation_get_rgba (annot, &got);
	g_assert_cmpfloat_with_epsilon (got.green, 1, 0.01);
	g_assert_cmpfloat_with_epsilon (got.red, 0, 0.01);
	ev_mapping_list_unref (list);
}

static void
test_pdf_remove_annotation (Fixture       *fixture,
			    gconstpointer  data)
{
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (fixture->document);
	EvMappingList *list;
	EvAnnotation *annot;

	list = get_features_annotations (fixture->document);
	annot = find_annotation_with_contents (list, "A sticky note");
	g_assert_nonnull (annot);

	ev_document_annotations_remove_annotation (annots, annot);
	g_assert_true (ev_document_annotations_document_is_modified (annots));
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 0);
	ev_mapping_list_unref (list);

	save_and_reload (fixture);

	if (!ev_test_document_is_sandboxed (fixture->document))
		g_test_expect_message (NULL, G_LOG_LEVEL_WARNING,
				       "Unimplemented annotation: POPPLER_ANNOT_SQUARE*");
	list = get_annotations (fixture->document, 0);
	g_test_assert_expected_messages ();
	g_assert_null (list);
}

static EvAnnotation *
add_note (EvDocument *document)
{
	EvPage *page = ev_document_get_page (document, 0);
	EvAnnotation *annot = ev_annotation_text_new (page);
	EvRectangle area = { 20, 100, 44, 124 };

	g_object_unref (page);
	ev_annotation_set_area (annot, &area);
	/* The document takes the reference */
	ev_document_annotations_add_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot, NULL);

	return annot;
}

#define assert_modified(document, annots, all) \
	G_STMT_START { \
		g_assert_cmpint (ev_document_annotations_document_is_modified (EV_DOCUMENT_ANNOTATIONS (document)), ==, annots); \
		g_assert_cmpint (ev_document_get_modified (document), ==, all); \
	} G_STMT_END

/* Issue #2019: adding an annotation and removing it left the document
 * modified */
static void
test_pdf_remove_unsaved_annotation (Fixture       *fixture,
				    gconstpointer  data)
{
	EvDocument *document = fixture->document;
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (document);
	EvAnnotation *annot;
	EvAnnotation *other;

	assert_modified (document, FALSE, FALSE);

	/* Editing it does not matter */
	annot = add_note (document);
	assert_modified (document, TRUE, TRUE);
	ev_annotation_set_contents (annot, "Edited");
	ev_document_annotations_save_annotation (annots, annot, EV_ANNOTATIONS_SAVE_CONTENTS);
	assert_modified (document, TRUE, TRUE);
	ev_document_annotations_remove_annotation (annots, annot);
	assert_modified (document, FALSE, FALSE);

	/* Until the last one is removed */
	annot = add_note (document);
	other = add_note (document);
	ev_document_annotations_remove_annotation (annots, annot);
	assert_modified (document, TRUE, TRUE);
	ev_document_annotations_remove_annotation (annots, other);
	assert_modified (document, FALSE, FALSE);
}

static void
test_pdf_remove_saved_annotation (Fixture       *fixture,
				  gconstpointer  data)
{
	EvDocument *document = fixture->document;
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (document);
	EvAnnotation *annot;
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) copy = NULL;
	g_autoptr(GFileIOStream) stream = NULL;
	g_autofree gchar *uri = NULL;

	/* A failed save changes nothing */
	annot = add_note (document);
	g_assert_false (ev_document_save (document, "file:///nonexistent/copy.pdf", &error));
	g_assert_nonnull (error);
	g_clear_error (&error);
	assert_modified (document, TRUE, TRUE);
	ev_document_annotations_remove_annotation (annots, annot);
	assert_modified (document, FALSE, FALSE);

	annot = add_note (document);
	copy = g_file_new_tmp ("test-ev-annotation-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	uri = g_file_get_uri (copy);
	g_assert_true (ev_document_save (document, uri, &error));
	g_assert_no_error (error);
	g_file_delete (copy, NULL, NULL);
	assert_modified (document, FALSE, FALSE);
	ev_document_annotations_remove_annotation (annots, annot);
	assert_modified (document, TRUE, TRUE);
}

/* The changes of a discarded save are unsaved again, also when the document
 * has changed in the meantime */
static void
test_pdf_discard_save (Fixture       *fixture,
		       gconstpointer  data)
{
	EvDocument *document = fixture->document;
	EvAnnotation *annot;
	g_autoptr(GError) error = NULL;
	g_autoptr(GFile) copy = NULL;
	g_autoptr(GFileIOStream) stream = NULL;
	g_autofree gchar *uri = NULL;

	copy = g_file_new_tmp ("test-ev-annotation-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	uri = g_file_get_uri (copy);

	/* There was nothing to save */
	g_assert_true (ev_document_save (document, uri, &error));
	g_assert_no_error (error);
	ev_document_discard_save (document);
	assert_modified (document, FALSE, FALSE);

	add_note (document);
	g_assert_true (ev_document_save (document, uri, &error));
	g_assert_no_error (error);
	assert_modified (document, FALSE, FALSE);
	annot = add_note (document);
	ev_document_discard_save (document);
	assert_modified (document, TRUE, TRUE);
	ev_document_annotations_remove_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot);
	assert_modified (document, TRUE, TRUE);

	g_file_delete (copy, NULL, NULL);
}

/* Removing a new annotation does not discard the other changes */
static void
test_pdf_remove_unsaved_annotation_keeps_changes (Fixture       *fixture,
						  gconstpointer  data)
{
	EvDocument *document = fixture->document;
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (document);
	EvDocumentForms *forms = EV_DOCUMENT_FORMS (document);
	EvMappingList *list;
	EvFormField *button = NULL;
	EvAnnotation *annot;
	EvPage *page;
	GList *l;

	page = ev_document_get_page (document, 0);
	list = ev_document_forms_get_form_fields (forms, page);
	g_object_unref (page);
	for (l = ev_mapping_list_get_list (list); l != NULL; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;

		if (EV_IS_FORM_FIELD_BUTTON (field))
			button = field;
	}
	g_assert_nonnull (button);
	ev_document_forms_form_field_button_set_state (forms, button, FALSE);
	assert_modified (document, FALSE, TRUE);
	ev_document_annotations_remove_annotation (annots, add_note (document));
	assert_modified (document, FALSE, TRUE);
	ev_mapping_list_unref (list);

	list = get_features_annotations (document);
	annot = find_annotation_with_contents (list, "A sticky note");
	g_assert_nonnull (annot);
	ev_annotation_set_contents (annot, "Edited");
	ev_document_annotations_save_annotation (annots, annot, EV_ANNOTATIONS_SAVE_CONTENTS);
	assert_modified (document, TRUE, TRUE);
	ev_document_annotations_remove_annotation (annots, add_note (document));
	assert_modified (document, TRUE, TRUE);
	ev_mapping_list_unref (list);
}

static void
test_pdf_highlight (Fixture       *fixture,
		    gconstpointer  data)
{
	EvDocumentAnnotations *annots = EV_DOCUMENT_ANNOTATIONS (fixture->document);
	EvMappingList *list;
	EvAnnotation *annot;
	EvPage *page;
	/* Around "Evince page one", drawn at the baseline y = 150 */
	EvRectangle area = { 15, 135, 120, 155 };
	EvRectangle got;
	GdkRGBA rgba = { 1, 1, 0, 1 };

	g_assert_null (get_annotations (fixture->document, 0));

	page = ev_document_get_page (fixture->document, 0);
	annot = ev_annotation_text_markup_highlight_new (page);
	g_object_unref (page);
	ev_annotation_set_area (annot, &area);
	ev_annotation_set_rgba (annot, &rgba);
	ev_document_annotations_add_annotation (annots, annot, NULL);

	/* The area shrinks to the bounding box of the selected text */
	ev_annotation_get_area (annot, &got);
	g_assert_cmpfloat (got.x1, >=, area.x1);
	g_assert_cmpfloat (got.x2, <=, area.x2);
	g_assert_cmpfloat (got.x1, <, got.x2);
	g_assert_cmpfloat (got.y1, <, got.y2);
	g_assert_cmpfloat (got.y2 - got.y1, <, area.y2 - area.y1 + 5);

	g_assert_cmpint (ev_document_annotations_over_markup (annots, annot,
							      (got.x1 + got.x2) / 2,
							      (got.y1 + got.y2) / 2),
			 ==, EV_ANNOTATION_OVER_MARKUP_YES);
	g_assert_cmpint (ev_document_annotations_over_markup (annots, annot, 190, 290),
			 ==, EV_ANNOTATION_OVER_MARKUP_NOT);

	save_and_reload (fixture);

	list = get_annotations (fixture->document, 0);
	g_assert_nonnull (list);
	g_assert_cmpuint (ev_mapping_list_length (list), ==, 1);
	annot = ((EvMapping *) ev_mapping_list_nth (list, 0))->data;
	g_assert_true (EV_IS_ANNOTATION_TEXT_MARKUP (annot));
	g_assert_cmpint (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot)),
			 ==, EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT);

	/* Changing the type replaces the poppler annotation */
	ev_annotation_text_markup_set_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot),
						   EV_ANNOTATION_TEXT_MARKUP_UNDERLINE);
	annots = EV_DOCUMENT_ANNOTATIONS (fixture->document);
	ev_document_annotations_save_annotation (annots, annot,
						 EV_ANNOTATIONS_SAVE_TEXT_MARKUP_TYPE);
	ev_mapping_list_unref (list);
	save_and_reload (fixture);

	list = get_annotations (fixture->document, 0);
	g_assert_nonnull (list);
	annot = ((EvMapping *) ev_mapping_list_nth (list, 0))->data;
	g_assert_cmpint (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot)),
			 ==, EV_ANNOTATION_TEXT_MARKUP_UNDERLINE);
	ev_mapping_list_unref (list);
}

static void
test_pdf_over_markup_not_markup (Fixture       *fixture,
				 gconstpointer  data)
{
	EvMappingList *list = get_features_annotations (fixture->document);
	EvAnnotation *annot = find_annotation_with_contents (list, "A sticky note");

	g_assert_cmpint (ev_document_annotations_over_markup (EV_DOCUMENT_ANNOTATIONS (fixture->document),
							      annot, 155, 35),
			 ==, EV_ANNOTATION_OVER_MARKUP_UNKNOWN);
	ev_mapping_list_unref (list);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libdocument/annotation/base", test_annotation_base);
	g_test_add_func ("/libdocument/annotation/color", test_annotation_color);
	g_test_add_func ("/libdocument/annotation/properties", test_annotation_properties);
	g_test_add_func ("/libdocument/annotation/markup", test_annotation_markup);
	g_test_add_func ("/libdocument/annotation/markup-defaults", test_annotation_markup_defaults);
	g_test_add_func ("/libdocument/annotation/text-markup", test_annotation_text_markup);
	g_test_add_func ("/libdocument/annotation/attachment", test_annotation_attachment);
	g_test_add_func ("/libdocument/attachment/attachment", test_attachment);

#if EV_TEST_HAVE_PDF
	g_test_add ("/libdocument/pdf/annotations/add", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_add_annotation, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/modify", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_modify_annotation, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/remove", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_remove_annotation, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/remove-unsaved", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_remove_unsaved_annotation, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/remove-saved", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_remove_saved_annotation, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/discard-save", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_discard_save, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/remove-unsaved-keeps-changes", Fixture, "test-features.pdf",
		    fixture_set_up, test_pdf_remove_unsaved_annotation_keeps_changes, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/highlight", Fixture, "shapes.pdf",
		    fixture_set_up, test_pdf_highlight, fixture_tear_down);
	g_test_add ("/libdocument/pdf/annotations/over-markup-not-markup", Fixture,
		    "test-features.pdf", fixture_set_up, test_pdf_over_markup_not_markup,
		    fixture_tear_down);
#endif

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
