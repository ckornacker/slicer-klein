#!/bin/bash
# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Run from the checkout after building the macos preset.
set -euo pipefail
build=$(cd "$1" && pwd -P)
archive=$2
scratch=$(mktemp -d "$build/bundle-test.XXXXXX")
trap 'rm -rf "$scratch"' EXIT

cmake --install "$build" --prefix "$scratch/install"
ditto -c -k --keepParent "$scratch/install/Slicer Klein.app" "$archive"
ditto -x -k "$archive" "$scratch/Moved Apps"
app="$scratch/Moved Apps/Slicer Klein.app"
contents="$app/Contents"
resources="$contents/Resources"
codesign --verify --deep --strict "$app"
plutil -lint "$contents/Info.plist"
executable=$(plutil -extract CFBundleExecutable raw "$contents/Info.plist")
server="$contents/MacOS/slicer-klein-mcp"
test -x "$server"
test ! -e "$contents/MacOS/slicer-klein-step"
test ! -e "$scratch/install/bin/slicer-klein-step"
test -s "$resources/Klein.icns"
test -s "$resources/locale/de/LC_MESSAGES/slicer-klein.mo"
test -s "$resources/icons/Adwaita/index.theme"
test -s "$resources/fonts.conf"
test -s "$resources/glib-2.0/schemas/gschemas.compiled"
test -s "$resources/LICENSES/Homebrew.txt"
grep -q '@executable_path/../Frameworks/' "$resources/loaders.cache"

# The mock engine uses /usr/bin/env python3. Expose just that interpreter
# from the build environment and start without the developer's GTK settings.
mkdir "$scratch/bin" "$scratch/home"
ln -s "$(command -v python3)" "$scratch/bin/python3"
clean=(env -i HOME="$scratch/home" PATH="$scratch/bin:/usr/bin:/bin:/usr/sbin:/sbin"
    LC_ALL=en_US.UTF-8 ANYCUBIC_ENGINE="$build/tests/Test Slicer.app")
"${clean[@]}" "$contents/MacOS/$executable" --help
for mode in --protocol --files; do
    "${clean[@]}" python3 -IB tests/McpTests.py "$server" "$mode"
done

# Give the UI test driver the same packaging and signing as the real app.
# Keep test code out of the archive and exercise the build without MCP too.
input="$scratch/input/Slicer Klein.app"
ditto "$build/src/gnome/Slicer Klein.app" "$input"
cp "$build/tests/gnome_ui_tests" "$input/Contents/MacOS/$executable"
cmake "-Dsource=$input" "-Dapp=$scratch/Slicer Klein.app" "-Dprefix=$(brew --prefix)" \
    -P scripts/MacBundle.cmake
mv "$scratch/Slicer Klein.app" "$scratch/Moved Apps/Smoke Test.app"
contents="$scratch/Moved Apps/Smoke Test.app/Contents"
test ! -e "$contents/MacOS/slicer-klein-mcp"
"${clean[@]}" SLICER_TEST_BUNDLE="$contents" SLICER_TEST_SMOKE=1 GSETTINGS_BACKEND=memory \
    XDG_DATA_DIRS=/usr/share DYLD_PRINT_LIBRARIES=1 "$contents/MacOS/$executable" \
    2>"$scratch/libraries.log" || { cat "$scratch/libraries.log" >&2; exit 1; }
if grep -E '/opt/homebrew/|/usr/local/(Cellar|opt|lib)/' "$scratch/libraries.log"; then
    echo "The relocated application still loaded a Homebrew library." >&2
    exit 1
fi
