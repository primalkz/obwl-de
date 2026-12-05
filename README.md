# obwl-de

A minimal GTK4 floating desktop environment built on [labwc](https://github.com/labwc/labwc).

labwc is Openbox on Wayland - wlroots-based, reads standard `rc.xml`/`menu.xml` config,
floating window manager, server-side decorations. obwl-de is the shell on top of it.

## Components

| Binary | What it does |
|--------|-------------|
| `obwl-session` | Session entry point - sets up env, execs `labwc -S` |
| `obwl-session-children` | Supervisor - spawns/respawns all daemons, runs autostart |
| `obwl-panel` | Modular panel: mac/windows/custom layout, movable to any edge |
| `obwl-launcher` | App launcher (Super+Space) with fuzzy search |
| `obwl-wallpaper` | Wallpaper daemon, per-output |
| `obwl-notify` | Notification daemon (org.freedesktop.Notifications) |
| `obwl-osd` | Volume/brightness on-screen display |
| `obwl-idle` | Idle daemon: dim -> lock -> display off -> suspend |
| `obwl-lock` | Lock screen with PAM auth |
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
    pipewire wireplumber networkmanager polkit libpam glib2 pango cairo \
    inter-font noto-fonts-emoji
```

**Optional but expected:**
```
sudo pacman -S grim slurp wl-clipboard wlopm wlr-randr brightnessctl foot power-profiles-daemon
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
The Makefile just wraps meson, so `meson setup build && ninja -C build` still works.

## Testing without installing

Run a nested session inside your current Wayland compositor:
```sh
./scripts/dev-run.sh --build
```

This uses `WLR_BACKENDS=wayland` to nest labwc inside your existing session.

## First login

1. Install and enable your greeter (greetd, SDDM, ly, etc.)
2. `sudo make install` adds the session to `/usr/share/wayland-sessions/`
3. Select "obwl" from the greeter's session picker

## Configuration

Config lives in `~/.config/obwl/`. Copy defaults from:
```
/usr/share/obwl/default-config/
```

Key files:
- `~/.config/obwl/panel.toml` - panel position, layout preset, module options
- `~/.config/obwl/theme.toml` - color tokens, fonts
- `~/.config/labwc/rc.xml` - WM keybinds, window rules, theme name
- `~/.config/labwc/environment` - session env overrides

## Font rendering

obwl ships a fontconfig snippet at `data/default-config/fontconfig/99-obwl-rendering.conf`
that enables LCD subpixel antialiasing with light hinting (the closest you can get to
macOS rendering on Linux without patching freetype).

Install it:
```sh
mkdir -p ~/.config/fontconfig/conf.d
cp /usr/share/obwl/default-config/fontconfig/99-obwl-rendering.conf \
   ~/.config/fontconfig/conf.d/
fc-cache -f
```

Recommended fonts for the best rendering:
- **UI:** `inter-font` (AUR) or Inter from rsms.me
- **Mono:** `ttf-jetbrains-mono-nerd` 
- **Emoji:** `noto-fonts-emoji`

## GPU acceleration

The session sets `GSK_RENDERER=ngl` for all GTK4 components. NGL is GTK4's
OpenGL renderer that keeps glyph caches and UI elements on the GPU.

labwc uses wlroots which picks GLES2 by default. To try Vulkan:
```sh
# in ~/.config/labwc/environment:
WLR_RENDERER=vulkan
```

Verify both are working:
```sh
GSK_DEBUG=renderer obwl-panel 2>&1 | grep -i renderer
```

## Wallpaper

```sh
obwl-wallpaper --set /path/to/image.jpg fill
# modes: fill fit center tile
```

Or use the Settings app (Appearance page).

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

Switch via Settings > Panel > Layout, or edit `preset = "mac"` in `panel.toml`.
The panel reads the change and reloads without restarting.

Move to any edge with `edge = "top|bottom|left|right"`.

## Architecture notes

All components talk via DBus session bus. Component names:
- `org.obwl.Panel` - Reload()
- `org.obwl.Launcher` - Toggle(), Show(), Hide()
- `org.obwl.Wallpaper` - Set(path, mode), GetImage()
- `org.obwl.Osd` - Show(icon, value)
- `org.freedesktop.Notifications` - standard spec

labwc configuration is in `~/.config/labwc/`. All changes to keybinds/theme
in the Settings app write to both `~/.config/obwl/` (human-readable TOML)
and `~/.config/labwc/rc.xml`, then call `labwc -r` to apply live.
