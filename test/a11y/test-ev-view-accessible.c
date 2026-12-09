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

#include <evince-view.h>

typedef struct {
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *window;
	GtkWidget       *view;
} Fixture;

typedef gboolean (* Predicate) (gpointer data);

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

static gboolean
wait_for (Predicate predicate,
	  gpointer  data)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!predicate (data)) {
		if (timed_out)
			return FALSE;
		g_main_context_iteration (NULL, TRUE);
	}
	g_source_remove (timeout_id);

	return TRUE;
}

static void
process_events (void)
{
	gint i;

	for (i = 0; i < 20; i++) {
		while (gtk_events_pending ())
			gtk_main_iteration ();
		ev_job_scheduler_wait ();
	}
	while (gtk_events_pending ())
		gtk_main_iteration ();
}

static EvDocument *
load_document (const gchar *dir,
	       const gchar *filename)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	EvDocument *document;

	path = g_test_build_filename (G_TEST_DIST, dir, filename, NULL);
	uri = g_filename_to_uri (path, NULL, NULL);
	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);

	return document;
}

static AtkObject *
ref_page (Fixture *fixture,
	  gint     index)
{
	return atk_object_ref_accessible_child (gtk_widget_get_accessible (fixture->view), index);
}

static gboolean
has_children (gpointer data)
{
	return atk_object_get_n_accessible_children (data) > 0;
}

static gboolean
fixture_setup (Fixture     *fixture,
	       const gchar *dir,
	       const gchar *filename)
{
	GtkWidget *scrolled_window;
	AtkObject *page;
	gboolean   loaded;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return FALSE;
	}

	fixture->document = load_document (dir, filename);
	fixture->model = ev_document_model_new_with_document (fixture->document);
	fixture->window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size (GTK_WINDOW (fixture->window), 600, 800);
	scrolled_window = gtk_scrolled_window_new (NULL, NULL);
	fixture->view = ev_view_new ();
	ev_view_set_model (EV_VIEW (fixture->view), fixture->model);
	gtk_container_add (GTK_CONTAINER (scrolled_window), fixture->view);
	gtk_container_add (GTK_CONTAINER (fixture->window), scrolled_window);
	gtk_widget_show_all (fixture->window);

	page = ref_page (fixture, 0);
	loaded = wait_for (has_children, page);
	g_object_unref (page);
	g_assert_true (loaded);

	return TRUE;
}

static void
fixture_teardown (Fixture *fixture)
{
	if (fixture->window)
		gtk_widget_destroy (fixture->window);
	process_events ();
	g_clear_object (&fixture->model);
	g_clear_object (&fixture->document);
}

/* Returns the first descendant of @accessible with @role, or NULL */
static AtkObject *
ref_descendant_by_role (AtkObject *accessible,
			AtkRole    role)
{
	gint i, n;

	n = atk_object_get_n_accessible_children (accessible);
	for (i = 0; i < n; i++) {
		AtkObject *child = atk_object_ref_accessible_child (accessible, i);
		AtkObject *found;

		if (child == NULL)
			continue;
		if (atk_object_get_role (child) == role)
			return child;

		found = ref_descendant_by_role (child, role);
		g_object_unref (child);
		if (found)
			return found;
	}

	return NULL;
}

static void
collect_descendants (AtkObject *accessible,
		     GPtrArray *descendants)
{
	gint i, n;

	n = atk_object_get_n_accessible_children (accessible);
	for (i = 0; i < n; i++) {
		AtkObject *child = atk_object_ref_accessible_child (accessible, i);

		if (child == NULL)
			continue;
		collect_descendants (child, descendants);
		g_ptr_array_add (descendants, child);
	}
}

static void
test_annotation_name (void)
{
	Fixture     fixture = { 0, };
	AtkObject  *page;
	AtkObject  *annot;
	const gchar *name;

	if (!fixture_setup (&fixture, "../data", "test-features.pdf"))
		return;

	page = ref_page (&fixture, 0);
	annot = ref_descendant_by_role (page, ATK_ROLE_COMMENT);
	g_assert_nonnull (annot);

	/* The name returned earlier stays valid */
	name = atk_object_get_name (annot);
	g_assert_nonnull (name);
	g_assert_cmpstr (atk_object_get_name (annot), ==, name);

	g_object_unref (annot);
	g_object_unref (page);
	fixture_teardown (&fixture);
}

static EvAnnotation *
get_text_annotation (EvDocument *document,
		     gint        index)
{
	EvAnnotation  *annot = NULL;
	EvMappingList *mappings;
	EvPage        *page;
	GList         *l;

	page = ev_document_get_page (document, index);
	mappings = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	g_object_unref (page);

	for (l = ev_mapping_list_get_list (mappings); l; l = l->next) {
		EvMapping *mapping = l->data;

		if (EV_IS_ANNOTATION_TEXT (mapping->data))
			annot = mapping->data;
	}
	g_assert_nonnull (annot);
	g_object_ref (annot);
	ev_mapping_list_unref (mappings);

	return annot;
}

static gboolean
has_no_comment (gpointer data)
{
	AtkObject *comment = ref_descendant_by_role (data, ATK_ROLE_COMMENT);

	if (comment == NULL)
		return TRUE;
	g_object_unref (comment);

	return FALSE;
}

/* The accessible of an annotation that was removed goes away, and its
 * action does nothing */
static void
test_annotation_removed (void)
{
	Fixture       fixture = { 0, };
	EvAnnotation *annot;
	AtkObject    *page;
	AtkObject    *accessible;

	if (!fixture_setup (&fixture, "../data", "test-features.pdf"))
		return;

	page = ref_page (&fixture, 0);
	accessible = ref_descendant_by_role (page, ATK_ROLE_COMMENT);
	g_assert_nonnull (accessible);
	g_assert_cmpint (atk_action_get_n_actions (ATK_ACTION (accessible)), ==, 1);

	annot = get_text_annotation (fixture.document, 0);
	ev_view_remove_annotation (EV_VIEW (fixture.view), annot);
	g_object_unref (annot);

	g_assert_false (atk_action_do_action (ATK_ACTION (accessible), 0));
	g_assert_true (wait_for (has_no_comment, page));

	g_object_unref (accessible);
	g_object_unref (page);
	fixture_teardown (&fixture);
}

static AtkObject *
ref_text_field (AtkObject   *page,
		const gchar *text)
{
	GPtrArray *descendants = g_ptr_array_new_with_free_func (g_object_unref);
	AtkObject *found = NULL;
	guint      i;

	collect_descendants (page, descendants);
	for (i = 0; i < descendants->len && !found; i++) {
		AtkObject *child = g_ptr_array_index (descendants, i);
		g_autofree gchar *child_text = NULL;

		if (!g_str_equal (G_OBJECT_TYPE_NAME (child), "EvFormFieldTextAccessible"))
			continue;

		child_text = atk_text_get_text (ATK_TEXT (child), 0, -1);
		if (g_strcmp0 (child_text, text) == 0)
			found = g_object_ref (child);
	}
	g_ptr_array_unref (descendants);

	return found;
}

static EvLinkAction *
get_reset_form_action (EvDocument *document)
{
	EvLinkAction  *action = NULL;
	EvMappingList *mappings;
	EvPage        *page;
	GList         *l;

	page = ev_document_get_page (document, 0);
	mappings = ev_document_forms_get_form_fields (EV_DOCUMENT_FORMS (document), page);
	g_object_unref (page);

	for (l = ev_mapping_list_get_list (mappings); l; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;
		EvLinkAction *link_action;

		if (!field->activation_link)
			continue;

		link_action = ev_link_get_action (field->activation_link);
		if (ev_link_action_get_action_type (link_action) == EV_LINK_ACTION_TYPE_RESET_FORM)
			action = g_object_ref (link_action);
	}
	ev_mapping_list_unref (mappings);
	g_assert_nonnull (action);

	return action;
}

/* The text of a field follows the document after a ResetForm action */
static void
test_form_field_text_reset (void)
{
	Fixture       fixture = { 0, };
	EvLinkAction *action;
	AtkObject    *page;
	AtkObject    *field;
	gchar        *text;

	if (!fixture_setup (&fixture, "../data", "test-more.pdf"))
		return;

	page = ref_page (&fixture, 0);
	field = ref_text_field (page, "Hello");
	g_assert_nonnull (field);

	action = get_reset_form_action (fixture.document);
	ev_document_forms_reset_form (EV_DOCUMENT_FORMS (fixture.document), action);
	ev_view_reload (EV_VIEW (fixture.view));
	g_object_unref (action);

	text = atk_text_get_text (ATK_TEXT (field), 0, -1);
	g_assert_cmpstr (text, ==, "");
	g_free (text);
	g_assert_cmpint (atk_text_get_character_count (ATK_TEXT (field)), ==, 0);

	g_object_unref (field);
	g_object_unref (page);
	fixture_teardown (&fixture);
}

static void
set_comment_text (EvDocument  *document,
		  const gchar *text)
{
	EvMappingList *mappings;
	EvPage        *page;
	GList         *l;

	page = ev_document_get_page (document, 0);
	mappings = ev_document_forms_get_form_fields (EV_DOCUMENT_FORMS (document), page);
	g_object_unref (page);

	for (l = ev_mapping_list_get_list (mappings); l; l = l->next) {
		EvFormField *field = ((EvMapping *) l->data)->data;

		if (EV_IS_FORM_FIELD_TEXT (field) &&
		    EV_FORM_FIELD_TEXT (field)->type == EV_FORM_FIELD_TEXT_MULTILINE)
			ev_document_forms_form_field_text_set_text (EV_DOCUMENT_FORMS (document),
								    field, text);
	}
	ev_mapping_list_unref (mappings);
}

static void
assert_word_at_offset (AtkObject   *field,
		       gint         offset,
		       const gchar *word,
		       gint         start,
		       gint         end)
{
	gchar *string;
	gint   start_offset, end_offset;

	string = atk_text_get_string_at_offset (ATK_TEXT (field), offset,
						ATK_TEXT_GRANULARITY_WORD,
						&start_offset, &end_offset);
	g_assert_cmpstr (string, ==, word);
	g_assert_cmpint (start_offset, ==, start);
	g_assert_cmpint (end_offset, ==, end);
	g_free (string);
}

/* A word goes from its start to the start of the next one */
static void
test_form_field_text_words (void)
{
	Fixture    fixture = { 0, };
	AtkObject *page;
	AtkObject *field;

	if (!fixture_setup (&fixture, "../data", "test-more.pdf"))
		return;

	page = ref_page (&fixture, 0);
	field = ref_text_field (page, "Hello");
	g_assert_nonnull (field);

	set_comment_text (fixture.document, "one two three");
	assert_word_at_offset (field, 0, "one ", 0, 4);
	assert_word_at_offset (field, 3, "one ", 0, 4);
	assert_word_at_offset (field, 4, "two ", 4, 8);
	assert_word_at_offset (field, 9, "three", 8, 13);

	g_object_unref (field);
	g_object_unref (page);
	fixture_teardown (&fixture);
}

static gboolean
is_checked (gpointer data)
{
	AtkStateSet *states = atk_object_ref_state_set (data);
	gboolean     checked;

	checked = atk_state_set_contains_state (states, ATK_STATE_CHECKED);
	g_object_unref (states);

	return checked;
}

static gboolean
is_not_checked (gpointer data)
{
	return !is_checked (data);
}

/* Actions run in an idle, so that the screen reader asking for them is
 * not blocked */
static void
test_form_field_action_idle (void)
{
	Fixture    fixture = { 0, };
	AtkObject *page;
	AtkObject *check_box;

	if (!fixture_setup (&fixture, "../data", "test-features.pdf"))
		return;

	page = ref_page (&fixture, 0);
	check_box = ref_descendant_by_role (page, ATK_ROLE_CHECK_BOX);
	g_assert_nonnull (check_box);
	g_assert_true (is_checked (check_box));

	g_assert_true (atk_action_do_action (ATK_ACTION (check_box), 0));
	g_assert_true (is_checked (check_box));
	g_assert_true (wait_for (is_not_checked, check_box));

	g_object_unref (check_box);
	g_object_unref (page);
	fixture_teardown (&fixture);
}

static gboolean
has_paragraph (gpointer data)
{
	AtkObject *paragraph = ref_descendant_by_role (data, ATK_ROLE_PARAGRAPH);

	if (paragraph == NULL)
		return FALSE;
	g_object_unref (paragraph);

	return TRUE;
}

/* The structure is loaded in a thread after the other children */
static void
wait_for_structure (Fixture *fixture)
{
	AtkObject *page = ref_page (fixture, 0);

	g_assert_true (wait_for (has_paragraph, page));
	g_object_unref (page);
}

static AtkObject *
ref_text_by_role (AtkObject   *page,
		  AtkRole      role,
		  const gchar *text)
{
	GPtrArray *descendants = g_ptr_array_new_with_free_func (g_object_unref);
	AtkObject *found = NULL;
	guint      i;

	collect_descendants (page, descendants);
	for (i = 0; i < descendants->len && !found; i++) {
		AtkObject *child = g_ptr_array_index (descendants, i);
		gchar     *child_text;

		if (atk_object_get_role (child) != role || !ATK_IS_TEXT (child))
			continue;

		child_text = atk_text_get_text (ATK_TEXT (child), 0, -1);
		if (g_strcmp0 (child_text, text) == 0)
			found = g_object_ref (child);
		g_free (child_text);
	}
	g_ptr_array_unref (descendants);

	return found;
}

static void
get_heading_size (AtkObject *page,
		  gint      *width,
		  gint      *height)
{
	AtkObject *heading = ref_descendant_by_role (page, ATK_ROLE_HEADING);
	gint       x, y;

	g_assert_nonnull (heading);
	atk_component_get_extents (ATK_COMPONENT (heading), &x, &y, width, height,
				   ATK_XY_WINDOW);
	g_object_unref (heading);
}

/* The extents of structure elements follow the zoom and the rotation */
static void
test_structure_extents (void)
{
	Fixture    fixture = { 0, };
	AtkObject *page;
	gint       width, height, zoomed_width, zoomed_height;

	if (!fixture_setup (&fixture, "data", "tagged.pdf"))
		return;
	wait_for_structure (&fixture);

	ev_document_model_set_sizing_mode (fixture.model, EV_SIZING_FREE);
	ev_document_model_set_scale (fixture.model, 1.);
	process_events ();
	page = ref_page (&fixture, 0);
	get_heading_size (page, &width, &height);
	g_assert_cmpint (width, >, height);

	ev_document_model_set_scale (fixture.model, 2.);
	process_events ();
	get_heading_size (page, &zoomed_width, &zoomed_height);
	g_assert_cmpint (ABS (zoomed_width - 2 * width), <=, 2);
	g_assert_cmpint (ABS (zoomed_height - 2 * height), <=, 2);

	ev_document_model_set_rotation (fixture.model, 90);
	process_events ();
	get_heading_size (page, &zoomed_width, &zoomed_height);
	g_assert_cmpint (ABS (zoomed_height - 2 * width), <=, 2);
	g_assert_cmpint (ABS (zoomed_width - 2 * height), <=, 2);

	g_object_unref (page);
	fixture_teardown (&fixture);
}

/* The text of a paragraph with an inline figure, and the text of an
 * element without a role, are exposed */
static void
test_structure_text (void)
{
	Fixture    fixture = { 0, };
	AtkObject *page;
	AtkObject *accessible;
	AtkObject *figure;

	if (!fixture_setup (&fixture, "data", "tagged-order.pdf"))
		return;
	wait_for_structure (&fixture);

	page = ref_page (&fixture, 0);
	accessible = ref_text_by_role (page, ATK_ROLE_PARAGRAPH, "Inline\nimage");
	g_assert_nonnull (accessible);
	figure = ref_descendant_by_role (accessible, ATK_ROLE_IMAGE);
	g_assert_nonnull (figure);
	g_assert_cmpstr (atk_object_get_name (figure), ==, "Icon");
	g_object_unref (figure);
	g_object_unref (accessible);

	accessible = ref_text_by_role (page, ATK_ROLE_SECTION, "Loose text");
	g_assert_nonnull (accessible);
	g_object_unref (accessible);

	g_object_unref (page);
	fixture_teardown (&fixture);
}

static void
query_accessible (AtkObject *accessible)
{
	AtkStateSet *states;
	gint         x, y, width, height;
	gint         start, end;

	states = atk_object_ref_state_set (accessible);
	g_assert_true (atk_state_set_contains_state (states, ATK_STATE_DEFUNCT));
	g_object_unref (states);
	atk_object_get_name (accessible);
	atk_object_get_parent (accessible);
	atk_object_get_index_in_parent (accessible);

	if (ATK_IS_COMPONENT (accessible))
		atk_component_get_extents (ATK_COMPONENT (accessible), &x, &y,
					   &width, &height, ATK_XY_WINDOW);
	if (ATK_IS_IMAGE (accessible))
		atk_image_get_image_size (ATK_IMAGE (accessible), &width, &height);
	if (ATK_IS_TEXT (accessible)) {
		AtkText *text = ATK_TEXT (accessible);
		gchar   *string;

		/* What is left of the text is consistent */
		string = atk_text_get_text (text, 0, -1);
		g_assert_nonnull (string);
		g_assert_cmpint (g_utf8_strlen (string, -1), ==,
				 atk_text_get_character_count (text));
		g_free (string);
		atk_text_get_character_at_offset (text, 0);
		atk_text_get_caret_offset (text);
		atk_text_set_caret_offset (text, 0);
		g_free (atk_text_get_string_at_offset (text, 0, ATK_TEXT_GRANULARITY_WORD,
						       &start, &end));
		atk_text_get_character_extents (text, 0, &x, &y, &width, &height,
						ATK_XY_WINDOW);
		atk_text_get_offset_at_point (text, 10, 10, ATK_XY_WINDOW);
		atk_attribute_set_free (atk_text_get_run_attributes (text, 0, &start, &end));
		atk_attribute_set_free (atk_text_get_default_attributes (text));
	}
	if (ATK_IS_ACTION (accessible))
		atk_action_do_action (ATK_ACTION (accessible), 0);
}

/* A screen reader can keep the accessibles of a page after the document
 * changes, and the page is gone, or after the view is gone */
static void
check_accessibles_outlive_page (const gchar *dir,
				const gchar *filename,
				const gchar *type_prefix,
				gboolean     destroy_view)
{
	Fixture     fixture = { 0, };
	EvDocument *other;
	AtkObject  *view_accessible = NULL;
	AtkObject  *page;
	GPtrArray  *descendants;
	GPtrArray  *kept;
	guint       i;

	if (!fixture_setup (&fixture, dir, filename))
		return;
	if (g_str_equal (type_prefix, "EvStructure"))
		wait_for_structure (&fixture);

	page = ref_page (&fixture, 0);
	descendants = g_ptr_array_new_with_free_func (g_object_unref);
	collect_descendants (page, descendants);

	kept = g_ptr_array_new_with_free_func (g_object_unref);
	for (i = 0; i < descendants->len; i++) {
		AtkObject *child = g_ptr_array_index (descendants, i);

		if (g_str_has_prefix (G_OBJECT_TYPE_NAME (child), type_prefix))
			g_ptr_array_add (kept, g_object_ref (child));
	}
	g_ptr_array_unref (descendants);
	g_assert_cmpuint (kept->len, >, 0);

	/* The page keeps a raw pointer to the view accessible */
	if (destroy_view) {
		view_accessible = g_object_ref (gtk_widget_get_accessible (fixture.view));
		g_clear_pointer (&fixture.window, gtk_widget_destroy);
	} else {
		g_clear_object (&page);
		other = load_document ("data", "untagged.pdf");
		ev_document_model_set_document (fixture.model, other);
		g_object_unref (other);
	}
	process_events ();

	for (i = 0; i < kept->len; i++)
		query_accessible (g_ptr_array_index (kept, i));

	g_ptr_array_unref (kept);
	g_clear_object (&page);
	g_clear_object (&view_accessible);
	fixture_teardown (&fixture);
}

static void
test_structure_outlives_page (void)
{
	check_accessibles_outlive_page ("data", "tagged.pdf", "EvStructure", FALSE);
}

static void
test_structure_outlives_view (void)
{
	check_accessibles_outlive_page ("data", "tagged.pdf", "EvStructure", TRUE);
}

static void
test_annotation_outlives_page (void)
{
	check_accessibles_outlive_page ("../data", "test-features.pdf", "EvAnnotation", FALSE);
}

static void
test_annotation_outlives_view (void)
{
	check_accessibles_outlive_page ("../data", "test-features.pdf", "EvAnnotation", TRUE);
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);
	/* test-features.pdf has a square annotation, and the PDF backend
	 * warns about it in a thread */
	g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libview/accessible/annotation-name", test_annotation_name);
	g_test_add_func ("/libview/accessible/annotation-removed", test_annotation_removed);
	g_test_add_func ("/libview/accessible/annotation-outlives-page",
			 test_annotation_outlives_page);
	g_test_add_func ("/libview/accessible/annotation-outlives-view",
			 test_annotation_outlives_view);
	g_test_add_func ("/libview/accessible/form-field-action-idle",
			 test_form_field_action_idle);
	g_test_add_func ("/libview/accessible/form-field-text-reset",
			 test_form_field_text_reset);
	g_test_add_func ("/libview/accessible/form-field-text-words",
			 test_form_field_text_words);
	g_test_add_func ("/libview/accessible/structure-extents", test_structure_extents);
	g_test_add_func ("/libview/accessible/structure-text", test_structure_text);
	g_test_add_func ("/libview/accessible/structure-outlives-page",
			 test_structure_outlives_page);
	g_test_add_func ("/libview/accessible/structure-outlives-view",
			 test_structure_outlives_view);

	return g_test_run ();
}
