dep_m = meson.get_compiler('c').find_library('m', required: true)

executable('obwl-wallpaper',
  'main.c',
  '../obwl-desktop/main.c', '../obwl-desktop/desktop-menu.c',
  c_args: '-DOBWL_WALLPAPER_HOST',
  dependencies: [dep_common, dep_m],
  install: true,
)
