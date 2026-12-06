#!/usr/bin/env bash
# Debian / Ubuntu package: the program under /opt/minidaw-<variant>, a launcher in /usr/bin, a menu entry and the icon.
#   make-deb.sh <qt|vulkan> <build-dir> <out-dir> <version>
set -euo pipefail
variant="$1"; build="$2"; outdir="$3"; version="${4:-0.14.0}"
here="$(cd "$(dirname "$0")" && pwd)"
arch="$(dpkg --print-architecture)"
pkg="minidaw-$variant"
exe="minidaw-$variant"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
root="$tmp/$pkg"
bash "$here/stage.sh" "$variant" "$build" "$root/opt/$pkg" > /dev/null
mkdir -p "$root/usr/bin" "$root/usr/share/applications" "$root/usr/share/icons/hicolor/256x256/apps" "$root/DEBIAN"
ln -s "/opt/$pkg/$exe" "$root/usr/bin/$exe"
install -m 644 "$root/opt/$pkg/minidaw.desktop" "$root/usr/share/applications/$pkg.desktop"
install -m 644 "$root/opt/$pkg/minidaw.png" "$root/usr/share/icons/hicolor/256x256/apps/minidaw-$variant.png"
rm "$root/opt/$pkg/minidaw.desktop" "$root/opt/$pkg/minidaw.png"
if [ "$variant" = qt ]; then
  deps="libqt6widgets6 (>= 6.4), libqt6gui6 (>= 6.4), libqt6core6 (>= 6.4), libasound2 | libasound2t64"
  desc="MiniDAW, the Qt version"
else
  deps="libvulkan1, libxcb1, libxcb-xkb1, libxkbcommon0, libxkbcommon-x11-0, libasound2 | libasound2t64, fonts-dejavu-core | fonts-noto-core | fonts-liberation"
  desc="MiniDAW, the Vulkan version"
fi
recommends="zenity | kdialog, mesa-vulkan-drivers"
[ "$variant" = vulkan ] && recommends="$recommends, fonts-nanum | fonts-wqy-microhei | fonts-droid-fallback"
size="$(du -sk "$root/opt" | cut -f1)"
cat > "$root/DEBIAN/control" <<CTL
Package: $pkg
Version: $version
Section: sound
Priority: optional
Architecture: $arch
Installed-Size: $size
Depends: $deps
Recommends: $recommends
Maintainer: MiniDAW contributors <noreply@example.org>
Homepage: https://github.com/
Description: $desc
 A lightweight digital audio workstation: audio and MIDI tracks, a software
 instrument, a drum machine, a Drummer, effects, automation and a mixer.
 Free software (GPL-3.0-or-later).
CTL
cat > "$root/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then update-desktop-database -q /usr/share/applications || true; fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true; fi
exit 0
POST
cp "$root/DEBIAN/postinst" "$root/DEBIAN/postrm"
chmod 755 "$root/DEBIAN/postinst" "$root/DEBIAN/postrm"
find "$root" -type d -exec chmod 755 {} +
mkdir -p "$outdir"
out="$outdir/${pkg}_${version}_${arch}.deb"
fakeroot dpkg-deb --build --root-owner-group "$root" "$out" > /dev/null
echo "$out"
