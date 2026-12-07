# wifi.c/bluetooth.c are reused verbatim from obwl-control (self-contained
# widgets) so Settings manages networks/devices with the same tested libnm
# and bluez code instead of a second implementation
dep_libnm_req = dependency('libnm', version: '>= 1.30', required: true,
    not_found_message: 'libnm required for the Settings network page')
dep_m = meson.get_compiler('c').find_library('m', required: true)

executable('obwl-settings',
  'main.c',
  'theme-gen.c',
  '../obwl-control/wifi.c',
  '../obwl-control/row-menu.c',
  '../obwl-control/bluetooth.c',
  '../obwl-control/audio.c',
  include_directories: include_directories('../obwl-control'),
  dependencies: [dep_common_base, dep_libnm_req, dep_m],
  install: true,
)
