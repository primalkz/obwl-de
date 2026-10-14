wayland_scanner = find_program('wayland-scanner')

wlr_ftl_xml = meson.project_source_root() / 'protocols' / 'wlr-foreign-toplevel-management-unstable-v1.xml'

wlr_ftl_h = custom_target('wlr-foreign-toplevel-management-client-header',
    input  : wlr_ftl_xml,
    output : 'wlr-foreign-toplevel-management-unstable-v1-client-protocol.h',
    command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)

wlr_ftl_c = custom_target('wlr-foreign-toplevel-management-client-code',
    input  : wlr_ftl_xml,
    output : 'wlr-foreign-toplevel-management-unstable-v1-protocol.c',
    command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

executable('obwl-switcher',
    ['main.c', wlr_ftl_h, wlr_ftl_c, ws_proto_h, ws_proto_c],
    dependencies: [dep_common, dep_wayland_client],
    install: true,
)

install_symlink('obwl-switcher-toggle',
    pointing_to: 'obwl-switcher',
    install_dir: get_option('bindir'),
)
