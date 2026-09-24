cc_pam = meson.get_compiler('c')
dep_pam = cc_pam.find_library('pam', required: true)

executable('obwl-lock',
  'main.c',
  'pam.c',
  dependencies: [dep_common, dep_pam],
  install: true,
)
