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

#include <config.h>

#include <gtk/gtk.h>

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#endif

#include "ev-application.h"
#include "ev-init.h"
#include "ev-properties-dialog.h"
#include "ev-test-utils.h"
#include "ev-window.h"

static GtkWindow *
find_properties (void)
{
	GListModel *toplevels = gtk_window_get_toplevels ();
	GtkWindow  *properties = NULL;
	guint       i;

	for (i = 0; i < g_list_model_get_n_items (toplevels); i++) {
		g_autoptr (GtkWindow) toplevel = g_list_model_get_item (toplevels, i);

		if (EV_IS_PROPERTIES_DIALOG (toplevel)) {
			g_assert_null (properties);
			properties = toplevel;
		}
	}

	return properties;
}

static GtkWindow *
show_properties (EvWindow *window)
{
	GtkWindow *properties;

	g_action_group_activate_action (G_ACTION_GROUP (window), "show-properties", NULL);
	properties = find_properties ();
	g_assert_nonnull (properties);
	ev_test_wait_until (gtk_widget_get_mapped (GTK_WIDGET (properties)));
	g_assert_true (gtk_widget_get_mapped (GTK_WIDGET (properties)));

	return properties;
}

static GtkWidget *
find_label (GtkWidget   *widget,
	    const gchar *text)
{
	GtkWidget *child;
	GtkWidget *label = NULL;

	if (GTK_IS_LABEL (widget) &&
	    g_str_equal (gtk_label_get_text (GTK_LABEL (widget)), text))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && label == NULL;
	     child = gtk_widget_get_next_sibling (child))
		label = find_label (child, text);

	return label;
}

static void
copy_test_file (const gchar *name,
		GFile       *destination)
{
	g_autofree gchar *uri = ev_test_get_uri (name);
	g_autoptr (GFile) source = g_file_new_for_uri (uri);
	GError           *error = NULL;

	g_file_copy (source, destination, G_FILE_COPY_OVERWRITE,
		     NULL, NULL, NULL, &error);
	g_assert_no_error (error);
}

/* Opens a copy of a document of two pages */
static EvWindow *
open_window (GFile **file)
{
	EvWindow               *window = ev_window_new ();
	g_autoptr (GFileIOStream) stream = NULL;
	g_autofree gchar       *uri = NULL;
	GError                 *error = NULL;

	*file = g_file_new_tmp ("test-ev-properties-dialog-XXXXXX.pdf", &stream, &error);
	g_assert_no_error (error);
	copy_test_file ("test-more.pdf", *file);

	uri = g_file_get_uri (*file);
	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));
	ev_test_wait_until (g_action_group_get_action_enabled (G_ACTION_GROUP (window),
							       "show-properties"));

	return window;
}

static void
delete_file (GFile *file)
{
	GError *error = NULL;

	g_file_delete (file, NULL, &error);
	g_assert_no_error (error);
	g_object_unref (file);
}

static void
test_window (void)
{
	EvWindow  *window;
	GtkWindow *properties;
	GFile     *file;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = open_window (&file);

	/* The document can be read with its properties open */
	properties = show_properties (window);
	g_assert_true (gtk_window_get_transient_for (properties) == GTK_WINDOW (window));
	g_assert_false (gtk_window_get_modal (properties));
	g_assert_true (show_properties (window) == properties);

	/* They follow the document when it is reloaded */
	g_assert_nonnull (find_label (GTK_WIDGET (properties), "2"));
	copy_test_file ("3-page.pdf", file);
	g_action_group_activate_action (G_ACTION_GROUP (window), "reload", NULL);
	ev_test_wait_until (find_label (GTK_WIDGET (properties), "3") != NULL);
	g_assert_nonnull (find_label (GTK_WIDGET (properties), "3"));
	g_assert_true (find_properties () == properties);

	gtk_window_close (properties);
	ev_test_wait_until (find_properties () == NULL);
	g_assert_null (find_properties ());

	show_properties (window);
	gtk_window_destroy (GTK_WINDOW (window));
	g_assert_null (find_properties ());
	delete_file (file);
}

static void
test_escape (void)
{
#ifdef EV_TEST_HAVE_XTEST
	EvWindow   *window;
	GtkWindow  *properties;
	GdkDisplay *display;
	Display    *xdisplay;
	GFile      *file;
	int         event_base, error_base, major, minor;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	display = gdk_display_get_default ();
	if (!GDK_IS_X11_DISPLAY (display) ||
	    !XTestQueryExtension (gdk_x11_display_get_xdisplay (display),
				  &event_base, &error_base, &major, &minor)) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		return;
	}

	window = open_window (&file);
	properties = show_properties (window);

	/* There is no window manager to give it the focus */
	xdisplay = gdk_x11_display_get_xdisplay (display);
	XSetInputFocus (xdisplay,
			gdk_x11_surface_get_xid (gtk_native_get_surface (GTK_NATIVE (properties))),
			RevertToParent, CurrentTime);
	XSync (xdisplay, False);
	ev_test_wait_until (gtk_window_is_active (properties));
	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, XK_Escape), True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, XK_Escape), False, CurrentTime);
	XSync (xdisplay, False);
	ev_test_wait_until (find_properties () == NULL);
	g_assert_null (find_properties ());

	gtk_window_destroy (GTK_WINDOW (window));
	delete_file (file);
#else
	g_test_skip ("Built without XTEST");
#endif
}

int
main (int argc, char *argv[])
{
	EvApplication *application = NULL;
	GError        *error = NULL;
	int            result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	if (ev_test_init_gtk ()) {
		/* The windows belong to the application */
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	g_test_add_func ("/shell/properties-dialog/window", test_window);
	g_test_add_func ("/shell/properties-dialog/escape", test_escape);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
