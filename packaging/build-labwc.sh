#!/bin/sh
# build the installed labwc version with obwl's patches into build/labwc
set -e
repo=$(cd "$(dirname "$0")/.." && pwd)
ver=$(labwc --version | awk '{print $2}')
src="$repo/build/labwc-src"

[ -d "$src" ] || git clone -q --depth 1 --branch "$ver" https://github.com/labwc/labwc.git "$src"
git -C "$src" checkout -q -- .
for p in "$repo"/packaging/labwc-patches/*.patch; do git -C "$src" apply "$p"; done
[ -d "$src/build" ] || meson setup "$src/build" "$src" --buildtype=release -Db_lto=true
ninja -C "$src/build"
ln -sf "$src/build/labwc" "$repo/build/labwc"
echo "built $repo/build/labwc ($ver + patches)"
