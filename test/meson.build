test_env = environment()
test_env.set('G_TEST_SRCDIR', meson.current_source_dir())
test_env.set('G_TEST_BUILDDIR', meson.current_build_dir())
test_env.set('EV_BACKENDS_DIR', meson.project_build_root() / 'backend')
# kpathsea, used by the DVI backend, exits when it cannot find the
# program it is set up for (evince) in PATH
test_env.prepend('PATH', meson.project_build_root() / 'shell')
test_env.set('G_DEBUG', 'gc-friendly')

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
  'test-ev-link': [],
  'test-ev-misc': [],
  'test-ev-annotation': test_backend_cflags,
  'test-ev-formats': test_backend_cflags,
}

if enable_pdf
  libdocument_tests += {
    'test-ev-document': [],
    'test-ev-pdf': test_backend_cflags,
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
        gspell_dep,
        gstreamer_base_dep,
        gstreamer_dep,
        gstreamer_video_dep,
        gtk_unix_print_dep,
        gthread_dep,
        m_dep,
      ],
      c_args: ['-DEVINCE_COMPILATION'],
    )

    test(
      name,
      exe,
      env: test_env,
      protocol: 'tap',
      args: ['--tap'],
      suite: 'libview',
    )
  endforeach
endif

# The media player is not exported by libevview either
if enable_multimedia
  test_ev_media_player = executable(
    'test-ev-media-player',
    'test-ev-media-player.c',
    objects: libevview.extract_all_objects(recursive: false),
    include_directories: [top_inc, libview_inc],
    dependencies: [
      libevtest_dep,
      libevview_dep.partial_dependency(includes: true, sources: true),
      gspell_dep,
      gstreamer_base_dep,
      gstreamer_dep,
      gstreamer_video_dep,
      gtk_unix_print_dep,
      gthread_dep,
      m_dep,
    ],
    c_args: ['-DEVINCE_COMPILATION'],
  )

  test(
    'test-ev-media-player',
    test_ev_media_player,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    suite: 'libview',
  )
endif

foreach name: ['test-ev-view', 'test-ev-jobs']
  exe = executable(
    name,
    name + '.c',
    include_directories: top_inc,
    dependencies: [libevtest_dep, libevview_dep],
    c_args: test_backend_cflags,
  )

  test(
    name,
    exe,
    env: test_env,
    protocol: 'tap',
    args: ['--tap'],
    suite: 'libview',
  )
endforeach

test_ev_page_action_widget = executable(
  'test-ev-page-action-widget',
  'test-ev-page-action-widget.c',
  include_directories: top_inc,
  dependencies: [libevtest_dep, libevmisc_dep],
  c_args: test_backend_cflags,
)

test(
  'test-ev-page-action-widget',
  test_ev_page_action_widget,
  env: test_env,
  protocol: 'tap',
  args: ['--tap'],
  suite: 'libmisc',
)

if enable_thumbnailer
  thumbnailer_env = test_env
  thumbnailer_env.set('EV_TEST_THUMBNAILER', thumbnailer.full_path())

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
    depends: thumbnailer,
    suite: 'thumbnailer',
  )
endif
