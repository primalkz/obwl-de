#!/bin/sh
# dev-run.sh - launch a nested obwl-de session for testing.
# opens as a window inside your current Wayland compositor.
#
# usage:
#   ./scripts/dev-run.sh            run (assumes already built)
#   ./scripts/dev-run.sh --build    rebuild first, then run
#   ./scripts/dev-run.sh --reset    wipe and reinstall default configs, then run

set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$REPO/build"
LOG="$REPO/dev-session.log"

# kill any leftover obwl processes from a previous session
obwl_kill() {
    pkill -f "obwl-wallpaper|obwl-panel|obwl-launcher|obwl-notify|obwl-osd|obwl-idle|obwl-polkit|obwl-lock" 2>/dev/null || true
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

if [ "$1" = "--init" ] || [ "$1" = "--reset" ]; then
    OBWL_DATA_DIR="$REPO/data/default-config" \
        "$BUILD/src/obwl-init-config/obwl-init-config"
fi

# always kill leftovers before starting a new session
obwl_kill

# build binaries path - every component in a single PATH prefix list
BINPATH="\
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
ln -sf "$BUILD/src/obwl-control/obwl-control" "$TMPBIN/obwl-control-toggle"
BINPATH="$TMPBIN:$BINPATH"

echo "starting nested session  (log -> $LOG)"
echo "right-click root for menu  |  Super+Space = launcher  |  W-q = close window"
echo ""

# run labwc:
#   -C  use our installed labwc config
#   -S  start obwl-session-children as the DE session (labwc exits when it does)
#   -d  debug logging -> log file (don't flood the terminal)
#
# PATH is passed explicitly so labwc, autostart, and session-children all
# inherit the build binary dirs.
exec env \
    PATH="$BINPATH" \
    WLR_BACKENDS=wayland \
    WLR_NO_HARDWARE_CURSORS=1 \
    GSK_RENDERER=gl \
    GDK_BACKEND=wayland \
    XDG_CURRENT_DESKTOP="obwl:wlroots" \
    XDG_SESSION_TYPE=wayland \
    labwc \
        -C ~/.config/labwc \
        -S "$BUILD/src/obwl-session-children/obwl-session-children" \
        -d >"$LOG" 2>&1
