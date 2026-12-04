#!/usr/bin/env bash
# AppImage: one file that runs on most Linux distributions. The libraries the program needs (Qt, xcb, xkbcommon ...) are inside it; the sound
# system (ALSA), the graphics driver (Vulkan) and the fonts come from the system. Needs linuxdeploy, its Qt plug-in and appimagetool
# (fetch-tools.sh downloads them).
#   make-appimage.sh <qt|vulkan> <build-dir> <out-dir> <version>
set -euo pipefail
variant="$1"; build="$2"; outdir="$3"; version="${4:-0.13}"
here="$(cd "$(dirname "$0")" && pwd)"
tools="${MINIDAW_TOOLS:-/tmp/tools}"
for t in linuxdeploy-x86_64.AppImage linuxdeploy-plugin-qt-x86_64.AppImage appimagetool-x86_64.AppImage; do
  [ -x "$tools/$t" ] || { echo "$tools/$t is missing: run packaging/linux/fetch-tools.sh" >&2; exit 1; }
done
exe="minidaw-$variant"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
export APPIMAGE_EXTRACT_AND_RUN=1 ARCH="$(uname -m)" NO_STRIP=1
appdir="$tmp/AppDir"
mkdir -p "$appdir/usr/bin"
bash "$here/stage.sh" "$variant" "$build" "$tmp/stage" > /dev/null
cp -a "$tmp/stage/." "$appdir/usr/bin/"            # the program with loops, translations, shaders and fonts next to it
rm -f "$appdir/usr/bin/minidaw.desktop" "$appdir/usr/bin/minidaw.png"
sed "s/^Icon=.*/Icon=minidaw-$variant/" "$tmp/stage/minidaw.desktop" > "$tmp/minidaw-$variant.desktop"
cp "$tmp/stage/minidaw.png" "$tmp/minidaw-$variant.png"
args=(--appdir "$appdir" --executable "$appdir/usr/bin/$exe" --desktop-file "$tmp/minidaw-$variant.desktop" --icon-file "$tmp/minidaw-$variant.png")
if [ "$variant" = qt ]; then
  export QMAKE="${QMAKE:-$(command -v qmake6 || command -v qmake || echo /usr/lib/qt6/bin/qmake)}"
  export DEPLOY_PLATFORM_THEMES=1
  PATH="$tools:$PATH" "$tools/linuxdeploy-x86_64.AppImage" "${args[@]}" --plugin qt
else
  "$tools/linuxdeploy-x86_64.AppImage" "${args[@]}"
fi
# linuxdeploy may leave the program as AppRun's target in usr/bin: run it with its own folder as the working place
mkdir -p "$outdir"
out="$outdir/MiniDAW-$version-$variant-$(uname -m).AppImage"
"$tools/appimagetool-x86_64.AppImage" --no-appstream "$appdir" "$out" > /dev/null
chmod +x "$out"
echo "$out"
