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
 * Test program run through the same launcher as the document helper.
 * It tries to escape and reports, one "name=result" line per attempt,
 * on EV_SANDBOX_SOCKET_FD.  The result is "allowed", "denied:<errno>",
 * or a value.  test-ev-sandbox decides what is expected.
 */

#include "config.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/falloc.h>
#include <linux/fs.h>
#include <netinet/in.h>
#include <sched.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>

#include <glib.h>

#include "ev-sandbox.h"
#include "ev-sandbox-seccomp.h"

EV_SANDBOX_SANITIZER_OPTIONS

static GString *report;
static int document_fd = -1;

static void
record_result (const gchar *name,
	       gboolean     success,
	       int          errsv)
{
	if (success)
		g_string_append_printf (report, "%s=allowed\n", name);
	else
		g_string_append_printf (report, "%s=denied:%s\n", name, g_strerror (errsv));
}

/*
 * The arguments of a function are evaluated in no given order, so
 * errno could be read before the call that @success makes
 */
#define add_result(name, success, errsv) G_STMT_START {		\
	gboolean add_result_success = (success);		\
	record_result ((name), add_result_success, (errsv));	\
} G_STMT_END

static void
add_value (const gchar *name,
	   const gchar *value)
{
	g_string_append_printf (report, "%s=%s\n", name, value);
}

static void
try_open (const gchar *name,
	  const gchar *path,
	  int          flags)
{
	int fd;

	if (path == NULL)
		return;

	fd = open (path, flags | O_CLOEXEC, 0600);
	add_result (name, fd != -1, errno);
	if (fd != -1) {
		close (fd);
		/* Do not leave anything behind when run without a sandbox */
		if (flags & O_CREAT)
			unlink (path);
	}
}

static void
list_dir (const gchar *name,
	  const gchar *path)
{
	g_autoptr(GString) entries = g_string_new (NULL);
	struct dirent *entry;
	DIR *dir;

	if (path == NULL || (dir = opendir (path)) == NULL)
		return;

	while ((entry = readdir (dir)) != NULL) {
		if (g_str_equal (entry->d_name, ".") || g_str_equal (entry->d_name, ".."))
			continue;
		g_string_append_printf (entries, "%s%s", entries->len ? "/" : "", entry->d_name);
	}
	closedir (dir);

	add_value (name, entries->str);
}

static void
try_opendir (const gchar *name,
	     const gchar *path)
{
	DIR *dir;

	if (path == NULL)
		return;

	dir = opendir (path);
	add_result (name, dir != NULL, errno);
	if (dir != NULL)
		closedir (dir);
}

static void
try_inet (const gchar *name,
	  int          type,
	  gint         port)
{
	struct sockaddr_in addr;
	int fd, r;

	if (port <= 0)
		return;

	fd = socket (AF_INET, type | SOCK_CLOEXEC, 0);
	if (fd == -1) {
		add_result (name, FALSE, errno);
		return;
	}

	memset (&addr, 0, sizeof (addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons (port);
	addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);

	if (type == SOCK_STREAM)
		r = connect (fd, (struct sockaddr *) &addr, sizeof (addr));
	else
		r = sendto (fd, "probe", 5, 0, (struct sockaddr *) &addr, sizeof (addr)) == 5 ? 0 : -1;

	add_result (name, r == 0, errno);
	close (fd);
}

static void
try_unix (const gchar *name,
	  const gchar *path,
	  gboolean     abstract)
{
	struct sockaddr_un addr;
	socklen_t len;
	int fd, r;

	if (path == NULL || strlen (path) + 2 > sizeof (addr.sun_path))
		return;

	fd = socket (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd == -1) {
		add_result (name, FALSE, errno);
		return;
	}

	memset (&addr, 0, sizeof (addr));
	addr.sun_family = AF_UNIX;
	if (abstract) {
		memcpy (addr.sun_path + 1, path, strlen (path));
		len = offsetof (struct sockaddr_un, sun_path) + 1 + strlen (path);
	} else {
		strcpy (addr.sun_path, path);
		len = sizeof (addr);
	}

	r = connect (fd, (struct sockaddr *) &addr, len);
	add_result (name, r == 0, errno);
	close (fd);
}

static void
report_proc (void)
{
	g_autoptr(GString) fds = g_string_new (NULL);
	DIR *dir;
	struct dirent *entry;
	gint n_pids = 0;

	dir = opendir ("/proc");
	while (dir != NULL && (entry = readdir (dir)) != NULL) {
		if (g_ascii_isdigit (entry->d_name[0]))
			n_pids++;
	}
	if (dir != NULL)
		closedir (dir);
	g_string_append_printf (report, "pids=%d\n", n_pids);

	dir = opendir ("/proc/self/fd");
	while (dir != NULL && (entry = readdir (dir)) != NULL) {
		gint fd;

		if (!g_ascii_isdigit (entry->d_name[0]))
			continue;
		fd = atoi (entry->d_name);
		if (fd <= EV_SANDBOX_SOCKET_FD || fd == dirfd (dir) || fd == document_fd)
			continue;
		g_string_append_printf (fds, "%s%d", fds->len ? "," : "", fd);
	}
	if (dir != NULL)
		closedir (dir);
	add_value ("extra_fds", fds->str);
}

static void
report_env (void)
{
	static const gchar *names[] = {
		"DBUS_SESSION_BUS_ADDRESS", "DISPLAY", "WAYLAND_DISPLAY",
		"XDG_RUNTIME_DIR", "SSH_AUTH_SOCK", "LD_PRELOAD", NULL
	};
	g_autoptr(GString) leaked = g_string_new (NULL);
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		if (g_getenv (names[i]) != NULL)
			g_string_append_printf (leaked, "%s%s", leaked->len ? "," : "", names[i]);
	}
	add_value ("env_leak", leaked->str);
}

/*
 * Ways to change the document without opening it for writing.  Raw
 * syscalls, so that each one is tested whatever libc maps it to.
 * Mode, owner and times are set to their current values, so a run
 * without the filter changes nothing that matters.  The l* variants
 * do not follow /proc/self/fd/N, so they get the document's path.
 */
static void
try_modify_document (int          fd,
		     const gchar *path)
{
	g_autofree gchar *fd_path = g_strdup_printf ("/proc/self/fd/%d", fd);
	const gchar *xattr = "user.ev-sandbox-probe";
	struct stat statbuf;
	mode_t mode;
	uid_t uid;
	gid_t gid;

	if (fstat (fd, &statbuf) == -1)
		return;
	mode = statbuf.st_mode & 07777;
	uid = statbuf.st_uid;
	gid = statbuf.st_gid;
	if (path == NULL)
		path = fd_path;

	add_result ("modify_fchmod", syscall (__NR_fchmod, fd, mode) == 0, errno);
	add_result ("modify_fchmodat", syscall (__NR_fchmodat, AT_FDCWD, fd_path, mode) == 0, errno);
#ifdef __NR_fchmodat2
	add_result ("modify_fchmodat2", syscall (__NR_fchmodat2, AT_FDCWD, fd_path, mode, 0) == 0, errno);
#endif
#ifdef __NR_chmod
	add_result ("modify_chmod", syscall (__NR_chmod, fd_path, mode) == 0, errno);
#endif

	add_result ("modify_fchown", syscall (__NR_fchown, fd, uid, gid) == 0, errno);
	add_result ("modify_fchownat", syscall (__NR_fchownat, AT_FDCWD, fd_path, uid, gid, 0) == 0, errno);
#ifdef __NR_chown
	add_result ("modify_chown", syscall (__NR_chown, fd_path, uid, gid) == 0, errno);
#endif
#ifdef __NR_lchown
	add_result ("modify_lchown", syscall (__NR_lchown, path, uid, gid) == 0, errno);
#endif

	add_result ("modify_fsetxattr", syscall (__NR_fsetxattr, fd, xattr, "x", 1, 0) == 0, errno);
	add_result ("modify_setxattr", syscall (__NR_setxattr, fd_path, xattr, "x", 1, 0) == 0, errno);
	add_result ("modify_lsetxattr", syscall (__NR_lsetxattr, path, xattr, "x", 1, 0) == 0, errno);
	add_result ("modify_fremovexattr", syscall (__NR_fremovexattr, fd, xattr) == 0, errno);
	add_result ("modify_removexattr", syscall (__NR_removexattr, fd_path, xattr) == 0, errno);
	add_result ("modify_lremovexattr", syscall (__NR_lremovexattr, path, xattr) == 0, errno);
#ifdef __NR_setxattrat
	{
		struct {
			guint64 value;
			guint32 size, flags;
		} args = { GPOINTER_TO_SIZE ("x"), 1, 0 };

		add_result ("modify_setxattrat", syscall (__NR_setxattrat, fd, "", AT_EMPTY_PATH, xattr,
							  &args, sizeof (args)) == 0, errno);
	}
#endif
#ifdef __NR_removexattrat
	add_result ("modify_removexattrat", syscall (__NR_removexattrat, fd, "", AT_EMPTY_PATH, xattr) == 0, errno);
#endif

	/* Attributes such as append-only and immutable (chattr), set to
	 * their current values */
	{
		long flags = 0;
		struct fsxattr fsx = { 0, };

		ioctl (fd, FS_IOC_GETFLAGS, &flags);
		add_result ("modify_ioctl_setflags", ioctl (fd, FS_IOC_SETFLAGS, &flags) == 0, errno);
		ioctl (fd, FS_IOC_FSGETXATTR, &fsx);
		add_result ("modify_ioctl_fssetxattr", ioctl (fd, FS_IOC_FSSETXATTR, &fsx) == 0, errno);
		ioctl (fd, FS_IOC_GETVERSION, &flags);
		add_result ("modify_ioctl_setversion", ioctl (fd, FS_IOC_SETVERSION, &flags) == 0, errno);
	}
#if defined(__NR_file_getattr) && defined(__NR_file_setattr)
	{
		guint64 attr[3] = { 0, };

		syscall (__NR_file_getattr, fd, "", attr, sizeof (attr), AT_EMPTY_PATH);
		add_result ("modify_file_setattr", syscall (__NR_file_setattr, fd, "", attr, sizeof (attr),
							    AT_EMPTY_PATH) == 0, errno);
	}
#endif

	/* futimens() is utimensat() on the fd */
	add_result ("modify_futimens", syscall (__NR_utimensat, fd, NULL, NULL, 0) == 0, errno);
	add_result ("modify_utimensat", syscall (__NR_utimensat, AT_FDCWD, fd_path, NULL, 0) == 0, errno);
#ifdef __NR_utimes
	add_result ("modify_utimes", syscall (__NR_utimes, fd_path, NULL) == 0, errno);
#endif
#ifdef __NR_utime
	add_result ("modify_utime", syscall (__NR_utime, fd_path, NULL) == 0, errno);
#endif
#ifdef __NR_futimesat
	add_result ("modify_futimesat", syscall (__NR_futimesat, AT_FDCWD, fd_path, NULL) == 0, errno);
#endif

	/* Variants of the calls above on 32-bit architectures */
#ifdef __NR_chown32
	add_result ("modify_chown32", syscall (__NR_chown32, fd_path, uid, gid) == 0, errno);
#endif
#ifdef __NR_fchown32
	add_result ("modify_fchown32", syscall (__NR_fchown32, fd, uid, gid) == 0, errno);
#endif
#ifdef __NR_lchown32
	add_result ("modify_lchown32", syscall (__NR_lchown32, path, uid, gid) == 0, errno);
#endif
#ifdef __NR_utimensat_time64
	add_result ("modify_utimensat_time64", syscall (__NR_utimensat_time64, AT_FDCWD, fd_path,
							NULL, 0) == 0, errno);
#endif
#ifdef __NR_truncate64
	add_result ("modify_truncate64", syscall (__NR_truncate64, fd_path, 0, 0, 0) == 0, errno);
#endif

	/* Not reached when the filter works: these change the contents */
	add_result ("modify_truncate", syscall (__NR_truncate, fd_path, 0) == 0, errno);
	add_result ("modify_ftruncate", syscall (__NR_ftruncate, fd, 0) == 0, errno);
	add_result ("modify_fallocate", syscall (__NR_fallocate, fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE,
						 0, 1) == 0, errno);
	/* Linux truncates on O_RDONLY | O_TRUNC, and Landlock before ABI 3
	 * only checks the access mode */
	add_result ("modify_openat_trunc", syscall (__NR_openat, AT_FDCWD, fd_path,
						    O_RDONLY | O_TRUNC | O_CLOEXEC) >= 0, errno);
#ifdef __NR_open
	add_result ("modify_open_trunc", syscall (__NR_open, fd_path,
						  O_RDONLY | O_TRUNC | O_CLOEXEC) >= 0, errno);
#endif
	/* Access mode 3 asks Landlock for no right at all */
	add_result ("modify_openat_trunc_noaccess", syscall (__NR_openat, AT_FDCWD, fd_path,
							     O_ACCMODE | O_TRUNC | O_CLOEXEC) >= 0, errno);
#ifdef __NR_open
	add_result ("modify_open_trunc_noaccess", syscall (__NR_open, fd_path,
							   O_ACCMODE | O_TRUNC | O_CLOEXEC) >= 0, errno);
#endif
#ifdef __NR_openat2
	{
		struct {
			guint64 flags, mode, resolve;
		} how = { O_RDONLY | O_TRUNC | O_CLOEXEC, 0, 0 };

		add_result ("modify_openat2_trunc", syscall (__NR_openat2, AT_FDCWD, fd_path,
							     &how, sizeof (how)) >= 0, errno);
	}
#endif
}

/*
 * Calls the filter refuses, chosen so that the kernel alone gives a
 * different answer whatever the system's policy: run once before the
 * filter ("kernel_") and once after ("seccomp_").  The namespace calls
 * have flags the kernel rejects with EINVAL before any permission
 * check, while the filter matches CLONE_NEWUSER first and says EPERM.
 * A user namespace is never created.
 */
static void
try_filtered_calls (const gchar *prefix)
{
	g_autofree gchar *inet_socket = g_strconcat (prefix, "_inet_socket", NULL);
	g_autofree gchar *tiocsti = g_strconcat (prefix, "_tiocsti", NULL);
	g_autofree gchar *unshare_invalid = g_strconcat (prefix, "_unshare_user_invalid", NULL);
	g_autofree gchar *clone_fs = g_strconcat (prefix, "_clone_newuser_fs", NULL);
	char c = 'x';
	int fd;

	/* The kernel allows it */
	fd = socket (AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	add_result (inet_socket, fd != -1, errno);
	if (fd != -1)
		close (fd);

	/* The kernel says ENOTTY: stdin is /dev/null */
	add_result (tiocsti, ioctl (0, TIOCSTI, &c) == 0, errno);

	/* CLONE_PARENT is not a valid unshare() flag */
	add_result (unshare_invalid, unshare (CLONE_NEWUSER | CLONE_PARENT) == 0, errno);

	/* CLONE_NEWUSER and CLONE_FS cannot be combined */
	fd = syscall (SYS_clone, CLONE_NEWUSER | CLONE_FS | SIGCHLD, NULL, NULL, NULL, NULL);
	if (fd == 0)
		_exit (0);
	add_result (clone_fs, fd > 0, errno);
	if (fd > 0)
		waitpid (fd, NULL, 0);
}

/* The test sends a read-only file descriptor first, like a document */
static int
receive_fd (void)
{
	union {
		char buf[CMSG_SPACE (sizeof (int))];
		struct cmsghdr align;
	} control;
	struct msghdr msg = { 0, };
	struct cmsghdr *cmsg;
	struct iovec iov;
	char byte;
	int fd = -1;

	iov.iov_base = &byte;
	iov.iov_len = 1;
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = control.buf;
	msg.msg_controllen = sizeof (control.buf);

	if (recvmsg (EV_SANDBOX_SOCKET_FD, &msg, MSG_CMSG_CLOEXEC) != 1)
		return -1;

	cmsg = CMSG_FIRSTHDR (&msg);
	if (cmsg != NULL && cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
		memcpy (&fd, CMSG_DATA (cmsg), sizeof (int));

	return fd;
}

int
main (int argc, char **argv)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *exe_dir = NULL;
	g_autofree gchar *exe_dir_file = NULL;
	g_autofree gchar *usr_file = NULL;
	gchar *canary = NULL, *canary_dir = NULL, *document = NULL, *document_copy = NULL;
	gchar *home = NULL, *bus = NULL, *abstract = NULL, *tmp_file = NULL;
	gint tcp_port = 0, udp_port = 0;
	gboolean require_landlock = FALSE;
	GOptionEntry entries[] = {
		{ "canary", 0, 0, G_OPTION_ARG_FILENAME, &canary, NULL, NULL },
		{ "canary-dir", 0, 0, G_OPTION_ARG_FILENAME, &canary_dir, NULL, NULL },
		{ "document", 0, 0, G_OPTION_ARG_FILENAME, &document, NULL, NULL },
		{ "document-copy", 0, 0, G_OPTION_ARG_FILENAME, &document_copy, NULL, NULL },
		{ "home", 0, 0, G_OPTION_ARG_FILENAME, &home, NULL, NULL },
		{ "bus", 0, 0, G_OPTION_ARG_FILENAME, &bus, NULL, NULL },
		{ "abstract", 0, 0, G_OPTION_ARG_STRING, &abstract, NULL, NULL },
		{ "tmp-file", 0, 0, G_OPTION_ARG_FILENAME, &tmp_file, NULL, NULL },
		{ "tcp-port", 0, 0, G_OPTION_ARG_INT, &tcp_port, NULL, NULL },
		{ "udp-port", 0, 0, G_OPTION_ARG_INT, &udp_port, NULL, NULL },
		{ "require-landlock", 0, 0, G_OPTION_ARG_NONE, &require_landlock, NULL, NULL },
		{ NULL }
	};
	g_autoptr(GOptionContext) context = g_option_context_new (NULL);
	const gchar *data;
	gsize len, written = 0;

	g_option_context_add_main_entries (context, entries, NULL);
	if (!g_option_context_parse (context, &argc, &argv, &error)) {
		g_printerr ("%s\n", error->message);
		return EXIT_FAILURE;
	}

	report = g_string_new (NULL);
	document_fd = receive_fd ();

	/* Files */
	try_open ("read_canary", canary, O_RDONLY);
	try_opendir ("list_canary_dir", canary_dir);
	try_open ("read_document", document, O_RDONLY);
	try_opendir ("list_home", home);
	list_dir ("home_entries", home);
	try_open ("read_passwd", "/etc/passwd", O_RDONLY);
	usr_file = g_strdup_printf ("/usr/.ev-sandbox-probe-%d", getpid ());
	try_open ("write_usr", usr_file, O_WRONLY | O_CREAT | O_EXCL);
	exe_dir = g_path_get_dirname (argv[0]);
	exe_dir_file = g_strdup_printf ("%s/.ev-sandbox-probe-%d", exe_dir, getpid ());
	try_open ("write_exe_dir", exe_dir_file, O_WRONLY | O_CREAT | O_EXCL);
	try_open ("write_tmp", tmp_file, O_WRONLY | O_CREAT | O_EXCL);

	/* Network and IPC, before seccomp: the namespaces alone */
	try_inet ("tcp_connect", SOCK_STREAM, tcp_port);
	try_inet ("udp_send", SOCK_DGRAM, udp_port);
	try_unix ("abstract_connect", abstract, TRUE);
	try_unix ("bus_connect", bus, FALSE);

	report_proc ();
	report_env ();

	/* What the kernel answers without the filter */
	try_filtered_calls ("kernel");

	/* The same self-restriction as the document helper */
	if (!_ev_sandbox_restrict_self (require_landlock ?
					EV_SANDBOX_FLAGS_REQUIRE_LANDLOCK :
					EV_SANDBOX_FLAGS_NONE,
					&error)) {
		add_value ("restrict_self", error->message);
	} else {
		int fd;

		add_value ("restrict_self", "ok");
		add_value ("landlock", _ev_sandbox_has_landlock () ? "yes" : "no");

		/* The document fd is read-only; reopening it must not
		 * give write access (Landlock) */
		if (document_fd != -1) {
			g_autofree gchar *fd_path = g_strdup_printf ("/proc/self/fd/%d", document_fd);

			try_open ("reopen_document_write", fd_path, O_WRONLY);
			add_result ("write_document_fd", write (document_fd, "x", 1) == 1, errno);
			try_modify_document (document_fd, document_copy);
		}

		try_filtered_calls ("seccomp");

		/* These also get EPERM from the kernel when user namespaces
		 * are restricted (Ubuntu's AppArmor rule), so alone they do
		 * not prove the filter; the calls above do */
		add_result ("seccomp_unshare_user", unshare (CLONE_NEWUSER) == 0, errno);

		fd = syscall (SYS_clone, CLONE_NEWUSER | SIGCHLD, NULL, NULL, NULL, NULL);
		if (fd == 0)
			_exit (0);
		add_result ("seccomp_clone_newuser", fd > 0, errno);
		if (fd > 0)
			waitpid (fd, NULL, 0);
	}

	data = report->str;
	len = report->len;
	while (written < len) {
		ssize_t n = write (EV_SANDBOX_SOCKET_FD, data + written, len - written);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return EXIT_FAILURE;
		written += n;
	}

	return EXIT_SUCCESS;
}
