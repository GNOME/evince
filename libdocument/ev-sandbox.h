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

/* Private API: not installed, not part of libevdocument's ABI. */

#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* The socket given to _ev_sandbox_spawn() is always this fd in the child */
#define EV_SANDBOX_SOCKET_FD 3

typedef enum {
	EV_SANDBOX_METHOD_NONE,          /* no isolation; debugging and tests only */
	EV_SANDBOX_METHOD_BWRAP,         /* bubblewrap, on the host */
	EV_SANDBOX_METHOD_FLATPAK_SPAWN  /* flatpak-spawn --sandbox, inside flatpak */
} EvSandboxMethod;

typedef enum {
	EV_SANDBOX_FLAGS_NONE             = 0,
	/* Fail instead of running without Landlock */
	EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK = 1 << 0
} EvSandboxFlags;

typedef enum {
	EV_SANDBOX_POLICY_OFF,      /* in-process backends, no helper */
	EV_SANDBOX_POLICY_AUTO,     /* sandbox if possible, else in-process with a warning */
	EV_SANDBOX_POLICY_REQUIRED, /* sandbox with Landlock, or refuse to load */
	EV_SANDBOX_POLICY_NONE      /* helper without isolation; debugging only */
} EvSandboxPolicy;

/* Passed to the helper for EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK */
#define EV_SANDBOX_REQUIRE_LANDLOCK_ARG "--require-landlock"
/* The helper only starts, restricts itself and exits */
#define EV_SANDBOX_CHECK_ARG "--check"

const gchar     *_ev_sandbox_method_to_string    (EvSandboxMethod       method);
EvSandboxMethod  _ev_sandbox_get_platform_method (void);
EvSandboxPolicy  _ev_sandbox_parse_policy        (const gchar          *value,
						  EvSandboxMethod      *method,
						  gchar               **warning);
EvSandboxPolicy  _ev_sandbox_get_policy          (EvSandboxMethod      *method);
gboolean         _ev_sandbox_select              (EvSandboxMethod      *method,
						  EvSandboxFlags       *flags,
						  GError              **error);
gboolean         _ev_sandbox_check               (EvSandboxMethod       method,
						  GError              **error);
void             _ev_sandbox_set_check_timeout   (gint                  timeout_ms);
const gchar     *_ev_sandbox_get_helper_path     (void);
const gchar     *_ev_sandbox_get_texfonts_dir    (void);
gchar           *_ev_sandbox_get_document_dir    (const gchar          *path);

/* Set in the helper's environment: its factory must not sandbox again */
#define EV_SANDBOX_HELPER_ENV "EV_SANDBOX_HELPER"
GSubprocess     *_ev_sandbox_spawn               (EvSandboxMethod       method,
						  const gchar * const  *argv,
						  gint                  socket_fd,
						  GError              **error);
GSubprocess     *_ev_sandbox_spawn_full          (EvSandboxMethod       method,
						  const gchar * const  *argv,
						  gint                  socket_fd,
						  const gchar          *document_dir,
						  GError              **error);

typedef struct _EvSandboxTimer EvSandboxTimer;

EvSandboxTimer  *_ev_sandbox_timer_start         (GCancellable         *cancellable,
						  gint                  timeout_ms);
void             _ev_sandbox_timer_stop          (EvSandboxTimer       *timer);

G_END_DECLS
