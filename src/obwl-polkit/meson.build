if dep_polkit_agent.found() and dep_polkit_gobject.found()
  executable('obwl-polkit',
    'main.c',
    dependencies: [dep_common, dep_polkit_agent, dep_polkit_gobject],
    install: true,
  )
endif
