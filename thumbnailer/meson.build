input = 'evince.thumbnailer'

# File managers launch the thumbnailer on their own. Leave out PostScript,
# which runs Ghostscript
thumbnailer_mime_types = []
foreach mime_type: evince_mime_types
  if mime_type not in mime_types_list.get('ps') + mime_types_list.get('illustrator')
    thumbnailer_mime_types += mime_type
  endif
endforeach

configure_file(
  input: input + '.in',
  output: input,
  configuration: {'THUMBNAILER_MIME_TYPES': ';'.join(thumbnailer_mime_types)},
  install: true,
  install_dir: join_paths(ev_datadir, 'thumbnailers'),
)

thumbnailer_sources = files(
  'evince-thumbnailer.c',
)

thumbnailer_deps = [
  libevdocument_dep,
]

thumbnailer = executable(
  'evince-thumbnailer',
  sources: thumbnailer_sources,
  include_directories: top_inc,
  dependencies: thumbnailer_deps,
  link_args: common_ldflags,
  install: true,
)
