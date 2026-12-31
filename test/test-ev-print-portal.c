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

#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <evince-view.h>

#include "ev-test-utils.h"

#define PORTAL_PATH "/org/freedesktop/portal/desktop"

/* The print portal, on a private bus */
static const gchar portal_xml[] =
	"<node>"
	"  <interface name='org.freedesktop.portal.Print'>"
	"    <method name='PreparePrint'>"
	"      <arg type='s' name='parent_window' direction='in'/>"
	"      <arg type='s' name='title' direction='in'/>"
	"      <arg type='a{sv}' name='settings' direction='in'/>"
	"      <arg type='a{sv}' name='page_setup' direction='in'/>"
	"      <arg type='a{sv}' name='options' direction='in'/>"
	"      <arg type='o' name='handle' direction='out'/>"
	"    </method>"
	"    <method name='Print'>"
	"      <arg type='s' name='parent_window' direction='in'/>"
	"      <arg type='s' name='title' direction='in'/>"
	"      <arg type='h' name='fd' direction='in'/>"
	"      <arg type='a{sv}' name='options' direction='in'/>"
	"      <arg type='o' name='handle' direction='out'/>"
	"    </method>"
	"    <property name='version' type='u' access='read'/>"
	"  </interface>"
	"</node>";

typedef struct {
	GMainLoop *loop;
	gboolean   ready;   /* atomic */
	gboolean   printed; /* atomic */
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
	g_autoptr(GVariant) settings = NULL;
	g_autoptr(GVariant) page_setup = NULL;
	g_autoptr(GVariant) options = NULL;
	g_autofree gchar   *client = NULL;
	g_autofree gchar   *handle = NULL;
	const gchar        *token = "none";
	GVariantBuilder     results;

	if (g_str_equal (method_name, "Print")) {
		g_atomic_int_set (&portal.printed, TRUE);
		g_dbus_method_invocation_return_value (invocation,
						       g_variant_new ("(o)", PORTAL_PATH "/request/print"));
		return;
	}

	/* Accept the dialog as it is */
	g_variant_get (parameters, "(ss@a{sv}@a{sv}@a{sv})",
		       NULL, NULL, &settings, &page_setup, &options);
	g_variant_builder_init (&results, G_VARIANT_TYPE_VARDICT);
	g_variant_builder_add (&results, "{sv}", "settings", settings);
	g_variant_builder_add (&results, "{sv}", "page-setup", page_setup);
	g_variant_builder_add (&results, "{sv}", "token", g_variant_new_uint32 (1));

	g_variant_lookup (options, "handle_token", "&s", &token);
	client = g_strdelimit (g_strdup (sender + 1), ".", '_');
	handle = g_strdup_printf (PORTAL_PATH "/request/%s/%s", client, token);
	g_dbus_method_invocation_return_value (invocation, g_variant_new ("(o)", handle));
	g_dbus_connection_emit_signal (connection, sender, handle,
				       "org.freedesktop.portal.Request", "Response",
				       g_variant_new ("(ua{sv})", 0, &results), NULL);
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

/* Keeps a weak pointer to the operation of GTK */
static gboolean
begin_print_hook (GSignalInvocationHint *hint,
		  guint                  n_values,
		  const GValue          *values,
		  gpointer               data)
{
	g_set_weak_pointer ((GObject **) data, g_value_get_object (&values[0]));

	return FALSE;
}

/* As EvWindow does */
static void
print_done_cb (EvPrintOperation       *op,
	       GtkPrintOperationResult result,
	       gchar                 **output)
{
	GtkPrintSettings *settings = ev_print_operation_get_print_settings (op);

	g_assert_cmpint (result, ==, GTK_PRINT_OPERATION_RESULT_APPLY);
	/* GTK does not remove the file it gives to the portal */
	*output = g_filename_from_uri (gtk_print_settings_get (settings, GTK_PRINT_SETTINGS_OUTPUT_URI),
				       NULL, NULL);
	g_object_unref (op);
}

/* GTK sends the file to the portal after it says that the operation is
 * done, and its status still changes then */
static void
test_status_after_done (void)
{
	EvDocument       *document;
	EvPrintOperation *op;
	GObject          *gtk_op = NULL;
	gpointer          gtk_op_class;
	g_autofree gchar *output = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return;
	}

	document = ev_test_load_document_or_fail ("shapes.pdf");
	if (ev_test_document_is_sandboxed (document)) {
		g_test_skip ("Documents in the sandbox are printed with the exporter");
		g_object_unref (document);
		return;
	}

	op = ev_print_operation_new (document);
	g_assert_nonnull (op);
	g_object_add_weak_pointer (G_OBJECT (op), (gpointer *) &op);
	g_signal_connect (op, "done", G_CALLBACK (print_done_cb), &output);

	gtk_op_class = g_type_class_ref (GTK_TYPE_PRINT_OPERATION);
	g_signal_add_emission_hook (g_signal_lookup ("begin-print", GTK_TYPE_PRINT_OPERATION), 0,
				    begin_print_hook, &gtk_op, NULL);

	ev_print_operation_run (op, NULL);

	ev_test_wait_until (op == NULL);
	g_assert_null (op);
	g_assert_nonnull (gtk_op);

	/* GTK keeps its operation until the portal answers */
	ev_test_wait_until (gtk_op == NULL);
	g_assert_null (gtk_op);
	g_assert_true (g_atomic_int_get (&portal.printed));

	g_type_class_unref (gtk_op_class);
	g_unlink (output);
	g_object_unref (document);
}

int
main (int argc, char *argv[])
{
	g_autofree gchar *display = g_strdup (g_getenv ("DISPLAY"));
	g_autofree gchar *runtime_dir = g_strdup (g_getenv ("XDG_RUNTIME_DIR"));
	/* Never freed: that waits for the last user of the session bus */
	static GTestDBus *bus;
	GThread          *thread = NULL;
	int               result;

	g_test_init (&argc, &argv, NULL);

	g_setenv ("GDK_DEBUG", "portals", TRUE);

	bus = g_test_dbus_new (G_TEST_DBUS_NONE);
	g_test_dbus_up (bus);
	/* The bus forgets the display */
	if (display != NULL)
		g_setenv ("DISPLAY", display, TRUE);
	if (runtime_dir != NULL)
		g_setenv ("XDG_RUNTIME_DIR", runtime_dir, TRUE);

	if (!ev_init ())
		g_error ("No document backends found");

	/* GTK warns that the portal has no settings, and no place for the
	 * options of Evince in its dialog */
	g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);

	if (ev_test_init_gtk ()) {
		/* Do not look for the printers of the system or the network */
		g_object_set (gtk_settings_get_default (),
			      "gtk-print-backends", "file", NULL);

		thread = g_thread_new ("portal", portal_thread,
				       (gpointer) g_test_dbus_get_bus_address (bus));
		ev_test_wait_until (g_atomic_int_get (&portal.ready));
		g_assert_true (g_atomic_int_get (&portal.ready));
	}

	g_test_add_func ("/libview/print-portal/status-after-done", test_status_after_done);

	result = g_test_run ();

	if (thread != NULL) {
		g_main_loop_quit (portal.loop);
		g_thread_join (thread);
		g_main_loop_unref (portal.loop);
	}
	ev_shutdown ();
	g_test_dbus_stop (bus);

	return result;
}
