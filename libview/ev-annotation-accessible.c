/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8; c-indent-level: 8 -*- */
/* this file is part of evince, a gnome document viewer
 *
 * Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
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

#include <config.h>

#include <glib/gi18n-lib.h>
#include "ev-annotation-accessible.h"
#include "ev-view-private.h"

struct _EvAnnotationAccessiblePrivate {
	EvPageAccessible *page;
	EvAnnotation     *annot;
	EvRectangle       area;

	gchar            *name;
};

static void ev_annotation_accessible_component_iface_init (AtkComponentIface *iface);
static void ev_annotation_accessible_action_iface_init    (AtkActionIface    *iface);

G_DEFINE_TYPE_WITH_CODE (EvAnnotationAccessible, ev_annotation_accessible, ATK_TYPE_OBJECT,
			 G_ADD_PRIVATE (EvAnnotationAccessible)
			 G_IMPLEMENT_INTERFACE (ATK_TYPE_COMPONENT, ev_annotation_accessible_component_iface_init)
			 G_IMPLEMENT_INTERFACE (ATK_TYPE_ACTION, ev_annotation_accessible_action_iface_init))

static const gchar *
annotation_type_get_label (EvAnnotation *annot)
{
	if (EV_IS_ANNOTATION_TEXT (annot))
		return _("Note");

	if (EV_IS_ANNOTATION_ATTACHMENT (annot))
		return _("Attachment");

	if (EV_IS_ANNOTATION_TEXT_MARKUP (annot)) {
		switch (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot))) {
		case EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT:
			return _("Highlight");
		case EV_ANNOTATION_TEXT_MARKUP_STRIKE_OUT:
			return _("Strike out");
		case EV_ANNOTATION_TEXT_MARKUP_UNDERLINE:
			return _("Underline");
		case EV_ANNOTATION_TEXT_MARKUP_SQUIGGLY:
			return _("Squiggly");
		default:
			break;
		}
	}

	return _("Annotation");
}

static const gchar *
annotation_type_get_nick (EvAnnotation *annot)
{
	if (EV_IS_ANNOTATION_TEXT (annot))
		return "text";

	if (EV_IS_ANNOTATION_ATTACHMENT (annot))
		return "attachment";

	if (EV_IS_ANNOTATION_TEXT_MARKUP (annot)) {
		switch (ev_annotation_text_markup_get_markup_type (EV_ANNOTATION_TEXT_MARKUP (annot))) {
		case EV_ANNOTATION_TEXT_MARKUP_HIGHLIGHT:
			return "highlight";
		case EV_ANNOTATION_TEXT_MARKUP_STRIKE_OUT:
			return "strike-out";
		case EV_ANNOTATION_TEXT_MARKUP_UNDERLINE:
			return "underline";
		case EV_ANNOTATION_TEXT_MARKUP_SQUIGGLY:
			return "squiggly";
		default:
			break;
		}
	}

	return "unknown";
}

static void
ev_annotation_accessible_get_extents (AtkComponent *atk_component,
				      gint         *x,
				      gint         *y,
				      gint         *width,
				      gint         *height,
				      AtkCoordType  coord_type)
{
	EvAnnotationAccessible *self = EV_ANNOTATION_ACCESSIBLE (atk_component);
	EvViewAccessible *view_accessible;
	EvRectangle atk_rect;
	gint page;

	*x = *y = *width = *height = 0;
	if (!self->priv->page)
		return;

	view_accessible = ev_page_accessible_get_view_accessible (self->priv->page);
	page = ev_page_accessible_get_page (self->priv->page);
	_transform_doc_rect_to_atk_rect (view_accessible, page, &self->priv->area, &atk_rect, coord_type);
	*x = atk_rect.x1;
	*y = atk_rect.y1;
	*width = atk_rect.x2 - atk_rect.x1;
	*height = atk_rect.y2 - atk_rect.y1;
}

static void
ev_annotation_accessible_component_iface_init (AtkComponentIface *iface)
{
	iface->get_extents = ev_annotation_accessible_get_extents;
}

static gboolean
annotation_is_actionable (EvAnnotation *annot)
{
	if (EV_IS_ANNOTATION_ATTACHMENT (annot))
		return ev_annotation_attachment_get_attachment (EV_ANNOTATION_ATTACHMENT (annot)) != NULL;

	return EV_IS_ANNOTATION_MARKUP (annot) &&
	       ev_annotation_markup_can_have_popup (EV_ANNOTATION_MARKUP (annot));
}

static gboolean
ev_annotation_accessible_action_do_action (AtkAction *atk_action,
					   gint       i)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_action)->priv;
	EvView *view;

	if (i != 0 || !annotation_is_actionable (priv->annot) || !priv->page)
		return FALSE;

	view = ev_page_accessible_get_view (priv->page);
	if (!view)
		return FALSE;

	return _ev_view_activate_annotation (view, priv->annot);
}

static gint
ev_annotation_accessible_action_get_n_actions (AtkAction *atk_action)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_action)->priv;

	return annotation_is_actionable (priv->annot) ? 1 : 0;
}

static const gchar *
ev_annotation_accessible_action_get_name (AtkAction *atk_action,
					  gint       i)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_action)->priv;

	if (i != 0 || !annotation_is_actionable (priv->annot))
		return NULL;

	return "activate";
}

static const gchar *
ev_annotation_accessible_action_get_description (AtkAction *atk_action,
						 gint       i)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_action)->priv;

	if (i != 0 || !annotation_is_actionable (priv->annot))
		return NULL;

	if (EV_IS_ANNOTATION_ATTACHMENT (priv->annot))
		return _("Opens the attachment");

	return _("Shows the annotation window");
}

static void
ev_annotation_accessible_action_iface_init (AtkActionIface *iface)
{
	iface->do_action = ev_annotation_accessible_action_do_action;
	iface->get_n_actions = ev_annotation_accessible_action_get_n_actions;
	iface->get_description = ev_annotation_accessible_action_get_description;
	iface->get_name = ev_annotation_accessible_action_get_name;
}

static const gchar *
ev_annotation_accessible_get_name (AtkObject *atk_object)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_object)->priv;
	const gchar *label = NULL;
	const gchar *type;

	if (atk_object->name)
		return atk_object->name;

	if (priv->name)
		return priv->name;

	if (EV_IS_ANNOTATION_MARKUP (priv->annot))
		label = ev_annotation_markup_get_label (EV_ANNOTATION_MARKUP (priv->annot));

	type = annotation_type_get_label (priv->annot);
	if (label && *label) {
		/* Translators: %1$s is the annotation type (e.g. "Note"), %2$s its author */
		priv->name = g_strdup_printf (_("%1$s by %2$s"), type, label);
	} else {
		priv->name = g_strdup (type);
	}

	return priv->name;
}

static const gchar *
ev_annotation_accessible_get_description (AtkObject *atk_object)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_object)->priv;
	const gchar *contents;

	if (atk_object->description)
		return atk_object->description;

	contents = ev_annotation_get_contents (priv->annot);

	return contents && *contents ? contents : NULL;
}

static AtkAttributeSet *
ev_annotation_accessible_get_attributes (AtkObject *atk_object)
{
	AtkObjectClass *parent_class = ATK_OBJECT_CLASS (ev_annotation_accessible_parent_class);
	AtkAttributeSet *attributes = NULL;
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_object)->priv;
	AtkAttribute *attr;
	const gchar *modified;

	if (parent_class->get_attributes)
		attributes = parent_class->get_attributes (atk_object);

	attr = g_new (AtkAttribute, 1);
	attr->name = g_strdup ("annotation-type");
	attr->value = g_strdup (annotation_type_get_nick (priv->annot));
	attributes = g_slist_prepend (attributes, attr);

	modified = ev_annotation_get_modified (priv->annot);
	if (modified && *modified) {
		attr = g_new (AtkAttribute, 1);
		attr->name = g_strdup ("modified");
		attr->value = g_strdup (modified);
		attributes = g_slist_prepend (attributes, attr);
	}

	return attributes;
}

static AtkStateSet *
ev_annotation_accessible_ref_state_set (AtkObject *atk_object)
{
	EvAnnotationAccessible *self = EV_ANNOTATION_ACCESSIBLE (atk_object);
	AtkStateSet *state_set;
	AtkStateSet *copy_set;
	AtkStateSet *page_accessible_state_set;
	EvViewAccessible *view_accessible;
	gint page;

	state_set = ATK_OBJECT_CLASS (ev_annotation_accessible_parent_class)->ref_state_set (atk_object);
	atk_state_set_clear_states (state_set);
	if (!self->priv->page) {
		atk_state_set_add_state (state_set, ATK_STATE_DEFUNCT);
		return state_set;
	}

	page_accessible_state_set = atk_object_ref_state_set (ATK_OBJECT (self->priv->page));
	copy_set = atk_state_set_or_sets (state_set, page_accessible_state_set);
	atk_state_set_remove_state (copy_set, ATK_STATE_FOCUSABLE);
	atk_state_set_remove_state (copy_set, ATK_STATE_FOCUSED);

	view_accessible = ev_page_accessible_get_view_accessible (self->priv->page);
	page = ev_page_accessible_get_page (self->priv->page);
	if (!ev_view_accessible_is_doc_rect_showing (view_accessible, page, &self->priv->area))
		atk_state_set_remove_state (copy_set, ATK_STATE_SHOWING);

	g_object_unref (state_set);
	g_object_unref (page_accessible_state_set);

	return copy_set;
}

static AtkObject *
ev_annotation_accessible_get_parent (AtkObject *atk_object)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (atk_object)->priv;

	return ATK_OBJECT (priv->page);
}

static void
ev_annotation_accessible_finalize (GObject *object)
{
	EvAnnotationAccessiblePrivate *priv = EV_ANNOTATION_ACCESSIBLE (object)->priv;

	if (priv->page)
		g_object_remove_weak_pointer (G_OBJECT (priv->page), (gpointer *) &priv->page);
	g_object_unref (priv->annot);
	g_free (priv->name);

	G_OBJECT_CLASS (ev_annotation_accessible_parent_class)->finalize (object);
}

static void
ev_annotation_accessible_class_init (EvAnnotationAccessibleClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *atk_class = ATK_OBJECT_CLASS (klass);

	object_class->finalize = ev_annotation_accessible_finalize;
	atk_class->get_parent = ev_annotation_accessible_get_parent;
	atk_class->get_name = ev_annotation_accessible_get_name;
	atk_class->get_description = ev_annotation_accessible_get_description;
	atk_class->get_attributes = ev_annotation_accessible_get_attributes;
	atk_class->ref_state_set = ev_annotation_accessible_ref_state_set;
}

static void
ev_annotation_accessible_init (EvAnnotationAccessible *accessible)
{
	atk_object_set_role (ATK_OBJECT (accessible), ATK_ROLE_COMMENT);

	accessible->priv = ev_annotation_accessible_get_instance_private (accessible);
}

static void
annotation_label_changed_cb (EvAnnotation           *annot,
			     GParamSpec             *pspec,
			     EvAnnotationAccessible *accessible)
{
	g_clear_pointer (&accessible->priv->name, g_free);
	g_object_notify (G_OBJECT (accessible), "accessible-name");
}

EvAnnotationAccessible *
ev_annotation_accessible_new (EvPageAccessible *page,
			      EvAnnotation     *annot,
			      EvRectangle      *area)
{
	EvAnnotationAccessible *accessible;

	accessible = g_object_new (EV_TYPE_ANNOTATION_ACCESSIBLE, NULL);
	accessible->priv->page = page;
	g_object_add_weak_pointer (G_OBJECT (page), (gpointer *) &accessible->priv->page);
	accessible->priv->annot = g_object_ref (annot);
	accessible->priv->area = *area;
	g_signal_connect_object (annot, "notify::label",
				 G_CALLBACK (annotation_label_changed_cb),
				 accessible, 0);

	return accessible;
}

EvAnnotation *
ev_annotation_accessible_get_annotation (EvAnnotationAccessible *accessible)
{
	return accessible->priv->annot;
}

void
ev_annotation_accessible_set_area (EvAnnotationAccessible *accessible,
				   const EvRectangle      *area)
{
	accessible->priv->area = *area;
}
