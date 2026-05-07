#!/bin/sh
# dev-run.sh - run a nested obwl-de session for testing
# works inside an existing Wayland session (GNOME, KDE, another labwc, etc.)
# usage: ./scripts/dev-run.sh [--build]

set -e

if [ "$1" = "--build" ]; then
    if [ ! -d build ]; then
        meson setup build
    fi
    ninja -C build
fi

BUILDDIR="$(dirname "$0")/../build"
export PATH="$BUILDDIR:$PATH"

# run labwc in nested wayland mode
# WLR_BACKENDS=wayland tells wlroots to use the existing wayland session as backend
# WLR_NO_HARDWARE_CURSORS=1 avoids cursor issues in nested mode
exec env \
    WLR_BACKENDS=wayland \
    WLR_NO_HARDWARE_CURSORS=1 \
    GSK_RENDERER=ngl \
    labwc -C "$(dirname "$0")/../data/default-config/labwc" \
          -S "$(dirname "$0")/../build/obwl-session-children" \
          -d
