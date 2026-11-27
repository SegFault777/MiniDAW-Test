#!/usr/bin/env bash
# A portable copy: unpack anywhere (a USB stick), run ./minidaw-<variant>; settings and autosaves stay in the "data" folder beside the program.
#   make-portable.sh <qt|vulkan> <build-dir> <out-dir> <version>
set -euo pipefail
variant="$1"; build="$2"; outdir="$3"; version="${4:-0.13}"
here="$(cd "$(dirname "$0")" && pwd)"
name="MiniDAW-$version-$variant-linux-$(uname -m)-portable"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
bash "$here/stage.sh" "$variant" "$build" "$tmp/$name" > /dev/null
rm -f "$tmp/$name/minidaw.desktop"
touch "$tmp/$name/MiniDAW.portable"
cat > "$tmp/$name/README-portable.txt" <<TXT
MiniDAW $version ($variant), portable.
Run ./minidaw-$variant . Everything the program keeps (settings, autosaves) goes into the "data" folder next to it.
Needs: ALSA (libasound2) for sound$( [ "$variant" = vulkan ] && echo ", a Vulkan driver (libvulkan1 + your GPU driver), X11 (xcb, xkbcommon-x11), a TrueType font (fonts-dejavu-core), and for Korean / Japanese / Chinese text a TrueType font with those characters (fonts-nanum). zenity or kdialog opens the file dialogs." || echo ", Qt 6 (libqt6widgets6)" ).
TXT
mkdir -p "$outdir"
tar -C "$tmp" -czf "$outdir/$name.tar.gz" "$name"
echo "$outdir/$name.tar.gz"
