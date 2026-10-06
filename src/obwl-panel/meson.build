# same protocol the switcher uses; ext-foreign-toplevel-list has no activate
# request so the taskbar could never focus windows through it
taskbar_proto_xml = meson.project_source_root() / 'protocols' / 'wlr-foreign-toplevel-management-unstable-v1.xml'

taskbar_proto_h = custom_target('wlr-foreign-toplevel-panel-header',
  input: taskbar_proto_xml,
  output: 'wlr-foreign-toplevel-management-unstable-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)

taskbar_proto_c = custom_target('wlr-foreign-toplevel-panel-source',
  input: taskbar_proto_xml,
  output: 'wlr-foreign-toplevel-management-unstable-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

ws_proto_xml = wayland_protocols_dir / 'staging/ext-workspace/ext-workspace-v1.xml'

ws_proto_h = custom_target('ext-workspace-panel-header',
  input: ws_proto_xml,
  output: 'ext-workspace-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)

ws_proto_c = custom_target('ext-workspace-panel-source',
  input: ws_proto_xml,
  output: 'ext-workspace-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

panel_src = files(
  'main.c',
  'panel-window.c',
  'module.c',
  'sni-watcher.c',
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
  ws_proto_h,
  ws_proto_c,
  dependencies: [dep_common, dep_m, dep_wayland_client],
  install: true,
)
