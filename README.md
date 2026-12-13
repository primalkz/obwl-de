# obwl-de

A minimal GTK4 floating desktop environment built on [labwc](https://github.com/labwc/labwc).

labwc is wlroots-based, reads standard `rc.xml`/`menu.xml` config, and handles floating windows and server-side decorations. obwl-de provides the shell on top.

## Components

| Binary | What it does |
|--------|--------------|
| `obwl-session` | Session entry point - sets up env, execs `labwc -S` |
| `obwl-session-children` | Supervisor - starts/restarts all daemons, runs autostart |
| `obwl-panel` | Modular panel: mac/windows/custom styles, docks to any edge |
| `obwl-launcher` | App launcher (`Super+Space`) with fuzzy search |
| `obwl-wallpaper` | Per-output wallpaper daemon |
| `obwl-notify` | Notification daemon (`org.freedesktop.Notifications`) |
| `obwl-osd` | Volume/brightness OSD |
| `obwl-idle` | Idle daemon: dim -> lock -> DPMS off -> suspend |
| `obwl-lock` | Screen locker with PAM auth |
| `obwl-polkit` | Polkit authentication agent |
| `obwl-settings` | Settings GUI |

## Dependencies

**Build:**
```
meson ninja gcc pkg-config wayland-scanner
```

**Required runtime (Arch):**
```
sudo pacman -S labwc gtk4 gtk4-layer-shell wayland wayland-protocols \
    pipewire wireplumber networkmanager polkit pam glib2 pango cairo \
    inter-font noto-fonts-emoji
```

**Optional but expected:**
```
sudo pacman -S grim slurp wl-clipboard wlopm brightnessctl foot power-profiles-daemon
```

`gtk4-layer-shell` is required - install it before building:
```
sudo pacman -S gtk4-layer-shell
```

## Building

```sh
make
sudo make install
```

Use `make PREFIX=/usr` for a different prefix and `sudo make uninstall` to remove it.
The Makefile wraps meson, so `meson setup build && ninja -C build` works too.

## Testing without installing

Run a nested session inside your current Wayland compositor:
```sh
./scripts/dev-run.sh --build
```

This uses `WLR_BACKENDS=wayland` to run labwc nested inside your existing session.

## First login

1. Install and enable a greeter (greetd, SDDM, ly, etc.)
2. `sudo make install` adds the session to `/usr/share/wayland-sessions/`
3. Select `obwl` in your greeter

## Configuration

Config lives in `~/.config/obwl/`. Copy defaults from:
```
/usr/share/obwl/default-config/
```

Key files:
- `~/.config/obwl/panel.toml` - panel position, layout preset, module options
- `~/.config/obwl/theme.toml` - colours and fonts
- `~/.config/labwc/rc.xml` - WM keybinds, window rules, labwc theme
- `~/.config/labwc/environment` - session env overrides

## Fonts

obwl ships `data/default-config/fontconfig/99-obwl-rendering.conf` for LCD subpixel
anti-aliasing with light hinting (close to macOS font rendering on Linux without
patching freetype).

Install it:
```sh
mkdir -p ~/.config/fontconfig/conf.d
cp /usr/share/obwl/default-config/fontconfig/99-obwl-rendering.conf \
   ~/.config/fontconfig/conf.d/
fc-cache -f
```

Recommended fonts:
- **UI:** `inter-font` (AUR) or Inter from rsms.me
- **Mono:** `ttf-jetbrains-mono-nerd`
- **Emoji:** `noto-fonts-emoji`

## GPU acceleration

The session sets `GSK_RENDERER=ngl` for GTK4 components. NGL is GTK4's OpenGL
renderer that keeps glyph caches and UI elements on the GPU.

labwc uses wlroots, which defaults to GLES2. To try Vulkan:
```sh
# in ~/.config/labwc/environment:
WLR_RENDERER=vulkan
```

Verify both:
```sh
GSK_DEBUG=renderer obwl-panel 2>&1 | grep -i renderer
```

## Wallpaper

```sh
obwl-wallpaper --set /path/to/image.jpg fill
# modes: fill fit center tile
```

Or set it from Settings (Appearance).

## Panel layout

Two built-in presets in `panel.toml`:

**Mac:**
```
[menu-button] [active-app] ... [clock] ... [tray] [battery] [volume] [network]
```

**Windows:**
```
[start] [window-list] ..................... [tray] [clock] [battery] [volume]
```

Change it in Settings > Panel > Layout, or edit `preset = "mac"` in `panel.toml`.
The panel picks up changes and reloads live.

Move it to any edge with `edge = "top|bottom|left|right"`.

## Architecture

Components talk over the session D-Bus:
- `org.obwl.Panel` - `Reload()`, `SetTheme(name)`
- `org.obwl.Launcher` - `Toggle()`, `Show()`, `Hide()`
- `org.obwl.Wallpaper` - `Set(path, mode)`, `GetImage()`
- `org.obwl.Osd` - `Show(icon, value)`
- `org.freedesktop.Notifications` - standard desktop notifications

labwc config lives in `~/.config/labwc/`. Keybind and theme changes in Settings
write to both `~/.config/obwl/` (TOML) and `~/.config/labwc/rc.xml`, then run
`labwc -r` to apply them live.
