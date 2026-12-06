#!/bin/sh
# Run the test suite on a display, as GTK's CI does:
#   run-tests.sh <x11|wayland> <build directory>

backend=$1
builddir=$2

# A private runtime directory and session bus for the display server
# and the tests
XDG_RUNTIME_DIR=$(mktemp -d)
chmod 700 "$XDG_RUNTIME_DIR"
export XDG_RUNTIME_DIR

case "$backend" in
x11)
	GDK_BACKEND=x11 dbus-run-session -- \
		xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" \
		meson test -C "$builddir" --print-errorlogs
	ret=$?
	;;
wayland)
	GDK_BACKEND=wayland dbus-run-session -- \
		mutter --headless --wayland --no-x11 \
		--virtual-monitor 1280x1024 -- \
		meson test -C "$builddir" --print-errorlogs
	ret=$?
	;;
*)
	echo "Unknown backend: $backend" >&2
	ret=1
	;;
esac

rm -rf "$XDG_RUNTIME_DIR"
exit $ret
