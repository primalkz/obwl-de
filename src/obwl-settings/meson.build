# wifi.c/bluetooth.c are reused verbatim from obwl-control (self-contained
# widgets) so Settings manages networks/devices with the same tested libnm
# and bluez code instead of a second implementation
dep_libnm_req = dependency('libnm', version: '>= 1.30', required: true,
    not_found_message: 'libnm required for the Settings network page')
dep_m = meson.get_compiler('c').find_library('m', required: true)

wlr_om_xml = meson.project_source_root() / 'protocols' / 'wlr-output-management-unstable-v1.xml'
wlr_om_h = custom_target('wlr-output-management-client-header',
  input  : wlr_om_xml,
  output : 'wlr-output-management-unstable-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
wlr_om_c = custom_target('wlr-output-management-client-code',
  input  : wlr_om_xml,
  output : 'wlr-output-management-unstable-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

executable('obwl-settings',
  'main.c',
  'theme-gen.c',
  'displays.c',
  wlr_om_h,
  wlr_om_c,
  '../obwl-control/wifi.c',
  '../obwl-control/row-menu.c',
  '../obwl-control/bluetooth.c',
  '../obwl-control/audio.c',
  include_directories: include_directories('../obwl-control'),
  dependencies: [dep_common_base, dep_libnm_req, dep_m, dep_wayland_client],
  install: true,
)
