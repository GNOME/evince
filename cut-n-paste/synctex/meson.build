sources = files(
  'synctex_parser.c',
  'synctex_parser_utils.c',
)

# GCC 15 with -fsanitize reports a null format string in the vfprintf ()
# inlined into _synctex_log (), which no caller can pass
synctex_cflags = cc.get_supported_arguments('-Wno-error=format-overflow')

libsynctex = static_library(
  'synctex',
  sources: sources,
  include_directories: top_inc,
  c_args: ['-DSYNCTEX_VERBOSE=0'] + synctex_cflags,
)

# for PathFindExtension
if host_machine.system() == 'windows'
  shlwapi = cc.find_library('shlwapi')
else
  shlwapi = []
endif

synctex_dep = declare_dependency(
  include_directories: include_directories('.'),
  dependencies: shlwapi,
  link_with: libsynctex,
)
