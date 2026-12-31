test_sandbox_probe = executable(
  'test-ev-sandbox-probe',
  'test-ev-sandbox-probe.c',
  include_directories: top_inc,
  dependencies: libevsandbox_dep,
)

test_sandbox_fake_helpers = []
foreach mode: [['hang-handshake', 'FAKE_HANG_HANDSHAKE'],
               ['hang-load', 'FAKE_HANG_LOAD'],
               ['bad-errors', 'FAKE_BAD_ERRORS'],
               ['fail-check', 'FAKE_FAIL_CHECK'],
               ['hang-check', 'FAKE_HANG_CHECK'],
               ['bad-replies', 'FAKE_BAD_REPLIES'],
               ['odd-replies', 'FAKE_ODD_REPLIES'],
               ['large-page', 'FAKE_LARGE_PAGE'],
               ['no-backend', 'FAKE_NO_BACKEND'],
               ['bad-attachments', 'FAKE_BAD_ATTACHMENTS'],
               ['bad-images', 'FAKE_BAD_IMAGES'],
               ['bad-layers', 'FAKE_BAD_LAYERS'],
               ['bad-fonts', 'FAKE_BAD_FONTS'],
               ['bad-transitions', 'FAKE_BAD_TRANSITIONS'],
               ['bad-annotations', 'FAKE_BAD_ANNOTATIONS'],
               ['bad-forms', 'FAKE_BAD_FORMS'],
               ['seek-document', 'FAKE_SEEK_DOCUMENT'],
               ['no-fds', 'FAKE_NO_FDS']]
  test_sandbox_fake_helpers += executable(
    'test-ev-sandbox-fake-helper-' + mode[0],
    'test-ev-sandbox-fake-helper.c',
    include_directories: top_inc,
    dependencies: [libevsandbox_dep, m_dep],
    c_args: ['-DFAKE_HELPER_MODE=' + mode[1]],
  )
endforeach

test_sandbox = executable(
  'test-ev-sandbox',
  'test-ev-sandbox.c',
  include_directories: [top_inc, include_directories('..')],
  dependencies: [libevsandbox_dep, libevtest_dep],
  c_args: test_backend_cflags,
)

# Not a test: loads any document through the helper, see the file
ev_sandbox_render = executable(
  'ev-sandbox-render',
  'ev-sandbox-render.c',
  include_directories: top_inc,
  dependencies: libevsandbox_dep,
  c_args: [
    '-DEV_RENDER_HELPER="@0@"'.format(evince_document_helper.full_path()),
    '-DEV_RENDER_BACKENDS_DIR="@0@"'.format(meson.project_build_root() / 'backend'),
  ],
)

# The environment of the other tests (backends, no desktop services),
# plus the test programs of the helper
test_sandbox_env = test_env
test_sandbox_env.set('G_TEST_SRCDIR', meson.project_source_root() / 'test')
test_sandbox_env.set('G_TEST_BUILDDIR', meson.current_build_dir())
# Type detection needs the shared MIME database, which is in the system
# data directories; a session may leave them out of XDG_DATA_DIRS
test_sandbox_env.append('XDG_DATA_DIRS', '/usr/local/share', '/usr/share', separator: ':')
test_sandbox_env.set('LSAN_OPTIONS', 'suppressions=' + meson.current_source_dir() / 'lsan.supp')
test_sandbox_env.set('EV_SANDBOX_PROBE', test_sandbox_probe.full_path())
test_sandbox_env.set('EV_TEST_FAKE_HELPER_PREFIX', meson.current_build_dir() / 'test-ev-sandbox-fake-helper-')
test_sandbox_env.set('EV_TEST_BUILD_ROOT', meson.project_build_root())
test_sandbox_env.set('EV_TEST_LIBDIR', ev_libdir)
test_sandbox_env.set('EV_TEST_LIBEXECDIR', ev_libexecdir)
test_sandbox_env.set('EV_TEST_DATADIR', ev_datadir)

# Caches of each test program, so that tests running in parallel do not
# share them (the DVI test empties its font cache).  Outside this
# directory, which the probe sees: the sandbox refuses to expose a
# directory that contains the user's cache.
test_sandbox_cache_root = meson.project_build_root() / 'test-sandbox-cache'
test_sandbox_envs = {}
foreach name : ['test-ev-sandbox', 'test-ev-sandbox-factory',
                'test-ev-sandbox-required-sandboxed',
                'test-ev-sandbox-required-isolation']
  env = test_sandbox_env
  # The helper creates its TeX font cache there, not in the user's
  env.set('XDG_CACHE_HOME', test_sandbox_cache_root / name / 'cache')
  # In-process rendering of the DVI tests must not write the user's fonts
  env.set('TEXMFVAR', test_sandbox_cache_root / name / 'texmf-var')
  env.set('VARTEXFONTS', test_sandbox_cache_root / name / 'texmf-var' / 'fonts')
  if name.startswith('test-ev-sandbox-required')
    env.set('EV_TEST_SANDBOX_REQUIRED', '1')
  endif
  test_sandbox_envs += {name: env}
endforeach

test(
  'test-ev-sandbox',
  test_sandbox,
  env: test_sandbox_envs['test-ev-sandbox'],
  protocol: 'tap',
  args: ['--tap'],
  suite: 'sandbox',
  depends: [evince_document_helper, test_sandbox_probe] + test_sandbox_fake_helpers,
  timeout: 120,
)

# The method of the platform is the default, so only the other one shows
# whether the subprocesses of the tests get the method asked for
foreach method : ['bwrap', 'flatpak']
  env = test_sandbox_env
  env.set('EV_SANDBOX', method)
  test(
    'test-ev-sandbox-method-' + method,
    test_sandbox,
    env: env,
    protocol: 'tap',
    args: ['--tap', '-p', '/sandbox/policy/method-in-subprocess'],
    suite: 'sandbox',
  )
endforeach

# The factory and EV_SANDBOX through the public API only: links
# libevdocument and none of the sandbox code (it reads the private
# backend info, a struct, to check the file filters' source)
test_sandbox_factory = executable(
  'test-ev-sandbox-factory',
  ['test-ev-sandbox-factory.c'] + gnome.compile_resources(
    'test-sandbox-resources',
    'test-sandbox.gresource.xml',
    source_dir: meson.project_source_root() / 'test' / 'data',
    c_name: 'test_sandbox',
  ),
  include_directories: top_inc,
  dependencies: libevdocument_dep,
  c_args: test_backend_cflags + ['-DEVINCE_COMPILATION'],
)

test(
  'test-ev-sandbox-factory',
  test_sandbox_factory,
  env: test_sandbox_envs['test-ev-sandbox-factory'],
  protocol: 'tap',
  args: ['--tap'],
  suite: 'sandbox',
  depends: [evince_document_helper],
  timeout: 120,
)

# The same tests that need a real sandbox, but failing instead of
# skipping when it cannot be created (no user namespaces, no bwrap, no
# Landlock).  Not run by default: CI runners and machines known to
# support the sandbox run them with "meson test --suite sandbox-required".
# One test per path: with several -p, GLib prints one TAP plan per path,
# which meson rejects.
foreach path : ['sandboxed', 'isolation']
  test(
    'test-ev-sandbox-required-' + path,
    test_sandbox,
    env: test_sandbox_envs['test-ev-sandbox-required-' + path],
    protocol: 'tap',
    args: ['--tap', '-p', '/sandbox/' + path],
    suite: 'sandbox-required',
    depends: [evince_document_helper, test_sandbox_probe],
    timeout: 120,
  )
endforeach

add_test_setup(
  'default',
  exclude_suites: ['sandbox-required'],
  is_default: true,
)
