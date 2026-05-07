# tomlc99 - MIT licensed TOML parser by cktan
# we just build it as a static lib and link everything against it

lib_tomlc99 = static_library('tomlc99',
  'toml.c',
  c_args: ['-Wno-discarded-qualifiers'],  # vendored code, not our problem
  install: false,
)

dep_tomlc99 = declare_dependency(
  link_with: lib_tomlc99,
  include_directories: include_directories('.'),
)
