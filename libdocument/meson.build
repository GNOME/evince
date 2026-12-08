libdocument_inc = include_directories('.')

include_subdir = join_paths(ev_include_subdir, 'libdocument')

headers = files(
  'ev-annotation.h',
  'ev-attachment.h',
  'ev-document-annotations.h',
  'ev-document-attachments.h',
  'ev-document-factory.h',
  'ev-document-find.h',
  'ev-document-fonts.h',
  'ev-document-forms.h',
  'ev-document-images.h',
  'ev-document-info.h',
  'ev-document-layers.h',
  'ev-document-links.h',
  'ev-document-media.h',
  'ev-document-misc.h',
  'ev-document-print.h',
  'ev-document-security.h',
  'ev-document-text.h',
  'ev-document-transition.h',
  'ev-document.h',
  'ev-file-exporter.h',
  'ev-file-helpers.h',
  'ev-font.h',
  'ev-form-field.h',
  'ev-image.h',
  'ev-init.h',
  'ev-layer.h',
  'ev-layer-item.h',
  'ev-link-action.h',
  'ev-link-dest.h',
  'ev-link.h',
  'ev-macros.h',
  'ev-mapping-list.h',
  'ev-media.h',
  'ev-outline-item.h',
  'ev-page.h',
  'ev-portal.h',
  'ev-render-context.h',
  'ev-selection.h',
  'ev-transition-effect.h',
)

install_headers(
  headers,
  subdir: include_subdir,
)

sources = files(
  'ev-annotation.c',
  'ev-attachment.c',
  'ev-backend-info.c',
  'ev-debug.c',
  'ev-document.c',
  'ev-document-annotations.c',
  'ev-document-attachments.c',
  'ev-document-factory.c',
  'ev-document-find.c',
  'ev-document-fonts.c',
  'ev-document-forms.c',
  'ev-document-images.c',
  'ev-document-info.c',
  'ev-document-layers.c',
  'ev-document-links.c',
  'ev-document-media.c',
  'ev-document-misc.c',
  'ev-document-print.c',
  'ev-document-security.c',
  'ev-document-text.c',
  'ev-document-transition.c',
  'ev-file-exporter.c',
  'ev-file-helpers.c',
  'ev-font.c',
  'ev-form-field.c',
  'ev-image.c',
  'ev-init.c',
  'ev-layer.c',
  'ev-layer-item.c',
  'ev-link-action.c',
  'ev-link.c',
  'ev-link-dest.c',
  'ev-mapping-list.c',
  'ev-media.c',
  'ev-outline-item.c',
  'ev-page.c',
  'ev-portal.c',
  'ev-render-context.c',
  'ev-selection.c',
  'ev-transition-effect.c',
  'ev-xmp.c',
  'ev-xmp.h',
)

version_conf = configuration_data()
version_conf.set('EV_MAJOR_VERSION', ev_major_version)
version_conf.set('EV_MINOR_VERSION', ev_minor_version)

version = 'ev-version.h'

version_header = configure_file(
  input: version + '.in',
  output: version,
  configuration: version_conf,
  install: true,
  install_dir: join_paths(ev_includedir, include_subdir),
)

enum_types = 'ev-document-type-builtins'
enum_header_prefix = '''
#if !defined (__EV_EVINCE_DOCUMENT_H_INSIDE__) && !defined (EVINCE_COMPILATION)
#error "Only <evince-document.h> can be included directly."
#endif

#include "ev-macros.h"
'''

enum_sources = gnome.mkenums_simple(
  enum_types,
  sources: headers,
  header_prefix: enum_header_prefix,
  decorator: 'EV_PUBLIC',
  install_header: true,
  install_dir: join_paths(ev_includedir, include_subdir),
)

common_deps = [
  cairo_dep,
  gdk_pixbuf_dep,
  gio_dep,
  glib_dep,
  gtk_dep,
]

deps = common_deps + [
  gmodule_dep,
  libsysprof_capture_dep,
  exempi_dep,
  m_dep,
  synctex_dep,
  zlib_dep,
]

cflags = [
  '-DG_LOG_DOMAIN="EvinceDocument"',
  '-DEV_LOCALEDIR="@0@"'.format(ev_localedir),
  '-DEV_BACKENDSDIR="@0@"'.format(ev_backendsdir),
  '-DEV_BACKENDSBINARYVERSION="@0@"'.format(ev_backends_binary_version),
  '-DEVINCE_COMPILATION',
]

# The factory loads documents through the sandboxed helper when asked
# (EV_SANDBOX); the sandbox code is compiled in with hidden visibility,
# so the exported symbols do not change.
sandbox_sources = []
sandbox_deps = []
sandbox_cflags = []
if enable_sandbox
  sandbox_sources = files(
    'ev-sandbox.c',
    'ev-sandbox-document.c',
    'ev-sandbox-marshal.c',
    'ev-sandbox-protocol.c',
    'ev-sandbox-seccomp.c',
  )
  sandbox_deps = [sandbox_gio_unix_dep, seccomp_dep]
  sandbox_cflags = [
    '-DENABLE_SANDBOX',
    '-DEV_LIBDIR="@0@"'.format(ev_libdir),
    '-DEV_DATADIR="@0@"'.format(ev_datadir),
    '-DEV_LIBEXECDIR="@0@"'.format(ev_libexecdir),
  ]
endif

libevdocument = shared_library(
  'evdocument-' + ev_api_version,
  version: ev_document_version,
  sources: sources + sandbox_sources + enum_sources + [version_header],
  include_directories: top_inc,
  dependencies: deps + sandbox_deps,
  c_args: cflags + sandbox_cflags,
  install: true,
  gnu_symbol_visibility: 'hidden',
)

libevdocument_dep = declare_dependency(
  sources: headers + [enum_sources[1]] + [version_header],
  include_directories: libdocument_inc,
  dependencies: deps,
  link_with: libevdocument,
)

pkg.generate(
  libevdocument,
  filebase: 'evince-document-' + ev_api_version,
  name: 'Evince Document',
  description: 'GNOME document viewer backend library',
  subdirs: ev_include_subdir,
  requires: [
    gio_dep,
    gtk_dep,
  ],
  variables: [
    'exec_prefix=${prefix}',
    'backenddir=' + join_paths('${libdir}', ev_backends_subdir),
  ],
)

# GObject Introspection
if enable_introspection
  incs = [
    'Gdk-4.0',
    'GdkPixbuf-2.0',
    'Gio-2.0',
    'GLib-2.0',
    'Gtk-4.0',
  ]

  libevdocument_gir = gnome.generate_gir(
    libevdocument,
    sources: sources + headers + [enum_sources[1], version_header],
    includes: incs,
    nsversion: ev_api_version,
    namespace: 'EvinceDocument',
    identifier_prefix: ev_code_prefix,
    symbol_prefix: ev_code_prefix.to_lower(),
    export_packages: 'evince-document-' + ev_api_version,
    extra_args: '-DEVINCE_COMPILATION',
    install: true,
  )
endif

# Sandboxed document helper.  Private: nothing here is installed except
# the helper itself, and nothing is exported from libevdocument.
if enable_sandbox
  libevsandbox = static_library(
    'evsandbox',
    sources: files(
      'ev-sandbox.c',
      'ev-sandbox-document.c',
      'ev-sandbox-marshal.c',
      'ev-sandbox-protocol.c',
      'ev-sandbox-seccomp.c',
    ) + [enum_sources[1], version_header],
    include_directories: top_inc,
    dependencies: deps + [sandbox_gio_unix_dep, seccomp_dep],
    c_args: [
      '-DG_LOG_DOMAIN="EvinceDocument"',
      '-DEV_LIBDIR="@0@"'.format(ev_libdir),
      '-DEV_DATADIR="@0@"'.format(ev_datadir),
      '-DEV_LIBEXECDIR="@0@"'.format(ev_libexecdir),
      '-DEVINCE_COMPILATION',
    ],
    link_with: libevdocument,
    gnu_symbol_visibility: 'hidden',
  )

  libevsandbox_dep = declare_dependency(
    include_directories: libdocument_inc,
    dependencies: [libevdocument_dep, sandbox_gio_unix_dep, seccomp_dep],
    link_with: libevsandbox,
  )

  evince_document_helper = executable(
    'evince-document-helper',
    'evince-document-helper.c',
    include_directories: top_inc,
    dependencies: [libevsandbox_dep, m_dep],
    c_args: [
      '-DG_LOG_DOMAIN="EvinceDocumentHelper"',
      # For the private ev-backend-info.h
      '-DEVINCE_COMPILATION',
    ],
    install: true,
    install_dir: ev_libexecdir,
  )
endif
