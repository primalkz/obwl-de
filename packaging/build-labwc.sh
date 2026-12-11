#!/bin/sh
# build the installed labwc version with obwl's patches into build/labwc
set -e
repo=$(cd "$(dirname "$0")/.." && pwd)
ver=$(labwc --version | awk '{sub(/-dirty$/, "", $2); print $2}')
src="$repo/build/labwc-src"

if [ ! -d "$src" ]; then
    git clone -q --depth 1 --branch "$ver" https://github.com/labwc/labwc.git "$src"
elif [ "$(git -C "$src" describe --tags --exact-match 2>/dev/null || true)" != "$ver" ]; then
    git -C "$src" fetch -q --depth 1 origin "refs/tags/$ver:refs/tags/$ver"
    git -C "$src" checkout -q -f "$ver"
fi
git -C "$src" checkout -q -- . && git -C "$src" clean -qfd -e build
sub=""
if grep -q "struct wlr_seat \*wlr_seat;" "$src/include/labwc.h" && [ -d "$repo/packaging/labwc-patches/0.20" ]; then
    sub="/0.20"
fi
for p in "$repo"/packaging/labwc-patches/*.patch; do
    f="$p"
    [ -n "$sub" ] && [ -f "$repo/packaging/labwc-patches$sub/$(basename "$p")" ] && f="$repo/packaging/labwc-patches$sub/$(basename "$p")"
    git -C "$src" apply "$f"
done
xwayland=disabled
labwc --version | grep -q '+xwayland' && xwayland=enabled
[ -d "$src/build" ] || meson setup "$src/build" "$src" --buildtype=release -Db_lto=true -Dxwayland="$xwayland"
ninja -C "$src/build"
ln -sf "$src/build/labwc" "$repo/build/labwc"
echo "built $repo/build/labwc ($ver + patches)"
