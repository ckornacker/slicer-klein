#!/usr/bin/env bash
# Refresh docs/images from the current build. Needs the Anycubic engine and a
# desktop session with a floating window manager. Uses its own temporary settings.
set -eu
cd "$(dirname "$0")/.."
build_dir=${1:-build-gnome}
cmake --build "$build_dir" --target screenshots --parallel 3
mkdir -p docs/images
# Use the stock accent color and sharp 3D views on any desktop.
ADW_DEBUG_ACCENT_COLOR=blue GDK_SCALE=2 "$build_dir/tests/screenshots" docs/images
