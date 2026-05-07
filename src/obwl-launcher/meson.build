executable('obwl-launcher',
  'main.c',
  'apps.c',
  dependencies: [dep_common],
  install: true,
)

# obwl-launchctl is just a symlink to the launcher binary -
# argv[1] determines the mode (toggle/show/hide)
install_symlink('obwl-launchctl',
  pointing_to: 'obwl-launcher',
  install_dir: get_option('bindir'),
)
