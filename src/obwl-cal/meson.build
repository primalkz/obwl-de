executable('obwl-cal',
    'main.c',
    dependencies: [dep_common],
    install: true,
)

install_symlink('obwl-cal-toggle',
    pointing_to: 'obwl-cal',
    install_dir: get_option('bindir'),
)
