project('obwl-de', 'c',
  version: '0.1.0',
  license: 'GPL-2.0-or-later',
  default_options: [
    'c_std=c17',
    'warning_level=2',
    'buildtype=debugoptimized',
  ],
)

cc = meson.get_compiler('c')

# shared flags for all components
add_project_arguments([
  '-D_GNU_SOURCE',
  '-DOBWL_VERSION="' + meson.project_version() + '"',
], language: 'c')

# suppress a couple of warnings we don't care about in vendored code
add_project_arguments([
  '-Wno-unused-parameter',
  '-Wno-missing-field-initializers',
], language: 'c')

# required deps - build fails without these
dep_gtk4   = dependency('gtk4', version: '>= 4.10')
dep_wayland_client = dependency('wayland-client')
dep_wayland_protocols = dependency('wayland-protocols')
dep_xkbcommon = dependency('xkbcommon')
dep_gio    = dependency('gio-2.0')
dep_gio_unix = dependency('gio-unix-2.0')

# gtk4-layer-shell - panels/notifications/launcher live here
# required: get_option('layer_shell') allows building without it for CI/testing
dep_layer_shell = dependency('gtk4-layer-shell-0',
  version: '>= 1.0',
  required: get_option('layer_shell'),
)
if not dep_layer_shell.found()
  warning('gtk4-layer-shell not found - install with: sudo pacman -S gtk4-layer-shell')
  warning('Panel, launcher, wallpaper, notify, osd, idle, and lock will NOT be built')
endif

# optional but expected at runtime
dep_libnm  = dependency('libnm',  required: false)  # network applet
dep_libpulse = dependency('libpulse', required: false)  # volume applet
dep_polkit_agent = dependency('polkit-agent-1', required: get_option('polkit'))
dep_polkit_gobject = dependency('polkit-gobject-1', required: get_option('polkit'))

# wayland protocol scanner - generates C from .xml
wayland_scanner = find_program('wayland-scanner')
wayland_protocols_dir = dep_wayland_protocols.get_variable('pkgdatadir')

# helper to generate protocol bindings
# usage: wl_proto('ext-idle-notify', 'staging/ext-idle-notify/ext-idle-notify-v1.xml')
# returns [client_header, client_source]
proto_dir = meson.current_source_dir() / 'src' / 'proto'

subdir('third_party/tomlc99')
subdir('src/common')
subdir('src/obwl-init-config')
subdir('src/obwl-session')
subdir('src/obwl-session-children')
subdir('src/obwl-settings')  # no layer-shell needed

# these all need gtk4-layer-shell
if dep_layer_shell.found()
  subdir('src/obwl-wallpaper')
  subdir('src/obwl-panel')
  subdir('src/obwl-launcher')
  subdir('src/obwl-notify')
  subdir('src/obwl-osd')
  subdir('src/obwl-idle')
  subdir('src/obwl-lock')
  subdir('src/obwl-polkit')
  subdir('src/obwl-control')
  subdir('src/obwl-switcher')
  subdir('src/obwl-cal')
  subdir('src/obwl-desktop')
  subdir('src/obwl-shell')

  # vendored labwc-menu-generator, used as a labwc pipemenu so the root
  # menu gets an always-fresh Applications submenu with zero daemons
  executable('obwl-menu-gen',
    files('labwc-menu-gen/main.c',
          'labwc-menu-gen/desktop.c',
          'labwc-menu-gen/ignore.c'),
    dependencies: [dependency('glib-2.0')],
    install: true,
  )
endif

# install data files
install_data(
  'data/default-config/labwc/rc.xml',
  'data/default-config/labwc/menu.xml',
  'data/default-config/labwc/autostart',
  'data/default-config/labwc/environment',
  install_dir: get_option('datadir') / 'obwl/default-config/labwc',
)
install_data(
  'data/default-config/obwl/panel.toml',
  'data/default-config/obwl/panel.css',
  'data/default-config/obwl/theme.toml',
  'data/default-config/obwl/keybinds.toml',
  'data/default-config/obwl/idle.toml',
  'data/default-config/obwl/gtk-settings.ini',
  'data/default-config/obwl/desktop.toml',
  'data/default-config/obwl/control.toml',
  install_dir: get_option('datadir') / 'obwl/default-config/obwl',
)
install_data(
  'data/default-config/fontconfig/99-obwl-rendering.conf',
  install_dir: get_option('datadir') / 'obwl/default-config/fontconfig',
)
install_subdir('data/themes', install_dir: get_option('datadir'))
install_subdir('data/icons', install_dir: get_option('datadir'))
install_data('scripts/obwl-snip', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
install_data('data/applications/org.obwl.Settings.desktop',
  install_dir: get_option('datadir') / 'applications')
dbus_cfg = {'BINDIR': get_option('prefix') / get_option('bindir')}
foreach s : ['org.obwl.Panel.service', 'org.obwl.Launcher.service',
             'org.obwl.Wallpaper.service', 'org.obwl.Notify.service']
  configure_file(
    input: 'data/dbus/' + s + '.in',
    output: s,
    configuration: dbus_cfg,
    install_dir: get_option('datadir') / 'dbus-1/services',
  )
endforeach
# display managers only scan /usr/share so the session lands there whatever the prefix
configure_file(
  input: 'packaging/obwl.desktop.in',
  output: 'obwl.desktop',
  configuration: dbus_cfg,
  install_dir: '/usr/share/wayland-sessions',
)
