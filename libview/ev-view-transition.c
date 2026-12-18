/* ev-view-transition.c
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2010 Carlos Garcia Campos <carlosgc@gnome.org>
 * Copyright (C) 2007 Carlos Garnacho <carlos@imendio.com>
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

#include <math.h>
#include <stdlib.h>

#include "ev-view-transition.h"

#define N_BLINDS 6
#define N_TILES  20

/* A transition is drawn in the coordinates of the page area, with the
 * origin at its top left corner. "Previous" is the page that goes away
 * and "current" the one that comes in. The shapes follow the Cairo
 * animations of GTK 3. */

typedef struct {
	GtkSnapshot           *snapshot;
	GdkTexture            *previous;
	GdkTexture            *current;
	graphene_rect_t        area; /* origin at 0, 0 */
	gdouble                progress;
	EvTransitionEffect    *effect;
} Transition;

static void
append_previous (Transition *t)
{
	if (t->previous != NULL)
		gtk_snapshot_append_texture (t->snapshot, t->previous, &t->area);
	else
		gtk_snapshot_append_color (t->snapshot, &(GdkRGBA) { 0., 0., 0., 1. }, &t->area);
}

static void
append_current (Transition *t)
{
	gtk_snapshot_append_texture (t->snapshot, t->current, &t->area);
}

/* Appends one of the pages, moved by (x, y) and cut to the page area */
static void
append_moved (Transition *t,
	      gboolean    current,
	      gdouble     x,
	      gdouble     y)
{
	gtk_snapshot_push_clip (t->snapshot, &t->area);
	gtk_snapshot_translate (t->snapshot, &GRAPHENE_POINT_INIT (x, y));
	if (current)
		append_current (t);
	else
		append_previous (t);
	gtk_snapshot_pop (t->snapshot);
}

/* Appends one of the pages, only inside the rectangle */
static void
append_clipped (Transition *t,
		gboolean    current,
		gdouble     x,
		gdouble     y,
		gdouble     width,
		gdouble     height)
{
	gtk_snapshot_push_clip (t->snapshot, &GRAPHENE_RECT_INIT (x, y, width, height));
	if (current)
		append_current (t);
	else
		append_previous (t);
	gtk_snapshot_pop (t->snapshot);
}

/* The direction in which an effect moves, from the "angle" (0 to 360
 * degrees, counterclockwise from left to right: 0 left to right, 90 bottom to
 * top, 180 right to left, 270 top to bottom) as a step on the screen,
 * with y going down. Other values are taken as the nearest of the four,
 * halfway rounding up (45 is 90, 315 is 0). */
static void
get_direction (EvTransitionEffect *effect,
	       gint               *dx,
	       gint               *dy)
{
	static const gint steps[4][2] = { { 1, 0 }, { 0, -1 }, { -1, 0 }, { 0, 1 } };
	gint angle, quadrant;

	g_object_get (effect, "angle", &angle, NULL);
	quadrant = (angle % 360 + 45) / 90 % 4;
	*dx = steps[quadrant][0];
	*dy = steps[quadrant][1];
}

static void
split (Transition *t)
{
	EvTransitionEffectAlignment alignment;
	EvTransitionEffectDirection direction;
	gdouble width = t->area.size.width;
	gdouble height = t->area.size.height;
	gdouble p = t->progress;
	gboolean horizontal;

	g_object_get (t->effect, "alignment", &alignment, "direction", &direction, NULL);
	horizontal = alignment == EV_TRANSITION_ALIGNMENT_HORIZONTAL;

	if (direction == EV_TRANSITION_DIRECTION_INWARD) {
		/* The previous page is cut from both sides towards the centre */
		append_current (t);
		if (horizontal)
			append_clipped (t, FALSE, 0, height * p / 2, width, height * (1 - p));
		else
			append_clipped (t, FALSE, width * p / 2, 0, width * (1 - p), height);
	} else {
		/* The current page grows from the centre */
		append_previous (t);
		if (horizontal)
			append_clipped (t, TRUE, 0, (height - height * p) / 2, width, height * p);
		else
			append_clipped (t, TRUE, (width - width * p) / 2, 0, width * p, height);
	}
}

static void
blinds (Transition *t)
{
	EvTransitionEffectAlignment alignment;
	gdouble width = t->area.size.width;
	gdouble height = t->area.size.height;

	g_object_get (t->effect, "alignment", &alignment, NULL);

	append_previous (t);
	for (int i = 0; i < N_BLINDS; i++) {
		if (alignment == EV_TRANSITION_ALIGNMENT_HORIZONTAL)
			append_clipped (t, TRUE,
					0, height / N_BLINDS * i,
					width, height / N_BLINDS * t->progress);
		else
			append_clipped (t, TRUE,
					width / N_BLINDS * i, 0,
					width / N_BLINDS * t->progress, height);
	}
}

static void
box (Transition *t)
{
	EvTransitionEffectDirection direction;
	gdouble width = t->area.size.width;
	gdouble height = t->area.size.height;
	gdouble p = t->progress;

	g_object_get (t->effect, "direction", &direction, NULL);

	if (direction == EV_TRANSITION_DIRECTION_INWARD) {
		append_current (t);
		append_clipped (t, FALSE,
				width * p / 2, height * p / 2,
				width * (1 - p), height * (1 - p));
	} else {
		append_previous (t);
		append_clipped (t, TRUE,
				(width - width * p) / 2, (height - height * p) / 2,
				width * p, height * p);
	}
}

static void
wipe (Transition *t)
{
	gdouble width = t->area.size.width;
	gdouble height = t->area.size.height;
	gdouble p = t->progress;
	gint dx, dy;

	get_direction (t->effect, &dx, &dy);

	/* The line sweeps in the direction, from the opposite edge */
	append_previous (t);
	if (dx > 0)
		append_clipped (t, TRUE, 0, 0, width * p, height);
	else if (dx < 0)
		append_clipped (t, TRUE, width * (1 - p), 0, width * p, height);
	else if (dy > 0)
		append_clipped (t, TRUE, 0, 0, width, height * p);
	else
		append_clipped (t, TRUE, 0, height * (1 - p), width, height * p);
}

/* Push, cover and uncover move the pages in the direction of the angle */
static void
slide (Transition *t,
       EvTransitionEffectType type)
{
	gdouble p = t->progress;
	gdouble w = t->area.size.width;
	gdouble h = t->area.size.height;
	gint dx, dy;

	get_direction (t->effect, &dx, &dy);

	switch (type) {
	case EV_TRANSITION_EFFECT_PUSH:
		append_moved (t, FALSE, dx * w * p, dy * h * p);
		append_moved (t, TRUE, -dx * w * (1 - p), -dy * h * (1 - p));
		break;
	case EV_TRANSITION_EFFECT_COVER:
		append_previous (t);
		append_moved (t, TRUE, -dx * w * (1 - p), -dy * h * (1 - p));
		break;
	case EV_TRANSITION_EFFECT_UNCOVER:
		append_current (t);
		append_moved (t, FALSE, dx * w * p, dy * h * p);
		break;
	default:
		g_assert_not_reached ();
	}
}

/* The page flies in the direction of the angle (counted counterclockwise
 * from left to right). Outward, the previous page flies away from the
 * centre, shrinking to "scale"; inward, the new page flies in to the
 * centre, growing from "scale" */
static void
fly (Transition *t)
{
	EvTransitionEffectDirection direction;
	gdouble width = t->area.size.width;
	gdouble height = t->area.size.height;
	gdouble scale, away, size, travel, radians;
	gboolean inward;
	gint angle;

	g_object_get (t->effect,
		      "angle", &angle,
		      "scale", &scale,
		      "direction", &direction,
		      NULL);
	inward = direction == EV_TRANSITION_DIRECTION_INWARD;
	radians = angle * G_PI / 180.;
	/* How far the flying page is from the centre, 1 being out of sight */
	away = inward ? 1. - t->progress : t->progress;
	size = (scale - 1.) * away + 1.;
	travel = (1. + scale) / 2. * (inward ? -away : away);

	if (inward)
		append_previous (t);
	else
		append_current (t);

	/* It has shrunk to nothing */
	if (size <= 0.)
		return;

	gtk_snapshot_push_clip (t->snapshot, &t->area);
	gtk_snapshot_translate (t->snapshot,
				&GRAPHENE_POINT_INIT (width / 2 + cos (radians) * travel * width,
						      height / 2 - sin (radians) * travel * height));
	gtk_snapshot_scale (t->snapshot, size, size);
	gtk_snapshot_translate (t->snapshot, &GRAPHENE_POINT_INIT (-width / 2, -height / 2));
	if (inward)
		append_current (t);
	else
		append_previous (t);
	gtk_snapshot_pop (t->snapshot);
}

static void
fade (Transition *t)
{
	gtk_snapshot_push_cross_fade (t->snapshot, t->progress);
	append_previous (t);
	gtk_snapshot_pop (t->snapshot);
	append_current (t);
	gtk_snapshot_pop (t->snapshot);
}

/* Dissolve and glitter show the current page through a grid of squares,
 * N_TILES x N_TILES, that appear one by one in a fixed random order.
 * The order does not change between frames. */
static guint32
hash_tile (guint32 x)
{
	x ^= x >> 16;
	x *= 0x7feb352dU;
	x ^= x >> 15;
	x *= 0x846ca68bU;
	x ^= x >> 16;

	return x;
}

static int
compare_tiles (gconstpointer a,
	       gconstpointer b)
{
	guint32 ha = hash_tile (*(const int *) a);
	guint32 hb = hash_tile (*(const int *) b);

	if (ha != hb)
		return ha < hb ? -1 : 1;

	return *(const int *) a - *(const int *) b;
}

/* Rank, from 0 to 1, at which each tile appears */
static void
tile_ranks (gdouble ranks[N_TILES * N_TILES])
{
	int order[N_TILES * N_TILES];

	for (int i = 0; i < N_TILES * N_TILES; i++)
		order[i] = i;
	qsort (order, N_TILES * N_TILES, sizeof (int), compare_tiles);

	for (int i = 0; i < N_TILES * N_TILES; i++)
		ranks[order[i]] = (gdouble) i / (N_TILES * N_TILES);
}

static void
tiles (Transition *t,
       gboolean    glitter)
{
	gdouble ranks[N_TILES * N_TILES];
	gdouble dx = 0, dy = 0;
	gdouble width = t->area.size.width;
	gdouble height = t->area.size.height;

	tile_ranks (ranks);

	if (glitter) {
		/* The nearest of 0, 90, 180, 270 and 315 degrees, the first
		 * when two are as near */
		static const gint angles[] = { 0, 90, 180, 270, 315 };
		gint angle, best = 0, best_distance = 360;

		g_object_get (t->effect, "angle", &angle, NULL);
		angle %= 360;
		for (guint i = 0; i < G_N_ELEMENTS (angles); i++) {
			gint distance = abs (angle - angles[i]);

			distance = MIN (distance, 360 - distance);
			if (distance < best_distance) {
				best = angles[i];
				best_distance = distance;
			}
		}
		dx = cos (best * G_PI / 180.);
		dy = sin (best * G_PI / 180.);
	}

	append_previous (t);

	gtk_snapshot_push_mask (t->snapshot, GSK_MASK_MODE_ALPHA);
	for (int row = 0; row < N_TILES; row++) {
		for (int col = 0; col < N_TILES; col++) {
			gdouble rank = ranks[row * N_TILES + col];
			int x0 = (int) floor (width * col / N_TILES);
			int x1 = (int) floor (width * (col + 1) / N_TILES);
			int y0 = (int) floor (height * row / N_TILES);
			int y1 = (int) floor (height * (row + 1) / N_TILES);

			if (glitter) {
				/* The squares that the sweep in the direction of the
				 * angle has not reached yet show up earlier. The
				 * position goes up, as the angle does. */
				gdouble x = (gdouble) col / N_TILES - t->progress * dx;
				gdouble y = (gdouble) (N_TILES - 1 - row) / N_TILES - t->progress * dy;

				if (x < 0. || x > 1. || y < 0. || y > 1.)
					rank = MAX (0., rank - 0.4);
			}

			if (rank < t->progress)
				gtk_snapshot_append_color (t->snapshot,
							   &(GdkRGBA) { 0., 0., 0., 1. },
							   &GRAPHENE_RECT_INIT (x0, y0, x1 - x0, y1 - y0));
		}
	}
	gtk_snapshot_pop (t->snapshot);
	append_current (t);
	gtk_snapshot_pop (t->snapshot);
}

void
ev_view_transition_snapshot (GtkSnapshot           *snapshot,
			     EvTransitionEffect    *effect,
			     GdkTexture            *previous,
			     GdkTexture            *current,
			     const graphene_rect_t *area,
			     gdouble                progress,
			     gboolean               inverted_colors)
{
	Transition t = {
		.snapshot = snapshot,
		.previous = previous,
		.current = current,
		.area = GRAPHENE_RECT_INIT (0, 0, area->size.width, area->size.height),
		.progress = CLAMP (progress, 0., 1.),
		.effect = effect,
	};
	EvTransitionEffectType type = EV_TRANSITION_EFFECT_REPLACE;

	if (effect != NULL)
		g_object_get (effect, "type", &type, NULL);

	/* The difference with white inverts what is drawn on top */
	if (inverted_colors) {
		gtk_snapshot_push_blend (snapshot, GSK_BLEND_MODE_DIFFERENCE);
		gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 1., 1., 1., 1. }, area);
		gtk_snapshot_pop (snapshot);
	}

	gtk_snapshot_save (snapshot);
	gtk_snapshot_translate (snapshot, &area->origin);

	switch (type) {
	case EV_TRANSITION_EFFECT_SPLIT:
		split (&t);
		break;
	case EV_TRANSITION_EFFECT_BLINDS:
		blinds (&t);
		break;
	case EV_TRANSITION_EFFECT_BOX:
		box (&t);
		break;
	case EV_TRANSITION_EFFECT_WIPE:
		wipe (&t);
		break;
	case EV_TRANSITION_EFFECT_DISSOLVE:
		tiles (&t, FALSE);
		break;
	case EV_TRANSITION_EFFECT_GLITTER:
		tiles (&t, TRUE);
		break;
	case EV_TRANSITION_EFFECT_FLY:
		fly (&t);
		break;
	case EV_TRANSITION_EFFECT_PUSH:
	case EV_TRANSITION_EFFECT_COVER:
	case EV_TRANSITION_EFFECT_UNCOVER:
		slide (&t, type);
		break;
	case EV_TRANSITION_EFFECT_FADE:
		fade (&t);
		break;
	case EV_TRANSITION_EFFECT_REPLACE:
	default:
		append_current (&t);
		break;
	}

	gtk_snapshot_restore (snapshot);

	if (inverted_colors)
		gtk_snapshot_pop (snapshot);
}
