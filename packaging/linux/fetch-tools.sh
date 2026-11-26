#!/usr/bin/env bash
# Downloads the tools that make-appimage.sh needs into $MINIDAW_TOOLS (default /tmp/tools).
set -euo pipefail
tools="${MINIDAW_TOOLS:-/tmp/tools}"; mkdir -p "$tools"; cd "$tools"
get() { [ -x "$(basename "$1")" ] || { curl -fsSL -o "$(basename "$1")" "$1" && chmod +x "$(basename "$1")"; }; }
get https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage
get https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage
get https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
echo "tools are in $tools"
