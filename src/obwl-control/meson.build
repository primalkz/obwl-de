dep_libnm = dependency('libnm', version: '>= 1.30', required: true,
    not_found_message: 'libnm required for obwl-control (sudo pacman -S networkmanager)')
dep_m = meson.get_compiler('c').find_library('m', required: true)

executable('obwl-control',
    'main.c',
    'wifi.c',
    'row-menu.c',
    'bluetooth.c',
    'audio.c',
    'mpris.c',
    '../obwl-settings/theme-gen.c',
    dependencies: [dep_common, dep_libnm, dep_m],
    install: true,
)

# obwl-control-toggle is a symlink - argv[1]="toggle" hides/shows
install_symlink('obwl-control-toggle',
    pointing_to: 'obwl-control',
    install_dir: get_option('bindir'),
)
