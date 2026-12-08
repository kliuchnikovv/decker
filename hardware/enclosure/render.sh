#!/bin/sh
set -eu
SCAD=${OPENSCAD:-/Applications/OpenSCAD.app/Contents/MacOS/openscad}
OUT=${1:-renders}
mkdir -p "$OUT"
for part in keyboard_base case_lid_front case_lid_back hinges coupons; do
  "$SCAD" -o "$OUT/$part.stl" "$(dirname "$0")/$part.scad"
done
"$SCAD" -D 'pose=180' -o "$OUT/assembly-flat.stl" "$(dirname "$0")/assembly.scad"
"$SCAD" -D 'pose=90' -o "$OUT/assembly-90.stl" "$(dirname "$0")/assembly.scad"
