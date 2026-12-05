data_dir = get_option('prefix') / get_option('datadir') / 'obwl' / 'default-config'

executable('obwl-init-config',
  'main.c',
  c_args: ['-DOBWL_DATA_DIR_DEFAULT="' + data_dir + '"'],
  install: true,
)
