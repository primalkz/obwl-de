dep_m = meson.get_compiler('c').find_library('m', required: true)

executable('obwl-osd',
  'main.c',
  dependencies: [dep_common, dep_m],
  install: true,
)

install_symlink('obwl-osd-tool',
  pointing_to: 'obwl-osd',
  install_dir: get_option('bindir'),
)
