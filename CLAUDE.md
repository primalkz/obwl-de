# obwl-de — contributor and AI coding guide

minimal GTK4 desktop environment on top of labwc (openbox-on-wayland).
this file is the authoritative style guide for all code in this repo.

---

## build

```sh
meson setup build
ninja -C build

# test in nested session (wayland inside hyprland/gnome/etc.)
./scripts/dev-run.sh --build
```

deps: labwc, gtk4, gtk4-layer-shell, wayland-protocols, gio, glib2,
libpam, polkit, wayland-scanner, meson, ninja.

---

## code style — mandatory

this project is written by a human CS grad. every line should read that way.

### language

- c17 only. no c++. no lambdas (`+[](...){}`). no compound statements
  that only work in c++ mode.
- every file compiles cleanly with `-Wall -Wextra -Wno-unused-parameter`.

### CSS formatting

- `property: value;` — one space after colon, no padding/alignment.
- **never** align colons in a column like this (AI formatting):
  ```css
  /* wrong */
  border:        none;
  box-shadow:    none;
  background:    transparent;
  ```
- **correct**:
  ```css
  border: none;
  box-shadow: none;
  background: transparent;
  ```
- no decorative comment separators like `/* ── section ─── */`.
  use `/* section name */` or just write the property without a comment.

### comments

- only comment things that are genuinely non-obvious.
- **never** comment what the code does — that's what names are for.
- comment the **why** behind a tricky choice, not the what.
- **format**: start with lowercase, no period, no capital first letter.

  ```c
  // correct: no capital, explains the why
  gtk_layer_set_exclusive_zone(win, -1);  // auto-size like waybar

  // wrong: capital letter, explains the what
  // Set the exclusive zone to -1
  gtk_layer_set_exclusive_zone(win, -1);
  ```

- **no em dashes** (`--`, `—`) anywhere in source files.
- no comment blocks longer than 3 lines except file-level headers.

### naming

- functions and variables: `snake_case`.
- types: `CamelCase` for structs/enums declared with typedef.
- macros: `UPPER_CASE`.
- private (file-scope) functions: `static` always. no unnecessary globals.

### memory

- every `g_malloc` / `g_new` has a matching free path.
- every `GVariant *` returned from dbus calls is `g_variant_unref`'d.
- every `GDBusConnection *` from `g_bus_get_sync` is `g_object_unref`'d.
- `GError *err` is cleared (`g_error_free(err); err = NULL;`) after use.

### null safety

- after any `g_dbus_connection_call_sync` check `if (err || !result)` — both.
- never call `g_variant_get` on a result that might be NULL.
- never call `strcmp` with a potentially-NULL first argument.

### GTK4 specifics

- use `G_GNUC_BEGIN_IGNORE_DEPRECATIONS` / `G_GNUC_END_IGNORE_DEPRECATIONS`
  around deprecated GTK3-era calls that still work in 4.22.
- icon pixel sizes: use 16, 22, 24, 32, 48 — never 18 or 20 (miss lookup
  tables in most themes that only ship standard sizes).
- `gtk_image_set_pixel_size(-1)` for automatic sizing.
- `all: unset` on buttons inside the panel to prevent adwaita from
  overriding our colors. buttons with `.flat` class handle their own hover.

### GLib patterns

- use `G_SOURCE_CONTINUE` and `G_SOURCE_REMOVE` — never raw 1/0 in callbacks.
- `g_timeout_add_seconds` for intervals >= 5s; `g_timeout_add` for shorter.
- `g_spawn_command_line_async` for fire-and-forget shell commands.
- never `g_spawn_command_line_sync` in a hot path (poll timer).

### dbus

- every component owns one well-known name matching its app-id.
- `g_application_get_dbus_connection()` — never a second `g_bus_own_name`
  for the same name (causes on_name_acquired to never fire).
- ipc_call() is fire-and-forget. use ipc_call_sync() only when a reply
  is required within a user action (e.g. settings applying a change).

---

## architecture

```
obwl-session          sets env, execs labwc -S obwl-session-children
obwl-session-children supervisor: spawns all daemons, runs autostart
obwl-panel            layer-shell top bar, modular, any edge
obwl-launcher         app search daemon (dbus toggle)
obwl-wallpaper        per-output background layer
obwl-notify           org.freedesktop.Notifications daemon
obwl-osd              volume/brightness on-screen display
obwl-idle             ext-idle-notify-v1 (dim/lock/dpms/suspend)
obwl-lock             ext-session-lock-v1 + PAM
obwl-polkit           polkit agent
obwl-settings         GTK4 preferences app
```

all components talk via dbus session bus. theme/icon/font changes are
broadcast as `SetTheme(s)`, `SetIconTheme(s)`, `SetFont(s)` dbus calls
so every process updates its own `GtkSettings` — writing settings.ini
alone only affects the next startup.

---

## panel CSS

`~/.config/obwl/panel.css` — loaded from disk, no recompile needed.
uses only standard GTK4 color variables (`@theme_bg_color` etc.) so it
adapts to any installed GTK theme. to override: `@define-color` at top.

`all: unset` on `.panel-workspace-button` and `.panel-window-button`
because those need clean state before we paint on top of them.
`.flat` on other buttons — GTK handles hover/color for us.

---

## labwc config

`~/.config/labwc/` — copied from `data/default-config/labwc/` by
`obwl-init-config` on first login.

`data/themes/obwl-dark/openbox-3/themerc` — static fallback.
`~/.local/share/themes/obwl-gtk/openbox-3/` — auto-generated from GTK
theme colors by `generate_labwc_theme()` in settings. always regenerate
after theme changes; uses SVG buttons for close/max/iconify.

labwc keybind modifiers: `W-` (super), `A-` (alt), `S-` (shift),
`C-` (ctrl). case-sensitive. `A-S-Tab` not `A-Shift-Tab`.

---

## things to never do

- never hardcode colors like `#1e1e1e` in C source — use `@theme_*` vars.
- never use `+[](args){body}` (c++ lambda syntax) — this is a C project.
- never use em dashes in source, commit messages, or comments.
- never call `g_dbus_connection_call_sync` inside a `g_timeout_add` callback
  with a blocking timeout > 500ms — it will stall the main loop.
- never use `GTK_STYLE_PROVIDER_PRIORITY_USER` unless absolutely necessary
  to beat adwaita (e.g. the launcher window where listbox forces white).
- never request icon pixel_size=18 or pixel_size=20 — use 16, 22, or 24.
- never add `.flat` and then override the flat button colors — pick one.

---

## launcher styles

configured in `~/.config/obwl/panel.toml` under `[launcher]`:
- `style = "spotlight"` — compact search list (default, like alfred)
- `style = "grid"` — large icon grid (like windows start / gnome apps)
- `icon_size = 48` — icon size in grid mode

---

## mandatory research policy

this is low-level C code touching GTK4 internals, Wayland protocols,
and labwc compositor behaviour. before ANY change, read the actual docs:

- **GTK4**: https://docs.gtk.org/gtk4/ — especially CSS properties
  (GTK4 CSS is a SUBSET of web CSS — `display:`, `cursor:`, `position:`
  and most layout properties DO NOT exist in GTK4 CSS. check before using.)
- **labwc config**: `man labwc-config`, `man labwc-theme`, `man labwc-menu`,
  `man labwc-actions` — always read before changing rc.xml or themerc
- **Wayland protocols**: read the actual .xml in /usr/share/wayland-protocols/
  before touching ext-idle-notify, ext-session-lock, or layer-shell
- **GLib/GObject**: https://docs.gtk.org/glib/ — never guess at API
- **libsfdo**: the library labwc uses for icon/desktop-entry lookup.
  understand how it resolves icon names before claiming icons "don't work"

how to research before coding:
1. `man <topic>` for labwc things
2. WebFetch or WebSearch for GTK4/GLib docs and changelogs
3. read the labwc source in /tmp/labwc-src/src/ when man pages don't answer
4. `find /usr/include/gtk-4.0 -name "*.h" | xargs grep <function>` to verify
   a function actually exists at the right GTK version (4.22.2 here)

**never** write CSS properties that you haven't verified are supported by
GTK4's CSS engine. GTK4 CSS is documented at docs.gtk.org/gtk4/css-properties.html

---

## design review process

every visual change to any component (panel CSS, launcher, settings UI,
notifications, OSD, lock screen, menu) must be reviewed using the
`/frontend-design:frontend-design` skill before committing.

the skill call should:
1. describe what the component looks like NOW and what problem it has
2. state the target aesthetic (minimal system UI, not generic AI output)
3. receive CSS or structural guidance back
4. apply it — no hardcoded colors, use @theme_* variables only

do NOT skip this step. a component that isn't reviewed by the skill
tends to look like a default GTK4 app rather than a cohesive DE.

---

## performance targets

- panel idle RSS: < 20 MB
- launcher idle RSS: < 15 MB (no polling, event-driven)
- session-children: < 5 MB (just supervisor loop + autostart)
- dbus poll interval: network = 15s, volume = 5s, battery = 30s
- no spinlocks. no busy-wait. every poll uses g_timeout_add_seconds.
