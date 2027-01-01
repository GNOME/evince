/*
 * Copyright (C) 2027 Germán Poo-Caamaño <gpoo@gnome.org>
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

/* The dialogs to open and save files, answered as the user does. Without
 * portals, GtkFileDialog shows a GtkFileChooserDialog, which is deprecated */

#include <config.h>

#include <glib/gstdio.h>

#include "ev-application.h"
#include "ev-document-images.h"
#include "ev-init.h"
#include "ev-job-scheduler.h"
#include "ev-sidebar-attachments.h"
#include "ev-test-utils.h"
#include "ev-view.h"
#include "ev-window.h"

G_GNUC_BEGIN_IGNORE_DEPRECATIONS

typedef struct {
	EvWindow  *window;
	GtkWidget *view;
	GSettings *settings;
	gchar     *dir;
	gchar     *start_dir;
} Fixture;

static GtkWidget *
find_widget (GtkWidget *widget,
	     GType      type)
{
	GtkWidget *child, *found = NULL;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_widget (child, type);

	return found;
}

static GtkFileChooser *
find_dialog (void)
{
	GListModel *toplevels = gtk_window_get_toplevels ();
	guint i;

	for (i = 0; i < g_list_model_get_n_items (toplevels); i++) {
		g_autoptr (GtkWindow) toplevel = g_list_model_get_item (toplevels, i);

		if (GTK_IS_FILE_CHOOSER (toplevel) && gtk_widget_get_visible (GTK_WIDGET (toplevel)))
			return GTK_FILE_CHOOSER (toplevel);
	}

	return NULL;
}

static void
run_pending (void)
{
	ev_job_scheduler_wait ();
	while (g_main_context_iteration (NULL, FALSE))
		;
}

static gboolean
fixture_init (Fixture     *f,
	      const gchar *filename)
{
	GError *error = NULL;

	memset (f, 0, sizeof (Fixture));

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}

	f->dir = g_dir_make_tmp ("evince-test-XXXXXX", &error);
	g_assert_no_error (error);
	f->start_dir = g_build_filename (f->dir, "start", NULL);
	g_assert_cmpint (g_mkdir (f->start_dir, 0700), ==, 0);
	f->settings = g_settings_new ("org.gnome.Evince");
	g_settings_set (f->settings, "document-directory", "ms", f->start_dir);
	g_settings_set (f->settings, "pictures-directory", "ms", f->start_dir);

	f->window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (f->window), (gpointer *) &f->window);
	if (filename != NULL) {
		g_autofree gchar *uri = ev_test_get_uri (filename);

		ev_window_open_uri (f->window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	}
	gtk_window_present (GTK_WINDOW (f->window));
	f->view = find_widget (GTK_WIDGET (f->window), EV_TYPE_VIEW);

	/* The view gets the focus once the document is loaded */
	if (filename != NULL) {
		gtk_window_set_focus (GTK_WINDOW (f->window), NULL);
		ev_test_wait_until (gtk_window_get_focus (GTK_WINDOW (f->window)) == f->view);
		g_assert_true (gtk_window_get_focus (GTK_WINDOW (f->window)) == f->view);
	}

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	g_autoptr (GError) error = NULL;
	g_autoptr (GDir) dir = g_dir_open (f->dir, 0, &error);
	const gchar *name;

	g_assert_no_error (error);

	if (f->window != NULL)
		gtk_window_destroy (GTK_WINDOW (f->window));
	ev_test_wait_until (f->window == NULL);
	g_assert_null (f->window);
	run_pending ();

	g_settings_reset (f->settings, "document-directory");
	g_settings_reset (f->settings, "pictures-directory");
	g_object_unref (f->settings);

	while ((name = g_dir_read_name (dir)) != NULL) {
		g_autofree gchar *path = g_build_filename (f->dir, name, NULL);

		g_assert_cmpint (g_remove (path), ==, 0);
	}
	g_assert_cmpint (g_rmdir (f->dir), ==, 0);
	g_free (f->start_dir);
	g_free (f->dir);
}

static GtkFileChooser *
show_dialog (Fixture              *f,
	     const gchar          *action,
	     const gchar          *title,
	     GtkFileChooserAction  chooser_action)
{
	GtkFileChooser *dialog;

	g_assert_null (find_dialog ());
	g_assert_true (g_action_group_get_action_enabled (G_ACTION_GROUP (f->window), action));
	g_action_group_activate_action (G_ACTION_GROUP (f->window), action, NULL);
	ev_test_wait_until (find_dialog () != NULL);

	dialog = find_dialog ();
	g_assert_nonnull (dialog);
	g_assert_cmpstr (gtk_window_get_title (GTK_WINDOW (dialog)), ==, title);
	g_assert_cmpint (gtk_file_chooser_get_action (dialog), ==, chooser_action);
	g_assert_true (gtk_window_get_modal (GTK_WINDOW (dialog)));
	g_assert_true (gtk_window_get_transient_for (GTK_WINDOW (dialog)) == GTK_WINDOW (f->window));
	ev_test_wait_for_file_dialog (GTK_WIDGET (dialog));

	return dialog;
}

static void
respond (Fixture *f,
	 gint     response)
{
	GtkFileChooser *dialog = find_dialog ();

	ev_test_wait_for_file_dialog (GTK_WIDGET (dialog));
	gtk_dialog_response (GTK_DIALOG (dialog), response);
	ev_test_wait_until (find_dialog () == NULL);
	g_assert_null (find_dialog ());
	run_pending ();
}

static void
wait_for_folder (GtkFileChooser *dialog,
		 const gchar    *path)
{
	g_autoptr (GFile) expected = g_file_new_for_path (path);
	gboolean found = FALSE;

	ev_test_wait_until (({
		g_autoptr (GFile) folder = gtk_file_chooser_get_current_folder (dialog);

		found = folder != NULL && g_file_equal (folder, expected);
	}));
	g_assert_true (found);
}

static void
choose_folder (Fixture        *f,
	       GtkFileChooser *dialog)
{
	g_autoptr (GFile) folder = g_file_new_for_path (f->dir);
	GError *error = NULL;

	gtk_file_chooser_set_current_folder (dialog, folder, &error);
	g_assert_no_error (error);
	wait_for_folder (dialog, f->dir);
	ev_test_wait_for_file_dialog (GTK_WIDGET (dialog));
}

static gboolean
is_selected (GtkFileChooser *dialog,
	     GFile          *file)
{
	g_autoptr (GFile) selected = gtk_file_chooser_get_file (dialog);

	return selected != NULL && g_file_equal (selected, file);
}

static void
select_file (GtkFileChooser *dialog,
	     GFile          *file)
{
	guint i;

	/* It does nothing while the dialog lists the files */
	for (i = 0; i < 100 && !is_selected (dialog, file); i++) {
		gint64 end = g_get_monotonic_time () + 100000;

		gtk_file_chooser_set_file (dialog, file, NULL);
		ev_test_wait_until (is_selected (dialog, file) ||
				    g_get_monotonic_time () > end);
	}
	g_assert_true (is_selected (dialog, file));
}

static void
save_with_name (Fixture        *f,
		GtkFileChooser *dialog,
		const gchar    *name)
{
	g_autoptr (GFile) folder = g_file_new_for_path (f->dir);
	g_autoptr (GFile) file = NULL;

	choose_folder (f, dialog);
	if (name != NULL) {
		GtkWidget *entry = find_widget (GTK_WIDGET (dialog), GTK_TYPE_ENTRY);

		/* The dialog saves the file selected in the list if it has
		 * the focus */
		g_assert_nonnull (entry);
		gtk_file_chooser_set_current_name (dialog, name);
		g_assert_true (gtk_widget_grab_focus (entry));
		file = g_file_get_child (folder, name);
		ev_test_wait_until (is_selected (dialog, file));
		g_assert_true (is_selected (dialog, file));
	}
	respond (f, GTK_RESPONSE_ACCEPT);
}

/* The names, with "*" for the selected one */
static void
assert_filters (GtkFileChooser *dialog,
		const gchar    *expected)
{
	g_autoptr (GListModel) filters = gtk_file_chooser_get_filters (dialog);
	g_autoptr (GString) names = g_string_new (NULL);
	guint i;

	for (i = 0; i < g_list_model_get_n_items (filters); i++) {
		g_autoptr (GtkFileFilter) filter = g_list_model_get_item (filters, i);

		g_string_append (names, gtk_file_filter_get_name (filter));
		if (filter == gtk_file_chooser_get_filter (dialog))
			g_string_append_c (names, '*');
		g_string_append_c (names, ';');
	}

	g_assert_cmpstr (names->str, ==, expected);
}

static void
assert_setting (Fixture     *f,
		const gchar *key,
		const gchar *expected)
{
	g_autofree gchar *path = NULL;

	g_settings_get (f->settings, key, "ms", &path);
	g_assert_cmpstr (path, ==, expected);
}

/* The type of the image in the file, or NULL if it does not exist */
static void
assert_image (Fixture     *f,
	      const gchar *name,
	      const gchar *expected)
{
	g_autofree gchar *path = g_build_filename (f->dir, name, NULL);
	GdkPixbufFormat *format = gdk_pixbuf_get_file_info (path, NULL, NULL);
	g_autofree gchar *type = format != NULL ? gdk_pixbuf_format_get_name (format) : NULL;

	g_assert_cmpstr (type, ==, expected);
}

static void
assert_contents (Fixture     *f,
		 const gchar *name,
		 const gchar *expected)
{
	g_autofree gchar *path = g_build_filename (f->dir, name, NULL);
	g_autofree gchar *contents = NULL;
	GError *error = NULL;

	g_file_get_contents (path, &contents, NULL, &error);
	g_assert_no_error (error);
	g_assert_cmpstr (contents, ==, expected);
}

static void
test_open (void)
{
	Fixture f;
	GtkFileChooser *dialog;
	g_autoptr (GFile) file = NULL;
	g_autoptr (GListModel) filters = NULL;
	g_autoptr (GtkFileFilter) first = NULL;
	g_autofree gchar *uri = ev_test_get_uri ("shapes.pdf");
	g_autofree gchar *folder = NULL;

	if (!fixture_init (&f, NULL))
		return;

	dialog = show_dialog (&f, "open", "Open Document", GTK_FILE_CHOOSER_ACTION_OPEN);
	g_assert_true (gtk_file_chooser_get_select_multiple (dialog));
	wait_for_folder (dialog, f.start_dir);

	/* One for each backend after this one */
	filters = gtk_file_chooser_get_filters (dialog);
	g_assert_cmpuint (g_list_model_get_n_items (filters), >, 2);
	first = g_list_model_get_item (filters, 0);
	g_assert_cmpstr (gtk_file_filter_get_name (first), ==, "All Documents");
	g_assert_true (gtk_file_chooser_get_filter (dialog) == first);

	/* The folder is not saved when it is cancelled */
	respond (&f, GTK_RESPONSE_CANCEL);
	assert_setting (&f, "document-directory", f.start_dir);
	g_assert_true (ev_window_is_empty (f.window));

	dialog = show_dialog (&f, "open", "Open Document", GTK_FILE_CHOOSER_ACTION_OPEN);
	file = g_file_new_for_uri (uri);
	select_file (dialog, file);
	respond (&f, GTK_RESPONSE_ACCEPT);
	ev_test_wait_until (!ev_window_is_empty (f.window));
	g_assert_cmpstr (ev_window_get_uri (f.window), ==, uri);

	folder = g_path_get_dirname (g_file_peek_path (file));
	assert_setting (&f, "document-directory", folder);

	fixture_clear (&f);
}

static void
test_save_as (void)
{
	Fixture f;
	GtkFileChooser *dialog;
	g_autofree gchar *path = NULL;
	g_autofree gchar *name = NULL;

	if (!fixture_init (&f, "shapes.pdf"))
		return;

	dialog = show_dialog (&f, "save-as", "Save As…", GTK_FILE_CHOOSER_ACTION_SAVE);
	assert_filters (dialog, "All Documents;PDF Documents*;All Files;");
	name = gtk_file_chooser_get_current_name (dialog);
	g_assert_cmpstr (name, ==, "shapes.pdf");
	respond (&f, GTK_RESPONSE_CANCEL);
	assert_setting (&f, "document-directory", f.start_dir);

	dialog = show_dialog (&f, "save-as", "Save As…", GTK_FILE_CHOOSER_ACTION_SAVE);
	save_with_name (&f, dialog, "copy.pdf");
	path = g_build_filename (f.dir, "copy.pdf", NULL);
	ev_test_wait_until (g_file_test (path, G_FILE_TEST_EXISTS));
	g_assert_true (g_file_test (path, G_FILE_TEST_EXISTS));
	assert_setting (&f, "document-directory", f.dir);

	fixture_clear (&f);
}

static void
test_save_image (void)
{
	Fixture f;
	GtkFileChooser *dialog;
	g_autoptr (EvDocument) document = NULL;
	g_autoptr (EvPage) page = NULL;
	EvMappingList *images;
	GList items = { NULL, };

	if (!ev_test_can_decode_images ()) {
		g_test_skip ("No image loaders");
		return;
	}

	if (!fixture_init (&f, "test-more.pdf"))
		return;

	document = ev_test_load_document_or_fail ("test-more.pdf");
	ev_document_doc_mutex_lock ();
	page = ev_document_get_page (document, 0);
	images = ev_document_images_get_image_mapping (EV_DOCUMENT_IMAGES (document), page);
	ev_document_doc_mutex_unlock ();
	g_assert_cmpuint (ev_mapping_list_length (images), ==, 1);
	items.data = ev_mapping_list_nth (images, 0)->data;
	/* GTK may leak the layout of the menu */
	ev_test_ignore_leaks (TRUE);
	g_signal_emit_by_name (f.view, "popup", &items, 0., 0.);
	ev_test_ignore_leaks (FALSE);

	dialog = show_dialog (&f, "save-image", "Save Image", GTK_FILE_CHOOSER_ACTION_SAVE);
	assert_filters (dialog, "Supported Image Files*;All Files;");
	respond (&f, GTK_RESPONSE_CANCEL);
	assert_setting (&f, "pictures-directory", f.start_dir);

	/* The extension sets the format, PNG without it */
	dialog = show_dialog (&f, "save-image", "Save Image", GTK_FILE_CHOOSER_ACTION_SAVE);
	save_with_name (&f, dialog, "one");
	assert_image (&f, "one.png", "png");
	assert_setting (&f, "pictures-directory", f.dir);
	assert_setting (&f, "document-directory", f.start_dir);

	dialog = show_dialog (&f, "save-image", "Save Image", GTK_FILE_CHOOSER_ACTION_SAVE);
	wait_for_folder (dialog, f.dir);
	save_with_name (&f, dialog, "two.bmp");
	assert_image (&f, "two.bmp", "bmp");

	ev_mapping_list_unref (images);
	fixture_clear (&f);
}

static void
popup_attachments (Fixture *f,
		   guint    n_attachments)
{
	GtkWidget *sidebar = find_widget (GTK_WIDGET (f->window), EV_TYPE_SIDEBAR_ATTACHMENTS);
	GList *attachments = NULL;

	while (n_attachments-- > 0) {
		g_autofree gchar *name = g_strdup_printf ("%u.txt", n_attachments);

		attachments = g_list_prepend (attachments,
					      ev_attachment_new (name, NULL, NULL, NULL,
								 strlen (name), g_strdup (name)));
	}

	/* The window takes the list */
	/* GTK may leak the layout of the menu */
	ev_test_ignore_leaks (TRUE);
	g_signal_emit_by_name (sidebar, "popup", 0., 0., attachments);
	ev_test_ignore_leaks (FALSE);
}

static void
test_save_attachments (void)
{
	Fixture f;
	GtkFileChooser *dialog;
	g_autofree gchar *name = NULL;

	if (!fixture_init (&f, "shapes.pdf"))
		return;

	popup_attachments (&f, 1);
	dialog = show_dialog (&f, "save-attachment", "Save Attachment", GTK_FILE_CHOOSER_ACTION_SAVE);
	name = gtk_file_chooser_get_current_name (dialog);
	g_assert_cmpstr (name, ==, "0.txt");
	respond (&f, GTK_RESPONSE_CANCEL);
	assert_setting (&f, "document-directory", f.start_dir);

	dialog = show_dialog (&f, "save-attachment", "Save Attachment", GTK_FILE_CHOOSER_ACTION_SAVE);
	save_with_name (&f, dialog, "other.txt");
	assert_contents (&f, "other.txt", "0.txt");
	assert_setting (&f, "document-directory", f.dir);

	/* Many of them go to a folder */
	popup_attachments (&f, 2);
	g_settings_set (f.settings, "document-directory", "ms", f.start_dir);
	dialog = show_dialog (&f, "save-attachment", "Save Attachment",
			      GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
	save_with_name (&f, dialog, NULL);
	assert_contents (&f, "0.txt", "0.txt");
	assert_contents (&f, "1.txt", "1.txt");
	assert_setting (&f, "document-directory", f.dir);

	fixture_clear (&f);
}

/* Another process can close the window while it has a dialog */
static void
test_close_window (void)
{
	Fixture f;

	if (!fixture_init (&f, "shapes.pdf"))
		return;

	show_dialog (&f, "save-as", "Save As…", GTK_FILE_CHOOSER_ACTION_SAVE);
	gtk_window_destroy (GTK_WINDOW (f.window));
	if (find_dialog () != NULL)
		respond (&f, GTK_RESPONSE_CANCEL);

	fixture_clear (&f);
}

G_GNUC_END_IGNORE_DEPRECATIONS

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	gchar         *config_dir;
	int            result;

	g_test_init (&argc, &argv, NULL);

	/* Do not use the metadata of the documents of the user */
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

	g_test_add_func ("/shell/file-dialogs/open", test_open);
	g_test_add_func ("/shell/file-dialogs/save-as", test_save_as);
	g_test_add_func ("/shell/file-dialogs/save-image", test_save_image);
	g_test_add_func ("/shell/file-dialogs/save-attachments", test_save_attachments);
	g_test_add_func ("/shell/file-dialogs/close-window", test_close_window);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
