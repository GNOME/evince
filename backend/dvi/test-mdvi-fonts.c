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
 * Loads crafted font files (TFM, OFM, VF, PK) with mdvi-lib. Valid files
 * must load, and malformed ones must be rejected without reading or
 * writing out of bounds. Each case runs in a subprocess, so a crash is
 * reported as a failure; build with -Db_sanitize=address to catch reads
 * out of bounds that do not crash. The cases with huge lengths limit the
 * address space, so an allocation of that length fails and mdvi-lib
 * aborts, as it does with overcommit disabled.
 */

#include "config.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>

#include "mdvi.h"

extern DviFontInfo vf_font_info;
extern DviFontInfo pk_font_info;
extern DviFontInfo gf_font_info;

static gchar *tmp_dir;

/* Big-endian writers */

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
	    GByteArray  *a,
	    gsize        length)
{
	gchar *path = g_build_filename (tmp_dir, name, NULL);
	GError *error = NULL;

	g_file_set_contents (path, (const gchar *) a->data, MIN (length, a->len), &error);
	g_assert_no_error (error);

	return path;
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

/*
 * TFM
 */

typedef struct {
	int lh;
	int bc, ec;
	int nw, nh, nd;
	int width_index;
	int coding_length;
	gboolean bad_lf;
} TfmSpec;

static const TfmSpec tfm_valid = {
	.lh = 18, .bc = 65, .ec = 65, .nw = 2, .nh = 2, .nd = 1,
	.width_index = 1, .coding_length = 8,
};

#define TFM_WIDTH 0x00100000

static GByteArray *
build_tfm (const TfmSpec *spec)
{
	GByteArray *a = g_byte_array_new ();
	int n_chars = MAX (spec->ec - spec->bc + 1, 0);
	int lf = 6 + spec->lh + n_chars + spec->nw + spec->nh + spec->nd;
	int i;

	put (a, spec->bad_lf ? lf + 100 : lf, 2);
	put (a, spec->lh, 2);
	put (a, spec->bc, 2);
	put (a, spec->ec, 2);
	put (a, spec->nw, 2);
	put (a, spec->nh, 2);
	put (a, spec->nd, 2);
	put (a, 0, 2);			/* italics */
	put (a, 0, 2);			/* lig/kern */
	put (a, 0, 2);			/* kern */
	put (a, 0, 2);			/* extensible */
	put (a, 0, 2);			/* parameters */

	/* header: checksum, design size, coding scheme, family */
	put (a, 0x12345678, 4);
	put (a, 10 << 20, 4);
	for (i = 2; i < spec->lh; i++) {
		if (i == 2) {
			put (a, ((guint32) (guint8) spec->coding_length << 24) | ('T' << 16) | ('E' << 8) | 'X', 4);
		} else if (i == 3) {
			put (a, (' ' << 24) | ('T' << 16) | ('E' << 8) | 'X', 4);
		} else if (i == 4) {
			put (a, ('T' << 24), 4);
		} else if (i == 12) {
			put (a, (3 << 24) | ('C' << 16) | ('M' << 8) | 'R', 4);
		} else {
			put (a, 0, 4);
		}
	}

	/* char info: width index, height and depth index */
	for (i = 0; i < n_chars; i++)
		put (a, ((guint32) spec->width_index << 24) | (0x10 << 16), 4);

	for (i = 0; i < spec->nw; i++)
		put (a, i == 0 ? 0 : TFM_WIDTH, 4);
	for (i = 0; i < spec->nh; i++)
		put (a, i == 0 ? 0 : 0x80000, 4);
	for (i = 0; i < spec->nd; i++)
		put (a, i == 0 ? 0 : 0x20000, 4);

	return a;
}

static int
load_tfm (const TfmSpec *spec,
	  gsize          length,
	  TFMInfo       *info)
{
	GByteArray *a = build_tfm (spec);
	gchar *path = write_file ("test.tfm", a, length);
	int status;

	memset (info, 0, sizeof (TFMInfo));
	status = tfm_load_file (path, info);

	g_byte_array_unref (a);
	g_free (path);

	return status;
}

static void
test_tfm_valid (void)
{
	TFMInfo info;

	g_assert_cmpint (load_tfm (&tfm_valid, G_MAXSIZE, &info), ==, 0);
	g_assert_cmpint (info.loc, ==, 65);
	g_assert_cmpint (info.hic, ==, 65);
	g_assert_cmpint (info.chars[0].advance, ==, TFM_WIDTH);
	g_assert_true (info.chars[0].present);
	g_assert_cmpstr (info.coding, ==, "TEX TEXT");
	g_assert_cmpstr (info.family, ==, "CMR");
	mdvi_free (info.chars);
}

static void
test_tfm_truncated (void)
{
	TFMInfo info;

	/* not even the table sizes */
	g_assert_cmpint (load_tfm (&tfm_valid, 10, &info), ==, -1);
}

static void
test_tfm_tables_past_end (void)
{
	TFMInfo info;
	TfmSpec spec = tfm_valid;
	GByteArray *a = build_tfm (&spec);
	gsize full = a->len;

	g_byte_array_unref (a);
	/* the table sizes add up, but the file ends before them */
	g_assert_cmpint (load_tfm (&spec, full - 8, &info), ==, -1);
}

static void
test_tfm_bad_lf (void)
{
	TFMInfo info;
	TfmSpec spec = tfm_valid;

	spec.bad_lf = TRUE;
	g_assert_cmpint (load_tfm (&spec, G_MAXSIZE, &info), ==, -1);
}

static void
test_tfm_width_index (void)
{
	TFMInfo info;
	TfmSpec spec = tfm_valid;

	/* only two widths, but the character uses the 201st */
	spec.width_index = 200;
	g_assert_cmpint (load_tfm (&spec, G_MAXSIZE, &info), ==, -1);
}

static void
test_tfm_negative_coding_length (void)
{
	TFMInfo info;
	TfmSpec spec = tfm_valid;

	/* a negative length used to move the read pointer back */
	spec.coding_length = 0x80;
	g_assert_cmpint (load_tfm (&spec, G_MAXSIZE, &info), ==, 0);
	g_assert_cmpstr (info.family, ==, "CMR");
	mdvi_free (info.chars);
}

static void
test_tfm_short_header (void)
{
	TFMInfo info;
	TfmSpec spec = tfm_valid;

	/* the coding scheme is longer than the 3-word header */
	spec.lh = 3;
	spec.coding_length = 39;
	g_assert_cmpint (load_tfm (&spec, G_MAXSIZE, &info), ==, 0);
	g_assert_cmpint (strlen (info.coding), ==, 3);
	mdvi_free (info.chars);
}

static void
test_tfm_empty (void)
{
	TFMInfo info;
	TfmSpec spec = tfm_valid;

	/* bc = ec + 1: no characters; this used to abort */
	spec.bc = 66;
	g_assert_cmpint (load_tfm (&spec, G_MAXSIZE, &info), ==, -1);
}

/*
 * OFM
 */

#define OFM_WIDTH 0x00200000

typedef struct {
	int level;
	int bc, ec;
	int nw, nh, nd;
	int width_index;
	int n_entries;
} OfmSpec;

static const OfmSpec ofm0_valid = {
	.level = 0, .bc = 65, .ec = 65, .nw = 2, .nh = 2, .nd = 2,
	.width_index = 1, .n_entries = 1,
};

static GByteArray *
build_ofm (const OfmSpec *spec)
{
	GByteArray *a = g_byte_array_new ();
	int n_chars = spec->ec - spec->bc + 1;
	int lh = 2;
	int i;

	put (a, 0, 2);
	put (a, spec->level, 2);

	if (spec->level == 0) {
		put (a, 14 + lh + 2 * n_chars + spec->nw + spec->nh + spec->nd, 4);
		put (a, lh, 4);
		put (a, spec->bc, 4);
		put (a, spec->ec, 4);
		put (a, spec->nw, 4);
		put (a, spec->nh, 4);
		put (a, spec->nd, 4);
		for (i = 0; i < 6; i++)	/* italics ... font direction */
			put (a, 0, 4);
		put (a, 0x12345678, 4);
		put (a, 10 << 20, 4);
		for (i = 0; i < n_chars; i++) {
			put (a, spec->width_index, 2);
			put (a, 1, 1);
			put (a, 1, 1);
			put (a, 0, 4);
		}
	} else {
		put (a, lh, 4);
		put (a, spec->bc, 4);
		put (a, spec->ec, 4);
		put (a, spec->nw, 4);
		put (a, spec->nh, 4);
		put (a, spec->nd, 4);
		for (i = 0; i < 6; i++)	/* italics ... font direction */
			put (a, 0, 4);
		put (a, 16 + lh, 4);	/* nco: words before the char info */
		put (a, spec->n_entries, 4);
		put (a, 0, 4);		/* npc */
		put (a, 0x12345678, 4);
		put (a, 10 << 20, 4);
		for (i = 0; i < spec->n_entries; i++) {
			put (a, spec->width_index, 2);
			put (a, 1, 1);
			put (a, 1, 1);
			put (a, 0, 4);
			put (a, 0, 2);	/* no repeats */
		}
	}

	for (i = 0; i < spec->nw; i++)
		put (a, i == 0 ? 0 : OFM_WIDTH, 4);
	for (i = 0; i < spec->nh; i++)
		put (a, i == 0 ? 0 : 0x80000, 4);
	for (i = 0; i < spec->nd; i++)
		put (a, i == 0 ? 0 : 0x20000, 4);

	return a;
}

static TFMInfo *
load_ofm (const OfmSpec *spec)
{
	GByteArray *a = build_ofm (spec);
	gchar *path = write_file ("test.ofm", a, G_MAXSIZE);
	TFMInfo *info;

	info = get_font_metrics ("test", DviFontOFM, path);

	g_byte_array_unref (a);
	g_free (path);

	return info;
}

static void
test_ofm_valid (void)
{
	OfmSpec spec = ofm0_valid;
	TFMInfo *info;

	info = load_ofm (&spec);
	g_assert_nonnull (info);
	g_assert_cmpint (info->chars[0].advance, ==, OFM_WIDTH);
}

static void
test_ofm_level1_valid (void)
{
	OfmSpec spec = ofm0_valid;
	TFMInfo *info;

	/* the char info entries fill the table exactly */
	spec.level = 1;
	info = load_ofm (&spec);
	g_assert_nonnull (info);
	g_assert_cmpint (info->chars[0].advance, ==, OFM_WIDTH);
}

static void
test_ofm_width_index (void)
{
	OfmSpec spec = ofm0_valid;

	spec.width_index = 300;
	g_assert_null (load_ofm (&spec));

	/* level 1, with a char left out so the table is not full */
	spec.level = 1;
	spec.ec = 66;
	g_assert_null (load_ofm (&spec));
}

static void
test_ofm_bad_sizes (void)
{
	OfmSpec spec = ofm0_valid;

	spec.nh = 0;
	g_assert_null (load_ofm (&spec));

	spec = ofm0_valid;
	spec.level = 1;
	spec.nd = 1000;
	g_assert_null (load_ofm (&spec));
}

/*
 * VF, PK and GF, loaded from an open file as the font search does
 */

static void
open_font (GByteArray *a,
	   DviParams  *params,
	   DviFont    *font)
{
	gchar *path = write_file ("test.font", a, G_MAXSIZE);

	memset (params, 0, sizeof (DviParams));
	params->mag = 1.0;
	params->tfm_conv = 1.0;
	params->dpi = params->vdpi = 600;

	memset (font, 0, sizeof (DviFont));
	font->fontname = (char *) "test";
	font->scale = 10 << 20;
	font->in = fopen (path, "rb");
	g_assert_nonnull (font->in);

	g_free (path);
}

static int
load_font (DviFontInfo *finfo,
	   GByteArray  *a,
	   DviFont     *font)
{
	DviParams params;
	int status;

	open_font (a, &params, font);
	status = finfo->load (&params, font);
	fclose (font->in);

	return status;
}

static GByteArray *
build_vf (gboolean with_char)
{
	GByteArray *a = g_byte_array_new ();

	put (a, 247, 1);		/* pre */
	put (a, 202, 1);		/* VF id */
	put (a, 0, 1);			/* no comment */
	put (a, 0x12345678, 4);
	put (a, 10 << 20, 4);
	if (with_char) {
		put (a, 2, 1);		/* short char, 2 bytes of DVI */
		put (a, 65, 1);
		put (a, 0x100000, 3);
		put (a, 138, 1);	/* nop */
		put (a, 138, 1);
	}
	put (a, 248, 1);		/* post */

	return a;
}

static void
test_vf_valid (void)
{
	GByteArray *a = build_vf (TRUE);
	DviFont font;

	g_assert_cmpint (load_font (&vf_font_info, a, &font), ==, 0);
	g_assert_cmpint (font.loc, ==, 65);
	g_assert_cmpint (font.hic, ==, 65);
	mdvi_free (font.chars);
	mdvi_free (font.private);
	g_byte_array_unref (a);
}

static void
test_vf_no_chars (void)
{
	GByteArray *a = build_vf (FALSE);
	DviFont font;

	/* this used to read before the start of the char array */
	g_assert_cmpint (load_font (&vf_font_info, a, &font), ==, -1);
	g_assert_null (font.chars);
	g_byte_array_unref (a);
}

static void
test_gf_no_chars (void)
{
	GByteArray *a = g_byte_array_new ();
	DviFont font;
	int i;

	put (a, 247, 1);		/* pre */
	put (a, 131, 1);
	put (a, 0, 1);
	put (a, 248, 1);		/* post, at offset 3 */
	put (a, 0, 4);			/* no eoc */
	put (a, 10 << 20, 4);
	put (a, 0, 4);
	put (a, 0x10000, 4);
	put (a, 0x10000, 4);
	for (i = 0; i < 4; i++)
		put (a, 0, 4);
	put (a, 249, 1);		/* post_post */
	put (a, 3, 4);
	put (a, 131, 1);
	for (i = 0; i < 4; i++)
		put (a, 223, 1);

	/* this used to move memory with a negative size */
	g_assert_cmpint (load_font (&gf_font_info, a, &font), ==, -1);
	g_assert_null (font.chars);
	g_byte_array_unref (a);
}

static void
test_pk_no_chars (void)
{
	GByteArray *a = g_byte_array_new ();
	DviFont font;

	put (a, 247, 1);		/* pre */
	put (a, 89, 1);
	put (a, 0, 1);
	put (a, 10 << 20, 4);
	put (a, 0, 4);
	put (a, 0x10000, 4);
	put (a, 0x10000, 4);
	put (a, 245, 1);		/* post */

	/* this used to move memory with a negative size */
	g_assert_cmpint (load_font (&pk_font_info, a, &font), ==, -1);
	g_assert_null (font.chars);
	g_byte_array_unref (a);
}

/* A VF font whose only character declares `length' bytes of DVI, of
 * which the file holds two */
static GByteArray *
build_vf_long_char (guint32 length)
{
	GByteArray *a = g_byte_array_new ();

	put (a, 247, 1);		/* pre */
	put (a, 202, 1);
	put (a, 0, 1);
	put (a, 0x12345678, 4);
	put (a, 10 << 20, 4);
	put (a, 242, 1);		/* long char */
	put (a, length, 4);
	put (a, 65, 4);
	put (a, 0x100000, 4);
	put (a, 138, 1);		/* nop */
	put (a, 138, 1);
	put (a, 248, 1);		/* post */

	return a;
}

static void
test_vf_long_char (void)
{
	GByteArray *a = build_vf_long_char (2);
	DviFont font;

	g_assert_cmpint (load_font (&vf_font_info, a, &font), ==, 0);
	g_assert_cmpint (font.chars[0].width, ==, 3);
	mdvi_free (font.chars);
	mdvi_free (font.private);
	g_byte_array_unref (a);
}

/* The loader must reject the length before it allocates for it */
static void
test_vf_long_char_huge (void)
{
	GByteArray *a = build_vf_long_char (0x7ffffe00);
	DviFont font;

	limit_address_space (512 * 1024 * 1024);
	g_assert_cmpint (load_font (&vf_font_info, a, &font), ==, -1);
	g_byte_array_unref (a);
}

#define GF_CHAR 65

/* A GF font with one blank character. Its bounding box is `box' (min_m,
 * max_m, min_n, max_n), or 1x1 if NULL. If `data' is not NULL, the glyph
 * holds a special of `length' bytes, of which only `data' is in the file */
static GByteArray *
build_gf (const gint32 *box,
	  guint32       length,
	  const gchar  *data)
{
	GByteArray *a = g_byte_array_new ();
	guint32 boc, post;
	int i;

	put (a, 247, 1);		/* pre */
	put (a, 131, 1);		/* GF id */
	put (a, 0, 1);			/* no comment */

	boc = a->len;
	if (box != NULL) {
		put (a, 67, 1);		/* boc */
		put (a, GF_CHAR, 4);
		put (a, 0xffffffff, 4);	/* no previous character */
		for (i = 0; i < 4; i++)
			put (a, box[i], 4);
	} else {
		put (a, 68, 1);		/* boc1 */
		put (a, GF_CHAR, 1);
		put (a, 0, 1);		/* max_m - min_m */
		put (a, 0, 1);		/* max_m */
		put (a, 0, 1);		/* max_n - min_n */
		put (a, 0, 1);		/* max_n */
	}
	if (data != NULL) {
		put (a, 242, 1);	/* xxx4 */
		put (a, length, 4);
		g_byte_array_append (a, (const guint8 *) data, strlen (data));
	}
	put (a, 69, 1);			/* eoc */

	post = a->len;
	put (a, 248, 1);		/* post */
	put (a, boc, 4);
	put (a, 10 << 20, 4);		/* design size */
	put (a, 0, 4);			/* checksum */
	put (a, 0x10000, 4);		/* hppp */
	put (a, 0x10000, 4);		/* vppp */
	for (i = 0; i < 4; i++)		/* bounding box */
		put (a, 0, 4);
	put (a, 246, 1);		/* char_loc0 */
	put (a, GF_CHAR, 1);
	put (a, 1, 1);			/* dm */
	put (a, 0x100000, 4);		/* TFM width */
	put (a, boc, 4);
	put (a, 249, 1);		/* post_post */
	put (a, post, 4);
	put (a, 131, 1);
	for (i = 0; i < 4; i++)
		put (a, 223, 1);

	return a;
}

static int
load_gf_glyph (GByteArray *a)
{
	DviParams params;
	DviFont font;
	DviFontChar *ch;
	int status;

	open_font (a, &params, &font);
	g_assert_cmpint (gf_font_info.load (&params, &font), ==, 0);
	g_assert_cmpint (font.loc, ==, GF_CHAR);
	g_assert_cmpint (font.hic, ==, GF_CHAR);

	status = gf_font_info.getglyph (&params, &font, GF_CHAR);
	fclose (font.in);

	ch = &font.chars[0];
	if (ch->glyph.data)
		bitmap_destroy (ch->glyph.data);
	mdvi_free (font.chars);

	return status;
}

static void
test_gf_special (void)
{
	GByteArray *a = build_gf (NULL, 5, "hello");

	g_assert_cmpint (load_gf_glyph (a), ==, 0);
	g_byte_array_unref (a);
}

static void
test_gf_special_huge (void)
{
	GByteArray *a = build_gf (NULL, 0x7ffffffe, "hello");

	limit_address_space (512 * 1024 * 1024);
	g_assert_cmpint (load_gf_glyph (a), ==, -1);
	g_byte_array_unref (a);
}

static void
test_gf_box (void)
{
	static const gint32 boxes[][4] = {
		{ -1, 2, -3, 4 },
		{ 1, 0, 1, 0 },		/* empty */
		{ 0, 16382, 0, 0 },
		{ 0, 0, -16382, 0 },
		{ G_MAXINT16, G_MAXINT16, -G_MAXINT16, -G_MAXINT16 },
		{ -G_MAXINT16, -G_MAXINT16, G_MAXINT16, G_MAXINT16 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (boxes); i++) {
		GByteArray *a = build_gf (boxes[i], 0, NULL);

		g_assert_cmpint (load_gf_glyph (a), ==, 0);
		g_byte_array_unref (a);
	}
}

/* The size of a glyph comes from its bounding box, whatever the size of
 * the file; a huge one made mdvi-lib abort */
static void
test_gf_box_huge (void)
{
	static const gint32 boxes[][4] = {
		{ 0, 0, 0, 0x7ffffffe },
		{ 0, 0x7fff, 0, 0x7fff },
		{ 0, 16383, 0, 0 },
		{ 0, 0, -16383, 0 },
		{ 0, 0, 1, -1 },
		{ G_MININT32, G_MAXINT32, 0, 0 },
		{ 0, 0, -2, G_MAXINT32 },
	};
	guint i;

	limit_address_space (512 * 1024 * 1024);
	for (i = 0; i < G_N_ELEMENTS (boxes); i++) {
		GByteArray *a = build_gf (boxes[i], 0, NULL);

		g_assert_cmpint (load_gf_glyph (a), ==, -1);
		g_byte_array_unref (a);
	}
}

/* A small box far from the reference point; negating its min_m
 * overflowed int */
static void
test_gf_box_offset (void)
{
	static const gint32 boxes[][4] = {
		{ G_MININT32, G_MININT32, 0, 0 },
		{ 0, 0, G_MAXINT32, G_MAXINT32 },
		{ G_MININT16, G_MININT16, 0, 0 },
		{ 0, 0, G_MAXINT16 + 1, G_MAXINT16 + 1 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (boxes); i++) {
		GByteArray *a = build_gf (boxes[i], 0, NULL);

		g_assert_cmpint (load_gf_glyph (a), ==, -1);
		g_byte_array_unref (a);
	}
}

static void
test_pk_truncated_preamble (void)
{
	GByteArray *a = g_byte_array_new ();
	DviFont font;

	/* the comment length is EOF; this overflowed a stack buffer */
	put (a, 247, 1);
	put (a, 89, 1);
	g_assert_cmpint (load_font (&pk_font_info, a, &font), ==, -1);
	g_byte_array_unref (a);
}

#define PK_CHAR 65

/* Appends a packed number n with dyn_f 13 */
static void
put_pk_packed_num (GByteArray *a,
		   guint64     n)
{
	guint8 nybbles[2 * 16];
	guint64 value = n + 2;
	int digits = 0, count = 0, i;

	if (n <= 13) {
		put (a, n << 4, 1);
		return;
	}

	/* digits - 1 zeros, then value in digits nybbles */
	for (i = 0; (value >> (4 * i)) != 0; i++)
		digits++;
	for (i = 1; i < digits; i++)
		nybbles[count++] = 0;
	for (i = digits - 1; i >= 0; i--)
		nybbles[count++] = (value >> (4 * i)) & 0xf;
	for (i = 0; i < count; i += 2)
		put (a, (nybbles[i] << 4) | (i + 1 < count ? nybbles[i + 1] : 0), 1);
}

/* Appends a w x h character in the long form, whose packed raster is a
 * single black run of w * h pixels */
static void
put_pk_long_char (GByteArray *a,
		  guint32     code,
		  guint32     w,
		  guint32     h)
{
	GByteArray *raster = g_byte_array_new ();

	put_pk_packed_num (raster, (guint64) w * h);
	put (a, (13 << 4) | 8 | 7, 1);	/* dyn_f 13, black, long form */
	put (a, 7 * 4 + raster->len, 4);	/* packet length */
	put (a, code, 4);
	put (a, 0x100000, 4);		/* TFM width */
	put (a, w << 16, 4);		/* dx */
	put (a, 0, 4);			/* dy */
	put (a, w, 4);
	put (a, h, 4);
	put (a, 0, 4);			/* x offset */
	put (a, h, 4);			/* y offset */
	g_byte_array_append (a, raster->data, raster->len);
	g_byte_array_unref (raster);
}

static GByteArray *
build_pk_preamble (void)
{
	GByteArray *a = g_byte_array_new ();

	put (a, 247, 1);		/* pre */
	put (a, 89, 1);			/* PK id */
	put (a, 0, 1);			/* no comment */
	put (a, 10 << 20, 4);		/* design size */
	put (a, 0, 4);			/* checksum */
	put (a, 0x10000, 4);		/* hppp */
	put (a, 0x10000, 4);		/* vppp */

	return a;
}

/* A PK font with three characters in the long form: PK_CHAR is w x h,
 * the ones around it are 2 x 2 */
static GByteArray *
build_pk_long (guint32 w,
	       guint32 h)
{
	GByteArray *a = build_pk_preamble ();

	put_pk_long_char (a, PK_CHAR - 1, 2, 2);
	put_pk_long_char (a, PK_CHAR, w, h);
	put_pk_long_char (a, PK_CHAR + 1, 2, 2);

	put (a, 245, 1);		/* post */

	return a;
}

static void
load_pk_long (GByteArray *a,
	      DviParams  *params,
	      DviFont    *font)
{
	open_font (a, params, font);
	g_assert_cmpint (pk_font_info.load (params, font), ==, 0);
	g_assert_cmpint (font->loc, ==, PK_CHAR - 1);
	g_assert_cmpint (font->hic, ==, PK_CHAR + 1);
}

static void
free_pk_long (DviFont *font)
{
	int i;

	for (i = 0; i < FONT_GLYPH_COUNT (font); i++) {
		if (glyph_present (&font->chars[i]) && font->chars[i].glyph.data)
			bitmap_destroy (font->chars[i].glyph.data);
	}
	mdvi_free (font->chars);
	fclose (font->in);
}

static void
test_pk_long_char (void)
{
	static const guint32 sizes[][2] = {
		{ 2, 2 },
		{ 16383, 1 },
		{ 1, 16383 },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS (sizes); i++) {
		GByteArray *a = build_pk_long (sizes[i][0], sizes[i][1]);
		DviParams params;
		DviFont font;
		DviFont *f = &font;
		int code;

		load_pk_long (a, &params, &font);
		for (code = PK_CHAR - 1; code <= PK_CHAR + 1; code++)
			g_assert_cmpint (pk_font_info.getglyph (&params, &font, code), ==, 0);
		g_assert_cmpint (FONTCHAR (f, PK_CHAR)->width, ==, sizes[i][0]);
		g_assert_cmpint (FONTCHAR (f, PK_CHAR)->height, ==, sizes[i][1]);
		free_pk_long (&font);
		g_byte_array_unref (a);
	}
}

/* The size of a glyph comes from its header, whatever the size of the
 * file; a huge one made mdvi-lib abort. Such a character is left out
 * and the others still load */
static void
test_pk_long_char_huge (void)
{
	static const guint32 sizes[][2] = {
		{ 1, 0xffffffff },
		{ 0x8000, 1 },
		{ 0x10001, 1 },
		{ 16384, 1 },
		{ 1, 16384 },
	};
	guint i;

	limit_address_space (512 * 1024 * 1024);
	for (i = 0; i < G_N_ELEMENTS (sizes); i++) {
		GByteArray *a = build_pk_long (sizes[i][0], sizes[i][1]);
		DviParams params;
		DviFont font;
		DviFont *f = &font;

		load_pk_long (a, &params, &font);
		g_assert_false (glyph_present (FONTCHAR (f, PK_CHAR)));
		g_assert_cmpint (FONTCHAR (f, PK_CHAR)->width, ==, 0);
		g_assert_cmpint (FONTCHAR (f, PK_CHAR)->height, ==, 0);
		g_assert_cmpint (pk_font_info.getglyph (&params, &font, PK_CHAR), ==, -1);
		g_assert_cmpint (pk_font_info.getglyph (&params, &font, PK_CHAR - 1), ==, 0);
		g_assert_cmpint (pk_font_info.getglyph (&params, &font, PK_CHAR + 1), ==, 0);
		free_pk_long (&font);
		g_byte_array_unref (a);
	}
}

/* The array of characters grows with codes past its end; a code equal
 * to its size was written one character past it */
static void
test_pk_char_codes (void)
{
	static const guint32 codes[][2] = {
		{ 255, 256 },
		{ 300, 316 },
	};
	guint i, j;

	for (i = 0; i < G_N_ELEMENTS (codes); i++) {
		GByteArray *a = build_pk_preamble ();
		DviParams params;
		DviFont font;
		DviFont *f = &font;

		for (j = 0; j < 2; j++)
			put_pk_long_char (a, codes[i][j], 2, 2);
		put (a, 245, 1);	/* post */

		open_font (a, &params, &font);
		g_assert_cmpint (pk_font_info.load (&params, &font), ==, 0);
		g_assert_cmpint (font.hic, ==, codes[i][1]);
		for (j = 0; j < 2; j++) {
			DviFontChar *ch = FONTCHAR (f, codes[i][j]);

			g_assert_cmpint (ch->code, ==, codes[i][j]);
			g_assert_cmpint (ch->width, ==, 2);
			g_assert_cmpint (pk_font_info.getglyph (&params, &font, codes[i][j]), ==, 0);
		}
		free_pk_long (&font);
		g_byte_array_unref (a);
	}
}

typedef struct {
	const gchar *path;
	GTestFunc    func;
	const gchar *stderr_pattern;
} TestCase;

static void
run_in_subprocess (gconstpointer data)
{
	const TestCase *test = data;

	if (g_test_subprocess ()) {
		test->func ();
		return;
	}

	g_test_trap_subprocess (NULL, 0, 0);
	g_test_trap_assert_passed ();
	if (test->stderr_pattern != NULL)
		g_test_trap_assert_stderr (test->stderr_pattern);
}

#define TOO_LARGE(size) \
	"character 65 is " size " pixels, larger than the limit of 16383 (MDVI_GLYPH_MAX_SIZE)"

int
main (int argc, char **argv)
{
	static const TestCase tests[] = {
		{ "/mdvi/tfm/valid", test_tfm_valid },
		{ "/mdvi/tfm/truncated", test_tfm_truncated },
		{ "/mdvi/tfm/tables-past-end", test_tfm_tables_past_end },
		{ "/mdvi/tfm/bad-lf", test_tfm_bad_lf },
		{ "/mdvi/tfm/width-index", test_tfm_width_index },
		{ "/mdvi/tfm/negative-coding-length", test_tfm_negative_coding_length },
		{ "/mdvi/tfm/short-header", test_tfm_short_header },
		{ "/mdvi/tfm/empty", test_tfm_empty },
		{ "/mdvi/ofm/valid", test_ofm_valid },
		{ "/mdvi/ofm/level1-valid", test_ofm_level1_valid },
		{ "/mdvi/ofm/width-index", test_ofm_width_index },
		{ "/mdvi/ofm/bad-sizes", test_ofm_bad_sizes },
		{ "/mdvi/vf/valid", test_vf_valid },
		{ "/mdvi/vf/no-chars", test_vf_no_chars },
		{ "/mdvi/gf/no-chars", test_gf_no_chars },
		{ "/mdvi/pk/no-chars", test_pk_no_chars },
		{ "/mdvi/vf/long-char", test_vf_long_char },
		{ "/mdvi/vf/long-char-huge", test_vf_long_char_huge },
		{ "/mdvi/gf/special", test_gf_special },
		{ "/mdvi/gf/special-huge", test_gf_special_huge },
		{ "/mdvi/gf/box", test_gf_box },
		{ "/mdvi/gf/box-huge", test_gf_box_huge,
		  "*" TOO_LARGE ("32768x32768") "*" TOO_LARGE ("16384x1") "*"
		  TOO_LARGE ("1x16384") "*" },
		{ "/mdvi/gf/box-offset", test_gf_box_offset },
		{ "/mdvi/pk/truncated-preamble", test_pk_truncated_preamble },
		{ "/mdvi/pk/long-char", test_pk_long_char },
		{ "/mdvi/pk/long-char-huge", test_pk_long_char_huge,
		  "*" TOO_LARGE ("1x4294967295") "*" TOO_LARGE ("32768x1") "*"
		  TOO_LARGE ("16384x1") "*" TOO_LARGE ("1x16384") "*" },
		{ "/mdvi/pk/char-codes", test_pk_char_codes },
	};
	guint i;
	int result;

	g_test_init (&argc, &argv, NULL);

	tmp_dir = g_dir_make_tmp ("test-mdvi-fonts-XXXXXX", NULL);
	g_assert_nonnull (tmp_dir);

	for (i = 0; i < G_N_ELEMENTS (tests); i++)
		g_test_add_data_func (tests[i].path, &tests[i], run_in_subprocess);

	result = g_test_run ();

	{
		GDir *dir = g_dir_open (tmp_dir, 0, NULL);
		const gchar *name;

		while (dir != NULL && (name = g_dir_read_name (dir)) != NULL) {
			gchar *path = g_build_filename (tmp_dir, name, NULL);

			g_unlink (path);
			g_free (path);
		}
		if (dir != NULL)
			g_dir_close (dir);
		g_rmdir (tmp_dir);
		g_free (tmp_dir);
	}

	return result;
}
