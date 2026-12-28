#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Run CTest inside an isolated headless Wayland session. Start at the repository root.
set -eu
build_dir=${1:-build-gnome}
export XDG_RUNTIME_DIR
XDG_RUNTIME_DIR=$(mktemp -d)
export XDG_CONFIG_HOME="$XDG_RUNTIME_DIR/config" XDG_CACHE_HOME="$XDG_RUNTIME_DIR/cache"
export XDG_DATA_HOME="$XDG_RUNTIME_DIR/data" GSETTINGS_BACKEND=memory
export WAYLAND_DISPLAY=wayland-test GDK_BACKEND=wayland GTK_A11Y=none
export GSK_RENDERER=gl LIBGL_ALWAYS_SOFTWARE=1
unset DISPLAY
if [[ -n ${SLICER_SCREENSHOTS:-} ]]; then
    mkdir -p "$SLICER_SCREENSHOTS"
    export SLICER_SCREENSHOTS="$(realpath "$SLICER_SCREENSHOTS")"
fi
weston --backend=headless --shell=kiosk-shell.so --width="${WIDTH:-1320}" --height="${HEIGHT:-860}" \
    --renderer=pixman --idle-time=0 --no-config -S "$WAYLAND_DISPLAY" --log="$XDG_RUNTIME_DIR/weston.log" &
compositor=$!
cleanup() {
    kill "$compositor" 2>/dev/null || true
    wait "$compositor" || true
    rm -rf -- "$XDG_RUNTIME_DIR"
}
trap cleanup EXIT
for i in {1..120}; do
    if [[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]]; then break; fi
    sleep 0.025
done
if [[ ! -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]]; then
    cat "$XDG_RUNTIME_DIR/weston.log"
    exit 1
fi
ctest --test-dir "$build_dir" --output-on-failure -R "${2:-^gnome-}"
