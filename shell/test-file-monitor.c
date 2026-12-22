/*
 * Copyright (C) 2026 Darafei Praliaskouski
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

#include "ev-file-monitor.c"

static void
changed_cb (EvFileMonitor *ev_monitor,
	    guint         *count)
{
	(*count)++;
}

static void
emit_event (EvFileMonitor     *ev_monitor,
	    GFileMonitorEvent  event)
{
	ev_file_monitor_changed_cb (NULL, NULL, NULL, event, ev_monitor);
}

static void
test_coalesce (void)
{
	EvFileMonitor        *ev_monitor = g_object_new (EV_TYPE_FILE_MONITOR, NULL);
	EvFileMonitorPrivate *priv = GET_PRIVATE (ev_monitor);
	guint                 count = 0;
	gint                  i;

	g_signal_connect (ev_monitor, "changed", G_CALLBACK (changed_cb), &count);

	for (i = 0; i < 3; i++) {
		emit_event (ev_monitor, G_FILE_MONITOR_EVENT_CHANGED);
		emit_event (ev_monitor, G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT);
	}
	g_assert_cmpuint (count, ==, 0);

	while (count == 0)
		g_main_context_iteration (NULL, TRUE);
	g_assert_cmpuint (count, ==, 1);
	g_assert_cmpuint (priv->timeout_id, ==, 0);

	g_object_unref (ev_monitor);
}

/* When the file changes again, the time to wait is the one of a file that
 * is being written */
static void
test_change_after_done (void)
{
	EvFileMonitor        *ev_monitor = g_object_new (EV_TYPE_FILE_MONITOR, NULL);
	EvFileMonitorPrivate *priv = GET_PRIVATE (ev_monitor);
	gint64                done_time;
	GSource              *source;

	emit_event (ev_monitor, G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT);
	source = g_main_context_find_source_by_id (NULL, priv->timeout_id);
	g_assert_nonnull (source);
	done_time = g_source_get_ready_time (source);

	emit_event (ev_monitor, G_FILE_MONITOR_EVENT_CHANGED);
	source = g_main_context_find_source_by_id (NULL, priv->timeout_id);
	g_assert_nonnull (source);
	g_assert_cmpint (g_source_get_ready_time (source), >, done_time + 4 * G_USEC_PER_SEC);

	g_object_unref (ev_monitor);
}

static void
test_finalize (void)
{
	EvFileMonitor        *ev_monitor = g_object_new (EV_TYPE_FILE_MONITOR, NULL);
	EvFileMonitorPrivate *priv = GET_PRIVATE (ev_monitor);
	guint                 timeout_id;

	emit_event (ev_monitor, G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT);
	timeout_id = priv->timeout_id;
	g_assert_cmpuint (timeout_id, !=, 0);

	g_object_unref (ev_monitor);
	g_assert_null (g_main_context_find_source_by_id (NULL, timeout_id));
}

int
main (int argc, char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/shell/file-monitor/coalesce", test_coalesce);
	g_test_add_func ("/shell/file-monitor/change-after-done", test_change_after_done);
	g_test_add_func ("/shell/file-monitor/finalize", test_finalize);

	return g_test_run ();
}
