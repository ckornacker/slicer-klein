#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build an AppImage from the Slicer Klein packages and the libraries of this Ubuntu system.

Install the packages first, so that all libraries they need are present. Graphics drivers,
video decoders and Anycubic Slicer Next are not included and come from the user's system.
"""
from argparse import ArgumentParser
from hashlib import sha256
from pathlib import Path
from subprocess import check_output, run
from tempfile import TemporaryDirectory
from urllib.request import urlopen
import os
import re
import shutil
import sys

RUNTIME = "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64"
RUNTIME_SHA256 = "2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"
ARCH_LIBS = Path("/usr/lib/x86_64-linux-gnu")
APP_ID = "io.github.ckornacker.SlicerKlein"
PROGRAMS = ("slicer-klein", "slicer-klein-mcp", "slicer-klein-step")
# These belong to the graphics driver of the running system.
SYSTEM_LIBS = re.compile(r"lib(GL|GLX|EGL|GLESv2|GLdispatch|OpenGL|gbm|drm|nvidia)\b")
C_LIBRARY = re.compile(r"(lib(c|m|dl|rt|pthread|resolv|util|nss_\w+)\.so|ld-linux)")
GSTREAMER = ("app", "audioconvert", "audiofx", "audioresample", "autodetect", "coreelements", "flv", "gio", "opengl",
             "playback", "typefindfunctions", "videoconvertscale", "videoparsersbad", "volume")
SCHEMAS = ("org.gtk.gtk4.*.xml", "org.gnome.desktop.enums.xml", "org.gnome.desktop.interface.gschema.xml",
           "org.gnome.desktop.a11y*.xml", "org.gnome.desktop.wm.preferences.gschema.xml")
# Packages whose copyright file names version 2 of the GPL for tools that are not in the AppImage.
REVIEWED = {"libcom-err2": "The library in lib/et is under the MIT license."}


class Bundle:
    def __init__(self, root):
        self.root = root
        self.lib = root / "usr/lib"
        self.sources = set()
        self.seen = set()

    def copy(self, source, target):
        """Copy a file of the system and remember it for the list of packages."""
        source = Path(source)
        self.sources.add(source)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(source, target)

    def libraries(self, program):
        for name, path in re.findall(r"^\s*(\S+) => (/\S+)", check_output(["ldd", program], text=True), re.M):
            if name in self.seen or SYSTEM_LIBS.match(name):
                continue
            self.seen.add(name)
            self.copy(path, (self.lib / "glibc" if C_LIBRARY.match(name) else self.lib) / name)


def unpack(packages, root):
    for package in packages:
        if package.is_dir():
            shutil.copytree(package / "usr", root / "usr", dirs_exist_ok=True, symlinks=True)
        else:
            run(["dpkg-deb", "-x", package, root], check=True)


def package_of(path):
    """Return the installed package that contains a file. The database can list it with or without /usr."""
    real = path.resolve()
    for name in (real, path, Path("/") / real.relative_to("/usr") if real.is_relative_to("/usr") else real):
        found = run(["dpkg", "-S", name], capture_output=True, text=True).stdout
        for line in found.splitlines():
            if not line.startswith("diversion by"):
                return line.split(":")[0]
    sys.exit(f"No package contains {path}")


def check_license(package, text):
    """Refuse code that is only available under version 2 of the GPL. Slicer Klein needs version 3."""
    main = re.search(r"^Files: *\*\s*\n(?:.*\n)*?License: *([^\n]+)", text, re.M)
    flat = re.sub(r"\s+", " ", text)
    if main:
        name = main[1]
        only = re.fullmatch(r"GPL-?v?2(\.0)?(-only)?", name.strip(), re.I)
    else:
        only = "GNU General Public License" in flat and not re.search(r"later version|or later|at your option", flat)
    if only and package not in REVIEWED:
        sys.exit(f"{package} may only be available under version 2 of the GPL. Check it and add it to REVIEWED.")


def licenses(bundle, output):
    """Add the license of every bundled package and the list of their exact versions."""
    rows = []
    for package in sorted({package_of(path) for path in bundle.sources}):
        source = Path("/usr/share/doc") / package / "copyright"
        if not source.is_file():
            sys.exit(f"{package} has no copyright file")
        text = source.read_text(errors="replace")
        check_license(package, text)
        target = bundle.root / "usr/share/doc" / package / "copyright"
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)
        # One line per architecture. All installed architectures have the same version.
        found = check_output(["dpkg-query", "-W", "-f=${Package} ${Version} ${source:Package} ${source:Version}\\n", package], text=True)
        rows.append(found.splitlines()[0].split())
    shutil.copytree("/usr/share/common-licenses", bundle.root / "usr/share/common-licenses")
    # Header-only and static libraries are part of the programs and have no file of their own.
    shutil.copytree(Path(__file__).resolve().parents[1] / "LICENSES", bundle.root / "usr/share/doc/slicer-klein/LICENSES")
    lines = ["This AppImage contains unmodified files from the following Ubuntu packages. Their licenses are in",
             "usr/share/doc and usr/share/common-licenses. Unpack the AppImage with --appimage-extract to read them",
             "or to replace a library. The page of each package has the source code of exactly this version.", ""]
    lines += [f"{name} {version}  https://launchpad.net/ubuntu/+source/{source}/{source_version}"
              for name, version, source, source_version in rows]
    lines += ["", f"AppImage runtime  {RUNTIME}", "  https://github.com/AppImage/type2-runtime", ""]
    text = "\n".join(lines)
    listing = bundle.root / "usr/share/doc/slicer-klein/bundled-packages.txt"
    listing.parent.mkdir(parents=True, exist_ok=True)
    listing.write_text(text)
    output.write_text(text)
    return len(rows)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="AppImage to write")
    parser.add_argument("packages", type=Path, nargs="+", help="Slicer Klein packages, or a folder with their contents")
    args = parser.parse_args()
    scripts = Path(__file__).resolve().parents[1] / "data/appimage"

    with TemporaryDirectory() as work:
        root = Path(work) / "AppDir"
        root.mkdir()
        bundle = Bundle(root)
        unpack(args.packages, root)
        bin_dir, programs = root / "usr/bin", bundle.lib / "programs"
        programs.mkdir(parents=True)
        for name in PROGRAMS:
            (bin_dir / name).rename(programs / name)
            bundle.libraries(programs / name)
        scanner = ARCH_LIBS / "gstreamer1.0/gstreamer-1.0/gst-plugin-scanner"
        bundle.copy(scanner, programs / scanner.name)
        for plugin in [scanner] + [ARCH_LIBS / f"gstreamer-1.0/libgst{name}.so" for name in GSTREAMER]:
            bundle.libraries(plugin)
            if plugin != scanner:
                bundle.copy(plugin, bundle.lib / "gstreamer-1.0" / plugin.name)
        bundle.copy("/lib64/ld-linux-x86-64.so.2", bundle.lib / "glibc/ld-linux-x86-64.so.2")
        (bundle.lib / "glibc/version").write_text(os.confstr("CS_GNU_LIBC_VERSION").split()[1] + "\n")

        shutil.copy(scripts / "AppRun", root / "AppRun")
        shutil.copy(scripts / "start", bin_dir / "start")
        for name in (*PROGRAMS, scanner.name):
            # A copy and not a symbolic link, because the script finds its folder and its name through $0.
            shutil.copy(scripts / "start", bin_dir / name)
        (bin_dir / "start").unlink()

        share = root / "usr/share"
        schemas = Path("/usr/share/glib-2.0/schemas")
        for pattern in SCHEMAS:
            for schema in schemas.glob(pattern):
                bundle.copy(schema, share / "glib-2.0/schemas" / schema.name)
        run(["glib-compile-schemas", share / "glib-2.0/schemas"], check=True)
        icons = Path("/usr/share/icons/Adwaita")
        shutil.copytree(icons, share / "icons/Adwaita", ignore=shutil.ignore_patterns("cursors"), symlinks=True)
        bundle.sources.add(icons / "index.theme")
        bundle.copy("/usr/share/icons/hicolor/index.theme", share / "icons/hicolor/index.theme")
        count = licenses(bundle, args.output.with_name(args.output.stem + "-packages.txt"))

        shutil.copy(share / f"applications/{APP_ID}.desktop", root)
        shutil.copy(share / f"icons/hicolor/scalable/apps/{APP_ID}.svg", root)
        (root / ".DirIcon").symlink_to(f"{APP_ID}.svg")

        runtime = urlopen(RUNTIME, timeout=60).read()
        if sha256(runtime).hexdigest() != RUNTIME_SHA256:
            sys.exit("The AppImage runtime does not match its checksum")
        image = Path(work) / "image"
        run(["mksquashfs", root, image, "-comp", "zstd", "-Xcompression-level", "19", "-root-owned", "-noappend", "-quiet",
             "-no-progress"], check=True)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("wb") as target:
            target.write(runtime)
            with image.open("rb") as source:
                shutil.copyfileobj(source, target)
        args.output.chmod(0o755)
        print(f"{args.output}: {args.output.stat().st_size / 1e6:.0f} MB with files from {count} packages")


if __name__ == "__main__":
    main()
