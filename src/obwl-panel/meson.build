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
)

executable('obwl-panel',
  panel_src,
  dependencies: [dep_common],
  install: true,
)
