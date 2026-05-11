#!/bin/sh
# dev-run.sh - run a nested obwl-de session inside your current Wayland session.
# usage:
#   ./scripts/dev-run.sh          - just run (assumes already built)
#   ./scripts/dev-run.sh --build  - rebuild first
#   ./scripts/dev-run.sh --init   - copy default configs then run
#   ./scripts/dev-run.sh --reset  - wipe ~/.config/obwl and ~/.config/labwc, reinit, then run

set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$REPO/build"

if [ "$1" = "--build" ] || [ "$1" = "--rebuild" ]; then
    shift
    if [ ! -d "$BUILD" ]; then
        meson setup "$BUILD"
    fi
    ninja -C "$BUILD"
fi

if [ "$1" = "--reset" ]; then
    echo "Resetting obwl config..."
    rm -rf ~/.config/obwl ~/.config/labwc
fi

if [ "$1" = "--init" ] || [ "$1" = "--reset" ]; then
    OBWL_DATA_DIR="$REPO/data/default-config" \
        "$BUILD/src/obwl-init-config/obwl-init-config"
fi

# put build binaries first so we use our dev versions
export PATH="$BUILD/src/obwl-session:$BUILD/src/obwl-session-children:$BUILD/src/obwl-panel:$BUILD/src/obwl-launcher:$BUILD/src/obwl-wallpaper:$BUILD/src/obwl-notify:$BUILD/src/obwl-osd:$BUILD/src/obwl-idle:$BUILD/src/obwl-lock:$BUILD/src/obwl-polkit:$BUILD/src/obwl-settings:$BUILD/src/obwl-init-config:$PATH"

# create a symlink for obwl-launchctl and obwl-osd-tool in a temp dir since
# they're symlinks in the installed layout but plain binaries in build/
TMPBIN="$(mktemp -d)"
trap 'rm -rf "$TMPBIN"' EXIT
ln -s "$BUILD/src/obwl-launcher/obwl-launcher" "$TMPBIN/obwl-launchctl"
ln -s "$BUILD/src/obwl-osd/obwl-osd"          "$TMPBIN/obwl-osd-tool"
export PATH="$TMPBIN:$PATH"

echo "Starting nested obwl-de session..."
echo "  WLR_BACKENDS=wayland  (nested in your current compositor)"
echo "  GSK_RENDERER=ngl      (GPU acceleration)"
echo "  labwc config: ~/.config/labwc/"
echo ""

exec env \
    WLR_BACKENDS=wayland \
    WLR_NO_HARDWARE_CURSORS=1 \
    GSK_RENDERER=ngl \
    XDG_CURRENT_DESKTOP=obwl:wlroots \
    labwc \
        -C ~/.config/labwc \
        -S "$BUILD/src/obwl-session-children/obwl-session-children" \
        -d 2>&1
