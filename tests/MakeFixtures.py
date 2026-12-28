# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate small local ZIP and sliced 3MF inputs without a printer."""
from pathlib import Path
import sys
import zipfile

directory = Path(sys.argv[1])
with zipfile.ZipFile(directory / "shapes.zip", "w", zipfile.ZIP_DEFLATED) as models:
    models.write(Path(__file__).parent / "data/20mm_cube.obj", "../../cube.obj")
    models.writestr("folder/one.stl", "solid\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nendsolid\n")
    models.writestr("folder/ignore.txt", "unused")
with zipfile.ZipFile(directory / "saved.3mf", "w", zipfile.ZIP_DEFLATED) as plates:
    for plate in (2, 4):
        plates.writestr(f"Metadata/plate_{plate}.gcode", f"M83\nG1 X1 Y1 Z0.2\nG1 X{plate} F1200 E1\n")
