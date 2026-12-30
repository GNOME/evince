/*
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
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

#include <gio/gunixfdlist.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <string.h>
#include <sys/stat.h>

#include "ev-application.h"
#include "ev-init.h"
#include "ev-test-utils.h"
#include "ev-view.h"
#include "ev-window.h"

#define PORTAL_PATH "/org/freedesktop/portal/desktop"

/* The portal that opens the links, on a private bus */
static const gchar portal_xml[] =
	"<node>"
	"  <interface name='org.freedesktop.portal.OpenURI'>"
	"    <method name='OpenURI'>"
	"      <arg type='s' name='parent_window' direction='in'/>"
	"      <arg type='s' name='uri' direction='in'/>"
	"      <arg type='a{sv}' name='options' direction='in'/>"
	"      <arg type='o' name='handle' direction='out'/>"
	"    </method>"
	"    <method name='OpenFile'>"
	"      <arg type='s' name='parent_window' direction='in'/>"
	"      <arg type='h' name='fd' direction='in'/>"
	"      <arg type='a{sv}' name='options' direction='in'/>"
	"      <arg type='o' name='handle' direction='out'/>"
	"    </method>"
	"    <property name='version' type='u' access='read'/>"
	"  </interface>"
	"</node>";

typedef struct {
	GMainLoop *loop;
	gboolean   ready;  /* atomic */
	gchar     *opened; /* atomic: the URI, or "fd:" and the file */
} Portal;

static Portal portal;

static void
portal_method_call (GDBusConnection       *connection,
		    const gchar           *sender,
		    const gchar           *object_path,
		    const gchar           *interface_name,
		    const gchar           *method_name,
		    GVariant              *parameters,
		    GDBusMethodInvocation *invocation,
		    gpointer               user_data)
{
	g_autoptr(GVariant) options = g_variant_get_child_value (parameters, 2);
	g_autofree gchar   *handle = NULL;
	g_autofree gchar   *client = g_strdelimit (g_strdup (sender + 1), ".", '_');
	const gchar        *token = "none";
	gchar              *opened;

	if (g_str_equal (method_name, "OpenFile")) {
		GUnixFDList      *fds = g_dbus_message_get_unix_fd_list (g_dbus_method_invocation_get_message (invocation));
		g_autofree gchar *path = g_test_build_filename (G_TEST_DIST, "data", "shapes.pdf", NULL);
		struct stat       received;
		struct stat       expected;

		g_assert_no_errno (fstat (g_unix_fd_list_peek_fds (fds, NULL)[0], &received));
		g_assert_no_errno (stat (path, &expected));
		if (received.st_dev == expected.st_dev && received.st_ino == expected.st_ino)
			opened = g_strdup ("fd:shapes.pdf");
		else
			opened = g_strdup ("fd:another file");
	} else {
		g_variant_get_child (parameters, 1, "s", &opened);
	}

	g_variant_lookup (options, "handle_token", "&s", &token);
	handle = g_strdup_printf (PORTAL_PATH "/request/%s/%s", client, token);
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(o)", handle));
	g_dbus_connection_emit_signal (connection, sender, handle,
				       "org.freedesktop.portal.Request", "Response",
				       g_variant_new ("(ua{sv})", 0, NULL), NULL);

	g_atomic_pointer_set (&portal.opened, opened);
}

static GVariant *
portal_get_property (GDBusConnection  *connection,
		     const gchar      *sender,
		     const gchar      *object_path,
		     const gchar      *interface_name,
		     const gchar      *property_name,
		     GError          **error,
		     gpointer          user_data)
{
	return g_variant_new_uint32 (3);
}

static void
portal_name_acquired (GDBusConnection *connection,
		      const gchar     *name,
		      gpointer         user_data)
{
	g_atomic_int_set (&portal.ready, TRUE);
}

/* In a thread, as GTK makes synchronous calls to the portal */
static gpointer
portal_thread (gpointer data)
{
	static const GDBusInterfaceVTable vtable = { portal_method_call, portal_get_property };
	g_autoptr(GMainContext)    context = g_main_context_new ();
	g_autoptr(GDBusConnection) connection = NULL;
	g_autoptr(GDBusNodeInfo)   info = NULL;
	g_autoptr(GError)          error = NULL;
	guint                      owner_id;

	g_main_context_push_thread_default (context);
	portal.loop = g_main_loop_new (context, FALSE);

	connection = g_dbus_connection_new_for_address_sync (data,
							     G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
							     G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
							     NULL, NULL, &error);
	g_assert_no_error (error);
	info = g_dbus_node_info_new_for_xml (portal_xml, &error);
	g_assert_no_error (error);
	g_dbus_connection_register_object (connection, PORTAL_PATH, info->interfaces[0],
					   &vtable, NULL, NULL, &error);
	g_assert_no_error (error);
	owner_id = g_bus_own_name_on_connection (connection, "org.freedesktop.portal.Desktop",
						 G_BUS_NAME_OWNER_FLAGS_NONE,
						 portal_name_acquired, NULL, NULL, NULL);

	g_main_loop_run (portal.loop);

	g_bus_unown_name (owner_id);
	g_dbus_connection_close_sync (connection, NULL, NULL);
	g_main_context_pop_thread_default (context);

	return NULL;
}

static GtkWidget *
find_view (GtkWidget *widget)
{
	GtkWidget *child;
	GtkWidget *view = NULL;

	if (EV_IS_VIEW (widget))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && view == NULL;
	     child = gtk_widget_get_next_sibling (child))
		view = find_view (child);

	return view;
}

/* Opens @uri as a link of the document, or the help if it is NULL */
static void
check_external_link (const gchar *uri,
		     const gchar *expected)
{
	EvWindow         *window;
	g_autofree gchar *opened = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	window = ev_window_new ();
	g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);

	if (uri != NULL) {
		EvLinkAction *action = ev_link_action_new_external_uri (uri);
		EvLink       *link = ev_link_new (NULL, action);

		ev_view_handle_link (EV_VIEW (find_view (GTK_WIDGET (window))), link);
		g_object_unref (link);
		g_object_unref (action);
	} else {
		g_action_group_activate_action (G_ACTION_GROUP (window), "help", NULL);
	}

	ev_test_wait_until (g_atomic_pointer_get (&portal.opened) != NULL);
	opened = g_atomic_pointer_exchange (&portal.opened, NULL);
	g_assert_cmpstr (opened, ==, expected);

	/* The launcher keeps the window until the portal answers */
	gtk_window_destroy (GTK_WINDOW (window));
	ev_test_wait_until (window == NULL);
	g_assert_null (window);
}

/* As gvfs does */
static GFile *
get_mailto_file (GVfs        *vfs,
		 const gchar *uri,
		 gpointer     user_data)
{
	g_autofree gchar *new_uri = NULL;

	if (g_str_has_prefix (uri, "mailto:/"))
		return NULL;

	new_uri = g_strconcat ("mailto:///", uri + strlen ("mailto:"), NULL);

	return g_file_new_for_uri (new_uri);
}

/* Issue #2078: the address changed on its way through a GFile */
static void
test_mailto (void)
{
	g_vfs_register_uri_scheme (g_vfs_get_default (), "mailto",
				   get_mailto_file, NULL, NULL,
				   get_mailto_file, NULL, NULL);

	check_external_link ("mailto:example@example.com", "mailto:example@example.com");
}

/* The portal does not open files by their URI */
static void
test_file (void)
{
	g_autofree gchar *uri = ev_test_get_uri ("shapes.pdf");

	check_external_link (uri, "fd:shapes.pdf");
}

static void
test_help (void)
{
	check_external_link (NULL, "help:evince");
}

int
main (int argc, char *argv[])
{
	g_autofree gchar *display = g_strdup (g_getenv ("DISPLAY"));
	g_autofree gchar *runtime_dir = g_strdup (g_getenv ("XDG_RUNTIME_DIR"));
	EvApplication    *application = NULL;
	/* Never freed: that waits for the last user of the session bus */
	static GTestDBus *bus;
	GThread          *thread = NULL;
	GError           *error = NULL;
	g_autofree gchar *dir = NULL;
	GLogLevelFlags    fatal_mask;
	int               result;

	g_test_init (&argc, &argv, NULL);

	/* No applications to open the links with, only the portal */
	dir = g_dir_make_tmp ("test-ev-external-links-XXXXXX", &error);
	g_assert_no_error (error);
	g_setenv ("XDG_DATA_HOME", dir, TRUE);
	g_setenv ("XDG_DATA_DIRS", dir, TRUE);
	g_setenv ("XDG_CONFIG_HOME", dir, TRUE);
	g_setenv ("XDG_CONFIG_DIRS", dir, TRUE);
	g_setenv ("GDK_DEBUG", "portals", TRUE);
	g_setenv ("GIO_USE_PORTALS", "1", TRUE);
	g_setenv ("GTK_IM_MODULE", "gtk-im-context-simple", TRUE);

	bus = g_test_dbus_new (G_TEST_DBUS_NONE);
	g_test_dbus_up (bus);
	/* The bus forgets the display */
	if (display != NULL)
		g_setenv ("DISPLAY", display, TRUE);
	if (runtime_dir != NULL)
		g_setenv ("XDG_RUNTIME_DIR", runtime_dir, TRUE);

	if (!ev_init ())
		g_error ("No document backends found");

	/* GDK warns on Wayland that there is no portal with the settings */
	fatal_mask = g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
	if (ev_test_init_gtk ()) {
		g_log_set_always_fatal (fatal_mask);
		application = ev_application_new ();
		g_application_register (G_APPLICATION (application), NULL, &error);
		g_assert_no_error (error);

		thread = g_thread_new ("portal", portal_thread,
				       (gpointer) g_test_dbus_get_bus_address (bus));
		ev_test_wait_until (g_atomic_int_get (&portal.ready));
		g_assert_true (g_atomic_int_get (&portal.ready));
	}

	g_test_add_func ("/shell/external-links/mailto", test_mailto);
	g_test_add_func ("/shell/external-links/file", test_file);
	g_test_add_func ("/shell/external-links/help", test_help);

	result = g_test_run ();

	if (thread != NULL) {
		g_main_loop_quit (portal.loop);
		g_thread_join (thread);
		g_main_loop_unref (portal.loop);
	}
	g_clear_object (&application);
	ev_shutdown ();
	g_test_dbus_stop (bus);
	g_rmdir (dir);

	return result;
}
