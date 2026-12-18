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

/* Renders the page transitions of the presentation mode with the Cairo
 * renderer, from a red previous page and a blue current one, and checks
 * the pixels. The expected shapes follow the GTK 3 animations
 * (ev-transition-animation.c of gnome-48). */

#include <gtk/gtk.h>

#include "ev-test-utils.h"
#include "ev-view-transition.h"

#define SIZE 100
#define MARGIN 10
#define VIEWPORT (SIZE + 2 * MARGIN)

#define PREVIOUS 0xffff0000u
#define CURRENT  0xff0000ffu

typedef struct {
	GskRenderer *renderer;
	GdkTexture  *previous;
	GdkTexture  *current;
	gboolean     inverted_colors;
} Fixture;

static GdkTexture *
solid_texture (guint32 argb)
{
	guint32 *pixels = g_new (guint32, SIZE * SIZE);
	GBytes *bytes;
	GdkTexture *texture;

	for (int i = 0; i < SIZE * SIZE; i++)
		pixels[i] = argb;

	bytes = g_bytes_new_take (pixels, SIZE * SIZE * 4);
	texture = gdk_memory_texture_new (SIZE, SIZE,
					  GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
					  bytes, SIZE * 4);
	g_bytes_unref (bytes);

	return texture;
}

static gboolean
fixture_init (Fixture *f)
{
	GError *error = NULL;

	if (!ev_test_init_gtk ())
		return FALSE;

	f->renderer = gsk_cairo_renderer_new ();
	if (!gsk_renderer_realize_for_display (f->renderer,
					       gdk_display_get_default (),
					       &error))
		g_error ("Cannot realize the renderer: %s", error->message);

	f->previous = solid_texture (PREVIOUS);
	f->current = solid_texture (CURRENT);
	f->inverted_colors = FALSE;

	return TRUE;
}

static void
fixture_clear (Fixture *f)
{
	gsk_renderer_unrealize (f->renderer);
	g_object_unref (f->renderer);
	g_object_unref (f->previous);
	g_object_unref (f->current);
}

/* Returns VIEWPORT x VIEWPORT pixels (ARGB32); the transition is drawn
 * in the SIZE x SIZE area at MARGIN, which is transparent around. */
static guint32 *
render (Fixture            *f,
	EvTransitionEffect *effect,
	gboolean            with_previous,
	gdouble             progress)
{
	graphene_rect_t area = GRAPHENE_RECT_INIT (MARGIN, MARGIN, SIZE, SIZE);
	graphene_rect_t viewport = GRAPHENE_RECT_INIT (0, 0, VIEWPORT, VIEWPORT);
	GtkSnapshot *snapshot = gtk_snapshot_new ();
	GskRenderNode *node;
	GdkTexture *texture;
	guint32 *pixels = g_new0 (guint32, VIEWPORT * VIEWPORT);

	ev_view_transition_snapshot (snapshot, f->renderer, effect,
				     with_previous ? f->previous : NULL,
				     f->current, &area, progress,
				     f->inverted_colors);
	node = gtk_snapshot_free_to_node (snapshot);
	g_assert_nonnull (node);

	texture = gsk_renderer_render_texture (f->renderer, node, &viewport);
	g_assert_nonnull (texture);
	g_assert_cmpint (gdk_texture_get_width (texture), ==, VIEWPORT);
	gdk_texture_download (texture, (guchar *) pixels, VIEWPORT * 4);

	g_object_unref (texture);
	gsk_render_node_unref (node);

	return pixels;
}

static guint32
pixel_at (const guint32 *pixels,
	  gdouble        fx,
	  gdouble        fy)
{
	int x = MARGIN + (int) (fx * SIZE);
	int y = MARGIN + (int) (fy * SIZE);

	return pixels[y * VIEWPORT + x];
}

static void
assert_point (const guint32 *pixels,
	      gdouble        fx,
	      gdouble        fy,
	      guint32        expected,
	      const char    *what)
{
	guint32 got = pixel_at (pixels, fx, fy);

	if (got != expected)
		g_error ("%s: pixel at (%.2f, %.2f) is %08x, expected %08x",
			 what, fx, fy, got, expected);
}

/* Fraction of the area showing the current page; the other pixels must
 * show the previous one */
static gdouble
current_fraction (const guint32 *pixels)
{
	int n_current = 0;

	for (int y = 0; y < SIZE; y++) {
		for (int x = 0; x < SIZE; x++) {
			guint32 p = pixels[(y + MARGIN) * VIEWPORT + x + MARGIN];

			g_assert_true (p == PREVIOUS || p == CURRENT);
			if (p == CURRENT)
				n_current++;
		}
	}

	return n_current / (gdouble) (SIZE * SIZE);
}

static EvTransitionEffect *
effect_new (EvTransitionEffectType type,
	    const char            *first_property_name,
	    ...)
{
	EvTransitionEffect *effect;
	va_list args;

	effect = ev_transition_effect_new (type, NULL);
	va_start (args, first_property_name);
	g_object_set_valist (G_OBJECT (effect), first_property_name, args);
	va_end (args);

	return effect;
}

typedef struct {
	gdouble fx, fy;
	guint32 expected;
} Point;

#define P(fx, fy) { fx, fy, PREVIOUS }
#define C(fx, fy) { fx, fy, CURRENT }

/* Renders @effect at @progress and checks the points */
static void
check (Fixture            *f,
       EvTransitionEffect *effect,
       gdouble             progress,
       const Point        *points,
       int                 n_points,
       const char         *what)
{
	guint32 *pixels = render (f, effect, TRUE, progress);

	for (int i = 0; i < n_points; i++)
		assert_point (pixels, points[i].fx, points[i].fy,
			      points[i].expected, what);

	g_free (pixels);
}

#define CHECK(f, effect, progress, what, ...) G_STMT_START { \
	const Point points[] = { __VA_ARGS__ }; \
	check (f, effect, progress, points, G_N_ELEMENTS (points), what); \
} G_STMT_END

static void
test_geometric_effects (void)
{
	Fixture f;
	EvTransitionEffect *e;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	/* Split: a band at the centre */
	e = effect_new (EV_TRANSITION_EFFECT_SPLIT,
			"alignment", EV_TRANSITION_ALIGNMENT_HORIZONTAL,
			"direction", EV_TRANSITION_DIRECTION_INWARD, NULL);
	CHECK (&f, e, 0.5, "split horizontal inward",
	       C (0.5, 0.1), C (0.5, 0.9), P (0.5, 0.5), P (0.1, 0.4), P (0.9, 0.6));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_SPLIT,
			"alignment", EV_TRANSITION_ALIGNMENT_VERTICAL,
			"direction", EV_TRANSITION_DIRECTION_INWARD, NULL);
	CHECK (&f, e, 0.5, "split vertical inward",
	       C (0.1, 0.5), C (0.9, 0.5), P (0.5, 0.5), P (0.4, 0.1), P (0.6, 0.9));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_SPLIT,
			"alignment", EV_TRANSITION_ALIGNMENT_HORIZONTAL,
			"direction", EV_TRANSITION_DIRECTION_OUTWARD, NULL);
	CHECK (&f, e, 0.5, "split horizontal outward",
	       P (0.5, 0.1), P (0.5, 0.9), C (0.5, 0.5), C (0.1, 0.4), C (0.9, 0.6));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_SPLIT,
			"alignment", EV_TRANSITION_ALIGNMENT_VERTICAL,
			"direction", EV_TRANSITION_DIRECTION_OUTWARD, NULL);
	CHECK (&f, e, 0.5, "split vertical outward",
	       P (0.1, 0.5), P (0.9, 0.5), C (0.5, 0.5), C (0.4, 0.1), C (0.6, 0.9));
	g_object_unref (e);

	/* Blinds: six bands, each opens from its start to half its size */
	e = effect_new (EV_TRANSITION_EFFECT_BLINDS,
			"alignment", EV_TRANSITION_ALIGNMENT_HORIZONTAL, NULL);
	CHECK (&f, e, 0.5, "blinds horizontal",
	       C (0.5, 0.04), P (0.5, 0.12), C (0.5, 0.54), P (0.5, 0.62),
	       C (0.5, 0.85), P (0.5, 0.96));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_BLINDS,
			"alignment", EV_TRANSITION_ALIGNMENT_VERTICAL, NULL);
	CHECK (&f, e, 0.5, "blinds vertical",
	       C (0.04, 0.5), P (0.12, 0.5), C (0.54, 0.5), P (0.62, 0.5),
	       C (0.85, 0.5), P (0.96, 0.5));
	g_object_unref (e);

	/* Box: a centred rectangle */
	e = effect_new (EV_TRANSITION_EFFECT_BOX,
			"direction", EV_TRANSITION_DIRECTION_INWARD, NULL);
	CHECK (&f, e, 0.5, "box inward",
	       P (0.5, 0.5), P (0.3, 0.7), C (0.1, 0.5), C (0.5, 0.1),
	       C (0.1, 0.1), C (0.9, 0.9));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_BOX,
			"direction", EV_TRANSITION_DIRECTION_OUTWARD, NULL);
	CHECK (&f, e, 0.5, "box outward",
	       C (0.5, 0.5), C (0.3, 0.7), P (0.1, 0.5), P (0.5, 0.1),
	       P (0.1, 0.1), P (0.9, 0.9));
	g_object_unref (e);

	/* Wipe: the line sweeps in the direction of the angle (0: left to
	 * right, 90: bottom to top, 180: right to left, 270: top to bottom) */
	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 0, NULL);
	CHECK (&f, e, 0.5, "wipe 0", C (0.25, 0.5), C (0.25, 0.1), P (0.75, 0.5), P (0.75, 0.9));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 90, NULL);
	CHECK (&f, e, 0.5, "wipe 90", C (0.5, 0.75), C (0.1, 0.75), P (0.5, 0.25), P (0.9, 0.25));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 180, NULL);
	CHECK (&f, e, 0.5, "wipe 180", C (0.75, 0.5), C (0.75, 0.1), P (0.25, 0.5), P (0.25, 0.9));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 270, NULL);
	CHECK (&f, e, 0.5, "wipe 270", C (0.5, 0.25), C (0.1, 0.25), P (0.5, 0.75), P (0.9, 0.75));
	g_object_unref (e);

	/* The pages move in the direction of the angle: 0 to the right,
	 * 90 up, 180 to the left, 270 down. Push: the previous page is
	 * pushed out and the current one comes in behind it */
	e = effect_new (EV_TRANSITION_EFFECT_PUSH, "angle", 0, NULL);
	CHECK (&f, e, 0.5, "push 0", P (0.75, 0.5), C (0.25, 0.5), P (0.75, 0.9));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_PUSH, "angle", 90, NULL);
	CHECK (&f, e, 0.5, "push 90", P (0.5, 0.25), C (0.5, 0.75), P (0.9, 0.25));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_PUSH, "angle", 180, NULL);
	CHECK (&f, e, 0.5, "push 180", P (0.25, 0.5), C (0.75, 0.5), P (0.25, 0.9));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_PUSH, "angle", 270, NULL);
	CHECK (&f, e, 0.5, "push 270", P (0.5, 0.75), C (0.5, 0.25), P (0.9, 0.75));
	g_object_unref (e);

	/* Cover: the current page slides in over the previous one */
	e = effect_new (EV_TRANSITION_EFFECT_COVER, "angle", 0, NULL);
	CHECK (&f, e, 0.5, "cover 0", C (0.25, 0.5), P (0.75, 0.5), C (0.25, 0.1));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_COVER, "angle", 90, NULL);
	CHECK (&f, e, 0.5, "cover 90", C (0.5, 0.75), P (0.5, 0.25), C (0.1, 0.75));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_COVER, "angle", 180, NULL);
	CHECK (&f, e, 0.5, "cover 180", C (0.75, 0.5), P (0.25, 0.5), C (0.75, 0.1));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_COVER, "angle", 270, NULL);
	CHECK (&f, e, 0.5, "cover 270", C (0.5, 0.25), P (0.5, 0.75), C (0.1, 0.25));
	g_object_unref (e);

	/* Uncover: the previous page slides off */
	e = effect_new (EV_TRANSITION_EFFECT_UNCOVER, "angle", 0, NULL);
	CHECK (&f, e, 0.5, "uncover 0", P (0.75, 0.5), C (0.25, 0.5), P (0.75, 0.9));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_UNCOVER, "angle", 90, NULL);
	CHECK (&f, e, 0.5, "uncover 90", P (0.5, 0.25), C (0.5, 0.75), P (0.9, 0.25));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_UNCOVER, "angle", 180, NULL);
	CHECK (&f, e, 0.5, "uncover 180", P (0.25, 0.5), C (0.75, 0.5), P (0.25, 0.9));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_UNCOVER, "angle", 270, NULL);
	CHECK (&f, e, 0.5, "uncover 270", P (0.5, 0.75), C (0.5, 0.25), P (0.9, 0.75));
	g_object_unref (e);

	/* Other angles are the nearest direction: 315 is 0, 45 is 90 */
	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 315, NULL);
	CHECK (&f, e, 0.5, "wipe 315", C (0.25, 0.5), P (0.75, 0.5));
	g_object_unref (e);
	e = effect_new (EV_TRANSITION_EFFECT_PUSH, "angle", 45, NULL);
	CHECK (&f, e, 0.5, "push 45", P (0.5, 0.25), C (0.5, 0.75));
	g_object_unref (e);

	/* Fly outward: the previous page leaves in the direction of the
	 * angle, scaled down to "scale" */
	e = effect_new (EV_TRANSITION_EFFECT_FLY, "angle", 0, "scale", 1.,
			"direction", EV_TRANSITION_DIRECTION_OUTWARD, NULL);
	CHECK (&f, e, 0.5, "fly out 0", C (0.25, 0.5), P (0.75, 0.5), P (0.75, 0.1));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_FLY, "angle", 90, "scale", 1.,
			"direction", EV_TRANSITION_DIRECTION_OUTWARD, NULL);
	CHECK (&f, e, 0.5, "fly out 90", P (0.5, 0.25), C (0.5, 0.75), P (0.1, 0.25));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_FLY, "angle", 0, "scale", 0.5,
			"direction", EV_TRANSITION_DIRECTION_OUTWARD, NULL);
	CHECK (&f, e, 0.5, "fly out 0 scaled",
	       P (0.7, 0.5), C (0.25, 0.5), C (0.7, 0.05), C (0.7, 0.95));
	g_object_unref (e);

	/* Fly inward, the default: the new page comes in in the direction of
	 * the angle, growing from "scale" */
	e = effect_new (EV_TRANSITION_EFFECT_FLY, "angle", 0, "scale", 0.5, NULL);
	CHECK (&f, e, 0.5, "fly in 0 scaled",
	       C (0.25, 0.5), P (0.75, 0.5), P (0.25, 0.05), P (0.25, 0.95));
	g_object_unref (e);

	e = effect_new (EV_TRANSITION_EFFECT_FLY, "angle", 90, "scale", 0.5, NULL);
	CHECK (&f, e, 0.5, "fly in 90 scaled",
	       C (0.5, 0.75), P (0.5, 0.25), P (0.05, 0.75), P (0.95, 0.75));
	g_object_unref (e);

	fixture_clear (&f);
}

static void
test_ends (void)
{
	Fixture f;
	EvTransitionEffectType type;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	for (type = EV_TRANSITION_EFFECT_REPLACE; type <= EV_TRANSITION_EFFECT_FADE; type++) {
		EvTransitionEffect *e = effect_new (type, "angle", 0, "scale", 1., NULL);
		guint32 *start = render (&f, e, TRUE, 0.);
		guint32 *end = render (&f, e, TRUE, 1.);
		char *what = g_strdup_printf ("effect %d", type);

		/* Replace shows the current page throughout */
		assert_point (start, 0.5, 0.5, type == EV_TRANSITION_EFFECT_REPLACE ? CURRENT : PREVIOUS, what);
		assert_point (start, 0.05, 0.05, type == EV_TRANSITION_EFFECT_REPLACE ? CURRENT : PREVIOUS, what);
		assert_point (start, 0.95, 0.95, type == EV_TRANSITION_EFFECT_REPLACE ? CURRENT : PREVIOUS, what);
		assert_point (end, 0.5, 0.5, CURRENT, what);
		assert_point (end, 0.05, 0.05, CURRENT, what);
		assert_point (end, 0.95, 0.95, CURRENT, what);
		/* Nothing is drawn outside the area */
		g_assert_cmpuint (start[0], ==, 0);
		g_assert_cmpuint (end[VIEWPORT * VIEWPORT - 1], ==, 0);

		g_free (what);
		g_free (start);
		g_free (end);
		g_object_unref (e);
	}

	fixture_clear (&f);
}

static void
test_fade (void)
{
	Fixture f;
	EvTransitionEffect *e;
	guint32 *pixels;
	guint32 p;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	e = effect_new (EV_TRANSITION_EFFECT_FADE, NULL);
	pixels = render (&f, e, TRUE, 0.25);
	p = pixel_at (pixels, 0.5, 0.5);
	/* A quarter of the current page, three quarters of the previous */
	g_assert_cmpuint (p >> 24, ==, 0xff);
	g_assert_cmpint (abs ((int) ((p >> 16) & 0xff) - 191), <=, 3);
	g_assert_cmpint (abs ((int) (p & 0xff) - 64), <=, 3);
	g_free (pixels);
	g_object_unref (e);

	fixture_clear (&f);
}

static void
test_dissolve_glitter (void)
{
	Fixture f;
	EvTransitionEffect *dissolve, *glitter;
	gdouble progress[] = { 0.25, 0.5, 0.75 };
	gdouble last_glitter = 0;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	dissolve = effect_new (EV_TRANSITION_EFFECT_DISSOLVE, NULL);
	glitter = effect_new (EV_TRANSITION_EFFECT_GLITTER, "angle", 0, NULL);

	for (int i = 0; i < G_N_ELEMENTS (progress); i++) {
		guint32 *pixels = render (&f, dissolve, TRUE, progress[i]);
		guint32 *again = render (&f, dissolve, TRUE, progress[i]);
		gdouble fraction = current_fraction (pixels);

		/* A fraction of the squares equal to the progress */
		g_assert_cmpfloat_with_epsilon (fraction, progress[i], 0.03);
		/* The pattern is the same on every frame */
		g_assert_cmpint (memcmp (pixels, again, VIEWPORT * VIEWPORT * 4), ==, 0);
		g_free (pixels);
		g_free (again);

		/* The glitter reveals at least as much, and more as it goes */
		pixels = render (&f, glitter, TRUE, progress[i]);
		fraction = current_fraction (pixels);
		g_assert_cmpfloat (fraction, >=, progress[i] - 0.03);
		g_assert_cmpfloat (fraction, <, 1.);
		g_assert_cmpfloat (fraction, >, last_glitter);
		last_glitter = fraction;
		g_free (pixels);
	}

	g_object_unref (dissolve);
	g_object_unref (glitter);
	fixture_clear (&f);
}

/* Fraction of current page pixels in a part of the area */
static gdouble
current_fraction_in (const guint32 *pixels,
		     gdouble x0, gdouble y0,
		     gdouble x1, gdouble y1)
{
	int n = 0, total = 0;

	for (int y = (int) (y0 * SIZE); y < (int) (y1 * SIZE); y++) {
		for (int x = (int) (x0 * SIZE); x < (int) (x1 * SIZE); x++) {
			total++;
			if (pixels[(y + MARGIN) * VIEWPORT + x + MARGIN] == CURRENT)
				n++;
		}
	}

	return n / (gdouble) total;
}

/* The glitter sweeps in the direction of the angle: the side it comes
 * from shows the current page first */
static void
test_glitter_direction (void)
{
	static const struct {
		int angle;
		gdouble from[4], to[4]; /* x0, y0, x1, y1 */
	} cases[] = {
		{ 0,   { 0, 0, .3, 1 },  { .7, 0, 1, 1 } },
		{ 90,  { 0, .7, 1, 1 },  { 0, 0, 1, .3 } },
		{ 180, { .7, 0, 1, 1 },  { 0, 0, .3, 1 } },
		{ 270, { 0, 0, 1, .3 },  { 0, .7, 1, 1 } },
		{ 315, { 0, 0, .4, .4 }, { .6, .6, 1, 1 } },
	};
	Fixture f;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	for (int i = 0; i < G_N_ELEMENTS (cases); i++) {
		EvTransitionEffect *e = effect_new (EV_TRANSITION_EFFECT_GLITTER,
						    "angle", cases[i].angle, NULL);
		guint32 *pixels = render (&f, e, TRUE, 0.5);
		gdouble from = current_fraction_in (pixels, cases[i].from[0], cases[i].from[1],
						    cases[i].from[2], cases[i].from[3]);
		gdouble to = current_fraction_in (pixels, cases[i].to[0], cases[i].to[1],
						  cases[i].to[2], cases[i].to[3]);

		if (from < to + 0.2)
			g_error ("glitter %d: %.2f where it comes from, %.2f where it goes",
				 cases[i].angle, from, to);

		g_free (pixels);
		g_object_unref (e);
	}

	fixture_clear (&f);
}

/* Without a previous page the transition starts from black */
static void
test_no_previous (void)
{
	Fixture f;
	EvTransitionEffect *e;
	guint32 *pixels;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 0, NULL);
	pixels = render (&f, e, FALSE, 0.5);
	assert_point (pixels, 0.25, 0.5, CURRENT, "no previous, current side");
	assert_point (pixels, 0.75, 0.5, 0xff000000, "no previous, black side");
	g_free (pixels);
	g_object_unref (e);

	fixture_clear (&f);
}

/* With inverted colours, the transition shows both pages inverted, and
 * nothing around them */
static void
test_inverted_colors (void)
{
	Fixture f;
	EvTransitionEffect *e;
	guint32 *pixels;

	if (!fixture_init (&f)) {
		g_test_skip ("No display");
		return;
	}

	f.inverted_colors = TRUE;
	e = effect_new (EV_TRANSITION_EFFECT_WIPE, "angle", 0, NULL);
	pixels = render (&f, e, TRUE, 0.5);
	assert_point (pixels, 0.25, 0.5, 0xffffff00, "inverted current");
	assert_point (pixels, 0.75, 0.5, 0xff00ffff, "inverted previous");
	g_assert_cmphex (pixels[0], ==, 0);
	g_free (pixels);
	g_object_unref (e);

	fixture_clear (&f);
}

int
main (int argc,
      char *argv[])
{
	g_test_init (&argc, &argv, NULL);

	g_test_add_func ("/libview/transition/geometric", test_geometric_effects);
	g_test_add_func ("/libview/transition/ends", test_ends);
	g_test_add_func ("/libview/transition/fade", test_fade);
	g_test_add_func ("/libview/transition/dissolve-glitter", test_dissolve_glitter);
	g_test_add_func ("/libview/transition/glitter-direction", test_glitter_direction);
	g_test_add_func ("/libview/transition/no-previous", test_no_previous);
	g_test_add_func ("/libview/transition/inverted-colors", test_inverted_colors);

	return g_test_run ();
}
