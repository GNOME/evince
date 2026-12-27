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

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/landlock.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/resource.h>
#include <sys/socket.h>

#include <sched.h>
#include <seccomp.h>
#include <sys/ioctl.h>

#include "ev-sandbox.h"
#include "ev-sandbox-seccomp.h"

/* Kernel-header numbers of the syscalls libseccomp 2.5 does not know */
#ifdef __NR_mount_setattr
#define NR_MOUNT_SETATTR __NR_mount_setattr
#else
#define NR_MOUNT_SETATTR __NR_SCMP_ERROR
#endif
#ifdef __NR_fchmodat2
#define NR_FCHMODAT2 __NR_fchmodat2
#else
#define NR_FCHMODAT2 __NR_SCMP_ERROR
#endif
#ifdef __NR_setxattrat
#define NR_SETXATTRAT __NR_setxattrat
#else
#define NR_SETXATTRAT __NR_SCMP_ERROR
#endif
#ifdef __NR_removexattrat
#define NR_REMOVEXATTRAT __NR_removexattrat
#else
#define NR_REMOVEXATTRAT __NR_SCMP_ERROR
#endif
#ifdef __NR_file_setattr
#define NR_FILE_SETATTR __NR_file_setattr
#else
#define NR_FILE_SETATTR __NR_SCMP_ERROR
#endif

static gboolean landlock_applied = FALSE;

static gboolean
add_rule_nr (scmp_filter_ctx            ctx,
	     int                        errnum,
	     const gchar               *name,
	     int                        syscall_nr,
	     unsigned int               arg_cnt,
	     const struct scmp_arg_cmp *arg,
	     GError                   **error)
{
	int r;

	r = seccomp_rule_add_array (ctx, SCMP_ACT_ERRNO (errnum), syscall_nr, arg_cnt, arg);
	if (r < 0) {
		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (-r),
			     "Cannot add seccomp rule for %s: %s", name, g_strerror (-r));
		return FALSE;
	}

	return TRUE;
}

/*
 * libseccomp gives a negative pseudo-number for a syscall this
 * architecture does not have, and ignores rules for it; it fails only
 * for names it does not know, which would leave the syscall allowed.
 */
static gboolean
add_rule (scmp_filter_ctx            ctx,
	  int                        errnum,
	  const gchar               *name,
	  unsigned int               arg_cnt,
	  const struct scmp_arg_cmp *arg,
	  GError                   **error)
{
	int syscall_nr;

	syscall_nr = seccomp_syscall_resolve_name (name);
	if (syscall_nr == __NR_SCMP_ERROR) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
			     "Cannot add seccomp rule for %s: unknown to libseccomp", name);
		return FALSE;
	}

	return add_rule_nr (ctx, errnum, name, syscall_nr, arg_cnt, arg, error);
}

/*
 * Deny list, in the spirit of flatpak's and gnome-desktop's thumbnailer
 * filters.  Everything here is unneeded to parse and render documents
 * and is a common kernel attack surface or a way out of the namespaces.
 */
static gboolean
apply_seccomp (GError **error)
{
	static const gchar *blocked[] = {
		/* Kernel and namespace manipulation */
		"mount", "umount", "umount2", "pivot_root", "chroot",
		"unshare", "setns",
		"fsopen", "fsconfig", "fsmount", "fspick", "open_tree",
		"move_mount",
		"init_module", "finit_module", "delete_module",
		"kexec_load", "kexec_file_load", "reboot", "swapon", "swapoff",
		"syslog", "acct", "quotactl", "uselib", "modify_ldt",
		/* Keyring */
		"add_key", "keyctl", "request_key",
		/* Introspection of other processes */
		"ptrace", "process_vm_readv", "process_vm_writev",
		"kcmp", "pidfd_getfd",
		/* Frequent sources of kernel exploits */
		"bpf", "perf_event_open", "userfaultfd",
		"io_uring_setup", "io_uring_enter", "io_uring_register",
		"open_by_handle_at", "name_to_handle_at",
		"personality", "lookup_dcookie",
		"mbind", "migrate_pages", "move_pages",
		"set_mempolicy", "get_mempolicy",
		/* Changing the document through its read-only fd or
		 * /proc/self/fd/N: Landlock does not cover metadata, and
		 * truncation only from ABI 3.  ftruncate() and fallocate()
		 * need an fd open for writing, which Landlock prevents, but
		 * ftruncate() stays allowed for memfds */
		"chmod", "fchmod", "fchmodat",
		"chown", "fchown", "fchownat", "lchown",
		"chown32", "fchown32", "lchown32",
		"setxattr", "lsetxattr", "fsetxattr",
		"removexattr", "lremovexattr", "fremovexattr",
		"utime", "utimes", "futimesat", "utimensat", "utimensat_time64",
		"truncate", "truncate64", "fallocate",
		NULL
	};
	/* Unknown to libseccomp 2.5.0 (file_setattr also to 2.6.0): by name
	 * if this libseccomp knows it, otherwise by the number of the kernel
	 * headers, which define only the syscalls of this architecture */
	static const struct {
		const gchar *name;
		int          nr;
	} blocked_new[] = {
		{ "mount_setattr", NR_MOUNT_SETATTR },
		{ "fchmodat2", NR_FCHMODAT2 },
		{ "setxattrat", NR_SETXATTRAT },
		{ "removexattrat", NR_REMOVEXATTRAT },
		{ "file_setattr", NR_FILE_SETATTR },
	};
	static const unsigned long blocked_ioctls[] = {
		/* Faking terminal input */
		TIOCSTI, TIOCLINUX,
		/* Changing the document's attributes (chattr) */
		FS_IOC_SETFLAGS, FS_IOC32_SETFLAGS, FS_IOC_FSSETXATTR,
		FS_IOC_SETVERSION, FS_IOC32_SETVERSION,
	};
	scmp_filter_ctx ctx;
	gboolean retval = FALSE;
	struct scmp_arg_cmp arg;
	int r;
	guint i;

	/* Syscalls from a non-native ABI (e.g. int 0x80 on x86_64) are
	 * killed: the default action for unknown architectures */
	ctx = seccomp_init (SCMP_ACT_ALLOW);
	if (ctx == NULL) {
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
				     "Cannot initialize seccomp");
		return FALSE;
	}

	for (i = 0; blocked[i] != NULL; i++) {
		if (!add_rule (ctx, EPERM, blocked[i], 0, NULL, error))
			goto out;
	}

	for (i = 0; i < G_N_ELEMENTS (blocked_new); i++) {
		int nr = seccomp_syscall_resolve_name (blocked_new[i].name);

		if (nr == __NR_SCMP_ERROR)
			nr = blocked_new[i].nr;
		/* Neither knows it: the syscall is newer than the headers */
		if (nr == __NR_SCMP_ERROR)
			continue;
		if (!add_rule_nr (ctx, EPERM, blocked_new[i].name, nr, 0, NULL, error))
			goto out;
	}

	/* Only local sockets; there is nothing to connect to anyway */
	arg = (struct scmp_arg_cmp) SCMP_A0 (SCMP_CMP_NE, AF_UNIX);
	if (!add_rule (ctx, EAFNOSUPPORT, "socket", 1, &arg, error))
		goto out;

	/* No new user namespaces through clone(); clone3() hides its
	 * flags in memory, so make it unavailable and let libc fall back */
#if defined(__s390__) || defined(__s390x__)
	/* The flags are the second argument there */
	arg = (struct scmp_arg_cmp) SCMP_A1 (SCMP_CMP_MASKED_EQ, CLONE_NEWUSER, CLONE_NEWUSER);
#else
	arg = (struct scmp_arg_cmp) SCMP_A0 (SCMP_CMP_MASKED_EQ, CLONE_NEWUSER, CLONE_NEWUSER);
#endif
	if (!add_rule (ctx, EPERM, "clone", 1, &arg, error) ||
	    !add_rule (ctx, ENOSYS, "clone3", 0, NULL, error))
		goto out;

	/* Linux truncates on O_TRUNC with O_RDONLY, or with access mode 3,
	 * for which Landlock asks for no right; and Landlock before ABI 3
	 * only checks for write access.  O_WRONLY and O_RDWR stay allowed:
	 * Landlock refuses them outside the temporary directories, and the
	 * scripts that make TeX fonts there use them.  openat2() hides its
	 * flags */
	for (i = 0; i < 2; i++) {
		int mode = i == 0 ? O_RDONLY : O_ACCMODE;

		arg = (struct scmp_arg_cmp) SCMP_A1 (SCMP_CMP_MASKED_EQ, O_ACCMODE | O_TRUNC, mode | O_TRUNC);
		if (!add_rule (ctx, EPERM, "open", 1, &arg, error))
			goto out;
		arg = (struct scmp_arg_cmp) SCMP_A2 (SCMP_CMP_MASKED_EQ, O_ACCMODE | O_TRUNC, mode | O_TRUNC);
		if (!add_rule (ctx, EPERM, "openat", 1, &arg, error))
			goto out;
	}
	if (!add_rule (ctx, ENOSYS, "openat2", 0, NULL, error))
		goto out;

	for (i = 0; i < G_N_ELEMENTS (blocked_ioctls); i++) {
		arg = (struct scmp_arg_cmp) SCMP_A1 (SCMP_CMP_MASKED_EQ, 0xffffffffu, blocked_ioctls[i]);
		if (!add_rule (ctx, EPERM, "ioctl", 1, &arg, error))
			goto out;
	}

	r = seccomp_load (ctx);
	if (r < 0) {
		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (-r),
			     "Cannot load seccomp filter: %s", g_strerror (-r));
		goto out;
	}

	retval = TRUE;
 out:
	seccomp_release (ctx);

	return retval;
}

/**
 * _ev_sandbox_get_landlock_abi:
 * @error: return location for a #GError
 *
 * Returns: the Landlock ABI version of the running kernel, or -1 with
 *   @error saying why Landlock cannot be used
 */
gint
_ev_sandbox_get_landlock_abi (GError **error)
{
#ifdef __NR_landlock_create_ruleset
	long abi;
	int errsv;

	abi = syscall (__NR_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
	errsv = errno;
	if (abi >= 1)
		return abi;

	if (errsv == EOPNOTSUPP)
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
				     "Landlock is disabled in this kernel (see the lsm= boot parameter)");
	else if (errsv == ENOSYS)
		g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
				     "Landlock is not supported by this kernel (Linux 5.13 or later) "
				     "or is blocked by a seccomp filter");
	else
		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
			     "Landlock is not available: %s", g_strerror (errsv));
#else
	g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
			     "Built without Landlock support");
#endif
	return -1;
}

#ifdef __NR_landlock_create_ruleset
static gboolean
landlock_allow (int          ruleset_fd,
		const gchar *path,
		guint64      access)
{
	struct landlock_path_beneath_attr attr = { 0, };
	int r;

	attr.parent_fd = open (path, O_PATH | O_CLOEXEC);
	if (attr.parent_fd == -1)
		return errno == ENOENT;
	attr.allowed_access = access;

	r = syscall (__NR_landlock_add_rule, ruleset_fd, LANDLOCK_RULE_PATH_BENEATH, &attr, 0);
	close (attr.parent_fd);

	return r == 0;
}

/*
 * A file descriptor does not limit what can be done with the file:
 * open("/proc/self/fd/N", O_RDWR) reopens the read-only document for
 * writing whenever its permissions allow it, and the helper runs as the
 * user.  Landlock (Linux >= 5.13) forbids any write outside the
 * temporary directory, the TeX font cache and /dev.  Reading is not restricted: mounts
 * already limit what is visible.
 */
static gboolean
apply_landlock (const gchar  *tmp_dir,
		const gchar  *cache_dir,
		guint64       abi,
		GError      **error)
{
	struct landlock_ruleset_attr ruleset = { 0, };
	guint64 writes;
	int fd;

	writes = LANDLOCK_ACCESS_FS_WRITE_FILE |
		LANDLOCK_ACCESS_FS_REMOVE_DIR |
		LANDLOCK_ACCESS_FS_REMOVE_FILE |
		LANDLOCK_ACCESS_FS_MAKE_CHAR |
		LANDLOCK_ACCESS_FS_MAKE_DIR |
		LANDLOCK_ACCESS_FS_MAKE_REG |
		LANDLOCK_ACCESS_FS_MAKE_SOCK |
		LANDLOCK_ACCESS_FS_MAKE_FIFO |
		LANDLOCK_ACCESS_FS_MAKE_BLOCK |
		LANDLOCK_ACCESS_FS_MAKE_SYM;
	if (abi >= 2)
		writes |= LANDLOCK_ACCESS_FS_REFER;
	if (abi >= 3)
		writes |= LANDLOCK_ACCESS_FS_TRUNCATE;
	ruleset.handled_access_fs = writes;

	fd = syscall (__NR_landlock_create_ruleset, &ruleset, sizeof (ruleset), 0);
	if (fd == -1 ||
	    !landlock_allow (fd, tmp_dir, writes) ||
	    (cache_dir != NULL && !landlock_allow (fd, cache_dir, writes)) ||
	    !landlock_allow (fd, "/dev", LANDLOCK_ACCESS_FS_WRITE_FILE |
			     (abi >= 3 ? LANDLOCK_ACCESS_FS_TRUNCATE : 0)) ||
	    syscall (__NR_landlock_restrict_self, fd, 0) != 0) {
		int errsv = errno;

		if (fd != -1)
			close (fd);
		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
			     "Cannot apply Landlock rules: %s", g_strerror (errsv));
		return FALSE;
	}

	close (fd);
	landlock_applied = TRUE;

	return TRUE;
}
#endif

/**
 * _ev_sandbox_restrict_self:
 * @flags: #EvSandboxFlags
 * @error: return location for a #GError
 *
 * Restricts the calling process before it touches untrusted data: no
 * new privileges, no core dumps, no writes outside the temporary
 * directory (Landlock) and a seccomp filter.  Applied by the helper
 * itself so that it works the same under bwrap and flatpak-spawn.
 *
 * Without Landlock in the kernel, this warns and goes on, unless
 * @flags has %EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK.  Any other failure is
 * an error.
 *
 * Returns: %TRUE on success
 */
gboolean
_ev_sandbox_restrict_self (EvSandboxFlags   flags,
			   GError         **error)
{
	struct rlimit no_core = { 0, 0 };
	g_autoptr(GError) landlock_error = NULL;
	gint abi;

	/* Document contents must not end up in core files */
	if (setrlimit (RLIMIT_CORE, &no_core) != 0 ||
	    prctl (PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
		int errsv = errno;

		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errsv),
			     "Cannot restrict process: %s", g_strerror (errsv));
		return FALSE;
	}

	abi = _ev_sandbox_get_landlock_abi (&landlock_error);
	if (abi < 1) {
		if (flags & EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK) {
			g_propagate_prefixed_error (error, g_steal_pointer (&landlock_error),
						    "Landlock is required: ");
			return FALSE;
		}
		g_warning ("Running without Landlock, so a document could modify itself "
			   "if its permissions allow it: %s", landlock_error->message);
	}
#ifdef __NR_landlock_create_ruleset
	else if (!apply_landlock (g_get_tmp_dir (), _ev_sandbox_get_texfonts_dir (), abi, error))
		return FALSE;
#endif

	return apply_seccomp (error);
}

/* Whether _ev_sandbox_restrict_self() could apply Landlock rules */
gboolean
_ev_sandbox_has_landlock (void)
{
	return landlock_applied;
}
