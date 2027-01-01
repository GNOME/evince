test_env = environment()
test_env.set('G_TEST_SRCDIR', meson.current_source_dir())
test_env.set('G_TEST_BUILDDIR', meson.current_build_dir())
test_env.set('EV_BACKENDS_DIR', meson.project_build_root() / 'backend')
test_env.set('G_DEBUG', 'gc-friendly')
# Keep the tests away from the services of the desktop: they do not need
# the accessibility bus (GTK warns without it, and warnings are fatal),
# portals, gvfs or dconf, and in a desktop session the portals start
# gnome-keyring and mount the document portal
test_env.set('GTK_A11Y', 'none')
test_env.set('GDK_DEBUG', 'no-portals')
test_env.set('GIO_USE_VFS', 'local')
test_env.set('GSETTINGS_BACKEND', 'memory')
# GTK adds the files it prints to the recent files of the user
test_env.set('XDG_DATA_HOME', meson.current_build_dir() / 'data-home')
# GTK aborts if GStreamer lacks an element it needs
test_env.set('GTK_MEDIA', 'none')
test_env.set('GSETTINGS_SCHEMA_DIR', meson.project_build_root() / 'data')
# With EV_SANDBOX, load the documents with the helper of the build, not the
# installed one
test_depends = []
if enable_sandbox
  test_env.set('EV_DOCUMENT_HELPER', evince_document_helper.full_path())
  test_depends += evince_document_helper
endif

test_backend_cflags = []
foreach backend: ['comics', 'djvu', 'dvi', 'pdf', 'ps', 'tiff', 'xps']
  test_backend_cflags += '-DEV_TEST_HAVE_@0@=@1@'.format(
    backend.to_upper(), backends.has_key(backend) ? 'TRUE' : 'FALSE')
endforeach

libevtest = static_library(
  'evtest',
  'ev-test-utils.c',
  include_directories: top_inc,
  dependencies: libevdocument_dep,
)

libevtest_dep = declare_dependency(
  link_with: libevtest,
  dependencies: libevdocument_dep,
)

libdocument_tests = {
  'test-ev-backends': test_backend_cflags,
  'test-ev-backend-load': [],
  'test-ev-link': [],
  'test-ev-misc': [],
  'test-ev-annotation': test_backend_cflags,
  'test-ev-formats': test_backend_cflags,
}

if enable_pdf
  libdocument_tests += {
    'test-ev-document': [],
    'test-ev-pdf': test_backend_cflags + [
      '-DEV_TEST_INTERNAL_SYNCTEX=@0@'.format(external_synctex ? 'FALSE' : 'TRUE'),
    ],
  }
endif

foreach name, cflags: libdocument_tests
  exe = executable(
    name,
    name + '.c',
    include_directories: top_inc,
    dependencies: libevtest_dep,
    c_args: cflags,
  )

  test(
    name,
    exe,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    depends: test_depends,
    suite: 'libdocument',
  )
endforeach

test_ev_attachment = executable(
  'test-ev-attachment',
  'test-ev-attachment.c',
  include_directories: top_inc,
  dependencies: libevtest_dep,
)

test(
  'test-ev-attachment',
  test_ev_attachment,
  env: test_env,
  protocol: 'tap',
  args: ['--tap'],
  depends: test_depends,
  suite: 'libdocument',
)

# The pixbuf and page caches are not exported by libevview, link their
# objects directly
if enable_pdf
  foreach name: ['test-ev-pixbuf-cache', 'test-ev-page-cache']
    exe = executable(
      name,
      name + '.c',
      objects: libevview.extract_all_objects(recursive: false),
      include_directories: [top_inc, libview_inc],
      dependencies: [
        libevtest_dep,
        libevview_dep.partial_dependency(includes: true, sources: true),
        gtk_unix_print_dep,
        gthread_dep,
        libaw_dep,
        m_dep,
      ],
      c_args: test_backend_cflags + ['-DEVINCE_COMPILATION'],
    )

    test(
      name,
      exe,
      env: test_env,
      protocol: 'tap',
      args: ['--tap'],
      depends: test_depends,
      suite: 'libview',
    )
  endforeach
endif

# The transitions of the presentation are not exported either
test_ev_view_transition = executable(
  'test-ev-view-transition',
  'test-ev-view-transition.c',
  objects: libevview.extract_all_objects(recursive: false),
  include_directories: [top_inc, libview_inc],
  dependencies: [
    libevtest_dep,
    libevview_dep.partial_dependency(includes: true, sources: true),
    gtk_unix_print_dep,
    gthread_dep,
    libaw_dep,
    m_dep,
  ],
  c_args: ['-DEVINCE_COMPILATION'],
)

test(
  'test-ev-view-transition',
  test_ev_view_transition,
  env: test_env,
  protocol: 'tap',
  args: ['--tap'],
  suite: 'libview',
)

# The view tests synthesize input on X11 with XTEST
test_xtest_deps = [
  dependency('gtk4-x11', required: false),
  dependency('xtst', required: false),
]
test_xtest_cflags = []
if test_xtest_deps[0].found() and test_xtest_deps[1].found()
  test_xtest_cflags += '-DEV_TEST_HAVE_XTEST'
endif

foreach name: ['test-ev-view', 'test-ev-jobs']
  exe = executable(
    name,
    name + '.c',
    include_directories: top_inc,
    dependencies: [libevtest_dep, libevview_dep, libaw_dep, test_xtest_deps],
    c_args: test_backend_cflags + test_xtest_cflags,
  )

  test(
    name,
    exe,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    depends: test_depends,
    suite: 'libview',
    timeout: 120,
    # The windows of other tests in the same display get the input
    is_parallel: name != 'test-ev-view',
  )
endforeach

# GTK only uses the print portal with gio-unix
if enable_pdf and gio_unix_dep.found()
  test_ev_print_portal = executable(
    'test-ev-print-portal',
    'test-ev-print-portal.c',
    include_directories: top_inc,
    dependencies: [libevtest_dep, libevview_dep],
  )

  test(
    'test-ev-print-portal',
    test_ev_print_portal,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    depends: test_depends,
    suite: 'libview',
  )
endif

test_ev_page_action_widget = executable(
  'test-ev-page-action-widget',
  'test-ev-page-action-widget.c',
  include_directories: top_inc,
  dependencies: [libevtest_dep, libevmisc_dep, test_xtest_deps],
  c_args: test_backend_cflags + test_xtest_cflags,
)

test(
  'test-ev-page-action-widget',
  test_ev_page_action_widget,
  env: test_env,
  protocol: 'tap',
  args: ['--tap'],
  depends: test_depends,
  suite: 'libmisc',
  # The windows of other tests in the same display get the input
  is_parallel: false,
)

if enable_viewer and enable_pdf
  hidpi_env = test_env
  hidpi_env.set('GDK_SCALE', '2')

  shell_tests = ['test-ev-window-close', 'test-ev-recent-view',
                 'test-ev-properties-fonts', 'test-ev-thumbnail-frames',
                 'test-ev-sidebar-thumbnails', 'test-ev-window-annotations',
                 'test-ev-containing-folder', 'test-ev-sidebar-layers',
                 'test-ev-sidebar-links', 'test-ev-sidebar-bookmarks',
                 'test-ev-sidebar-attachments', 'test-ev-find-results',
                 'test-ev-file-dialogs', 'test-ev-properties-dialog',
                 'test-ev-message-area', 'test-ev-find-sidebar']
  if backends.has_key('dvi')
    shell_tests += 'test-ev-missing-fonts'
  endif
  # There are no portals without gio-unix
  if gio_unix_dep.found()
    shell_tests += 'test-ev-external-links'
  endif

  foreach name: shell_tests
    exe = executable(
      name,
      sources: evince_sources + files(name + '.c'),
      include_directories: [top_inc, include_directories('../shell')],
      dependencies: [libevtest_dep, evince_deps, gio_unix_dep, test_xtest_deps],
      c_args: evince_cflags + test_xtest_cflags,
    )

    test(
      name,
      exe,
      env: test_env,
      protocol: 'tap',
      args: ['--tap'],
      depends: test_depends,
      suite: 'shell',
      # The sidebar tests wait for frames and render thumbnails, and the
      # file dialogs have to list their folder
      timeout: name in ['test-ev-sidebar-thumbnails',
                        'test-ev-file-dialogs'] ? 120 : 30,
      # The windows of other tests in the same display get the input
      is_parallel: name not in ['test-ev-sidebar-bookmarks',
                                'test-ev-sidebar-attachments',
                                'test-ev-find-results',
                                'test-ev-properties-dialog',
                                'test-ev-message-area'],
    )

    # The scale of the tests above depends on the display; GDK_SCALE only
    # works on X11
    if name in ['test-ev-recent-view', 'test-ev-thumbnail-frames',
                'test-ev-sidebar-thumbnails']
      test(
        name + '-hidpi',
        exe,
        env: hidpi_env,
        protocol: 'tap',
        args: ['--tap'],
        depends: test_depends,
        suite: 'shell',
        timeout: name == 'test-ev-sidebar-thumbnails' ? 120 : 30,
      )
    endif
  endforeach
endif

if enable_previewer and enable_gtk_unix_print
  test_ev_previewer = executable(
    'test-ev-previewer',
    sources: previewer_window_sources + files('test-ev-previewer.c'),
    include_directories: [top_inc, include_directories('../previewer')],
    dependencies: [libevtest_dep, previewer_deps],
    c_args: test_backend_cflags,
  )

  test(
    'test-ev-previewer',
    test_ev_previewer,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    depends: test_depends,
    suite: 'previewer',
  )
endif

if enable_thumbnailer
  thumbnailer_env = test_env
  thumbnailer_env.set('EV_TEST_THUMBNAILER', thumbnailer.full_path())
  thumbnailer_env.set('EV_TEST_THUMBNAILER_ENTRY', meson.project_build_root() / 'thumbnailer' / 'evince.thumbnailer')

  test_thumbnailer = executable(
    'test-thumbnailer',
    'test-thumbnailer.c',
    include_directories: top_inc,
    dependencies: libevtest_dep,
    c_args: test_backend_cflags,
  )

  test(
    'test-thumbnailer',
    test_thumbnailer,
    env: thumbnailer_env,
    protocol: 'tap',
    args: ['--tap'],
    depends: [thumbnailer] + test_depends,
    suite: 'thumbnailer',
  )
endif

if enable_sandbox
  subdir('sandbox')
endif
