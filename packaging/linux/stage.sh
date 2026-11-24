#!/usr/bin/env bash
# Lays out the program folder that every Linux package contains (the same layout as the Windows folder: the program, loops, translations, licenses):
#   stage.sh <qt|vulkan> <build-dir> <out-dir>
set -euo pipefail
variant="${1:?qt or vulkan}"; build="${2:?build dir}"; out="${3:?output dir}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
case "$variant" in
  qt)     exe="minidaw-qt";     title="MiniDAW (Qt)";;
  vulkan) exe="minidaw-vulkan"; title="MiniDAW (Vulkan)";;
  *) echo "variant must be qt or vulkan" >&2; exit 2;;
esac
[ -x "$build/$exe" ] || { echo "$build/$exe is not built" >&2; exit 1; }
rm -rf "$out"; mkdir -p "$out"
install -m 755 "$build/$exe" "$out/$exe"
strip --strip-unneeded "$out/$exe" 2>/dev/null || true
cp -r "$root/loops" "$out/loops"
cp -r "$root/translations" "$out/translations"
mkdir -p "$out/licenses"; cp -r "$root/licenses/." "$out/licenses/"; cp "$root/LICENSE" "$root/THIRD-PARTY.md" "$out/"
[ -d "$root/resources/fonts" ] && cp -r "$root/resources/fonts" "$out/fonts"
if [ "$variant" = vulkan ]; then mkdir -p "$out/shaders"; cp "$build"/*.spv "$out/shaders/" 2>/dev/null || cp "$build"/shaders/*.spv "$out/shaders/"; fi
# the icon (256 x 256) from the Windows icon
python3 - "$root/resources/app.ico" "$out/minidaw.png" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1])
sizes = im.info.get("sizes") or {im.size}
im.size = max(sizes)
im.load()
im.convert("RGBA").resize((256, 256)).save(sys.argv[2])
PY
cat > "$out/minidaw.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=$title
GenericName=Digital Audio Workstation
Comment=A lightweight digital audio workstation
Exec=$exe %F
Icon=minidaw-$variant
Terminal=false
Categories=AudioVideo;Audio;Midi;Music;Sequencer;
MimeType=application/x-minidaw-project;
DESK
echo "$out is ready ($(du -sh "$out" | cut -f1))"
