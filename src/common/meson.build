# base common lib - no gtk4-layer-shell dependency
# used by session, session-children, settings
base_src = files(
  'log.c',
  'config.c',
  'ipc.c',
  'style.c',
)

lib_common_base = static_library('obwl-common-base',
  base_src,
  dependencies: [dep_gtk4, dep_gio, dep_gio_unix, dep_tomlc99],
  include_directories: include_directories('..'),
  install: false,
)

dep_common_base = declare_dependency(
  link_with: lib_common_base,
  dependencies: [dep_gtk4, dep_gio, dep_gio_unix, dep_tomlc99],
  include_directories: include_directories('..'),
)

# full common lib - includes layer.c which needs gtk4-layer-shell
# only built when layer-shell is available
if dep_layer_shell.found()
  lib_common = static_library('obwl-common',
    base_src + files('layer.c'),
    dependencies: [dep_gtk4, dep_layer_shell, dep_gio, dep_gio_unix, dep_tomlc99],
    include_directories: include_directories('..'),
    install: false,
  )

  dep_common = declare_dependency(
    link_with: lib_common,
    dependencies: [dep_gtk4, dep_layer_shell, dep_gio, dep_gio_unix, dep_tomlc99],
    include_directories: include_directories('..'),
  )
else
  # fallback so the meson variable exists but points to base
  dep_common = dep_common_base
endif
