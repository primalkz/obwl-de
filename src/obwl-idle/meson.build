# generate wayland client bindings for ext-idle-notify-v1
idle_proto_xml = wayland_protocols_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml'

idle_proto_h = custom_target('ext-idle-notify-v1-header',
  input: idle_proto_xml,
  output: 'ext-idle-notify-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)

idle_proto_c = custom_target('ext-idle-notify-v1-source',
  input: idle_proto_xml,
  output: 'ext-idle-notify-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

executable('obwl-idle',
  'main.c',
  idle_proto_h,
  idle_proto_c,
  dependencies: [dep_common, dep_wayland_client],
  install: true,
)
