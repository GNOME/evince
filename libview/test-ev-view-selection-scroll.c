/* test-ev-view-selection-scroll.c
 *  this file is part of evince, a gnome document viewer
 *
 * Evince is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Evince is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include "config.h"

#include <unistd.h>
#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include <evince-document.h>
#include <evince-view.h>

#define TIMEOUT_SECONDS 10

/* One page, larger than the window in both directions. */
static gchar *
write_pdf (void)
{
	const gchar *objects[] = {
		"<< /Type /Catalog /Pages 2 0 R >>",
		"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
		"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 2000 2000] >>",
	};
	GString *pdf = g_string_new ("%PDF-1.4\n");
	gsize    offsets[G_N_ELEMENTS (objects)];
	gsize    xref;
	GError  *error = NULL;
	gchar   *path;
	guint    i;
	gint     fd;

	for (i = 0; i < G_N_ELEMENTS (objects); i++) {
		offsets[i] = pdf->len;
		g_string_append_printf (pdf, "%u 0 obj\n%s\nendobj\n", i + 1, objects[i]);
	}

	xref = pdf->len;
	g_string_append_printf (pdf, "xref\n0 %u\n0000000000 65535 f \n",
				(guint) G_N_ELEMENTS (objects) + 1);
	for (i = 0; i < G_N_ELEMENTS (objects); i++)
		g_string_append_printf (pdf, "%010" G_GSIZE_FORMAT " 00000 n \n", offsets[i]);
	g_string_append_printf (pdf,
				"trailer\n<< /Size %u /Root 1 0 R >>\nstartxref\n%" G_GSIZE_FORMAT "\n%%%%EOF\n",
				(guint) G_N_ELEMENTS (objects) + 1, xref);

	fd = g_file_open_tmp ("test-ev-view-selection-scroll-XXXXXX.pdf", &path, &error);
	g_assert_no_error (error);
	close (fd);
	g_file_set_contents (path, pdf->str, pdf->len, &error);
	g_assert_no_error (error);
	g_string_free (pdf, TRUE);

	return path;
}

static gboolean
timeout_cb (gpointer data)
{
	*(gboolean *) data = TRUE;

	return G_SOURCE_REMOVE;
}

static gboolean
can_scroll (GtkAdjustment *adjustment)
{
	return gtk_adjustment_get_upper (adjustment) -
	       gtk_adjustment_get_page_size (adjustment) > 200;
}

static gboolean
wait_for_scrollable (GtkScrollable *scrollable)
{
	gboolean timed_out = FALSE;
	guint    timeout_id;

	timeout_id = g_timeout_add_seconds (TIMEOUT_SECONDS, timeout_cb, &timed_out);
	while (!timed_out) {
		if (can_scroll (gtk_scrollable_get_hadjustment (scrollable)) &&
		    can_scroll (gtk_scrollable_get_vadjustment (scrollable))) {
			g_source_remove (timeout_id);
			return TRUE;
		}
		g_main_context_iteration (NULL, TRUE);
	}

	return FALSE;
}

static void
send_button_event (GtkWidget      *widget,
		   GdkEventType    type,
		   gdouble         x,
		   gdouble         y)
{
	GdkEvent *event = gdk_event_new (type);
	GdkSeat  *seat = gdk_display_get_default_seat (gtk_widget_get_display (widget));

	event->button.window = g_object_ref (gtk_widget_get_window (widget));
	event->button.x = x;
	event->button.y = y;
	event->button.button = 1;
	event->button.time = GDK_CURRENT_TIME;
	gdk_event_set_device (event, gdk_seat_get_pointer (seat));
	gtk_widget_event (widget, event);
	gdk_event_free (event);
}

static void
send_motion_event (GtkWidget *widget,
		   gdouble    x,
		   gdouble    y)
{
	GdkEvent *event = gdk_event_new (GDK_MOTION_NOTIFY);
	GdkSeat  *seat = gdk_display_get_default_seat (gtk_widget_get_display (widget));

	event->motion.window = g_object_ref (gtk_widget_get_window (widget));
	event->motion.x = x;
	event->motion.y = y;
	event->motion.state = GDK_BUTTON1_MASK;
	event->motion.time = GDK_CURRENT_TIME;
	gdk_event_set_device (event, gdk_seat_get_pointer (seat));
	gtk_widget_event (widget, event);
	gdk_event_free (event);
}

/* Selecting with the pointer below the view scrolls down only. */
static void
test_scroll_below_view (void)
{
	EvDocumentModel *model;
	EvDocument      *document;
	GtkWidget       *window;
	GtkWidget       *swindow;
	GtkWidget       *view;
	GtkAdjustment   *hadj, *vadj;
	GtkAllocation    allocation;
	GdkSeat         *seat;
	GError          *error = NULL;
	gchar           *path, *uri;
	gdouble          hvalue, vvalue;
	gint             origin_x, origin_y;
	gint             x, y;

	path = write_pdf ();
	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);

	document = ev_document_factory_get_document (uri, &error);
	if (document == NULL) {
		g_test_skip (error->message);
		g_clear_error (&error);
		goto out;
	}

	model = ev_document_model_new_with_document (document);
	ev_document_model_set_sizing_mode (model, EV_SIZING_FREE);
	ev_document_model_set_scale (model, 1.0);

	window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	gtk_window_set_default_size (GTK_WINDOW (window), 400, 300);
	gtk_window_move (GTK_WINDOW (window), 0, 0);
	swindow = gtk_scrolled_window_new (NULL, NULL);
	view = ev_view_new ();
	ev_view_set_model (EV_VIEW (view), model);
	gtk_container_add (GTK_CONTAINER (swindow), view);
	gtk_container_add (GTK_CONTAINER (window), swindow);
	gtk_widget_show_all (window);

	g_assert_true (wait_for_scrollable (GTK_SCROLLABLE (view)));

	hadj = gtk_scrollable_get_hadjustment (GTK_SCROLLABLE (view));
	vadj = gtk_scrollable_get_vadjustment (GTK_SCROLLABLE (view));
	gtk_adjustment_set_value (hadj, 100);
	gtk_adjustment_set_value (vadj, 100);
	while (g_main_context_iteration (NULL, FALSE));
	hvalue = gtk_adjustment_get_value (hadj);
	vvalue = gtk_adjustment_get_value (vadj);

	/* The scroll timeout reads the pointer position from the display. */
	gtk_widget_get_allocation (view, &allocation);
	gdk_window_get_origin (gtk_widget_get_window (view), &origin_x, &origin_y);
	x = allocation.width / 2;
	y = allocation.height + 100;
	seat = gdk_display_get_default_seat (gtk_widget_get_display (view));
	gdk_device_warp (gdk_seat_get_pointer (seat),
			 gtk_widget_get_screen (view),
			 origin_x + x, origin_y + y);
	gdk_display_sync (gtk_widget_get_display (view));
	ev_document_misc_get_pointer_position (view, &x, &y);
	if (y <= allocation.height) {
		g_test_skip ("Could not move the pointer below the view");
		goto destroy;
	}

	send_button_event (view, GDK_BUTTON_PRESS, allocation.width / 2, allocation.height / 2);
	/* The first motion event adds the scroll timeout, the second one
	 * scrolls at once. */
	send_motion_event (view, x, y);
	send_motion_event (view, x, y);

	g_assert_cmpfloat (gtk_adjustment_get_value (vadj), >, vvalue);
	g_assert_cmpfloat (gtk_adjustment_get_value (hadj), ==, hvalue);

	send_button_event (view, GDK_BUTTON_RELEASE, x, y);
destroy:
	gtk_widget_destroy (window);
	/* Render jobs may still be running in the scheduler thread */
	ev_job_scheduler_wait ();
	g_object_unref (model);
	g_object_unref (document);
out:
	g_unlink (path);
	g_free (uri);
	g_free (path);
}

int
main (int argc, char *argv[])
{
	int ret;

	g_test_init (&argc, &argv, NULL);

	/* 77 tells meson that the test was skipped. */
	if (!gtk_init_check (&argc, &argv)) {
		g_printerr ("No display available\n");
		return 77;
	}

	ev_init ();

	g_test_add_func ("/libview/selection-scroll/below-view",
			 test_scroll_below_view);

	ret = g_test_run ();
	ev_shutdown ();

	return ret;
}
