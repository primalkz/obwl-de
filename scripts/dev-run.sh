#!/bin/sh
# dev-run.sh - launch a nested obwl-de session for testing.
# opens as a window inside your current Wayland compositor.
#
# usage:
#   ./scripts/dev-run.sh            run (nested if in a session, else on the VT)
#   ./scripts/dev-run.sh --build    rebuild first, then run
#   ./scripts/dev-run.sh --tty      force a real DRM session on the current VT
#   ./scripts/dev-run.sh --reset    wipe and reinstall default configs, then run
#
# from a bare TTY (no WAYLAND_DISPLAY/DISPLAY) it auto-selects --tty and drives
# all connected displays via the wlroots DRM backend.

set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$REPO/build"
# patched labwc from packaging/build-labwc.sh when present
LABWC="$BUILD/labwc"
[ -x "$LABWC" ] || LABWC=labwc
LOG="$REPO/dev-session.log"

# kill any leftover obwl processes from a previous session
obwl_kill() {
    pkill -f "obwl-" 2>/dev/null || true
    sleep 0.3
}

if [ "$1" = "--kill" ]; then
    echo "killing leftover obwl processes..."
    obwl_kill
    exit 0
fi

if [ "$1" = "--build" ]; then
    shift
    [ ! -d "$BUILD" ] && meson setup "$BUILD"
    ninja -C "$BUILD"
fi

if [ "$1" = "--reset" ]; then
    echo "resetting obwl configs..."
    rm -rf ~/.config/obwl ~/.config/labwc
fi

# tty mode runs a real session on the current VT via the wlroots DRM backend
# (handles every connected display). nested mode runs inside an existing
# wayland/x session. auto-detect a bare VT, or force with --tty.
TTY_MODE=0
for a in "$@"; do [ "$a" = "--tty" ] && TTY_MODE=1; done
if [ -z "$WAYLAND_DISPLAY" ] && [ -z "$DISPLAY" ]; then TTY_MODE=1; fi

if [ "$1" = "--init" ] || [ "$1" = "--reset" ]; then
    OBWL_DATA_DIR="$REPO/data/default-config" \
        "$BUILD/src/obwl-init-config/obwl-init-config"
fi

# first run on a fresh machine has no config yet; labwc -C would fail
if [ ! -d "$HOME/.config/labwc" ]; then
    echo "no labwc config found, installing defaults..."
    OBWL_DATA_DIR="$REPO/data/default-config" \
        "$BUILD/src/obwl-init-config/obwl-init-config"
fi

# always kill leftovers before starting a new session
obwl_kill

# build binaries path - every component in a single PATH prefix list
BINPATH="\
$REPO/scripts:\
$BUILD/src/obwl-panel:\
$BUILD/src/obwl-wallpaper:\
$BUILD/src/obwl-launcher:\
$BUILD/src/obwl-notify:\
$BUILD/src/obwl-osd:\
$BUILD/src/obwl-idle:\
$BUILD/src/obwl-lock:\
$BUILD/src/obwl-polkit:\
$BUILD/src/obwl-settings:\
$BUILD/src/obwl-control:\
$BUILD/src/obwl-switcher:\
$BUILD/src/obwl-cal:\
$BUILD/src/obwl-desktop:\
$BUILD/src/obwl-shell:\
$BUILD:\
$BUILD/src/obwl-init-config:\
$BUILD/src/obwl-session-children:\
$BUILD/src/obwl-session:\
$PATH"

# obwl-launchctl and obwl-osd-tool are installed as symlinks; in dev we
# put them in a temp dir
TMPBIN="$(mktemp -d)"
trap 'rm -rf "$TMPBIN"' EXIT
ln -sf "$BUILD/src/obwl-launcher/obwl-launcher" "$TMPBIN/obwl-launchctl"
ln -sf "$BUILD/src/obwl-osd/obwl-osd"           "$TMPBIN/obwl-osd-tool"
ln -sf "$BUILD/src/obwl-control/obwl-control"   "$TMPBIN/obwl-control-toggle"
ln -sf "$BUILD/src/obwl-switcher/obwl-switcher" "$TMPBIN/obwl-switcher-toggle"
ln -sf "$BUILD/src/obwl-cal/obwl-cal"         "$TMPBIN/obwl-cal-toggle"
BINPATH="$TMPBIN:$BINPATH"

# PATH is passed explicitly so labwc, autostart, and session-children all
# inherit the build binary dirs. SESSION points at the DE supervisor.
SESSION="$BUILD/src/obwl-session-children/obwl-session-children"

if [ "$TTY_MODE" = "1" ]; then
    echo "starting obwl-de on this VT via the DRM backend (all connected displays)"
    echo "Super+Space = launcher  |  W-q = close window  |  Ctrl-Alt-F<n> = switch VT"
    echo ""
    # no WLR_BACKENDS: wlroots auto-selects DRM+libinput on a real VT and
    # enumerates every connected output. hardware cursors are fine on drm.
    # not exec'd so tee can mirror labwc output to the VT and the log.
    env \
        PATH="$BINPATH" \
        GSK_RENDERER=gl \
        GDK_BACKEND=wayland \
        XDG_CURRENT_DESKTOP="obwl:wlroots" \
    XDG_DATA_DIRS="$REPO/data:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
        XDG_SESSION_TYPE=wayland \
        "$LABWC" \
            -C ~/.config/labwc \
            -S "$SESSION" \
            -d 2>&1 | tee "$LOG"
    exit 0
fi

echo "starting nested session  (log -> $LOG)"
echo "right-click root for menu  |  Super+Space = launcher  |  W-q = close window"
echo ""

# run labwc:
#   -C  use our installed labwc config
#   -S  start obwl-session-children as the DE session (labwc exits when it does)
#   -d  debug logging -> log file (don't flood the terminal)
#
# WLR_BACKENDS=wayland forces the nested backend inside the host compositor.
exec env \
    PATH="$BINPATH" \
    WLR_BACKENDS=wayland \
    WLR_NO_HARDWARE_CURSORS=1 \
    GSK_RENDERER=gl \
    GDK_BACKEND=wayland \
    XDG_CURRENT_DESKTOP="obwl:wlroots" \
    XDG_DATA_DIRS="$REPO/data:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
    XDG_SESSION_TYPE=wayland \
    "$LABWC" \
        -C ~/.config/labwc \
        -S "$SESSION" \
        -d >"$LOG" 2>&1
