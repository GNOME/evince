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

#include "ev-page-action-widget.h"
#include "ev-test-utils.h"

static void
activate_link_cb (EvPageActionWidget *action_widget,
		  EvLink             *link,
		  gchar             **label)
{
	EvLinkAction *action = ev_link_get_action (link);
	EvLinkDest *dest = ev_link_action_get_dest (action);

	g_free (*label);
	*label = g_strdup (ev_link_dest_get_page_label (dest));
}

static GtkWidget *
get_entry (GtkWidget *action_widget)
{
	GtkWidget *hbox = gtk_bin_get_child (GTK_BIN (action_widget));
	GList *children = gtk_container_get_children (GTK_CONTAINER (hbox));
	GtkWidget *entry = children->data;

	g_list_free (children);
	g_assert_true (GTK_IS_ENTRY (entry));

	return entry;
}

static gchar *
activate_with_text (GtkWidget   *action_widget,
		    const gchar *text)
{
	GtkWidget *entry = get_entry (action_widget);
	gchar *label = NULL;
	gulong id;

	id = g_signal_connect (action_widget, "activate-link",
			       G_CALLBACK (activate_link_cb), &label);
	gtk_entry_set_text (GTK_ENTRY (entry), text);
	g_signal_emit_by_name (entry, "activate");
	g_signal_handler_disconnect (action_widget, id);

	return label;
}

/* Issue #2123: in a document with an outline, labels such as 6-133 went
 * to the outline search instead of the page
 */
static void
test_page_label_with_outline (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *action_widget;
	gchar *label;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif
	g_assert_true (ev_document_links_has_document_links (EV_DOCUMENT_LINKS (document)));

	model = ev_document_model_new_with_document (document);
	action_widget = g_object_ref_sink (g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL));
	ev_page_action_widget_set_model (EV_PAGE_ACTION_WIDGET (action_widget), model);

	label = activate_with_text (action_widget, "6-133");
	g_assert_cmpstr (label, ==, "6-133");
	g_free (label);

	/* Spaces around the label, e.g. when pasted */
	label = activate_with_text (action_widget, " 6-132 ");
	g_assert_cmpstr (label, ==, "6-132");
	g_free (label);

	/* A page number is still a page */
	label = activate_with_text (action_widget, "2");
	g_assert_cmpstr (label, ==, "2");
	g_free (label);

	/* Other text searches the outline */
	label = activate_with_text (action_widget, "Chapter");
	g_assert_null (label);

	gtk_widget_destroy (action_widget);
	g_object_unref (action_widget);
	g_object_unref (model);
	g_object_unref (document);
}

/* Each focus out adds an idle: destroying the widget must remove them all */
static void
test_focus_out_then_destroy (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *action_widget;
	GdkEvent *event;
	gboolean handled;
	gint i;

	if (!gtk_init_check (NULL, NULL)) {
		g_test_skip ("No display available");
		return;
	}

#if EV_TEST_HAVE_PDF
	document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
#else
	g_test_skip ("PDF backend not built");
	return;
#endif
	model = ev_document_model_new_with_document (document);
	action_widget = g_object_ref_sink (g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL));
	ev_page_action_widget_set_model (EV_PAGE_ACTION_WIDGET (action_widget), model);

	event = gdk_event_new (GDK_FOCUS_CHANGE);
	for (i = 0; i < 2; i++)
		g_signal_emit_by_name (get_entry (action_widget),
				       "focus-out-event", event, &handled);
	gdk_event_free (event);

	gtk_widget_destroy (action_widget);
	g_object_unref (action_widget);

	while (g_main_context_iteration (NULL, FALSE));

	g_object_unref (model);
	g_object_unref (document);
}

int
main (int argc, char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libmisc/page-action-widget/page-label-with-outline",
			 test_page_label_with_outline);
	g_test_add_func ("/libmisc/page-action-widget/focus-out-then-destroy",
			 test_focus_out_then_destroy);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
