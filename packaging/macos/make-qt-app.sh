#!/usr/bin/env bash
# macOS, the Qt version: MiniDAW.app (Qt frameworks inside) as a portable .zip and as a .dmg installer.
# NOT RUN on the machine that wrote it (it has no Mac): the first run on a Mac may need small fixes.
#   make-qt-app.sh <cmake-build-dir> <out-dir> <version>
# The build: brew install qt cmake ninja; cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release; cmake --build build
set -euo pipefail
build="$1"; out="$2"; version="${3:-0.13}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
app="$build/MiniDAW.app"
[ -d "$app" ] || { echo "$app was not built" >&2; exit 1; }
arch="$(uname -m)"
# loops, translations and licenses lie next to the program, the way the program looks for them
cp -R "$root/loops" "$root/translations" "$app/Contents/MacOS/"
mkdir -p "$app/Contents/MacOS/licenses" && cp -R "$root/licenses/." "$app/Contents/MacOS/licenses/"
cp "$root/LICENSE" "$root/THIRD-PARTY.md" "$app/Contents/MacOS/"
# the icon, from the Windows icon
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
python3 - "$root/resources/app.ico" "$tmp/icon.iconset" <<'PY'
import os, sys
from PIL import Image
im = Image.open(sys.argv[1]); sizes = im.info.get("sizes") or {im.size}; im.size = max(sizes); im.load()
base = im.convert("RGBA"); os.makedirs(sys.argv[2], exist_ok=True)
for s in (16, 32, 128, 256, 512):
    base.resize((s, s)).save(f"{sys.argv[2]}/icon_{s}x{s}.png")
    base.resize((s * 2, s * 2)).save(f"{sys.argv[2]}/icon_{s}x{s}@2x.png")
PY
mkdir -p "$app/Contents/Resources"
iconutil -c icns "$tmp/icon.iconset" -o "$app/Contents/Resources/MiniDAW.icns"
macdeployqt "$app"                                   # copies the Qt frameworks and plug-ins into the bundle
codesign --force --deep --sign - "$app"              # ad-hoc signature: runs on this Mac; for others: right-click > Open
mkdir -p "$out"
ditto -c -k --keepParent "$app" "$out/MiniDAW-$version-qt-macos-$arch-portable.zip"
mkdir -p "$tmp/dmg"; cp -R "$app" "$tmp/dmg/"; ln -s /Applications "$tmp/dmg/Applications"
hdiutil create -volname "MiniDAW $version" -srcfolder "$tmp/dmg" -ov -format UDZO "$out/MiniDAW-$version-qt-macos-$arch.dmg" > /dev/null
ls -la "$out"
