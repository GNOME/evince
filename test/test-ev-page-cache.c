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

#include "ev-test-utils.h"
#include "ev-jobs.h"
#include "ev-page-cache.h"

#define TIMEOUT_SECONDS 5
#define N_LINKS 9

typedef struct {
	gint page;
	gint n_finished;
	gint n_finished_when_cached;
} FinishedCount;

static void
page_cached_cb (EvPageCache *cache,
		gint         page,
		gint        *pending)
{
	if (page == *pending)
		*pending = -1;
}

static gboolean
wait_for_page_cached (EvPageCache *cache,
		      gint         page)
{
	gint64 end = g_get_monotonic_time () + TIMEOUT_SECONDS * G_USEC_PER_SEC;
	gulong id;

	id = g_signal_connect (cache, "page-cached", G_CALLBACK (page_cached_cb), &page);
	while (page != -1 && g_get_monotonic_time () < end) {
		while (g_main_context_iteration (NULL, FALSE));
		g_usleep (1000);
	}
	g_signal_handler_disconnect (cache, id);

	return page == -1;
}

static gboolean
count_cancelled_hook (GSignalInvocationHint *hint,
		      guint                  n_params,
		      const GValue          *params,
		      gpointer               data)
{
	if (EV_IS_JOB_PAGE_DATA (g_value_get_object (&params[0])))
		(*(gint *) data)++;

	return TRUE;
}

static gboolean
count_finished_hook (GSignalInvocationHint *hint,
		     guint                  n_params,
		     const GValue          *params,
		     gpointer               data)
{
	FinishedCount *count = data;
	GObject *job = g_value_get_object (&params[0]);

	if (EV_IS_JOB_PAGE_DATA (job) && EV_JOB_PAGE_DATA (job)->page == count->page)
		count->n_finished++;

	return TRUE;
}

static void
page_cached_count_cb (EvPageCache   *cache,
		      gint           page,
		      FinishedCount *count)
{
	if (page == count->page)
		count->n_finished_when_cached = count->n_finished;
}

/* Mark a page dirty while its job runs, out of the range. The page must
 * be cached with the results of a second job, without a range update */
static void
check_dirty_page_fetched_again (EvPageCache *cache,
				gint         page)
{
	FinishedCount count = { page, 0, 0 };
	guint signal_id;
	gulong hook, id;

	signal_id = g_signal_lookup ("finished", EV_TYPE_JOB);
	hook = g_signal_add_emission_hook (signal_id, 0, count_finished_hook, &count, NULL);
	id = g_signal_connect (cache, "page-cached", G_CALLBACK (page_cached_count_cb), &count);

	ev_page_cache_mark_dirty (cache, page, EV_PAGE_DATA_INCLUDE_LINKS);

	g_assert_true (wait_for_page_cached (cache, page));
	g_assert_cmpint (count.n_finished_when_cached, ==, 2);
	g_assert_true (ev_page_cache_is_page_cached (cache, page));

	g_signal_handler_disconnect (cache, id);
	g_signal_remove_emission_hook (signal_id, hook);
}

/* A range update does not restart the job of a dirty page, but marking
 * the page dirty again while its job runs does */
static void
test_dirty_page (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvPageCache *cache = ev_page_cache_new (document);
	gint cancelled = 0;
	guint signal_id;
	gulong hook;
	gint i;

	ev_page_cache_set_page_range (cache, 0, 0);
	g_assert_true (wait_for_page_cached (cache, 0));
	g_assert_cmpuint (ev_mapping_list_length (ev_page_cache_get_link_mapping (cache, 0)), ==, N_LINKS);

	signal_id = g_signal_lookup ("cancelled", EV_TYPE_JOB);
	hook = g_signal_add_emission_hook (signal_id, 0, count_cancelled_hook, &cancelled, NULL);

	ev_page_cache_mark_dirty (cache, 0, EV_PAGE_DATA_INCLUDE_LINKS);
	g_assert_null (ev_page_cache_get_link_mapping (cache, 0));
	for (i = 0; i < 5; i++)
		ev_page_cache_set_page_range (cache, 0, 0);
	g_assert_cmpint (cancelled, ==, 0);

	ev_page_cache_mark_dirty (cache, 0, EV_PAGE_DATA_INCLUDE_LINKS);
	g_assert_cmpint (cancelled, ==, 1);

	g_assert_true (wait_for_page_cached (cache, 0));
	g_assert_cmpuint (ev_mapping_list_length (ev_page_cache_get_link_mapping (cache, 0)), ==, N_LINKS);

	ev_page_cache_set_page_range (cache, 0, 0);
	g_assert_cmpint (cancelled, ==, 1);

	g_signal_remove_emission_hook (signal_id, hook);
	g_object_unref (cache);
	g_object_unref (document);
}

/* A page that leaves the range while its job runs */
static void
test_dirty_page_out_of_range (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("test-more.pdf");
	EvPageCache *cache = ev_page_cache_new (document);

	ev_page_cache_set_page_range (cache, 0, 0);
	ev_page_cache_set_page_range (cache, 1, 1);
	check_dirty_page_fetched_again (cache, 0);
	g_assert_cmpuint (ev_mapping_list_length (ev_page_cache_get_link_mapping (cache, 0)), ==, N_LINKS);

	g_object_unref (cache);
	g_object_unref (document);
}

/* A page loaded out of the range with ev_page_cache_ensure_page(), as
 * the accessibility code does */
static void
test_dirty_page_ensured (void)
{
	EvDocument *document = ev_test_load_document_or_fail ("4-page.pdf");
	EvPageCache *cache = ev_page_cache_new (document);

	ev_page_cache_set_page_range (cache, 0, 0);
	ev_page_cache_ensure_page (cache, 3);
	check_dirty_page_fetched_again (cache, 3);

	g_object_unref (cache);
	g_object_unref (document);
}

int
main (int argc,
      char *argv[])
{
	int result;

	g_test_init (&argc, &argv, NULL);

	if (!ev_init ())
		g_error ("No document backends found");

	g_test_add_func ("/libview/page-cache/dirty-page", test_dirty_page);
	g_test_add_func ("/libview/page-cache/dirty-page-out-of-range",
			 test_dirty_page_out_of_range);
	g_test_add_func ("/libview/page-cache/dirty-page-ensured",
			 test_dirty_page_ensured);

	result = g_test_run ();

	ev_shutdown ();

	return result;
}
