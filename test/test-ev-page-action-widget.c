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

#ifdef EV_TEST_HAVE_XTEST
#include <gdk/x11/gdkx.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#endif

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
find_entry (GtkWidget *widget)
{
	GtkWidget *child;

	if (GTK_IS_ENTRY (widget))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		GtkWidget *entry = find_entry (child);

		if (entry != NULL)
			return entry;
	}

	return NULL;
}

static GtkWidget *
get_entry (GtkWidget *action_widget)
{
	GtkWidget *entry = find_entry (action_widget);

	g_assert_nonnull (entry);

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
	gtk_editable_set_text (GTK_EDITABLE (entry), text);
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

	if (!ev_test_init_gtk ()) {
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

	/* The accents may be composed or decomposed in the document */
	label = activate_with_text (action_widget, "Año <1>");
	g_assert_cmpstr (label, ==, "Año <1>");
	g_free (label);

	label = activate_with_text (action_widget, "Año <2>");
	g_assert_cmpstr (label, ==, "An\u0303o <2>");
	g_free (label);

	label = activate_with_text (action_widget, "An\u0303o <2>");
	g_assert_cmpstr (label, ==, "An\u0303o <2>");
	g_free (label);

	/* Issue #1518: fullwidth numbers, and a fullwidth space */
	label = activate_with_text (action_widget, "２\u3000");
	g_assert_cmpstr (label, ==, "2");
	g_free (label);

	/* A page number is still a page */
	label = activate_with_text (action_widget, "2");
	g_assert_cmpstr (label, ==, "2");
	g_free (label);

	/* Other text searches the outline */
	label = activate_with_text (action_widget, "Chapter");
	g_assert_null (label);

	g_object_unref (action_widget);
	g_object_unref (model);
	g_object_unref (document);
}

static GtkEventController *
find_focus_controller (GtkWidget *entry)
{
	GListModel *controllers = gtk_widget_observe_controllers (entry);
	GtkEventController *focus = NULL;
	guint i;

	for (i = 0; i < g_list_model_get_n_items (controllers); i++) {
		GtkEventController *controller = g_list_model_get_item (controllers, i);

		if (GTK_IS_EVENT_CONTROLLER_FOCUS (controller))
			focus = controller;
		g_object_unref (controller);
	}
	g_object_unref (controllers);

	g_assert_nonnull (focus);

	return focus;
}

/* Each focus out adds an idle: destroying the widget must remove them all */
static void
test_focus_out_then_destroy (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	GtkWidget *action_widget;
	GtkEventController *focus;
	gint i;

	if (!ev_test_init_gtk ()) {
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

	focus = find_focus_controller (get_entry (action_widget));
	for (i = 0; i < 2; i++)
		g_signal_emit_by_name (focus, "leave");

	g_object_run_dispose (G_OBJECT (action_widget));
	g_object_unref (action_widget);

	while (g_main_context_iteration (NULL, FALSE));

	g_object_unref (model);
	g_object_unref (document);
}

static GtkWidget *
find_popover (GtkWidget *entry)
{
	GtkWidget *child;

	for (child = gtk_widget_get_first_child (entry);
	     child != NULL;
	     child = gtk_widget_get_next_sibling (child)) {
		if (GTK_IS_POPOVER (child))
			return child;
	}

	return NULL;
}

static void
link_title_cb (EvPageActionWidget *action_widget,
	       EvLink             *link,
	       gchar             **title)
{
	g_free (*title);
	*title = g_strdup (ev_link_get_title (link));
}

static GtkWidget *
find_list_view (GtkWidget *widget)
{
	GtkWidget *child, *found = NULL;

	if (GTK_IS_LIST_VIEW (widget))
		return widget;

	for (child = gtk_widget_get_first_child (widget);
	     child != NULL && found == NULL;
	     child = gtk_widget_get_next_sibling (child))
		found = find_list_view (child);

	return found;
}

/* Choose the first result of the search */
static void
assert_search_works (EvPageActionWidget *action_widget)
{
	GtkWidget *popover = find_popover (get_entry (GTK_WIDGET (action_widget)));
	gchar *title = NULL;
	gulong id;

	g_assert_true (gtk_widget_get_visible (popover));

	id = g_signal_connect (action_widget, "activate-link",
			       G_CALLBACK (link_title_cb), &title);
	g_signal_emit_by_name (find_list_view (popover), "activate", 0);
	g_signal_handler_disconnect (action_widget, id);

	g_assert_cmpstr (title, ==, "Chapter");
	g_free (title);
	g_assert_false (gtk_widget_get_visible (popover));
}

/* The search is disabled when the outline is loaded, and each time that the
 * entry loses the focus. Enabling it again crashed */
static void
test_search_outline_again (void)
{
	EvDocument *document;
	EvDocumentModel *model;
	EvPageActionWidget *action_widget;
	GListModel *links_model;
	GtkWidget *window;
	GtkWidget *entry;
	gchar *label;
	gint i;

	if (!ev_test_init_gtk ()) {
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
	action_widget = g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL);
	ev_page_action_widget_set_model (action_widget, model);
	window = gtk_window_new ();
	gtk_window_set_child (GTK_WINDOW (window), GTK_WIDGET (action_widget));
	gtk_window_present (GTK_WINDOW (window));
	ev_test_wait_until (gtk_widget_get_mapped (window));

	/* The outline may be gone before the next search */
	links_model = ev_document_links_get_links_model (EV_DOCUMENT_LINKS (document));
	ev_page_action_widget_update_links_model (action_widget, links_model);
	g_object_unref (links_model);
	ev_page_action_widget_enable_completion_search (action_widget, FALSE);

	entry = get_entry (GTK_WIDGET (action_widget));
	gtk_editable_set_text (GTK_EDITABLE (entry), "Chap");
	g_assert_false (gtk_widget_get_visible (find_popover (entry)));

	for (i = 0; i < 2; i++) {
		/* From the menu of the outline */
		ev_page_action_widget_enable_completion_search (action_widget, TRUE);
		gtk_editable_set_text (GTK_EDITABLE (entry), "Chapter");
		assert_search_works (action_widget);

		ev_page_action_widget_enable_completion_search (action_widget, FALSE);

		/* With a word in the entry */
		label = activate_with_text (GTK_WIDGET (action_widget), "Chapter");
		g_assert_null (label);
		assert_search_works (action_widget);

		label = activate_with_text (GTK_WIDGET (action_widget), "Chapter");
		g_assert_null (label);
		ev_page_action_widget_enable_completion_search (action_widget, FALSE);
		g_assert_false (gtk_widget_get_visible (find_popover (entry)));
	}

	gtk_window_destroy (GTK_WINDOW (window));
	g_object_unref (model);
	g_object_unref (document);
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

static void
timeout_cb (gpointer timed_out)
{
	*(gboolean *) timed_out = TRUE;
}

/* The results may take a moment to appear, or to close */
static void
run_main_loop_for (guint ms)
{
	gboolean timed_out = FALSE;

	g_timeout_add_once (ms, timeout_cb, &timed_out);
	while (!timed_out)
		g_main_context_iteration (NULL, TRUE);
}

static void
xtest_key (KeySym key)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gdk_display_get_default ());

	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), True, CurrentTime);
	XTestFakeKeyEvent (xdisplay, XKeysymToKeycode (xdisplay, key), False, CurrentTime);
	XSync (xdisplay, False);
	run_main_loop_for (300);
}

static void
xtest_type (const gchar *text)
{
	for (; *text != '\0'; text++)
		xtest_key ((KeySym) *text);
}

static void
xtest_click (GtkWidget *widget,
	     gdouble    x,
	     gdouble    y)
{
	Display *xdisplay = gdk_x11_display_get_xdisplay (gtk_widget_get_display (widget));
	GtkNative *native = gtk_widget_get_native (widget);
	graphene_point_t point;
	gdouble sx, sy;

	g_assert_true (gtk_widget_compute_point (widget, GTK_WIDGET (native),
						 &GRAPHENE_POINT_INIT (x, y), &point));
	gtk_native_get_surface_transform (native, &sx, &sy);
	XWarpPointer (xdisplay, None,
		      gdk_x11_surface_get_xid (gtk_native_get_surface (native)),
		      0, 0, 0, 0, point.x + sx, point.y + sy);
	XSync (xdisplay, False);
	run_main_loop_for (100);
	XTestFakeButtonEvent (xdisplay, 1, True, CurrentTime);
	XTestFakeButtonEvent (xdisplay, 1, False, CurrentTime);
	XSync (xdisplay, False);
	run_main_loop_for (300);
}

static void
append_outline_item (GListStore   *model,
		     const gchar  *title,
		     EvLinkAction *action,
		     GListModel   *children)
{
	g_autoptr (EvLink) link = ev_link_new (title, action);
	g_autoptr (EvOutlineItem) item = ev_outline_item_new (title, link, FALSE, children);

	g_list_store_append (model, item);
}

static GListModel *
create_outline (void)
{
	GListStore *model = g_list_store_new (EV_TYPE_OUTLINE_ITEM);
	g_autoptr (GListStore) sections = g_list_store_new (EV_TYPE_OUTLINE_ITEM);
	g_autoptr (EvLinkDest) dest = ev_link_dest_new_page (0);
	g_autoptr (EvLinkAction) page = ev_link_action_new_dest (dest);
	g_autoptr (EvLinkAction) uri = ev_link_action_new_external_uri ("https://www.gnome.org/");
	g_autoptr (EvOutlineItem) no_link = ev_outline_item_new ("Zebra without a link", NULL, FALSE, NULL);

	append_outline_item (sections, "The zebra", page, NULL);
	append_outline_item (sections, "Lion", page, NULL);
	g_list_store_append (model, no_link);
	append_outline_item (model, "Zebra on the web", uri, NULL);
	append_outline_item (model, "Animals", page, G_LIST_MODEL (sections));
	append_outline_item (model, "ZEBRA Crossing", page, NULL);

	return G_LIST_MODEL (model);
}

typedef struct {
	EvDocument         *document;
	EvDocumentModel    *model;
	EvPageActionWidget *action_widget;
	GtkWidget          *window;
	GtkWidget          *entry;
	gchar              *title;
} SearchFixture;

static gboolean
search_fixture_init (SearchFixture *f)
{
	g_autoptr (GListModel) outline = NULL;

	if (!ev_test_init_gtk ()) {
		g_test_skip ("No display available");
		return FALSE;
	}
#if !EV_TEST_HAVE_PDF
	g_test_skip ("PDF backend not built");
	return FALSE;
#endif
	if (!xtest_available ()) {
		g_test_skip ("Synthesizing input needs X11 with XTEST");
		return FALSE;
	}

	f->title = NULL;
	f->document = ev_test_load_document_or_fail ("test-labels-outline.pdf");
	f->model = ev_document_model_new_with_document (f->document);
	f->action_widget = g_object_new (EV_TYPE_PAGE_ACTION_WIDGET, NULL);
	g_signal_connect (f->action_widget, "activate-link",
			  G_CALLBACK (link_title_cb), &f->title);
	ev_page_action_widget_set_model (f->action_widget, f->model);
	outline = create_outline ();
	ev_page_action_widget_update_links_model (f->action_widget, outline);
	ev_page_action_widget_enable_completion_search (f->action_widget, FALSE);
	f->entry = get_entry (GTK_WIDGET (f->action_widget));

	f->window = gtk_window_new ();
	gtk_window_set_default_size (GTK_WINDOW (f->window), 600, 400);
	gtk_widget_set_valign (GTK_WIDGET (f->action_widget), GTK_ALIGN_START);
	gtk_widget_set_halign (GTK_WIDGET (f->action_widget), GTK_ALIGN_CENTER);
	gtk_window_set_child (GTK_WINDOW (f->window), GTK_WIDGET (f->action_widget));
	gtk_window_present (GTK_WINDOW (f->window));
	ev_test_wait_until (gtk_window_is_active (GTK_WINDOW (f->window)));
	gtk_widget_grab_focus (GTK_WIDGET (f->action_widget));
	run_main_loop_for (100);

	return TRUE;
}

static void
search_fixture_clear (SearchFixture *f)
{
	gtk_window_destroy (GTK_WINDOW (f->window));
	g_object_unref (f->model);
	g_object_unref (f->document);
	g_free (f->title);
}

static gboolean
results_are_shown (SearchFixture *f)
{
	GtkWidget *popover = find_popover (f->entry);

	return popover != NULL && gtk_widget_get_mapped (popover);
}

/* Takes the title of the last link activated */
static void
assert_activated (SearchFixture *f,
		  const gchar   *title)
{
	g_assert_cmpstr (f->title, ==, title);
	g_clear_pointer (&f->title, g_free);
}

/* What the user does after selecting the text of the entry */
static void
search_for (SearchFixture *f,
	    const gchar   *text)
{
	gtk_widget_grab_focus (f->entry);
	gtk_editable_select_region (GTK_EDITABLE (f->entry), 0, -1);
	xtest_type (text);
}
#endif

/* Enter starts the search with the text of the entry, and shows the results
 * right away */
static void
test_search_outline_after_enter (void)
{
#ifdef EV_TEST_HAVE_XTEST
	SearchFixture f;

	if (!search_fixture_init (&f))
		return;

	/* Not before Enter, because it can be the label of a page */
	search_for (&f, "zeb");
	g_assert_false (results_are_shown (&f));
	xtest_key (XK_Return);
	g_assert_true (results_are_shown (&f));
	assert_activated (&f, NULL);

	/* What is typed next continues the word */
	xtest_type ("ra");
	g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (f.entry)), ==, "zebra");
	g_assert_true (results_are_shown (&f));

	/* Losing the focus finishes it, and restores the page */
	gtk_window_set_focus (GTK_WINDOW (f.window), NULL);
	run_main_loop_for (300);
	g_assert_false (results_are_shown (&f));
	g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (f.entry)), ==, "6-131");
	search_for (&f, "zebra");
	g_assert_false (results_are_shown (&f));

	search_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

static void
test_search_outline_keys (void)
{
#ifdef EV_TEST_HAVE_XTEST
	const KeySym close_keys[] = { XK_Escape, XK_Left, XK_Right };
	g_autoptr (GListStore) other_outline = NULL;
	g_autoptr (EvLinkDest) dest = ev_link_dest_new_page (0);
	g_autoptr (EvLinkAction) page = ev_link_action_new_dest (dest);
	SearchFixture f;
	guint i;

	if (!search_fixture_init (&f))
		return;

	ev_page_action_widget_clear (f.action_widget);
	ev_page_action_widget_enable_completion_search (f.action_widget, TRUE);
	run_main_loop_for (300);
	g_assert_false (results_are_shown (&f));

	/* Only the links to a page, in the order of the document, and without
	 * selecting any at first */
	xtest_type ("zebra");
	g_assert_true (results_are_shown (&f));
	xtest_key (XK_Down);
	xtest_key (XK_Return);
	assert_activated (&f, "The zebra");
	g_assert_false (results_are_shown (&f));

	search_for (&f, "zebra");
	g_assert_true (results_are_shown (&f));
	xtest_key (XK_Down);
	xtest_key (XK_Down);
	xtest_key (XK_Return);
	assert_activated (&f, "ZEBRA Crossing");

	/* After the last one, no selection; then the last one */
	search_for (&f, "zebra");
	for (i = 0; i < 3; i++)
		xtest_key (XK_Down);
	xtest_key (XK_Up);
	xtest_key (XK_Return);
	assert_activated (&f, "ZEBRA Crossing");

	search_for (&f, "zebra");
	xtest_key (XK_Page_Down);
	xtest_key (XK_Page_Down);
	xtest_key (XK_Return);
	assert_activated (&f, "ZEBRA Crossing");

	/* Another text clears the selection */
	search_for (&f, "z");
	xtest_key (XK_Down);
	xtest_type ("e");
	xtest_key (XK_Return);
	assert_activated (&f, NULL);

	/* No results, and results again */
	search_for (&f, "liz");
	g_assert_false (results_are_shown (&f));
	xtest_key (XK_BackSpace);
	g_assert_true (results_are_shown (&f));
	xtest_key (XK_BackSpace);
	xtest_key (XK_BackSpace);
	g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (f.entry)), ==, "");
	g_assert_false (results_are_shown (&f));

	/* They close the results, and the search goes on */
	for (i = 0; i < G_N_ELEMENTS (close_keys); i++) {
		search_for (&f, "li");
		g_assert_true (results_are_shown (&f));
		xtest_key (close_keys[i]);
		g_assert_false (results_are_shown (&f));
		g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (f.entry)), ==, "li");
	}

	/* The outline of another document */
	other_outline = g_list_store_new (EV_TYPE_OUTLINE_ITEM);
	append_outline_item (other_outline, "Zebu", page, NULL);
	ev_page_action_widget_update_links_model (f.action_widget, G_LIST_MODEL (other_outline));
	g_assert_false (results_are_shown (&f));
	ev_page_action_widget_enable_completion_search (f.action_widget, TRUE);
	search_for (&f, "zeb");
	xtest_key (XK_Down);
	xtest_key (XK_Return);
	assert_activated (&f, "Zebu");

	search_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
}

static void
test_search_outline_mouse (void)
{
#ifdef EV_TEST_HAVE_XTEST
	SearchFixture f;
	GtkWidget *popover;

	if (!search_fixture_init (&f))
		return;

	ev_page_action_widget_clear (f.action_widget);
	ev_page_action_widget_enable_completion_search (f.action_widget, TRUE);
	xtest_type ("zebra");
	g_assert_true (results_are_shown (&f));
	popover = find_popover (f.entry);
	xtest_click (popover, gtk_widget_get_width (popover) / 2, 20);
	assert_activated (&f, "The zebra");
	g_assert_false (results_are_shown (&f));

	search_fixture_clear (&f);
#else
	g_test_skip ("Built without XTEST");
#endif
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
	g_test_add_func ("/libmisc/page-action-widget/search-outline-again",
			 test_search_outline_again);
	g_test_add_func ("/libmisc/page-action-widget/search-outline-after-enter",
			 test_search_outline_after_enter);
	g_test_add_func ("/libmisc/page-action-widget/search-outline-keys",
			 test_search_outline_keys);
	g_test_add_func ("/libmisc/page-action-widget/search-outline-mouse",
			 test_search_outline_mouse);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
