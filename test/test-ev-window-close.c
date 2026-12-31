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

#include <config.h>

#include <adwaita.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#if GTKUNIXPRINT_ENABLED
#include <gtk/gtkunixprint.h>
#endif

#include "ev-application.h"
#include "ev-document-factory.h"
#include "ev-document-images.h"
#include "ev-file-helpers.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-message-area.h"
#include "ev-page-action-widget.h"
#include "ev-progress-message-area.h"
#include "ev-test-utils.h"
#include "ev-sidebar.h"
#include "ev-sidebar-annotations.h"
#include "ev-sidebar-links.h"
#include "ev-sidebar-page.h"
#include "ev-sidebar-thumbnails.h"
#include "ev-toolbar.h"
#include "ev-view.h"
#include "ev-window.h"

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

static void
run_main_loop (guint ms)
{
	gboolean timed_out = FALSE;

	g_timeout_add (ms, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
}

/* The window starts reading or copying the file in the background; it was
 * freed under those operations when closed before they finished */
static void
test_window_close_while_loading (gconstpointer data)
{
	const gchar *uri = data;
	EvWindow    *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	/* GIO's resources have no edit name, which the window asks for */
	if (g_str_has_prefix (uri, "resource:")) {
		g_test_expect_message ("GLib-GIO", G_LOG_LEVEL_CRITICAL,
				       "*standard::edit-name*");
		g_test_expect_message ("GLib-GIO", G_LOG_LEVEL_CRITICAL,
				       "*g_file_info_get_edit_name*");
	}

	window = ev_window_new ();
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_destroy (GTK_WINDOW (window));

	run_main_loop (1000);
	g_test_assert_expected_messages ();
}

static void
test_window_close_destroys_help_overlay (void)
{
	EvWindow  *window;
	GtkWidget *overlay;
	GtkWidget *content;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_window_new ();
	overlay = GTK_WIDGET (gtk_application_window_get_help_overlay (GTK_APPLICATION_WINDOW (window)));
	g_assert_nonnull (overlay);
	content = gtk_window_get_child (GTK_WINDOW (overlay));
	g_assert_nonnull (content);

	g_object_add_weak_pointer (G_OBJECT (overlay), (gpointer *) &overlay);
	g_object_add_weak_pointer (G_OBJECT (content), (gpointer *) &content);

	gtk_window_destroy (GTK_WINDOW (window));
	run_main_loop (500);

	g_assert_null (overlay);
	g_assert_null (content);
}

/* The menu shows whether the pages are in the dual layout */
static void
test_window_dual_page_state (void)
{
	EvWindow  *window;
	GSettings *settings, *default_settings;
	GVariant  *state;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	settings = g_settings_new ("org.gnome.Evince");
	default_settings = g_settings_get_child (settings, "default");
	g_settings_set_boolean (default_settings, "dual-page", TRUE);

	window = ev_window_new ();
	state = g_action_group_get_action_state (G_ACTION_GROUP (window), "dual-page");
	g_assert_true (g_variant_get_boolean (state));
	g_variant_unref (state);

	gtk_window_destroy (GTK_WINDOW (window));
	g_settings_reset (default_settings, "dual-page");
	g_object_unref (default_settings);
	g_object_unref (settings);
	run_main_loop (100);
}

/* Loading a document and rotating it reload the thumbnails, which
 * refreshes them from an idle source. It ran on the sidebar freed
 * before that */
static void
test_thumbnails_destroy_with_pending_idle (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *sidebar;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	model = ev_document_model_new ();

	sidebar = g_object_ref_sink (ev_sidebar_thumbnails_new ());
	ev_sidebar_page_set_model (EV_SIDEBAR_PAGE (sidebar), model);
	ev_document_model_set_document (model, document);
	ev_document_model_set_rotation (model, 90);

	g_object_unref (sidebar);
	g_object_unref (model);
	g_object_unref (document);

	run_main_loop (100);
}

static GtkWidget *
find_widget_of_type (GtkWidget *widget,
		     GType      type)
{
	GtkWidget *child;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *found = find_widget_of_type (child, type);

		if (found != NULL)
			return found;
	}

	return NULL;
}

static GtkWidget *
find_form_field (GtkWidget *view,
		 GType      type)
{
	GtkWidget *field = gtk_widget_get_first_child (view);

	while (field != NULL && !G_TYPE_CHECK_INSTANCE_TYPE (field, type))
		field = gtk_widget_get_next_sibling (field);

	return field;
}

/* Focusing a text or choice field adds a widget to the view. The fields
 * are loaded in a thread, so keep trying */
static GtkWidget *
focus_form_field (GtkWidget *view,
		  GType      type)
{
	GtkWidget *field = NULL;

	ev_test_wait_until (gtk_widget_child_focus (view, GTK_DIR_TAB_FORWARD) &&
			    (field = find_form_field (view, type)) != NULL);
	g_assert_nonnull (field);

	return field;
}

static GtkWindow *
find_dialog (EvWindow *window)
{
	GListModel *toplevels = gtk_window_get_toplevels ();
	guint       i;

	for (i = 0; i < g_list_model_get_n_items (toplevels); i++) {
		g_autoptr(GtkWindow) toplevel = g_list_model_get_item (toplevels, i);

		if (GTK_IS_DIALOG (toplevel) &&
		    gtk_window_get_transient_for (toplevel) == GTK_WINDOW (window))
			return toplevel;
	}

	return NULL;
}

static AdwAlertDialog *
find_alert_dialog (EvWindow *window)
{
	AdwDialog *dialog = adw_application_window_get_visible_dialog (ADW_APPLICATION_WINDOW (window));

	return ADW_IS_ALERT_DIALOG (dialog) ? ADW_ALERT_DIALOG (dialog) : NULL;
}

static GtkWidget *
find_button (GtkWidget   *widget,
	     const gchar *label)
{
	GtkWidget *child;
	GtkWidget *button = NULL;

	if (GTK_IS_BUTTON (widget) &&
	    g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && button == NULL;
	     child = gtk_widget_get_next_sibling (child))
		button = find_button (child, label);

	return button;
}

/* Clicks the button of a response, as the user does */
static void
respond (EvWindow    *window,
	 const gchar *response)
{
	AdwAlertDialog *dialog = find_alert_dialog (window);
	GtkWidget      *button;

	g_assert_nonnull (dialog);
	button = find_button (GTK_WIDGET (dialog),
			      adw_alert_dialog_get_response_label (dialog, response));
	g_assert_nonnull (button);
	g_assert_true (gtk_widget_is_sensitive (button));
	g_signal_emit_by_name (button, "clicked");
}

/* The view gets the focus once the document is loaded */
static GtkWidget *
wait_for_view (EvWindow *window)
{
	GtkWidget *view = find_widget_of_type (GTK_WIDGET (window), EV_TYPE_VIEW);

	g_assert_nonnull (view);
	gtk_window_set_focus (GTK_WINDOW (window), NULL);
	ev_test_wait_until (gtk_window_get_focus (GTK_WINDOW (window)) == view);
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (window)) == view);

	return view;
}

static void
cancel_file_dialog (EvWindow *window)
{
	ev_test_wait_for_file_dialog (GTK_WIDGET (find_dialog (window)));
	gtk_dialog_response (GTK_DIALOG (find_dialog (window)), GTK_RESPONSE_CANCEL);
	ev_test_wait_until (find_dialog (window) == NULL);
	run_main_loop (200);
	g_assert_null (find_dialog (window));
}

/* GTK 4 cannot synthesize events: emit the signal of the controller */
static gboolean
press_key (GtkWidget *widget,
	   guint      keyval)
{
	g_autoptr(GListModel) controllers = gtk_widget_observe_controllers (widget);
	gboolean              handled = FALSE;
	guint                 i;

	for (i = 0; i < g_list_model_get_n_items (controllers) && !handled; i++) {
		g_autoptr(GtkEventController) controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_EVENT_CONTROLLER_KEY (controller))
			g_signal_emit_by_name (controller, "key-pressed", keyval, 0, 0, &handled);
	}

	return handled;
}

typedef struct {
	const gchar *filename;
	GType      (*get_type) (void);
} FormFieldTest;

/* Issue #1474: a form field is saved when it loses the focus, so closing
 * the window while editing it lost the edit without asking */
static void
test_window_close_editing_form_field (gconstpointer data)
{
	const FormFieldTest *test = data;
	EvWindow         *window;
	GtkWidget        *view;
	GtkWidget        *field;
	GtkWidget        *focus;
	GtkTextBuffer    *buffer = NULL;
	GtkTextIter       caret;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri (test->filename);
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	view = wait_for_view (window);
	field = focus_form_field (view, test->get_type ());
	focus = gtk_window_get_focus (GTK_WINDOW (window));
	g_assert_true (focus == field || gtk_widget_is_ancestor (focus, field));

	/* Leave the caret after the "E" */
	if (GTK_IS_TEXT_VIEW (focus)) {
		buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (focus));
		gtk_text_buffer_set_text (buffer, "Edited", -1);
		gtk_text_buffer_get_iter_at_offset (buffer, &caret, 1);
		gtk_text_buffer_place_cursor (buffer, &caret);
	} else if (GTK_IS_EDITABLE (focus)) {
		gtk_editable_set_text (GTK_EDITABLE (focus), "Edited");
		gtk_editable_set_position (GTK_EDITABLE (focus), 1);
	} else {
		/* As the Down key does, without opening the list */
		g_assert_true (press_key (field, GDK_KEY_Down));
	}

	g_action_group_activate_action (G_ACTION_GROUP (window), "close", NULL);

	g_assert_nonnull (window);

	/* After cancelling, the user can go on editing */
	respond (window, "cancel");
	ev_test_wait_until (find_alert_dialog (window) == NULL);
	run_main_loop (200);
	g_assert_nonnull (window);
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (window)) == focus);
	if (GTK_IS_TEXT_VIEW (focus)) {
		gtk_text_buffer_get_iter_at_mark (buffer, &caret,
						  gtk_text_buffer_get_insert (buffer));
		g_assert_cmpint (gtk_text_iter_get_offset (&caret), ==, 1);
		g_assert_false (gtk_text_buffer_get_has_selection (buffer));
	} else if (GTK_IS_EDITABLE (focus)) {
		g_assert_false (gtk_editable_get_selection_bounds (GTK_EDITABLE (focus),
								   NULL, NULL));
		g_assert_cmpint (gtk_editable_get_position (GTK_EDITABLE (focus)), ==, 1);
	}

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* The button of the window closed it without asking */
static void
test_window_close_button_editing_form_field (void)
{
	EvWindow         *window;
	GtkWidget        *entry;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri ("test-more.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));

	entry = focus_form_field (wait_for_view (window), GTK_TYPE_ENTRY);
	gtk_editable_set_text (GTK_EDITABLE (entry), "Edited");

	/* As the button does */
	gtk_window_close (GTK_WINDOW (window));
	g_assert_nonnull (window);

	respond (window, "discard");
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

static void
test_window_reload_editing_form_field (void)
{
	EvWindow         *window;
	GtkWidget        *entry;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri ("test-more.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));

	entry = focus_form_field (wait_for_view (window), GTK_TYPE_ENTRY);
	g_object_add_weak_pointer (G_OBJECT (entry), (gpointer *) &entry);
	gtk_editable_set_text (GTK_EDITABLE (entry), "Edited");

	g_action_group_activate_action (G_ACTION_GROUP (window), "reload", NULL);
	respond (window, "cancel");
	ev_test_wait_until (find_alert_dialog (window) == NULL);
	run_main_loop (200);
	g_assert_nonnull (entry);

	/* The fields of the old document are removed */
	g_action_group_activate_action (G_ACTION_GROUP (window), "reload", NULL);
	respond (window, "reload");
	ev_test_wait_until (entry == NULL);
	g_assert_null (entry);
	g_assert_nonnull (window);

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

static GtkWidget *
open_password_dialog (EvWindow *window)
{
	g_autofree gchar *uri = ev_test_get_uri ("test-password.pdf");
	GtkWidget        *entry;

	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	ev_test_wait_until (find_alert_dialog (window) != NULL);
	g_assert_nonnull (find_alert_dialog (window));
	g_assert_false (adw_alert_dialog_get_response_enabled (find_alert_dialog (window), "unlock"));
	entry = find_widget_of_type (GTK_WIDGET (find_alert_dialog (window)), GTK_TYPE_PASSWORD_ENTRY);
	g_assert_nonnull (entry);

	return entry;
}

static void
test_window_password (void)
{
	EvWindow  *window;
	GtkWidget *entry;
	GtkWidget *focus;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	gtk_window_present (GTK_WINDOW (window));

	entry = open_password_dialog (window);
	ev_test_wait_until ((focus = gtk_window_get_focus (GTK_WINDOW (window))) != NULL &&
			    gtk_widget_is_ancestor (focus, entry));
	g_assert_true (gtk_widget_is_ancestor (focus, entry));

	/* A wrong password asks again */
	gtk_editable_set_text (GTK_EDITABLE (entry), "wrong");
	respond (window, "unlock");
	ev_test_wait_until (find_alert_dialog (window) != NULL &&
			    find_widget_of_type (GTK_WIDGET (find_alert_dialog (window)),
						 GTK_TYPE_PASSWORD_ENTRY) != entry);
	entry = find_widget_of_type (GTK_WIDGET (find_alert_dialog (window)), GTK_TYPE_PASSWORD_ENTRY);

	ev_test_wait_until (gtk_widget_get_mapped (entry));

	/* The Enter key unlocks the document */
	gtk_editable_set_text (GTK_EDITABLE (entry), "evince");
	g_signal_emit_by_name (gtk_editable_get_delegate (GTK_EDITABLE (entry)), "activate");
	ev_test_wait_until ((focus = gtk_window_get_focus (GTK_WINDOW (window))) != NULL &&
			    EV_IS_VIEW (focus));
	g_assert_true (EV_IS_VIEW (focus));
	g_assert_null (find_alert_dialog (window));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

static void
test_window_password_cancel (void)
{
	EvWindow *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	gtk_window_present (GTK_WINDOW (window));

	open_password_dialog (window);
	respond (window, "cancel");
	ev_test_wait_until (find_alert_dialog (window) == NULL);
	g_assert_null (find_alert_dialog (window));

	/* Closing the window with the question open */
	g_signal_emit_by_name (find_button (GTK_WIDGET (window), "_Unlock Document"), "clicked");
	g_assert_nonnull (find_alert_dialog (window));
	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* The saved copy lacked the edit too */
static void
test_window_save_as_editing_form_field (void)
{
	EvWindow         *window;
	EvFormField      *field;
	GtkWidget        *text_view;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri ("test-more.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));

	text_view = focus_form_field (wait_for_view (window), GTK_TYPE_TEXT_VIEW);
	field = g_object_get_data (G_OBJECT (text_view), "form-field");
	gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (text_view)),
				  "Edited", -1);
	g_assert_true (field->changed);
	g_action_group_activate_action (G_ACTION_GROUP (window), "save-as", NULL);
	g_assert_false (field->changed);
	g_assert_nonnull (find_dialog (window));
	cancel_file_dialog (window);

	/* The edit is already in the document, or this would not ask */
	g_action_group_activate_action (G_ACTION_GROUP (window), "close", NULL);
	g_assert_nonnull (find_alert_dialog (window));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* The dialog did not start in the folder of the document */
static void
test_window_save_as_folder (void)
{
	EvWindow         *window;
	GtkWindow        *dialog;
	g_autoptr(GFile)  file = NULL;
	g_autoptr(GFile)  parent = NULL;
	g_autoptr(GFile)  folder = NULL;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri ("shapes.pdf");
	file = g_file_new_for_uri (uri);
	parent = g_file_get_parent (file);
	if (ev_file_is_temp (file)) {
		g_test_skip ("The dialog does not suggest the temporary directory");
		return;
	}

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	g_action_group_activate_action (G_ACTION_GROUP (window), "save-as", NULL);
	dialog = find_dialog (window);
	g_assert_nonnull (dialog);
	ev_test_wait_until ((folder = gtk_file_chooser_get_current_folder (GTK_FILE_CHOOSER (dialog))) != NULL);
	g_assert_nonnull (folder);
	g_assert_cmpstr (g_file_peek_path (folder), ==, g_file_peek_path (parent));

	cancel_file_dialog (window);
	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* Issue #1978: the rows of the sidebar point to the annotations of the
 * document. They were kept after removing an annotation, until the new
 * ones were loaded, or for good when it was the last one */
static void
test_annotations_remove (void)
{
	EvDocument      *document;
	EvDocumentModel *model;
	EvPage          *page;
	EvMappingList   *annots;
	EvAnnotation    *annot;
	GtkWidget       *sidebar;
	GtkWidget       *list_box;
	GLogLevelFlags   fatal_mask;
	gboolean         timed_out = FALSE;
	guint            timeout_id;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	/* The square annotation of test-features.pdf is not implemented */
	fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	document = ev_test_load_document_or_fail ("test-features.pdf");
	model = ev_document_model_new ();
	sidebar = g_object_new (EV_TYPE_SIDEBAR_ANNOTATIONS,
				"document-model", model, NULL);
	g_object_ref_sink (sidebar);
	ev_document_model_set_document (model, document);

	list_box = find_widget_of_type (sidebar, GTK_TYPE_LIST_BOX);
	g_assert_nonnull (list_box);
	timeout_id = g_timeout_add_seconds (10, timeout_cb, &timed_out);
	while (!timed_out && gtk_list_box_get_row_at_index (GTK_LIST_BOX (list_box), 0) == NULL)
		g_main_context_iteration (NULL, TRUE);
	g_assert_false (timed_out);
	g_source_remove (timeout_id);

	/* The jobs of the sidebar use the document in a thread */
	ev_document_doc_mutex_lock ();
	page = ev_document_get_page (document, 0);
	annots = ev_document_annotations_get_annotations (EV_DOCUMENT_ANNOTATIONS (document), page);
	g_assert_cmpuint (ev_mapping_list_length (annots), ==, 1);
	annot = g_object_ref (ev_mapping_list_nth (annots, 0)->data);
	ev_document_annotations_remove_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot);
	ev_document_doc_mutex_unlock ();
	ev_sidebar_annotations_annot_removed (EV_SIDEBAR_ANNOTATIONS (sidebar));
	g_assert_null (gtk_list_box_get_row_at_index (GTK_LIST_BOX (list_box), 0));

	g_object_unref (annot);
	ev_mapping_list_unref (annots);
	g_object_unref (page);
	run_main_loop (200);
	g_object_unref (sidebar);
	g_object_unref (model);
	g_object_unref (document);

	g_log_set_always_fatal (fatal_mask);
}

static EvAnnotation *
add_note (EvDocument *document,
	  gint        index)
{
	EvPage       *page;
	EvAnnotation *annot;
	EvRectangle   area = { 20, 20, 44, 44 };

	/* The jobs of the window use the document in a thread */
	ev_document_doc_mutex_lock ();
	page = ev_document_get_page (document, index);
	annot = ev_annotation_text_new (page);
	g_object_unref (page);
	ev_annotation_set_area (annot, &area);
	/* The document takes the reference */
	ev_document_annotations_add_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot, NULL);
	ev_document_doc_mutex_unlock ();

	return annot;
}

/* Issue #2120: the rows of the pages show their labels */
static void
test_annotations_page_labels (void)
{
	const gchar     *expected[] = { "Page 6-131", "Page Año &lt;1&gt;" };
	EvDocument      *document;
	EvDocumentModel *model;
	GtkWidget       *sidebar;
	GtkListBox      *list_box;
	guint            i;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
	add_note (document, 0);
	add_note (document, 3);

	model = ev_document_model_new ();
	sidebar = g_object_new (EV_TYPE_SIDEBAR_ANNOTATIONS,
				"document-model", model, NULL);
	g_object_ref_sink (sidebar);
	ev_document_model_set_document (model, document);

	list_box = GTK_LIST_BOX (find_widget_of_type (sidebar, GTK_TYPE_LIST_BOX));
	ev_test_wait_until (gtk_list_box_get_row_at_index (list_box, 1) != NULL);

	for (i = 0; i < G_N_ELEMENTS (expected); i++) {
		GtkListBoxRow *row = gtk_list_box_get_row_at_index (list_box, i);

		/* The title is markup */
		g_assert_nonnull (row);
		g_assert_cmpstr (adw_preferences_row_get_title (ADW_PREFERENCES_ROW (row)), ==,
				 expected[i]);
	}

	g_object_unref (sidebar);
	g_object_unref (model);
	g_object_unref (document);
}

#define assert_title(title, expected) \
	G_STMT_START { \
		ev_test_wait_until (g_strcmp0 (adw_window_title_get_title (title), expected) == 0); \
		g_assert_cmpstr (adw_window_title_get_title (title), ==, expected); \
	} G_STMT_END

static void
remove_note (EvDocument   *document,
	     EvAnnotation *annot)
{
	ev_document_doc_mutex_lock ();
	ev_document_annotations_remove_annotation (EV_DOCUMENT_ANNOTATIONS (document), annot);
	ev_document_doc_mutex_unlock ();
}

/* The mark of a modified document stayed in the title when the document
 * was not modified any more */
static void
test_window_modified_title (void)
{
	EvDocument       *document;
	EvAnnotation     *annot;
	EvWindow         *window;
	EvJob            *job;
	AdwWindowTitle   *title;
	GtkWidget        *toolbar;
	GFile            *copy;
	GFileIOStream    *stream;
	GError           *error = NULL;
	g_autofree gchar *unmodified = NULL;
	g_autofree gchar *modified = NULL;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_document (window, document, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	toolbar = find_widget_of_type (GTK_WIDGET (window), EV_TYPE_TOOLBAR);
	title = ADW_WINDOW_TITLE (adw_header_bar_get_title_widget (ev_toolbar_get_header_bar (EV_TOOLBAR (toolbar))));
	unmodified = g_strdup (adw_window_title_get_title (title));
	modified = g_strconcat (unmodified, " •", NULL);

	annot = add_note (document, 0);
	assert_title (title, modified);
	remove_note (document, annot);
	assert_title (title, unmodified);

	/* The title is still updated after cancelling the close */
	annot = add_note (document, 0);
	assert_title (title, modified);
	g_action_group_activate_action (G_ACTION_GROUP (window), "close", NULL);
	respond (window, "cancel");
	remove_note (document, annot);
	assert_title (title, unmodified);

	/* The job saves the document in a thread */
	add_note (document, 0);
	assert_title (title, modified);
	copy = g_file_new_tmp ("test-ev-window-close-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	uri = g_file_get_uri (copy);
	job = ev_job_save_new (document, uri, ev_document_get_uri (document));
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_NONE);
	assert_title (title, unmodified);
	ev_test_wait_until (ev_job_is_finished (job));
	g_assert_false (ev_job_is_failed (job));
	g_object_unref (job);
	g_file_delete (copy, NULL, NULL);
	g_object_unref (stream);
	g_object_unref (copy);

	/* When it cannot be saved, closing still asks */
	add_note (document, 0);
	job = ev_job_save_new (document, "file:///nonexistent-evince-test-dir/a.pdf",
			       ev_document_get_uri (document));
	ev_job_scheduler_push_job (job, EV_JOB_PRIORITY_NONE);
	ev_test_wait_until (ev_job_is_finished (job));
	g_assert_true (ev_job_is_failed (job));
	g_object_unref (job);
	assert_title (title, modified);
	g_action_group_activate_action (G_ACTION_GROUP (window), "close", NULL);
	respond (window, "cancel");

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
	g_object_unref (document);
}

/* "Search in the Outline…", in the context menu of the outline, crashed */
static void
test_window_search_outline (void)
{
	EvWindow         *window;
	GtkWidget        *sidebar, *list_view, *popup, *entry, *results;
	GtkEditable      *editable;
	g_autofree gchar *uri = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri ("test-labels-outline.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	sidebar = find_widget_of_type (GTK_WIDGET (window), EV_TYPE_SIDEBAR_LINKS);
	list_view = find_widget_of_type (sidebar, GTK_TYPE_LIST_VIEW);
	popup = find_widget_of_type (sidebar, GTK_TYPE_POPOVER_MENU);
	entry = find_widget_of_type (find_widget_of_type (GTK_WIDGET (window), EV_TYPE_PAGE_ACTION_WIDGET),
				     GTK_TYPE_ENTRY);
	editable = GTK_EDITABLE (entry);
	results = find_widget_of_type (entry, GTK_TYPE_POPOVER);
	ev_test_wait_until (g_list_model_get_n_items (G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (list_view)))) > 0);

	g_assert_true (gtk_widget_activate_action (popup, "links.search-outline", NULL));
	g_assert_cmpstr (gtk_editable_get_text (editable), ==, "");
	gtk_editable_set_text (editable, "Chapter");
	g_assert_true (gtk_widget_get_visible (results));

	/* The search ends when the entry loses the focus */
	gtk_widget_grab_focus (find_widget_of_type (GTK_WIDGET (window), EV_TYPE_VIEW));
	ev_test_wait_until (!gtk_widget_get_visible (results));
	g_assert_false (gtk_widget_get_visible (results));
	g_assert_cmpstr (gtk_editable_get_text (editable), ==, "6-131");

	g_assert_true (gtk_widget_activate_action (popup, "links.search-outline", NULL));
	gtk_editable_set_text (editable, "Chapter");
	g_assert_true (gtk_widget_get_visible (results));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

static void
test_window_copy_image (void)
{
	EvWindow               *window;
	g_autofree gchar       *uri = NULL;
	g_autoptr (EvDocument)  document = NULL;
	g_autoptr (EvPage)      page = NULL;
	g_autoptr (GdkPixbuf)   pixbuf = NULL;
	g_autofree guchar      *pixels = NULL;
	EvMappingList          *images;
	GList                   items = { NULL, };
	GdkClipboard           *clipboard;
	GdkTexture             *texture;
	GValue                  value = G_VALUE_INIT;
	GError                 *error = NULL;
	guchar                 *expected;
	guint32                 pixel;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("test-more.pdf");
	ev_document_doc_mutex_lock ();
	page = ev_document_get_page (document, 0);
	images = ev_document_images_get_image_mapping (EV_DOCUMENT_IMAGES (document), page);
	items.data = ev_mapping_list_nth (images, 0)->data;
	pixbuf = ev_document_images_get_image (EV_DOCUMENT_IMAGES (document), items.data);
	ev_document_doc_mutex_unlock ();

	uri = ev_test_get_uri ("test-more.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	/* GTK may leak the layout of the menu */
	ev_test_ignore_leaks (TRUE);
	g_signal_emit_by_name (find_widget_of_type (GTK_WIDGET (window), EV_TYPE_VIEW),
			       "popup", &items, 0., 0.);
	ev_test_ignore_leaks (FALSE);
	g_action_group_activate_action (G_ACTION_GROUP (window), "copy-image", NULL);

	clipboard = gtk_widget_get_clipboard (GTK_WIDGET (window));
	g_value_init (&value, GDK_TYPE_TEXTURE);
	gdk_content_provider_get_value (gdk_clipboard_get_content (clipboard), &value, &error);
	g_assert_no_error (error);
	texture = g_value_get_object (&value);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, gdk_pixbuf_get_width (pixbuf));
	g_assert_cmpint (gdk_texture_get_height (texture), ==, gdk_pixbuf_get_height (pixbuf));
	pixels = g_malloc (gdk_texture_get_width (texture) * gdk_texture_get_height (texture) * 4);
	gdk_texture_download (texture, pixels, gdk_texture_get_width (texture) * 4);
	expected = gdk_pixbuf_get_pixels (pixbuf);
	pixel = *(guint32 *) pixels;
	g_assert_cmphex (pixel & 0xffffff, ==, expected[0] << 16 | expected[1] << 8 | expected[2]);

	/* Only the clipboard keeps it */
	g_object_add_weak_pointer (G_OBJECT (texture), (gpointer *) &texture);
	g_value_unset (&value);
	g_assert_nonnull (texture);
	gdk_clipboard_set_content (clipboard, NULL);
	ev_test_wait_until (texture == NULL);
	g_assert_null (texture);

	ev_mapping_list_unref (images);
	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* The results of the search were as narrow as an ellipsis */
static void
test_search_outline_width (void)
{
	EvDocument         *document;
	EvDocumentModel    *model;
	EvPageActionWidget *action_widget;
	GListModel         *links_model;
	GtkWidget          *window, *entry, *results;
	gint                width;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
	model = ev_document_model_new_with_document (document);
	action_widget = g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL);
	ev_page_action_widget_set_model (action_widget, model);
	links_model = ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document));
	ev_page_action_widget_update_links_model (action_widget, links_model);
	g_object_unref (links_model);

	window = gtk_window_new ();
	gtk_window_set_child (GTK_WINDOW (window), GTK_WIDGET (action_widget));
	entry = find_widget_of_type (GTK_WIDGET (action_widget), GTK_TYPE_ENTRY);
	gtk_window_present (GTK_WINDOW (window));
	ev_test_wait_until (gtk_widget_get_mapped (window));

	ev_page_action_widget_enable_completion_search (action_widget, TRUE);
	results = find_widget_of_type (entry, GTK_TYPE_POPOVER);
	gtk_editable_set_text (GTK_EDITABLE (entry), "Chapter");
	gtk_widget_measure (results, GTK_ORIENTATION_HORIZONTAL, -1, &width, NULL, NULL, NULL);
	g_assert_cmpint (width, >, 200);

	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (model);
	g_object_unref (document);
}

/* Issue #1660: a document may outlive the window, or be replaced in it.
 * Modifying it then updated the title of a freed window */
static void
test_window_modified_after_close (void)
{
	EvDocument *replaced;
	EvDocument *document;
	EvWindow   *window;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	replaced = ev_test_load_document_or_fail ("shapes.pdf");
	document = ev_test_load_document_or_fail ("3-page.pdf");

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_document (window, replaced, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	ev_window_open_document (window, document, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);

	ev_document_set_modified (replaced, TRUE);
	ev_document_set_modified (document, TRUE);

	g_object_unref (document);
	g_object_unref (replaced);
}

/* Issue #1896: the decompressed copy is removed with the document, which
 * was never freed */
static void
test_window_close_compressed (void)
{
	g_autofree gchar *program = g_find_program_in_path ("gzip");
	g_autofree gchar *source = NULL;
	g_autofree gchar *compressed = NULL;
	g_autofree gchar *compressed_path = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *uri = NULL;
	g_autofree gchar *uncompressed = NULL;
	EvDocument       *document;
	EvWindow         *window;
	GError           *error = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	if (program == NULL) {
		g_test_skip ("gzip is not installed");
		return;
	}

	source = ev_test_get_uri ("shapes.pdf");
	compressed = ev_file_compress (source, EV_COMPRESSION_GZIP, &error);
	g_assert_no_error (error);
	/* The MIME type comes from the extension */
	compressed_path = g_filename_from_uri (compressed, NULL, NULL);
	path = g_strconcat (compressed_path, ".pdf.gz", NULL);
	g_assert_cmpint (g_rename (compressed_path, path), ==, 0);
	uri = g_filename_to_uri (path, NULL, NULL);

	document = ev_document_factory_get_document (uri, &error);
	g_assert_no_error (error);
	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("The helper decompresses documents in the sandbox");
		g_object_unref (document);
		g_unlink (path);
		return;
	}
	uncompressed = g_filename_from_uri (g_object_get_data (G_OBJECT (document), "uri-uncompressed"),
					    NULL, NULL);

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_document (window, document, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);
	g_object_unref (document);
	g_assert_true (g_file_test (uncompressed, G_FILE_TEST_EXISTS));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL && !g_file_test (uncompressed, G_FILE_TEST_EXISTS));
	g_assert_null (window);
	g_assert_false (g_file_test (uncompressed, G_FILE_TEST_EXISTS));

	g_unlink (path);
}

/* The sidebar leaked the list of its pages, and the pages in it, every
 * time the document changed */
static void
test_window_close_frees_sidebar_pages (void)
{
	EvDocument *document;
	EvWindow   *window;
	GtkWidget  *stack;
	GListModel *pages;
	GObject    *page;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_document (window, document, NULL, EV_WINDOW_MODE_NORMAL, NULL);

	stack = find_widget_of_type (find_widget_of_type (GTK_WIDGET (window), EV_TYPE_SIDEBAR),
				     GTK_TYPE_STACK);
	pages = G_LIST_MODEL (gtk_stack_get_pages (GTK_STACK (stack)));
	page = g_list_model_get_item (pages, 0);
	g_object_add_weak_pointer (G_OBJECT (pages), (gpointer *) &pages);
	g_object_add_weak_pointer (page, (gpointer *) &page);
	g_object_unref (page);
	g_object_unref (pages);

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
	g_assert_null (pages);
	g_assert_null (page);

	g_object_unref (document);
}

static GtkWidget *
find_menu_item (GtkWidget   *widget,
		const gchar *label)
{
	GtkWidget *child, *found = NULL;

	if (g_str_equal (G_OBJECT_TYPE_NAME (widget), "GtkModelButton")) {
		g_autofree gchar *text = NULL;

		g_object_get (widget, "text", &text, NULL);
		/* The menu is translated */
		return g_strcmp0 (text, g_dgettext (NULL, label)) == 0 ? widget : NULL;
	}

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_menu_item (child, label);

	return found;
}

static void
click_menu_item (GtkWidget   *popup,
		 const gchar *label)
{
	GtkWidget *item = find_menu_item (popup, label);

	g_assert_nonnull (item);
	gtk_popover_popup (GTK_POPOVER (popup));
	ev_test_wait_until (gtk_widget_get_mapped (item));
	g_assert_true (gtk_widget_get_mapped (item));
	g_assert_true (gtk_widget_is_sensitive (item));
	g_assert_true (gtk_widget_activate (item));
	ev_test_wait_until (!gtk_widget_get_mapped (popup));
}

/* Two items of the context menu of the outline were always disabled */
static void
test_outline_menu (void)
{
	EvWindow         *window;
	GtkWidget        *sidebar;
	GtkWidget        *popup;
	GListModel       *rows;
	GtkTreeListRow   *row;
	GtkWidget        *list_view;
	g_autofree gchar *uri = NULL;
#if GTKUNIXPRINT_ENABLED
	GtkPrintUnixDialog *dialog;
	GtkPrintSettings   *settings;
	GtkPageRange       *ranges;
	gint                n_ranges;
#endif

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	uri = ev_test_get_uri ("test-outline-nested.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	sidebar = find_widget_of_type (GTK_WIDGET (window), EV_TYPE_SIDEBAR_LINKS);
	list_view = find_widget_of_type (sidebar, GTK_TYPE_LIST_VIEW);
	rows = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (list_view)));
	popup = find_widget_of_type (sidebar, GTK_TYPE_POPOVER_MENU);
	ev_sidebar_set_page (EV_SIDEBAR (find_widget_of_type (GTK_WIDGET (window), EV_TYPE_SIDEBAR)),
			     sidebar);
	ev_test_wait_until (gtk_widget_get_mapped (sidebar) &&
			    g_list_model_get_n_items (rows) == 2);

	g_assert_true (gtk_widget_get_mapped (sidebar));

	/* The entry of the current page is selected and expanded */
	row = gtk_single_selection_get_selected_item (GTK_SINGLE_SELECTION (rows));
	g_assert_nonnull (row);
	g_assert_cmpuint (gtk_tree_list_row_get_position (row), ==, 0);
	g_assert_true (gtk_tree_list_row_get_expanded (row));
	gtk_tree_list_row_set_expanded (row, FALSE);
	click_menu_item (popup, "Expand all Under This Element");
	g_assert_true (gtk_tree_list_row_get_expanded (row));

#if GTKUNIXPRINT_ENABLED
	click_menu_item (popup, "Print This Section…");
	ev_test_wait_until (find_dialog (window) != NULL);
	dialog = GTK_PRINT_UNIX_DIALOG (find_dialog (window));
	settings = gtk_print_unix_dialog_get_settings (dialog);
	g_assert_cmpint (gtk_print_settings_get_print_pages (settings), ==, GTK_PRINT_PAGES_RANGES);
	/* Up to the page before the next chapter */
	ranges = gtk_print_settings_get_page_ranges (settings, &n_ranges);
	g_assert_cmpint (n_ranges, ==, 1);
	g_assert_cmpint (ranges[0].start, ==, 0);
	g_assert_cmpint (ranges[0].end, ==, 0);
	g_free (ranges);
	g_object_unref (settings);
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
	ev_test_wait_until (find_dialog (window) == NULL);
#endif

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

static gboolean
shows_folder (GtkFileChooser *chooser,
	      GFile          *folder)
{
	g_autoptr(GFile) current = gtk_file_chooser_get_current_folder (chooser);

	return current != NULL && g_file_equal (current, folder);
}

/* The image of the context menu may be one that the document cannot
 * give: copying it crashed, saving it too */
static void
test_window_missing_image (void)
{
	g_autoptr(EvImage) image = ev_image_new (0, 99);
	g_autoptr(GFile)   folder = NULL;
	g_autoptr(GError)  error = NULL;
	g_autofree gchar  *dir = NULL;
	EvDocument        *document;
	EvWindow          *window;
	GtkWidget         *view;
	GtkWindow         *dialog;
	GList             *items;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_document (window, document, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	view = wait_for_view (window);

	items = g_list_prepend (NULL, image);
	g_signal_emit_by_name (view, "popup", items, 10., 10.);
	g_list_free (items);

	g_action_group_activate_action (G_ACTION_GROUP (window), "copy-image", NULL);

	dir = g_dir_make_tmp ("test-ev-window-XXXXXX", &error);
	g_assert_no_error (error);
	folder = g_file_new_for_path (dir);
	/* Not the leaks of the dialog: its filters, and GTK's */
	ev_test_ignore_leaks (TRUE);
	g_action_group_activate_action (G_ACTION_GROUP (window), "save-image", NULL);
	dialog = find_dialog (window);
	g_assert_nonnull (dialog);
	g_assert_true (gtk_file_chooser_set_current_folder (GTK_FILE_CHOOSER (dialog), folder, &error));
	g_assert_no_error (error);
	gtk_file_chooser_set_current_name (GTK_FILE_CHOOSER (dialog), "image.png");
	/* The dialog refuses to respond until it shows the folder */
	ev_test_wait_until (shows_folder (GTK_FILE_CHOOSER (dialog), folder));
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_ACCEPT);
	ev_test_wait_until (find_dialog (window) == NULL);
	ev_test_ignore_leaks (FALSE);
	g_assert_nonnull (find_widget_of_type (GTK_WIDGET (window), EV_TYPE_MESSAGE_AREA));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
	g_object_unref (document);

	/* Empty: nothing was saved */
	g_assert_cmpint (g_rmdir (dir), ==, 0);
}

#if GTKUNIXPRINT_ENABLED
static gboolean
is_whole_pdf (const gchar *filename)
{
	g_autofree gchar *contents = NULL;
	gsize             length;

	return g_file_get_contents (filename, &contents, &length, NULL) &&
		length > 6 && memcmp (contents + length - 6, "%%EOF\n", 6) == 0;
}

/* Selects the printer to a file. Returns the file of the settings */
static gchar *
save_print_to_file_settings (GKeyFile    *settings,
			     const gchar *output)
{
	GError           *error = NULL;
	gchar            *filename;
	g_autofree gchar *output_uri = g_filename_to_uri (output, NULL, NULL);

	filename = g_build_filename (ev_application_get_dot_dir (EV_APP, TRUE),
				     "print-settings", NULL);
	/* The name is translated */
	g_key_file_set_string (settings, "Print Settings", GTK_PRINT_SETTINGS_PRINTER,
			       g_dgettext ("gtk40", "Print to File"));
	g_key_file_set_string (settings, "Print Settings", GTK_PRINT_SETTINGS_OUTPUT_URI,
			       output_uri);
	g_key_file_save_to_file (settings, filename, &error);
	g_assert_no_error (error);

	return filename;
}

/* Issue #196: the reverse order was saved with the document only */
static void
test_print_settings_reverse (void)
{
	EvWindow           *window;
	GtkPrintUnixDialog *dialog;
	GError             *error = NULL;
	g_autoptr(GKeyFile) settings = g_key_file_new ();
	g_autofree gchar   *uri = NULL;
	g_autofree gchar   *filename = NULL;
	g_autofree gchar   *dir = NULL;
	g_autofree gchar   *output = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	dir = g_dir_make_tmp ("test-ev-window-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "output.pdf", NULL);
	g_key_file_set_string (settings, "Print Settings", GTK_PRINT_SETTINGS_REVERSE, "true");
	filename = save_print_to_file_settings (settings, output);

	uri = ev_test_get_uri ("shapes.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	g_action_group_activate_action (G_ACTION_GROUP (window), "print", NULL);
	dialog = GTK_PRINT_UNIX_DIALOG (find_dialog (window));
	ev_test_wait_until (gtk_print_unix_dialog_get_selected_printer (dialog) != NULL);
	g_assert_nonnull (gtk_print_unix_dialog_get_selected_printer (dialog));

	/* The settings are saved again after printing, and GTK writes the
	 * file later */
	g_unlink (filename);
	ev_test_ignore_leaks (TRUE);
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
	ev_test_wait_until (is_whole_pdf (output) && g_file_test (filename, G_FILE_TEST_EXISTS));
	ev_test_ignore_leaks (FALSE);
	g_assert_true (is_whole_pdf (output));
	g_key_file_load_from_file (settings, filename, G_KEY_FILE_NONE, &error);
	g_assert_no_error (error);
	g_assert_true (g_key_file_get_boolean (settings, "Print Settings",
					       GTK_PRINT_SETTINGS_REVERSE, NULL));

	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
	g_unlink (filename);
	g_unlink (output);
	g_rmdir (dir);
}

static GtkWidget *
find_labelled_button (GtkWidget   *widget,
		      const gchar *label)
{
	GtkWidget *child;
	GtkWidget *button = NULL;

	if (GTK_IS_BUTTON (widget) &&
	    g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0)
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && button == NULL;
	     child = gtk_widget_get_next_sibling (child))
		button = find_labelled_button (child, label);

	return button;
}

static GtkWidget *
find_button_with_class (GtkWidget   *widget,
			const gchar *css_class)
{
	GtkWidget *child;
	GtkWidget *button = NULL;

	if (GTK_IS_BUTTON (widget) && gtk_widget_has_css_class (widget, css_class))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && button == NULL;
	     child = gtk_widget_get_next_sibling (child))
		button = find_button_with_class (child, css_class);

	return button;
}

/* The question can be in the window or in a dialog of its own */
static GtkWidget *
find_button_in_windows (const gchar *label)
{
	GListModel *toplevels = gtk_window_get_toplevels ();
	GtkWidget  *button = NULL;
	guint       i;

	for (i = 0; i < g_list_model_get_n_items (toplevels) && button == NULL; i++) {
		g_autoptr(GtkWidget) toplevel = g_list_model_get_item (toplevels, i);

		button = find_labelled_button (toplevel, label);
	}

	return button;
}

/* The window waited for the print job to be cancelled without returning to
 * the main loop, where it is cancelled. With @from_message, it is cancelled
 * in the message of the window instead, after hiding it */
static void
test_window_close_cancel_print (gconstpointer from_message)
{
	EvWindow           *window;
	GtkPrintUnixDialog *dialog;
	GtkWidget          *area;
	GtkWidget          *button;
	GError             *error = NULL;
	g_autoptr(GKeyFile) settings = g_key_file_new ();
	g_autofree gchar   *uri = NULL;
	g_autofree gchar   *filename = NULL;
	g_autofree gchar   *dir = NULL;
	g_autofree gchar   *output = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	dir = g_dir_make_tmp ("test-ev-window-XXXXXX", &error);
	g_assert_no_error (error);
	output = g_build_filename (dir, "output.pdf", NULL);
	filename = save_print_to_file_settings (settings, output);

	uri = ev_test_get_uri ("test-many-pages.pdf");
	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	wait_for_view (window);

	g_action_group_activate_action (G_ACTION_GROUP (window), "print", NULL);
	dialog = GTK_PRINT_UNIX_DIALOG (find_dialog (window));
	ev_test_wait_until (gtk_print_unix_dialog_get_selected_printer (dialog) != NULL);
	g_assert_nonnull (gtk_print_unix_dialog_get_selected_printer (dialog));

	ev_test_ignore_leaks (TRUE);
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_OK);
	ev_test_wait_until ((area = find_widget_of_type (GTK_WIDGET (window),
							 EV_TYPE_PROGRESS_MESSAGE_AREA)) != NULL);

	if (from_message != NULL) {
		g_assert_nonnull (area);
		g_object_add_weak_pointer (G_OBJECT (area), (gpointer *) &area);
		g_signal_emit_by_name (find_button_with_class (area, "close"), "clicked");
		g_assert_false (gtk_widget_is_visible (find_labelled_button (area, "C_ancel")));
		g_signal_emit_by_name (find_labelled_button (area, "C_ancel"), "clicked");
		ev_test_wait_until (area == NULL);
		g_assert_null (area);
	}

	g_action_group_activate_action (G_ACTION_GROUP (window), "close", NULL);
	if (from_message == NULL) {
		button = find_button_in_windows ("Cancel _print and Close");
		g_assert_nonnull (button);
		g_signal_emit_by_name (button, "clicked");
	}

	ev_test_wait_until (window == NULL);
	ev_test_ignore_leaks (FALSE);
	g_assert_null (window);
	g_assert_false (g_file_test (output, G_FILE_TEST_EXISTS));

	g_unlink (filename);
	g_rmdir (dir);
}
#endif /* GTKUNIXPRINT_ENABLED */

int
main (int argc, char *argv[])
{
	static const FormFieldTest text_field = { "test-more.pdf", gtk_entry_get_type };
	static const FormFieldTest multiline_field = { "test-more.pdf", gtk_text_view_get_type };
	static const FormFieldTest choice_field = { "test-more.pdf", gtk_box_get_type };
	static const FormFieldTest list_field = { "test-combo.pdf", gtk_box_get_type };
	EvApplication *application = NULL;
	GError        *error = NULL;
	gchar         *local_uri;
	gchar         *config_dir;
	int            result;

	g_test_init (&argc, &argv, NULL);

	/* Do not use the print settings of the user, nor the metadata of
	 * the documents, where the window saves them too */
	g_setenv ("GIO_USE_VFS", "local", TRUE);
	config_dir = g_test_build_filename (G_TEST_BUILT, "config", NULL);
	g_setenv ("XDG_CONFIG_HOME", config_dir, TRUE);
	g_free (config_dir);

	if (!ev_init ())
		g_error ("No document backends found");

	/* The windows belong to the application, which needs a display */
	if (ev_test_init_gtk ()) {
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	local_uri = ev_test_get_uri ("shapes.pdf");

	g_test_add_data_func ("/shell/window/close-while-loading-local",
			      local_uri, test_window_close_while_loading);
	/* Not a native file: it is copied to a temporary file first */
	g_test_add_data_func ("/shell/window/close-while-loading-remote",
			      "resource:///org/gnome/evince/style.css",
			      test_window_close_while_loading);
	g_test_add_func ("/shell/window/close-destroys-help-overlay",
			 test_window_close_destroys_help_overlay);
	g_test_add_data_func ("/shell/window/close-editing-text-field",
			      &text_field,
			      test_window_close_editing_form_field);
	g_test_add_data_func ("/shell/window/close-editing-multiline-field",
			      &multiline_field,
			      test_window_close_editing_form_field);
	g_test_add_data_func ("/shell/window/close-editing-choice-field",
			      &choice_field,
			      test_window_close_editing_form_field);
	g_test_add_data_func ("/shell/window/close-editing-list-field",
			      &list_field,
			      test_window_close_editing_form_field);
	g_test_add_func ("/shell/window/close-button-editing-field",
			 test_window_close_button_editing_form_field);
	g_test_add_func ("/shell/window/reload-editing-field",
			 test_window_reload_editing_form_field);
	g_test_add_func ("/shell/window/password", test_window_password);
	g_test_add_func ("/shell/window/password-cancel", test_window_password_cancel);
	g_test_add_func ("/shell/window/save-as-editing-field",
			 test_window_save_as_editing_form_field);
	g_test_add_func ("/shell/window/save-as-folder",
			 test_window_save_as_folder);
	g_test_add_func ("/shell/window/modified-title",
			 test_window_modified_title);
	g_test_add_func ("/shell/window/search-outline",
			 test_window_search_outline);
	g_test_add_func ("/shell/window/search-outline-width",
			 test_search_outline_width);
	g_test_add_func ("/shell/window/copy-image", test_window_copy_image);
	g_test_add_func ("/shell/window/modified-after-close",
			 test_window_modified_after_close);
	g_test_add_func ("/shell/window/close-compressed",
			 test_window_close_compressed);
	g_test_add_func ("/shell/window/close-frees-sidebar-pages",
			 test_window_close_frees_sidebar_pages);
	g_test_add_func ("/shell/window/missing-image",
			 test_window_missing_image);
#if GTKUNIXPRINT_ENABLED
	g_test_add_func ("/shell/window/print-settings-reverse",
			 test_print_settings_reverse);
	g_test_add_data_func ("/shell/window/close-cancel-print",
			      NULL, test_window_close_cancel_print);
	g_test_add_data_func ("/shell/window/cancel-print-in-message",
			      GINT_TO_POINTER (TRUE), test_window_close_cancel_print);
#endif

	g_test_add_func ("/shell/window/dual-page-state",
			 test_window_dual_page_state);

	g_test_add_func ("/shell/sidebar-thumbnails/destroy-with-pending-idle",
			 test_thumbnails_destroy_with_pending_idle);
	g_test_add_func ("/shell/sidebar-links/menu", test_outline_menu);
	g_test_add_func ("/shell/sidebar-annotations/remove",
			 test_annotations_remove);
	g_test_add_func ("/shell/sidebar-annotations/page-labels",
			 test_annotations_page_labels);

	result = g_test_run ();

	g_free (local_uri);
	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
