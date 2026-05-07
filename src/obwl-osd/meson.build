executable('obwl-osd',
  'main.c',
  dependencies: [dep_common],
  install: true,
)

install_symlink('obwl-osd-tool',
  pointing_to: 'obwl-osd',
  install_dir: get_option('bindir'),
)
