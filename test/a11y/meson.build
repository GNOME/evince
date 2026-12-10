test_env = environment()
test_env.set('G_TEST_SRCDIR', meson.current_source_dir())
test_env.set('G_TEST_BUILDDIR', meson.current_build_dir())
test_env.set('EV_BACKENDS_DIR', meson.project_build_root() / 'backend')
test_env.set('G_DEBUG', 'gc-friendly')

if enable_pdf
  test_ev_document_structure = executable(
    'test-ev-document-structure',
    'test-ev-document-structure.c',
    include_directories: top_inc,
    dependencies: libevdocument_dep,
    c_args: ['-DEVINCE_COMPILATION'],
  )

  test(
    'test-ev-document-structure',
    test_ev_document_structure,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    suite: ['libdocument', 'a11y'],
  )

  test_ev_view_accessible = executable(
    'test-ev-view-accessible',
    'test-ev-view-accessible.c',
    include_directories: top_inc,
    dependencies: libevview_dep,
  )

  test(
    'test-ev-view-accessible',
    test_ev_view_accessible,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    suite: ['libview', 'a11y'],
  )
endif

python3 = find_program('python3', required: false)
if enable_pdf and python3.found() and enable_viewer
  test(
    'test-atspi',
    python3,
    args: [
      files('test-atspi.py'),
      evince,
      meson.project_build_root() / 'backend',
      meson.project_build_root() / 'data',
    ],
    env: test_env,
    protocol: 'exitcode',
    suite: 'a11y',
    timeout: 120,
    is_parallel: false,
  )
endif
