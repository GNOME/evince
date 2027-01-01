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
#include <string.h>

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#endif

#include "ev-application.h"
#include "ev-init.h"
#include "ev-message-area.h"
#include "ev-progress-message-area.h"
#include "ev-test-utils.h"
#include "ev-view.h"
#include "ev-window.h"

static GtkWidget *
find_widget_of_type (GtkWidget *widget,
		     GType      type)
{
	GtkWidget *child;
	GtkWidget *found = NULL;

	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_widget_of_type (child, type);

	return found;
}

/* The button with @label, or the one to close if it is NULL */
static GtkWidget *
find_button (GtkWidget   *widget,
	     const gchar *label)
{
	GtkWidget *child;
	GtkWidget *button = NULL;

	if (GTK_IS_BUTTON (widget) &&
	    (label != NULL ? g_strcmp0 (gtk_button_get_label (GTK_BUTTON (widget)), label) == 0 :
	     gtk_widget_has_css_class (widget, "close")))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && button == NULL;
	     child = gtk_widget_get_next_sibling (child))
		button = find_button (child, label);

	return button;
}

static void
click_button (GtkWidget   *area,
	      const gchar *label)
{
	GtkWidget *button = find_button (area, label);

	g_assert_nonnull (button);
	g_signal_emit_by_name (button, "clicked");
}

static GtkWidget *
find_message_area (EvWindow *window)
{
	return find_widget_of_type (GTK_WIDGET (window), EV_TYPE_MESSAGE_AREA);
}

static void
response_cb (GtkWidget *area,
	     gint       response,
	     gint      *last_response)
{
	*last_response = response;
}

static void
test_responses (void)
{
	GtkWidget *area;
	gint       response = 0;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	area = g_object_ref_sink (ev_message_area_new (GTK_MESSAGE_QUESTION, "Question",
						       "_Yes", GTK_RESPONSE_YES,
						       "_No", GTK_RESPONSE_NO,
						       NULL));
	g_signal_connect (area, "response", G_CALLBACK (response_cb), &response);
	click_button (area, "_Yes");
	g_assert_cmpint (response, ==, GTK_RESPONSE_YES);
	click_button (area, "_No");
	g_assert_cmpint (response, ==, GTK_RESPONSE_NO);
	click_button (area, NULL);
	g_assert_cmpint (response, ==, GTK_RESPONSE_CLOSE);
	g_object_unref (area);

	area = g_object_ref_sink (ev_progress_message_area_new ("document-open-symbolic", "Loading",
								"C_ancel", GTK_RESPONSE_CANCEL,
								NULL));
	g_signal_connect (area, "response", G_CALLBACK (response_cb), &response);
	click_button (area, "C_ancel");
	g_assert_cmpint (response, ==, GTK_RESPONSE_CANCEL);
	g_object_unref (area);
}

/* A screen reader reads the texts, not the name of the icon */
static void
test_accessible_name (void)
{
	GtkWidget *area;
	GtkWidget *label;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	area = g_object_ref_sink (ev_message_area_new (GTK_MESSAGE_ERROR, "Text", NULL));
	label = find_widget_of_type (area, GTK_TYPE_LABEL);
	gtk_test_accessible_assert_role (area, GTK_ACCESSIBLE_ROLE_ALERT);
	g_assert_false (gtk_test_accessible_has_property (GTK_ACCESSIBLE (area),
							  GTK_ACCESSIBLE_PROPERTY_LABEL));
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Text");
	gtk_test_accessible_assert_relation (area, GTK_ACCESSIBLE_RELATION_LABELLED_BY, label, NULL);
	g_object_unref (area);
}

static EvWindow *
open_window (const gchar *uri)
{
	EvWindow *window = ev_window_new ();

	ev_window_open_uri (window, uri, NULL, EV_WINDOW_MODE_NORMAL, NULL);
	gtk_window_present (GTK_WINDOW (window));

	return window;
}

static GtkWidget *
open_with_error (EvWindow **window)
{
	g_autofree gchar *uri = ev_test_get_uri ("README");
	GtkWidget        *area;

	/* It is not a document */
	*window = open_window (uri);
	ev_test_wait_until ((area = find_message_area (*window)) != NULL);
	g_assert_nonnull (area);
	ev_test_wait_until (gtk_widget_get_mapped (area));
	g_assert_true (gtk_widget_get_mapped (area));

	return area;
}

static void
test_error (void)
{
	EvWindow         *window;
	GtkWidget        *area;
	g_autofree gchar *text = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	area = open_with_error (&window);
	g_object_get (area, "text", &text, NULL);
	g_assert_nonnull (strstr (text, "Unable to open document"));

	/* The window removes the area while it is responding */
	click_button (area, NULL);
	g_assert_null (find_message_area (window));

	gtk_window_destroy (GTK_WINDOW (window));
}

static EvWindow *
open_document (void)
{
	g_autofree gchar *uri = ev_test_get_uri ("shapes.pdf");
	EvWindow         *window = open_window (uri);

	ev_test_wait_until (g_action_group_get_action_enabled (G_ACTION_GROUP (window),
							       "caret-navigation"));

	return window;
}

static gboolean
get_caret_navigation (EvWindow *window)
{
	g_autoptr (GVariant) state = g_action_group_get_action_state (G_ACTION_GROUP (window),
								      "caret-navigation");

	return g_variant_get_boolean (state);
}

static GtkWidget *
ask_caret_navigation (EvWindow *window)
{
	g_action_group_activate_action (G_ACTION_GROUP (window), "caret-navigation", NULL);

	return find_message_area (window);
}

static void
test_caret_navigation (void)
{
	g_autoptr (GSettings)  settings = NULL;
	EvWindow              *window;
	GtkWidget             *area;
	GtkWidget             *check;
	GtkWidget             *focus;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	settings = g_settings_new ("org.gnome.Evince");
	g_settings_reset (settings, "show-caret-navigation-message");

	window = open_document ();

	/* Closing the message does not enable it */
	area = ask_caret_navigation (window);
	g_assert_nonnull (area);
	click_button (area, NULL);
	g_assert_null (find_message_area (window));
	g_assert_false (get_caret_navigation (window));

	area = ask_caret_navigation (window);
	g_assert_nonnull (area);
	click_button (area, "_Enable");
	g_assert_null (find_message_area (window));
	g_assert_true (get_caret_navigation (window));
	focus = gtk_window_get_focus (GTK_WINDOW (window));
	g_assert_true (EV_IS_VIEW (focus));
	g_assert_true (g_settings_get_boolean (settings, "show-caret-navigation-message"));

	/* Turning it off does not ask */
	g_assert_null (ask_caret_navigation (window));
	g_assert_false (get_caret_navigation (window));

	area = ask_caret_navigation (window);
	check = find_widget_of_type (area, GTK_TYPE_CHECK_BUTTON);
	gtk_check_button_set_active (GTK_CHECK_BUTTON (check), TRUE);
	click_button (area, "_Enable");
	g_assert_false (g_settings_get_boolean (settings, "show-caret-navigation-message"));
	g_assert_null (ask_caret_navigation (window));
	g_assert_null (ask_caret_navigation (window));
	g_assert_true (get_caret_navigation (window));

	g_settings_reset (settings, "show-caret-navigation-message");
	gtk_window_destroy (GTK_WINDOW (window));
}

#ifdef EV_TEST_HAVE_XTEST
/* GTK 4 cannot create input events: send real ones through the XTEST
 * extension of the X server */
static gboolean
xtest_available (void)
{
	GdkDisplay *display = gdk_display_get_default ();
	int event_base, error_base, major, minor;

	return GDK_IS_X11_DISPLAY (display) &&
		XTestQueryExtension (gdk_x11_display_get_xdisplay (display),
				     &event_base, &error_base, &major, &minor);
}

/* There is no window manager to give it the focus */
static void
xtest_focus_window (GtkWidget *window)
{
	GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (window));
	Display    *xdisplay = gdk_x11_display_get_xdisplay (gdk_surface_get_display (surface));

	XSetInputFocus (xdisplay, gdk_x11_surface_get_xid (surface),
			RevertToParent, CurrentTime);
	XSync (xdisplay, False);
	ev_test_wait_until (gtk_window_is_active (GTK_WINDOW (window)));
}

/* In the middle of @widget */
static void
xtest_click (GtkWidget *widget)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));
	GtkNative *native = gtk_widget_get_native (widget);
	graphene_point_t point;
	gdouble sx, sy;

	g_assert_true (gtk_widget_compute_point (widget, GTK_WIDGET (native),
						 &GRAPHENE_POINT_INIT (gtk_widget_get_width (widget) / 2,
								       gtk_widget_get_height (widget) / 2),
						 &point));
	gtk_native_get_surface_transform (native, &sx, &sy);
	XWarpPointer (xdisplay, None,
		      gdk_x11_surface_get_xid (gtk_native_get_surface (native)),
		      0, 0, 0, 0, point.x + sx, point.y + sy);
	XTestFakeButtonEvent (xdisplay, GDK_BUTTON_PRIMARY, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, GDK_BUTTON_PRIMARY, False, CurrentTime);
	XSync (xdisplay, False);
}

static void
xtest_key (KeySym key)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gdk_display_get_default ());

	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), False, CurrentTime);
	XSync (xdisplay, False);
}

static void
wait_for_layout (GtkWidget *widget)
{
	ev_test_wait_until (gtk_widget_get_mapped (widget) && gtk_widget_get_width (widget) > 0);
	g_assert_cmpint (gtk_widget_get_width (widget), >, 0);
}
#endif

/* With the mouse and the keyboard */
static void
test_input (void)
{
#ifdef EV_TEST_HAVE_XTEST
	EvWindow  *window;
	GtkWidget *plain_window;
	GtkWidget *area;
	GtkWidget *button;
	gint       response = 0;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}
	if (!xtest_available ()) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		return;
	}

	area = open_with_error (&window);
	button = find_button (area, NULL);
	wait_for_layout (button);
	xtest_click (button);
	ev_test_wait_until (find_message_area (window) == NULL);
	g_assert_null (find_message_area (window));
	gtk_window_destroy (GTK_WINDOW (window));

	/* Without an action for Escape in the window, as when it shows the
	 * recent documents */
	plain_window = gtk_window_new ();
	area = ev_message_area_new (GTK_MESSAGE_ERROR, "Error", NULL);
	g_signal_connect (area, "response", G_CALLBACK (response_cb), &response);
	gtk_window_set_child (GTK_WINDOW (plain_window), area);
	gtk_window_present (GTK_WINDOW (plain_window));
	wait_for_layout (area);
	xtest_focus_window (plain_window);
	g_assert_true (gtk_widget_grab_focus (find_button (area, NULL)));
	xtest_key (XK_Escape);
	ev_test_wait_until (response != 0);
	g_assert_cmpint (response, ==, GTK_RESPONSE_CANCEL);
	gtk_window_destroy (GTK_WINDOW (plain_window));

	/* Tab goes from the buttons of the message to the one to close */
	window = open_document ();
	xtest_focus_window (GTK_WIDGET (window));
	area = ask_caret_navigation (window);
	button = find_button (area, "_Enable");
	wait_for_layout (button);
	g_assert_true (gtk_widget_grab_focus (button));
	xtest_key (XK_Tab);
	ev_test_wait_until (gtk_window_get_focus (GTK_WINDOW (window)) == find_button (area, NULL));
	g_assert_true (gtk_window_get_focus (GTK_WINDOW (window)) == find_button (area, NULL));
	g_assert_true (gtk_widget_grab_focus (button));
	xtest_key (XK_Return);
	ev_test_wait_until (get_caret_navigation (window));
	g_assert_true (get_caret_navigation (window));
	g_assert_null (find_message_area (window));
	gtk_window_destroy (GTK_WINDOW (window));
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

	/* The tests have no accessibility: this one does not need its bus */
	g_setenv ("GTK_A11Y", "test", TRUE);

	if (!ev_init ())
		g_error ("No document backends found");

	if (ev_test_init_gtk ()) {
		/* The windows belong to the application */
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);
	}

	g_test_add_func ("/shell/message-area/responses", test_responses);
	g_test_add_func ("/shell/message-area/accessible-name", test_accessible_name);
	g_test_add_func ("/shell/message-area/error", test_error);
	g_test_add_func ("/shell/message-area/caret-navigation", test_caret_navigation);
	g_test_add_func ("/shell/message-area/input", test_input);

	result = g_test_run ();

	g_clear_object (&application);
	ev_shutdown ();

	return result;
}
