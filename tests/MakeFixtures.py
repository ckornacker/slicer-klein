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

assembly = """<model xmlns:p="http://schemas.microsoft.com/3dmanufacturing/production/2015/06">
  <resources><object id="1" name="Assembly"><components>
    <component p:path="/3D/Objects/part.model" objectid="2" transform="1 0 0 0 1 0 0 0 1 10 20 0"/>
  </components></object></resources>
  <build><item objectid="1" printable="0"/></build>
</model>"""
part = """<model><resources><object id="2"><mesh>
  <vertices><vertex x="0" y="0" z="0"/><vertex x="2" y="0" z="0"/><vertex x="0" y=" +4 " z="1"/></vertices>
  <triangles><triangle v1="2" v2="0" v3="1" paint_supports="4"/></triangles>
</mesh></object></resources><build/></model>"""
for name, model in [
    ("assembly", part),
    ("doctype", "<!DOCTYPE model>" + part),
    ("trailing", part + " " * 8192 + "<model/>"),
    ("bad-index", part.replace('v1="2"', 'v1="3"')),
    ("bad-coordinate", part.replace('x="2"', 'x="invalid"')),
]:
    with zipfile.ZipFile(directory / f"{name}.3mf", "w", zipfile.ZIP_DEFLATED) as package:
        package.writestr("3D/3dmodel.model", assembly)
        package.writestr("3D/Objects/part.model", model)
