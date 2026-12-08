# Decker clamshell enclosure

Parametric OpenSCAD first-fit design for the Waveshare ESP32-S3-RLCD-4.2, CardKB, M5Stack Scroll, 18650 cell, and supplied speaker. All dimensions are millimeters. Values tagged `MEASURE` in `params.scad` are provisional and must be checked against the actual parts before printing a full case.

## Layout

- Lid carries the RLCD through its four M2.5 mounting holes. The screen stays centered; the USB-C port enters from the left edge. Board buttons and microphone openings have separate access paths.
- Lid rear shell is 27.1 mm deep in the current V2/header configuration so the modeled rear header stays inside the case; the screen board sits directly behind the bezel.
- The 20 × 40 × 5 mm speaker sits in a shallow recess behind the display and vents through the rear wall.
- CardKB and Scroll share the lower user-facing plane. Scroll is to the right of the key field and fastens through its own mounting holes. The base depth is sized from the 18.9 mm Scroll envelope; added keycaps and its recess are adjustable to bring their touch surfaces close in height.
- The 18650 sits near the hinge. Keep battery positive and negative in separate hinge routes; keep the two I²C buses separate and away from hinge pins and pinch surfaces.
- The reed switch is in the lid and the magnet in the base near the far edge. The reed signal stays on the lid side.
- The Scroll wheel and push button reference geometry stay within the 18.9 mm module envelope so their tops meet the keyboard key plane. The lid depth includes the rear board projections and clearance.
- Exposed outer top and bottom edges use a 1 mm chamfer.

## Preview and export

Open `assembly.scad` in OpenSCAD. Set `pose` to 0, 90, or 180 degrees for closed, handheld, or flat layouts. Set `show_reference_parts=false` for an uncluttered case preview. `components.scad` also supports `-D 'preview_components=true'` to inspect component envelopes.

Run `./render.sh [output-directory]` to export part meshes and two assembly poses. Set `OPENSCAD` if the executable is not at the macOS default path. Assembly poses are visual layout references; export only individual parts for printing.

## Print and assembly notes

Print the shell parts with their broad faces on the bed; print the fit coupon first. Select fasteners to suit measured board and Scroll holes. Do not clamp the display or acrylic spacer with the bezel. Use insulated wire and a flexible service loop at the hinges; no conductor passes through the pivot pin. A battery boost module remains optional until battery-powered VBUS is confirmed.

Before a full print, measure the board revision and rear projections, USB plug envelope, microphone and button positions, Scroll mount-hole diameter/orientation, keycap height, actual battery and XT60 strain relief, and speaker outlet/adhesive geometry. The speaker pocket must be revised if its envelope overlaps a board projection; move the screen only after that interference is confirmed.
