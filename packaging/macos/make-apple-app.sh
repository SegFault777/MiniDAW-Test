#!/usr/bin/env bash
# macOS, the Apple version (SwiftUI + AppKit + Metal): MiniDAW.app as a portable .zip and as a .dmg installer.
# NOT RUN on the machine that wrote it (it has no Mac): the first run on a Mac may need small fixes.
#   make-apple-app.sh <out-dir> <version>      (from the repository root; needs Xcode 15 or newer)
set -euo pipefail
# GitHub shows "::error::" lines as annotations of the run (readable without the full log): see what failed and where.
trap 'echo "::error::make-apple-app.sh failed at line $LINENO"' ERR
out="$1"; version="${2:-0.14}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"
log="$(mktemp)"
if ! swift build -c release --arch arm64 --arch x86_64 > "$log" 2>&1; then   # one program for both kinds of Mac
  echo "swift build failed. The errors:"; grep -E "error:|fatal error:" "$log" | sort -u | head -80
  grep -E "error:|fatal error:" "$log" | sort -u | head -25 | cut -c1-400 | sed 's/^/::error::/'
  echo "---- the last lines of the log ----"; tail -60 "$log"; exit 1
fi
bin="$(swift build -c release --arch arm64 --arch x86_64 --show-bin-path)/MiniDAW"
[ -x "$bin" ] || { echo "$bin was not built" >&2; exit 1; }
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
app="$tmp/MiniDAW.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$bin" "$app/Contents/MacOS/MiniDAW"
sed "s/@VERSION@/$version/g" "$root/packaging/macos/Info-apple.plist.in" > "$app/Contents/Info.plist"
python3 - "$root/resources/app.ico" "$tmp/icon.iconset" <<'PY'
import os, sys
from PIL import Image
im = Image.open(sys.argv[1]); sizes = im.info.get("sizes") or {im.size}; im.size = max(sizes); im.load()
base = im.convert("RGBA"); os.makedirs(sys.argv[2], exist_ok=True)
for s in (16, 32, 128, 256, 512):
    base.resize((s, s)).save(f"{sys.argv[2]}/icon_{s}x{s}.png")
    base.resize((s * 2, s * 2)).save(f"{sys.argv[2]}/icon_{s}x{s}@2x.png")
PY
iconutil -c icns "$tmp/icon.iconset" -o "$app/Contents/Resources/MiniDAW.icns"
cp "$root/LICENSE" "$root/THIRD-PARTY.md" "$app/Contents/Resources/"
cp "$root/resources/logos/MiniDAW.png" "$root/resources/logos/MiniDAW_Word.png" "$root/resources/logos/MiniDAW_Word_Black.png" "$root/resources/logos/forMET_B.png" "$root/resources/logos/forMET_W.png" "$app/Contents/Resources/"
codesign --force --deep --sign - "$app"
mkdir -p "$out"
ditto -c -k --keepParent "$app" "$out/MiniDAW-$version-apple-macos-universal-portable.zip"
mkdir -p "$tmp/dmg"; cp -R "$app" "$tmp/dmg/"; ln -s /Applications "$tmp/dmg/Applications"
hdiutil create -volname "MiniDAW $version" -srcfolder "$tmp/dmg" -ov -format UDZO "$out/MiniDAW-$version-apple-macos-universal.dmg" > /dev/null
ls -la "$out"
