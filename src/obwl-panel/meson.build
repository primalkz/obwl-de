taskbar_proto_xml = wayland_protocols_dir / 'staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml'

taskbar_proto_h = custom_target('ext-foreign-toplevel-list-v1-panel-header',
  input: taskbar_proto_xml,
  output: 'ext-foreign-toplevel-list-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)

taskbar_proto_c = custom_target('ext-foreign-toplevel-list-v1-panel-source',
  input: taskbar_proto_xml,
  output: 'ext-foreign-toplevel-list-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

panel_src = files(
  'main.c',
  'panel-window.c',
  'module.c',
  'modules/clock.c',
  'modules/window-list.c',
  'modules/tray.c',
  'modules/workspaces.c',
  'modules/launcher-button.c',
  'modules/menu-button.c',
  'modules/active-app.c',
  'modules/battery.c',
  'modules/volume.c',
  'modules/network.c',
  'modules/quick-settings.c',
  'modules/taskbar.c',
)

dep_m = meson.get_compiler('c').find_library('m', required: true)

executable('obwl-panel',
  panel_src,
  taskbar_proto_h,
  taskbar_proto_c,
  dependencies: [dep_common, dep_m, dep_wayland_client],
  install: true,
)
