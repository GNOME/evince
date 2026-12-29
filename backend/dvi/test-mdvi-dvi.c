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

/*
 * Runs the pages of crafted DVI files with mdvi-lib. Each case runs in a
 * subprocess, so a crash or an exit of mdvi-lib is reported as a failure.
 */

#include "config.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/resource.h>

#include "mdvi.h"

#define DVI_NUM 25400000
#define DVI_DEN 473628672

static gchar *tmp_dir;

static void
put (GByteArray *a, guint32 value, int n)
{
	while (n-- > 0) {
		guint8 byte = (value >> (8 * n)) & 0xff;

		g_byte_array_append (a, &byte, 1);
	}
}

/* A DVI file without fonts, with one page that holds a special of
 * `length' bytes, of which only `data' is in the file.
 */
static gchar *
write_dvi (guint32      length,
	   const gchar *data)
{
	GByteArray *a = g_byte_array_new ();
	gchar *path = g_build_filename (tmp_dir, "test.dvi", NULL);
	GError *error = NULL;
	guint32 bop, post;
	int i;

	put (a, 247, 1);		/* pre */
	put (a, 2, 1);
	put (a, DVI_NUM, 4);
	put (a, DVI_DEN, 4);
	put (a, 1000, 4);		/* mag */
	put (a, 0, 1);			/* no comment */

	bop = a->len;
	put (a, 139, 1);		/* bop */
	for (i = 0; i < 10; i++)
		put (a, i == 0 ? 1 : 0, 4);
	put (a, 0xffffffff, 4);		/* no previous page */
	put (a, 242, 1);		/* xxx4 */
	put (a, length, 4);
	g_byte_array_append (a, (const guint8 *) data, strlen (data));
	put (a, 140, 1);		/* eop */

	post = a->len;
	put (a, 248, 1);		/* post */
	put (a, bop, 4);
	put (a, DVI_NUM, 4);
	put (a, DVI_DEN, 4);
	put (a, 1000, 4);
	put (a, 1000, 4);		/* height */
	put (a, 1000, 4);		/* width */
	put (a, 1, 2);			/* stack depth */
	put (a, 1, 2);			/* pages */
	put (a, 249, 1);		/* post_post */
	put (a, post, 4);
	put (a, 2, 1);
	put (a, 0xdfdfdfdf, 4);		/* trailer */
	while (a->len % 4 != 0)
		put (a, 223, 1);

	g_file_set_contents (path, (const gchar *) a->data, a->len, &error);
	g_assert_no_error (error);
	g_byte_array_unref (a);

	return path;
}

static DviContext *
open_dvi (const gchar *path)
{
	DviParams params;

	memset (&params, 0, sizeof (params));
	params.mag = 1.0;
	params.dpi = params.vdpi = 75;
	params.hshrink = params.vshrink = 1;
	params.density = 50;
	params.gamma = 1.0;
	params.hdrift = params.vdrift = -1;

	return mdvi_init_context (&params, NULL, path);
}

static int
run_page (const gchar *path)
{
	DviContext *dvi = open_dvi (path);
	int status;

	g_assert_nonnull (dvi);
	g_assert_cmpint (dvi->npages, ==, 1);

	status = mdvi_dopage (dvi, 0);
	mdvi_destroy_context (dvi);

	return status;
}

/* Leave `margin' bytes of address space to the process */
static void
limit_address_space (rlim_t margin)
{
	struct rlimit limit;
	gchar *statm = NULL;
	guint64 pages;

	if (!g_file_get_contents ("/proc/self/statm", &statm, NULL, NULL)) {
		g_test_message ("no /proc/self/statm: not limiting memory");
		return;
	}
	pages = g_ascii_strtoull (statm, NULL, 10);
	g_free (statm);

	g_assert_cmpint (getrlimit (RLIMIT_AS, &limit), ==, 0);
	limit.rlim_cur = pages * sysconf (_SC_PAGESIZE) + margin;
	g_assert_cmpint (setrlimit (RLIMIT_AS, &limit), ==, 0);
}

static void
test_special (void)
{
	gchar *path = write_dvi (5, "hello");

	g_assert_cmpint (run_page (path), ==, 0);
	g_free (path);
}

static void
test_special_truncated (void)
{
	gchar *path = write_dvi (100, "hello");

	g_assert_cmpint (run_page (path), ==, -1);
	g_free (path);
}

/* The reader must reject the length before it allocates for it: with
 * overcommit disabled the allocation fails, and mdvi_malloc() exits.
 */
static void
test_special_huge (void)
{
	gchar *path = write_dvi (0x7fffffff, "hello");

	limit_address_space (512 * 1024 * 1024);
	g_assert_cmpint (run_page (path), ==, -1);
	g_free (path);
}

static void
ignore_special (DviContext *dvi,
		const char *prefix,
		const char *arg)
{
}

/* A psfile special with nothing after the file name ends where its
 * memory ends: the page after it cannot be read */
static void
test_psfile (void)
{
	static const gchar * const specials[] = {
		"psfile=x",
		"psfile=\"x",
		"psfile=\"x\"",
		"psfile=x ",
		"psfile=x llx=0",
	};
	gchar *path = write_dvi (5, "hello");
	DviContext *dvi = open_dvi (path);
	gsize page_size = sysconf (_SC_PAGESIZE);
	gchar *map;
	guint i;

	g_assert_nonnull (dvi);
	g_assert_cmpint (mdvi_dopage (dvi, 0), ==, 0);

	/* the first one registers those of mdvi too */
	mdvi_register_special ("Test", "test", NULL, ignore_special, 1);

	map = mmap (NULL, 2 * page_size, PROT_READ | PROT_WRITE,
		    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	g_assert_true (map != MAP_FAILED);
	g_assert_cmpint (mprotect (map + page_size, page_size, PROT_NONE), ==, 0);

	for (i = 0; i < G_N_ELEMENTS (specials); i++) {
		gsize size = strlen (specials[i]) + 1;
		gchar *special = map + page_size - size;

		memcpy (special, specials[i], size);
		g_assert_cmpint (mdvi_do_special (dvi, special), ==, 0);
	}

	munmap (map, 2 * page_size);
	mdvi_destroy_context (dvi);
	g_free (path);
}

static void
run_in_subprocess (gconstpointer data)
{
	const GTestFunc *func = data;

	if (g_test_subprocess ()) {
		(*func) ();
		return;
	}

	g_test_trap_subprocess (NULL, 0, 0);
	g_test_trap_assert_passed ();
}

int
main (int argc, char **argv)
{
	static const struct {
		const gchar *path;
		GTestFunc    func;
	} tests[] = {
		{ "/mdvi/dvi/special", test_special },
		{ "/mdvi/dvi/special-truncated", test_special_truncated },
		{ "/mdvi/dvi/special-huge", test_special_huge },
		{ "/mdvi/dvi/psfile", test_psfile },
	};
	guint i;
	int result;
	gchar *path;

	g_test_init (&argc, &argv, NULL);

	tmp_dir = g_dir_make_tmp ("test-mdvi-dvi-XXXXXX", NULL);
	g_assert_nonnull (tmp_dir);

	for (i = 0; i < G_N_ELEMENTS (tests); i++)
		g_test_add_data_func (tests[i].path, &tests[i].func, run_in_subprocess);

	result = g_test_run ();

	path = g_build_filename (tmp_dir, "test.dvi", NULL);
	g_unlink (path);
	g_free (path);
	g_rmdir (tmp_dir);
	g_free (tmp_dir);

	return result;
}
