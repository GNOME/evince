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

#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <gst/gst.h>

#include "ev-media-player.h"

/* Writes a short Theora video, or returns FALSE if it cannot */
static gboolean
make_video (const gchar *path)
{
	GstElement *pipeline;
	GstBus     *bus;
	GstMessage *message;
	gchar      *description;
	gboolean    done;

	description = g_strdup_printf ("videotestsrc num-buffers=10 ! "
				       "video/x-raw,width=64,height=48,framerate=10/1 ! "
				       "theoraenc ! oggmux ! filesink location=\"%s\"",
				       path);
	pipeline = gst_parse_launch (description, NULL);
	g_free (description);
	if (pipeline == NULL)
		return FALSE;

	gst_element_set_state (pipeline, GST_STATE_PLAYING);
	bus = gst_element_get_bus (pipeline);
	message = gst_bus_timed_pop_filtered (bus, 10 * GST_SECOND,
					      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
	done = message != NULL && GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS;
	g_clear_pointer (&message, gst_message_unref);
	gst_object_unref (bus);
	gst_element_set_state (pipeline, GST_STATE_NULL);
	gst_object_unref (pipeline);

	return done;
}

static gboolean
timeout_cb (gpointer user_data)
{
	*(gboolean *) user_data = TRUE;

	return G_SOURCE_REMOVE;
}

/* Issue #2175: on Wayland the player handed GStreamer the X11 window of
 * its drawing area, which does not exist, and the video opened in a
 * window of its own */
static void
test_media_player_play (void)
{
	GError    *error = NULL;
	EvPage    *page;
	EvMedia   *media;
	GtkWidget *window;
	gchar     *dir, *path, *uri;
	gboolean   timed_out = FALSE;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

	dir = g_dir_make_tmp ("test-ev-media-player-XXXXXX", &error);
	g_assert_no_error (error);
	path = g_build_filename (dir, "video.ogv", NULL);
	if (!make_video (path)) {
		g_test_skip ("Cannot encode a Theora video");
		g_unlink (path);
		g_rmdir (dir);
		g_free (path);
		g_free (dir);
		return;
	}
	uri = g_filename_to_uri (path, NULL, &error);
	g_assert_no_error (error);

	page = ev_page_new (0);
	media = ev_media_new_for_uri (page, uri);
	ev_media_set_show_controls (media, TRUE);

	window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	gtk_container_add (GTK_CONTAINER (window), ev_media_player_new (media));
	gtk_window_set_default_size (GTK_WINDOW (window), 64, 80);
	gtk_widget_show_all (window);

	g_timeout_add (2000, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);

	gtk_widget_destroy (window);
	while (g_main_context_iteration (NULL, FALSE));

	g_object_unref (media);
	g_object_unref (page);
	g_unlink (path);
	g_rmdir (dir);
	g_free (uri);
	g_free (path);
	g_free (dir);
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);
	gst_init (&argc, &argv);

	g_test_add_func ("/libview/media-player/play", test_media_player_play);

	return g_test_run ();
}
