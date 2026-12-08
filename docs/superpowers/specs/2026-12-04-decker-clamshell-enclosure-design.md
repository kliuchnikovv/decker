# Decker enclosure: handheld clamshell

Date: 2026-12-04  
Status: **draft for review**. This supersedes the earlier slider concept only if approved.

## Intent

Make a handheld Decker clamshell that opens to 180° for two-handed use. The screen is in the upper lid; CardKB, the 18650 cell, and the M5Stack Scroll unit are in the lower half. Scroll sits to the right of CardKB on the same user-facing plane, nearly level with the key tops; side-wall mounting was rejected. The supplied speaker sits in a shallow recessed pocket behind the display and vents through the rear lid.

The earlier enclosure spec at `docs/superpowers/specs/2026-09-18-deck-enclosure-design.md` describes a slider and is not the geometry for this proposal.

## Goals

- Open as a clamshell for typing while held in both hands; maximum opening angle 180° (display and keyboard halves lie flat).
- Protect the display and keys when closed.
- Keep the two I²C buses separate across the hinge: CardKB (`0x5F`) and Scroll (`0x40`).
- Move the 18650 connection to the keyboard half using an XT60 lead.
- Fix the RLCD board through its four M2.5 mounting holes, with matching enclosure bosses and clearance around all board projections.
- Mount the supplied speaker behind the display in a rear-lid recess, with an acoustic outlet through the rear wall; preserve the screen's centered position unless measured projections make the recess impossible.
- Add caps over the CardKB buttons and external actuators for the RLCD board buttons.
- Detect opening magnetically so firmware can distinguish closed from open.

## Non-goals

- Firmware changes, battery gauge calibration, and implementation of Scroll behavior.
- Final hinge hardware selection or print tuning in this design draft.
- Adding a frontlight or touch layer.

## Known dimensions and constraints

| Part | Working dimensions | Notes |
|---|---:|---|
| Waveshare ESP32-S3-RLCD-4.2 | 92.5 × 70.1 mm footprint | Board outline from Waveshare mechanical drawing. |
| RLCD thickness | 14.1 mm V2; 13.5 mm V1 | Use 14.1 mm as the conservative envelope until the user's revision is measured. Do not clamp the display/spacer. |
| RLCD mounting | 4 × M2.5; 85.5 × 62.1 mm hole pitch | Case bosses align to these holes; keep screw heads and local component projections clear. |
| CardKB v1.1 | 88 × 54 × 5 mm PCB; keys add about 1.5 mm | Place keys facing inward when closed. |
| 18650 cell | about 65 × 18.4 mm | Cell and XT60 lead move to the lower half. Confirm whether the board's original holder is removed or left in place. |
| M5Stack Unit Scroll | 32 × 24 × 18.9 mm | To the right of CardKB, alongside the key field; rotate to use 24 mm as added width. Fasten through its factory mounting holes into matching case bosses. |
| Supplied speaker | 20 × 40 × 5 mm | Recess behind the screen; use the front adhesive and keep its outlet clear to a rear-facing opening. |

Waveshare's current documentation distinguishes V1 and V2 thicknesses and warns against squeezing the screen/spacer. The actual board revision and component heights must be measured before final CAD. Sources: [Waveshare board documentation](https://docs.waveshare.com/ESP32-S3-RLCD-4.2), [M5Stack Unit Scroll dimensions](https://docs.m5stack.com/en/unit/Unit_Scroll).

## Proposed layout sketch

Not to scale; outlines are first-fit estimates, not final CAD dimensions.

```text
DISPLAY LID — preliminary approx. 124 × 90 mm
┌──────────────────────────────┐
│   ┌────────────────────────┐ │
│   │ RLCD board 92.5 × 70.1 │ │
│   │  • M2.5            M2.5•│ │
│   │  • M2.5            M2.5•│ │
│   └────────────────────────┘ │
│ rear: speaker + grille        │
│ USB-C / buttons / mic ports   │
└────── hinge ───────── hinge ──┘
       opens flat to 180°
┌────── hinge ───────── hinge ──┐
│ CardKB + caps    │ Scroll     │
│ 88 × 54          │ 24 × 32    │
│                  │ screws via │
│                  │ M5 holes   │
├──────────────────┴────────────┤
│ 18650 65 × 18.4, near hinge   │
└───────────────────────────────┘
KEYBOARD BASE — preliminary approx. 124 × 88 mm
```

The keyboard base is wider than the screen board so the Scroll can sit to the right of CardKB, alongside the key field. The lid uses the same full-width envelope so it protects the Scroll when closed; the RLCD board remains centered within it. Fasten the Scroll through its factory mounting holes into two case bosses; do not clamp its body or obstruct the wheel/button. Measure the actual hole pitch and diameter before CAD. The battery occupies the rear band next to the hinge line. The 124 × 88 mm base and 124 × 90 mm lid are first-fit estimates: hinge mounts, XT60 lead, Scroll orientation, and actual keycap height may change them. Add-on CardKB caps should bring the key tops close to the Scroll's usable wheel/button surface; final cap height and any Scroll recess are set from a physical mock-up. Estimated lower-half thickness is 24–27 mm; estimated lid thickness is 18–24 mm depending on how much the rear-mounted speaker can be recessed; closed thickness is roughly 42–51 mm. These estimates must be revised after measuring the real board, speaker, connector, and local projections.

## Hinge and wiring

- Use two hinge mounts near the left and right edges. Their stops and barrels must permit a full 180° opening without the shells, display, or keyboard colliding.
- Each hinge mount gets an insulated wire passage separate from the pivot hardware. Do not route conductors through a metal pin or across a screw/boss contact surface.
- Route battery positive through one mount and battery negative through the other, as requested. Add flexible slack and strain relief on both sides of the hinge.
- Carry two independent I²C pairs across the moving joint: one SDA/SCL pair for CardKB and one for Scroll. Reserve supply and ground conductors for both peripherals; keep the two buses distinct.
- The exact wire count, gauge, and connector placement depend on the 5 V power check below. Provide clearance for a flexible service loop and keep wires out of the pinch zone.
- Use a low-power reed switch on the display half and a small magnet on the keyboard half, near the edge opposite the hinge. In the closed position they align; lifting the lid separates them and signals “open”. Keeping the reed on the display half avoids adding a sensor signal through the hinge. Final gap and magnet position are set from the actual reed's operate/release distance.
- Provide a side-entry USB-C cutout on the board's left edge with plug insertion clearance; do not move it to the front or rear panel. Add external actuators for the board's PWR/BOOT/KEY buttons and clear acoustic paths for both microphones. Keep microphone channels separate from the speaker cavity and clear of hinge hardware; set exact positions from the mechanical drawing and actual board.

## Power question to resolve before electrical layout

CardKB and Scroll are intended to run from 5 V/VBUS in the current project notes. Waveshare's schematic labels VBUS as the USB supply and shows the battery power path separately; battery operation must not be assumed to provide 5 V on VBUS. Verify VBUS with the board powered only from the 18650. If it is not present, decide whether to add a small 5 V boost supply before fixing the power-wire route or component pocket.

## Approaches considered

1. **Full-width clamshell (selected working approach):** lid about 124 × 90 mm and base about 124 × 88 mm, with Scroll beside CardKB and the cell near the hinge. This protects the controls when closed and avoids stacking the cell under the keys.
2. **Screen-sized lid with wider base:** rejected because the Scroll would sit outside the lid and remain exposed when closed.

The draft uses approach 1 because the user wants the Scroll beside the keys and the case should close over it. The dimensions remain adjustable after a hand-held fit check.

## Open measurements / builder calls

- Identify whether the user's RLCD is V1 or V2; measure its complete front-to-back envelope, including battery-holder remnants, header, screw features, and buttons.
- Confirm whether the 18650 holder is removed with the cell or remains on the screen board.
- Measure the XT60 lead/connector, including bend clearance; confirm the supplied speaker's adhesive face and sound outlet.
- Verify rear-face speaker depth and ensure its grille and both microphone openings remain unobstructed.
- Check the Scroll's wheel direction and top-surface height relative to the added CardKB caps in a mock-up.
- Measure the Scroll mounting-hole pitch and diameter and fit case bosses to the actual module.
- Measure clearances for USB-C, PWR/BOOT/KEY actuators, and both microphone channels on the actual board.
- Verify VBUS on battery, then settle the peripheral power route.
- Set exact hinge offset and stop geometry after a hand-held mock-up; the opening limit remains 180°.
- Select the reed switch and magnet pair and confirm their trigger gap in the closed position.

## Next step after approval

Write a build plan, then make a parametric OpenSCAD assembly with the measured board keep-outs, screw bosses, 180° two-hinge geometry, wire passages/loop, speaker pocket, reed/magnet seats, and replaceable lower-half layout. Print a hinge/wire-clearance coupon before printing the full enclosure.
