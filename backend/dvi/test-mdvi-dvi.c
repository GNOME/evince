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

extern DviFontInfo vf_font_info;

static gchar *tmp_dir;

static void
put (GByteArray *a, guint32 value, int n)
{
	while (n-- > 0) {
		guint8 byte = (value >> (8 * n)) & 0xff;

		g_byte_array_append (a, &byte, 1);
	}
}

static gchar *
write_file (const gchar *name,
	    GByteArray  *a)
{
	gchar *path = g_build_filename (tmp_dir, name, NULL);
	GError *error = NULL;

	g_file_set_contents (path, (const gchar *) a->data, a->len, &error);
	g_assert_no_error (error);

	return path;
}

/* What write_dvi_page() puts before the contents of the page */
#define PAGE_OFFSET 60

/* A DVI file with one page, and optionally a font definition in the
 * postamble */
static gchar *
write_dvi_page (GByteArray *page,
		GByteArray *font,
		guint       n_pages)
{
	GByteArray *a = g_byte_array_new ();
	gchar *path;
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
	g_assert_cmpuint (a->len, ==, PAGE_OFFSET);
	g_byte_array_append (a, page->data, page->len);
	put (a, 140, 1);		/* eop */

	post = a->len;
	put (a, 248, 1);		/* post */
	put (a, n_pages > 0 ? bop : 0xffffffff, 4);
	put (a, DVI_NUM, 4);
	put (a, DVI_DEN, 4);
	put (a, 1000, 4);
	put (a, 1000, 4);		/* height */
	put (a, 1000, 4);		/* width */
	put (a, 1, 2);			/* stack depth */
	put (a, n_pages, 2);
	if (font != NULL)
		g_byte_array_append (a, font->data, font->len);
	put (a, 249, 1);		/* post_post */
	put (a, post, 4);
	put (a, 2, 1);
	put (a, 0xdfdfdfdf, 4);		/* trailer */
	while (a->len % 4 != 0)
		put (a, 223, 1);

	path = write_file ("test.dvi", a);
	g_byte_array_unref (a);

	return path;
}

/* A DVI file without fonts, with one page that holds a special of
 * `length' bytes, of which only `data' is in the file.
 */
static gchar *
write_dvi (guint32      length,
	   const gchar *data)
{
	GByteArray *page = g_byte_array_new ();
	gchar *path;

	put (page, 242, 1);		/* xxx4 */
	put (page, length, 4);
	g_byte_array_append (page, (const guint8 *) data, strlen (data));
	path = write_dvi_page (page, NULL, 1);
	g_byte_array_unref (page);

	return path;
}

#define TEN_PT (10 << 16)

/* Defines the font 1 */
static GByteArray *
build_font_def (const gchar *name,
		guint32      scale,
		guint32      design)
{
	GByteArray *a = g_byte_array_new ();

	put (a, 243, 1);		/* fnt_def1 */
	put (a, 1, 1);
	put (a, 0, 4);			/* checksum */
	put (a, scale, 4);
	put (a, design, 4);
	put (a, 0, 1);			/* no directory */
	put (a, strlen (name), 1);
	g_byte_array_append (a, (const guint8 *) name, strlen (name));

	return a;
}

/* A font type that takes any name, so that the tests need no TeX fonts */
static Ushort last_hdpi, last_vdpi;

static char *
fake_font_lookup (const char *name,
		  Ushort     *hdpi,
		  Ushort     *vdpi)
{
	last_hdpi = *hdpi;
	last_vdpi = *vdpi;

	return mdvi_strdup ("/dev/null");
}

static int
fake_font_load (DviParams *params,
		DviFont   *font)
{
	return 0;
}

static void
register_fake_font (void)
{
	DviFontInfo info;

	memset (&info, 0, sizeof (info));
	info.name = "fake";
	info.load = fake_font_load;
	info.lookup = fake_font_lookup;
	g_assert_cmpint (mdvi_register_font_type (&info, 0), ==, 0);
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

/* The special is the last thing in the file, without an eop: the end of
 * the file must not be taken as a command */
static void
test_page_past_eof (void)
{
	gchar *path = write_dvi (5, "hello");
	GStatBuf buf;

	g_assert_cmpint (g_stat (path, &buf), ==, 0);
	g_free (path);

	/* xxx4 and its length take 5 bytes */
	path = write_dvi (buf.st_size - PAGE_OFFSET - 5, "hello");
	g_assert_cmpint (run_page (path), ==, -1);
	g_free (path);
}

/* Finds the virtual font of the test, whatever the name */
static char *
lookup_test_vf (const char *name,
		Ushort     *hdpi,
		Ushort     *vdpi)
{
	gchar *path = g_build_filename (tmp_dir, "test.vf", NULL);
	char *filename = mdvi_strdup (path);

	g_free (path);

	return filename;
}

/* The macro of the character ends in a command without its operand, which
 * takes the eop that mdvi adds: the end of the macro must not be taken as
 * a command */
static void
test_vf_macro_past_end (void)
{
	GByteArray *vf = g_byte_array_new ();
	GByteArray *font = build_font_def ("x", TEN_PT, TEN_PT);
	GByteArray *page = g_byte_array_new ();
	DviFontInfo info = vf_font_info;
	gchar *vf_path, *path;

	put (vf, 247, 1);		/* pre */
	put (vf, 202, 1);		/* VF id */
	put (vf, 0, 1);			/* no comment */
	put (vf, 0, 4);			/* checksum */
	put (vf, 10 << 20, 4);		/* design size */
	put (vf, 1, 1);			/* short char, 1 byte of DVI */
	put (vf, 65, 1);
	put (vf, 0x100000, 3);
	put (vf, 143, 1);		/* right1 */
	put (vf, 248, 1);		/* post */
	vf_path = write_file ("test.vf", vf);

	info.lookup = lookup_test_vf;
	g_assert_cmpint (mdvi_register_font_type (&info, 0), ==, 0);

	put (page, 172, 1);		/* fnt_num_1 */
	put (page, 65, 1);		/* set_char_65 */

	/* mdvi warns about the macro and goes on with the page */
	path = write_dvi_page (page, font, 1);
	g_assert_cmpint (run_page (path), ==, 0);

	g_unlink (vf_path);
	g_free (vf_path);
	g_free (path);
	g_byte_array_unref (page);
	g_byte_array_unref (font);
	g_byte_array_unref (vf);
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

/* Pages that use fonts: 1 is defined, any other is an error */
static void
test_font_undefined (void)
{
	static const struct {
		int font;
		int status;
	} pages[] = { { 1, 0 }, { 0, -1 }, { 2, -1 } };
	GByteArray *font = build_font_def ("fake", TEN_PT, TEN_PT);
	guint i;

	register_fake_font ();
	alarm (10);	/* the search never ended */
	for (i = 0; i < G_N_ELEMENTS (pages); i++) {
		GByteArray *page = g_byte_array_new ();
		gchar *path;

		put (page, 171 + pages[i].font, 1);	/* fnt_num */
		path = write_dvi_page (page, font, 1);
		g_assert_cmpint (run_page (path), ==, pages[i].status);
		g_free (path);
		g_byte_array_unref (page);
	}
	g_byte_array_unref (font);
}

/* A font definition in the page, without a name */
static void
test_font_no_name (void)
{
	GByteArray *font = build_font_def ("fake", TEN_PT, TEN_PT);
	GByteArray *page = build_font_def ("", TEN_PT, TEN_PT);
	gchar *path = write_dvi_page (page, font, 1);

	register_fake_font ();
	g_assert_cmpint (run_page (path), ==, 0);
	g_free (path);
	g_byte_array_unref (page);
	g_byte_array_unref (font);
}

static void
test_font_scale (void)
{
	static const struct {
		guint32  scale;
		guint32  design;
		gboolean valid;
	} fonts[] = {
		{ TEN_PT, TEN_PT, TRUE },
		{ 1, TEN_PT, TRUE },		/* less than 1 dpi */
		{ 0, TEN_PT, FALSE },
		{ 0xffffffff, TEN_PT, FALSE },
		{ (1 << 27) - 1, TEN_PT, TRUE },
		{ 1 << 27, TEN_PT, FALSE },
		{ TEN_PT, 750, FALSE },		/* 65536 dpi */
	};
	GByteArray *page = g_byte_array_new ();
	guint i;

	register_fake_font ();
	for (i = 0; i < G_N_ELEMENTS (fonts); i++) {
		GByteArray *font = build_font_def ("fake", fonts[i].scale, fonts[i].design);
		gchar *path = write_dvi_page (page, font, 1);
		DviContext *dvi = open_dvi (path);

		if (fonts[i].valid) {
			g_assert_nonnull (dvi);
			g_assert_cmpint (last_hdpi, >, 0);
			g_assert_cmpint (last_vdpi, >, 0);
			mdvi_destroy_context (dvi);
		} else {
			g_assert_null (dvi);
		}
		g_free (path);
		g_byte_array_unref (font);
	}
	g_byte_array_unref (page);
}

static void
test_no_pages (void)
{
	GByteArray *page = g_byte_array_new ();
	gchar *path = write_dvi_page (page, NULL, 0);

	g_assert_null (open_dvi (path));
	g_free (path);
	g_byte_array_unref (page);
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
		{ "/mdvi/dvi/page-past-eof", test_page_past_eof },
		{ "/mdvi/dvi/vf-macro-past-end", test_vf_macro_past_end },
		{ "/mdvi/dvi/psfile", test_psfile },
		{ "/mdvi/dvi/font-undefined", test_font_undefined },
		{ "/mdvi/dvi/font-no-name", test_font_no_name },
		{ "/mdvi/dvi/font-scale", test_font_scale },
		{ "/mdvi/dvi/no-pages", test_no_pages },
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
