#include "module.h"
#include <string.h>

extern const ObwlModule module_clock;
extern const ObwlModule module_window_list;
extern const ObwlModule module_tray;
extern const ObwlModule module_workspaces;
extern const ObwlModule module_launcher_button;
extern const ObwlModule module_menu_button;
extern const ObwlModule module_active_app;
extern const ObwlModule module_battery;
extern const ObwlModule module_volume;
extern const ObwlModule module_network;
extern const ObwlModule module_quick_settings;
extern const ObwlModule module_taskbar;

const ObwlModule *obwl_modules[] = {
    &module_clock,
    &module_window_list,
    &module_tray,
    &module_workspaces,
    &module_launcher_button,
    &module_menu_button,
    &module_active_app,
    &module_battery,
    &module_volume,
    &module_network,
    &module_quick_settings,
    &module_taskbar,
    NULL,
};

const ObwlModule *module_find(const char *name) {
    for (int i = 0; obwl_modules[i]; i++) {
        if (strcmp(obwl_modules[i]->name, name) == 0)
            return obwl_modules[i];
    }
    return NULL;
}
