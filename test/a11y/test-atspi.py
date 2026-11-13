#!/usr/bin/env python3
#
# Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
#
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Opens data/tagged.pdf in the evince of the build tree and checks,
# through AT-SPI, that the page text, a link, the headings and the
# figure description are exposed.
#
# It needs a display and a session bus with the accessibility bus, so it
# is skipped (exit code 77) when they are not available. To run it in a
# headless environment:
#
#   xvfb-run -a dbus-run-session -- meson test -C <builddir> --suite a11y
#
# Usage: test-atspi.py <path to evince> <backends dir> <schemas dir>

import os
import shutil
import subprocess
import sys
import tempfile
import time

SKIP = 77
TIMEOUT = 30


def skip(reason):
    print('SKIP: %s' % reason)
    sys.exit(SKIP)


def accessibility_bus_available():
    if not os.environ.get('DBUS_SESSION_BUS_ADDRESS'):
        return False
    try:
        result = subprocess.run(['gdbus', 'call', '--session',
                                 '--dest', 'org.a11y.Bus',
                                 '--object-path', '/org/a11y/bus',
                                 '--method', 'org.a11y.Bus.GetAddress'],
                                stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL,
                                timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return result.returncode == 0


def wait_for(predicate, what):
    deadline = time.monotonic() + TIMEOUT
    while time.monotonic() < deadline:
        try:
            value = predicate()
        except Exception:
            value = None
        if value:
            return value
        time.sleep(0.5)
    raise AssertionError('Timed out waiting for %s' % what)


def find_all(pyatspi, root, predicate):
    return pyatspi.utils.findAllDescendants(root, predicate)


def attributes(accessible):
    return dict(attr.split(':', 1) for attr in accessible.getAttributes() if ':' in attr)


def main():
    if len(sys.argv) != 4:
        print('Usage: %s EVINCE BACKENDS_DIR SCHEMAS_DIR' % sys.argv[0])
        return 1

    evince, backends_dir, schemas_dir = sys.argv[1:]

    if not os.environ.get('DISPLAY') and not os.environ.get('WAYLAND_DISPLAY'):
        skip('no display; run under xvfb-run -a dbus-run-session')
    if not accessibility_bus_available():
        skip('no AT-SPI accessibility bus on the session bus; run under dbus-run-session')

    try:
        import pyatspi
    except ImportError:
        skip('pyatspi is not installed')

    srcdir = os.environ.get('G_TEST_SRCDIR', os.path.dirname(os.path.abspath(__file__)))
    document = os.path.join(srcdir, 'data', 'tagged.pdf')

    tmpdir = tempfile.mkdtemp(prefix='evince-a11y-test-')
    env = dict(os.environ)
    env.update({
        'EV_BACKENDS_DIR': backends_dir,
        'GSETTINGS_SCHEMA_DIR': schemas_dir,
        'GSETTINGS_BACKEND': 'memory',
        'GIO_USE_VFS': 'local',
        'GNOME_ACCESSIBILITY': '1',
        'XDG_CONFIG_HOME': os.path.join(tmpdir, 'config'),
        'XDG_DATA_HOME': os.path.join(tmpdir, 'data'),
        'XDG_CACHE_HOME': os.path.join(tmpdir, 'cache'),
    })
    env.pop('NO_AT_BRIDGE', None)

    process = subprocess.Popen([evince, document], env=env)
    try:
        desktop = pyatspi.Registry.getDesktop(0)

        def find_app():
            for app in desktop:
                if app is not None and app.get_process_id() == process.pid:
                    return app
            return None

        app = wait_for(find_app, 'the evince application')

        def find_pages():
            return find_all(pyatspi, app, lambda a: a.getRole() == pyatspi.ROLE_PAGE)

        pages = wait_for(find_pages, 'the page accessibles')
        page = pages[0]

        text = page.queryText()
        page_text = wait_for(lambda: text.getText(0, -1), 'the page text')
        assert 'Tagged Title' in page_text, page_text
        assert 'First paragraph of text.' in page_text, page_text
        print('ok - page text: %r' % page_text)

        def find_headings():
            headings = find_all(pyatspi, page, lambda a: a.getRole() == pyatspi.ROLE_HEADING)
            return headings if len(headings) >= 2 else None

        headings = wait_for(find_headings, 'the headings')
        title = headings[0]
        assert title.name == 'Tagged Title', title.name
        assert attributes(title).get('level') == '1', title.getAttributes()
        assert title.queryText().getText(0, -1) == 'Tagged Title'
        section = headings[1]
        assert section.name == 'Second Section', section.name
        assert attributes(section).get('level') == '2', section.getAttributes()
        print('ok - headings: %s' % [(h.name, attributes(h).get('level')) for h in headings])

        images = find_all(pyatspi, page, lambda a: a.getRole() == pyatspi.ROLE_IMAGE)
        assert len(images) == 1, images
        figure = images[0]
        assert figure.name == 'A red square', figure.name
        assert figure.queryImage().imageDescription == 'A red square'
        print('ok - figure description: %r' % figure.queryImage().imageDescription)

        links = find_all(pyatspi, page, lambda a: a.getRole() == pyatspi.ROLE_LINK)
        assert len(links) == 1, links
        action = links[0].queryAction()
        assert action.nActions == 1
        assert action.getDescription(0) == 'https://example.org/', action.getDescription(0)
        print('ok - link action description: %r' % action.getDescription(0))

        items = find_all(pyatspi, page, lambda a: a.getRole() == pyatspi.ROLE_LIST_ITEM)
        assert [i.queryText().getText(0, -1) for i in items] == ['Item one', 'Item two'], items
        print('ok - list items')
    finally:
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
        shutil.rmtree(tmpdir, ignore_errors=True)

    return 0


if __name__ == '__main__':
    sys.exit(main())
