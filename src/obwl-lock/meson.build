lock_proto_xml = wayland_protocols_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml'

lock_proto_h = custom_target('ext-session-lock-v1-header',
  input: lock_proto_xml,
  output: 'ext-session-lock-v1-client-protocol.h',
  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)

lock_proto_c = custom_target('ext-session-lock-v1-source',
  input: lock_proto_xml,
  output: 'ext-session-lock-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

cc_pam = meson.get_compiler('c')
dep_pam = cc_pam.find_library('pam', required: true)

executable('obwl-lock',
  'main.c',
  'pam.c',
  lock_proto_h,
  lock_proto_c,
  dependencies: [dep_common, dep_wayland_client, dep_pam],
  install: true,
)
