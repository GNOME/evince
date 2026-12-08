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

#include "ev-sandbox.h"

G_BEGIN_DECLS

#ifndef __has_feature
#define __has_feature(x) 0
#endif

/*
 * LeakSanitizer stops the threads with ptrace(2) before scanning, which
 * the seccomp filter forbids, and then aborts at exit.  Programs that
 * call _ev_sandbox_restrict_self() expand this once, at file scope, so
 * that sanitizer builds leave leak checking to unrestricted processes.
 */
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
#define EV_SANDBOX_SANITIZER_OPTIONS					\
	const char *__asan_default_options (void);			\
	const char *__asan_default_options (void)			\
	{								\
		return "detect_leaks=0";				\
	}
#else
#define EV_SANDBOX_SANITIZER_OPTIONS
#endif

gboolean _ev_sandbox_restrict_self    (EvSandboxFlags   flags,
				       GError         **error);
gboolean _ev_sandbox_has_landlock     (void);
gint     _ev_sandbox_get_landlock_abi (GError         **error);

G_END_DECLS
