/* ev-view-transition.c
 *  this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2010 Carlos Garcia Campos <carlosgc@gnome.org>
 * Copyright (C) 2021 Qiu Wenbo <crab2313@gmail.com>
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

#include "ev-view-transition.h"

static GskGLShader *
ev_view_transition_load_shader (EvTransitionEffectType type)
{
	static const char *shader_resources[] = {
		[EV_TRANSITION_EFFECT_REPLACE] = NULL,
		[EV_TRANSITION_EFFECT_SPLIT] = "/org/gnome/evince/shader/split.glsl",
		[EV_TRANSITION_EFFECT_WIPE] = "/org/gnome/evince/shader/wipe.glsl",
		[EV_TRANSITION_EFFECT_COVER] = "/org/gnome/evince/shader/cover.glsl",
		[EV_TRANSITION_EFFECT_UNCOVER] = "/org/gnome/evince/shader/uncover.glsl",
		[EV_TRANSITION_EFFECT_DISSOLVE] = "/org/gnome/evince/shader/dissolve.glsl",
		[EV_TRANSITION_EFFECT_PUSH] = "/org/gnome/evince/shader/push.glsl",
		[EV_TRANSITION_EFFECT_BOX] = "/org/gnome/evince/shader/box.glsl",
		[EV_TRANSITION_EFFECT_BLINDS] = "/org/gnome/evince/shader/blinds.glsl",
		[EV_TRANSITION_EFFECT_FLY] = "/org/gnome/evince/shader/fly.glsl",
		[EV_TRANSITION_EFFECT_GLITTER] = "/org/gnome/evince/shader/glitter.glsl",
		[EV_TRANSITION_EFFECT_FADE] = "/org/gnome/evince/shader/fade.glsl",
	};

	static GskGLShader *shaders[G_N_ELEMENTS (shader_resources)] = {};

	if (type >= G_N_ELEMENTS (shader_resources) || !shader_resources[type])
		return NULL;

	if (!shaders[type]) {
		shaders[type] = gsk_gl_shader_new_from_resource (shader_resources[type]);
		g_assert (shaders[type] != NULL);
	}

	return shaders[type];
}

static GBytes *
ev_view_transition_build_shader_args (GskGLShader *shader,
					EvTransitionEffect *effect,
					gdouble progress)
{
	GskShaderArgsBuilder *builder = gsk_shader_args_builder_new (shader, NULL);
	EvTransitionEffectType type;
	EvTransitionEffectAlignment alignment;
	EvTransitionEffectDirection direction;
	gint angle;
	gdouble scale;

	g_object_get (effect, "type", &type, NULL);

	switch (type) {
	case EV_TRANSITION_EFFECT_SPLIT:
		g_object_get (effect, "direction", &direction,
				"alignment", &alignment, NULL);
		gsk_shader_args_builder_set_int (builder, 1, direction);
		gsk_shader_args_builder_set_int (builder, 2, alignment);
		break;
	case EV_TRANSITION_EFFECT_WIPE:
	case EV_TRANSITION_EFFECT_PUSH:
	case EV_TRANSITION_EFFECT_COVER:
	case EV_TRANSITION_EFFECT_UNCOVER:
	case EV_TRANSITION_EFFECT_GLITTER:
		g_object_get (effect, "angle", &angle, NULL);
		gsk_shader_args_builder_set_int (builder, 1, angle);
		break;
	case EV_TRANSITION_EFFECT_BOX:
		g_object_get (effect, "direction", &direction, NULL);
		gsk_shader_args_builder_set_int (builder, 1, direction);
		break;
	case EV_TRANSITION_EFFECT_BLINDS:
		g_object_get (effect, "alignment", &alignment, NULL);
		gsk_shader_args_builder_set_int (builder, 1, alignment);
		break;
	case EV_TRANSITION_EFFECT_FLY:
		g_object_get (effect, "angle", &angle,
				"scale", &scale, NULL);
		gsk_shader_args_builder_set_int (builder, 1, angle);
		gsk_shader_args_builder_set_float (builder, 2, scale);
		break;
	default:
		g_assert_not_reached ();
	}

	gsk_shader_args_builder_set_float (builder, 0, progress);

	return gsk_shader_args_builder_free_to_args (builder);
}

gboolean
ev_view_transition_snapshot (GtkSnapshot          *snapshot,
			     GskRenderer          *renderer,
			     EvTransitionEffect   *effect,
			     GdkTexture           *previous,
			     GdkTexture           *current,
			     const graphene_rect_t *area,
			     gdouble               progress,
			     gboolean              inverted_colors)
{
	GskGLShader *shader;
	EvTransitionEffectType type;
	GError *error = NULL;

	g_object_get (effect, "type", &type, NULL);

	shader = ev_view_transition_load_shader (type);

	if (shader && gsk_gl_shader_compile (shader, renderer, &error)) {
		if (inverted_colors) {
			gtk_snapshot_push_blend (snapshot, GSK_BLEND_MODE_DIFFERENCE);
			gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 1., 1., 1., 1.}, area);
			gtk_snapshot_pop (snapshot);
		}

		gtk_snapshot_push_gl_shader (snapshot, shader, area,
					ev_view_transition_build_shader_args (shader, effect, progress));

		if (previous)
			gtk_snapshot_append_texture (snapshot, previous, area);
		else
			gtk_snapshot_append_color (snapshot, &(GdkRGBA){0., 0., 0., 1.}, area);

		gtk_snapshot_gl_shader_pop_texture (snapshot); /* current child */

		gtk_snapshot_append_texture (snapshot, current, area);
		gtk_snapshot_gl_shader_pop_texture (snapshot); /* next child */
		gtk_snapshot_pop (snapshot);

		if (inverted_colors)
			gtk_snapshot_pop (snapshot);

		return TRUE;
	}

	if (error)
		g_warning ("failed to compile shader '%s'\n", error->message);
	else if (type != EV_TRANSITION_EFFECT_REPLACE)
		g_warning ("shader for type %d is not implemented\n", type);

	g_clear_pointer (&error, g_error_free);

	return FALSE;
}
