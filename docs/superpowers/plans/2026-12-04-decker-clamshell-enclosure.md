# Decker Handheld Clamshell Enclosure Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a parametric, 3D-printable clamshell case for Decker that opens flat to 180° and carries the display, CardKB, Scroll, battery, and speaker.

**Architecture:** OpenSCAD modules use one parameter file and a shared component-coordinate system. Separate lid, base, and hinge modules compose in an assembly preview; component envelopes remain visible as non-printing reference geometry. Unknown measurements stay explicit parameters until checked against the actual hardware.

**Tech Stack:** OpenSCAD ≥ 2021.01; FDM-printable parts; STL and visual assembly previews.

**Spec:** `docs/superpowers/specs/2026-12-04-decker-clamshell-enclosure-design.md`

## Global Constraints

- Units are millimeters; the design is parametric and all measured/derived values live in `params.scad`.
- RLCD outline is 92.5 × 70.1 mm; plan for 14.1 mm V2 thickness unless the user's physical board measures otherwise.
- RLCD mounts through four M2.5 holes on an 85.5 × 62.1 mm pattern; the case must not squeeze the screen or acrylic spacer.
- Preserve clearance for the board's rear projections, screw features, USB-C, PWR/BOOT/KEY buttons, and both microphone openings.
- The supplied speaker is 20 × 40 × 5 mm, mounts in a recessed rear-lid pocket behind the centered screen using its front adhesive, and must retain an open rear-facing acoustic outlet.
- CardKB is 88 × 54 mm; add-on caps cover its buttons and should align near the Scroll control surface.
- Scroll is 32 × 24 × 18.9 mm, to the right of CardKB on the same user-facing plane and nearly level with key tops; attach through its own factory mounting holes. Side-wall mounting is rejected.
- The 18650 and XT60 lead sit in the rear keyboard-base zone near the hinge.
- Two hinges must open to 180° and provide separate insulated passages for battery positive and negative, two distinct I²C SDA/SCL pairs, and required peripheral power/ground. No wire passes through a metal pivot pin.
- A reed switch on the lid and magnet on the base indicate opening; keep the reed signal local to the lid.
- Keep VBUS-on-battery unresolved until checked; reserve an optional 5 V boost-module pocket rather than assuming VBUS supplies 5 V from the cell.
- Lid/base envelopes start around 124 × 90 mm / 124 × 88 mm respectively, so the closed lid covers the right-side Scroll; both remain adjustable to fit real clearances.

## Review Focus

- Board version and rear projections: inspect the actual V1/V2 stack, holder remnants, headers, and fasteners before setting lid depth.
- Hinge sweep: inspect closed, mid-travel, and 180° poses for case collision, wire pinching, and strain.
- Scroll/key height: inspect wheel/button reach and CardKB cap height together; do not infer vertical alignment from nominal package sizes alone.
- Audio and microphones: inspect speaker adhesive seating and outlet, then ensure the two microphone paths do not share the speaker cavity.
- Power route: confirm 5 V availability from the battery before choosing the optional boost module dimensions and cable count.

---

## File Structure

```text
hardware/enclosure/
  params.scad          # measured values, clearances, optional configuration switches
  lib.scad             # shared rounded shells, bosses, hinges, channels, and cutout helpers
  components.scad      # non-printing RLCD/CardKB/Scroll/battery/speaker references
  case_lid_front.scad  # display bezel, board opening, button actuators, microphone paths
  case_lid_back.scad   # RLCD mounting bosses, rear projections, speaker seat/grille
  keyboard_base.scad   # CardKB seat/caps, Scroll mounting bosses, battery/XT60 pocket
  hinges.scad          # two 180° hinge joints, stops, wire passages, reed/magnet seats
  assembly.scad        # closed/open assembly poses and component clearances
  coupons.scad         # small printable fit pieces for hinges, M2.5 and Scroll mounts
  render.sh            # render selected parts and assembly previews
  README.md            # print orientation, assembly, measurements, and wiring route
```

The legacy slider plan and its geometry are not reused. Keep all new case files under `hardware/enclosure/`.

### Task 1: Parameters and component references

**Files:**
- Create: `hardware/enclosure/params.scad`
- Create: `hardware/enclosure/components.scad`

**Interfaces:**
- Consumes: approved design spec and existing board measurements.
- Produces: named dimensions and component envelopes used by every later module.

- [ ] **Step 1: Record fixed dimensions and make unresolved dimensions explicit**

In `params.scad`, define the board, mounting pattern, CardKB, Scroll, 18650, speaker, XT60 lead, wall, fit-clearance, hinge-angle, and wire-channel parameters. Include switches for `board_rev`, `battery_holder_present`, and `boost_module_present`; mark values that require physical measurement with `// MEASURE` and do not silently assume them.

- [ ] **Step 2: Add non-printing component envelope modules**

In `components.scad`, create `rlcd_board()`, `cardkb()`, `scroll_unit()`, `battery_18650()`, and `speaker()` as simplified reference geometry using the parameter names from `params.scad`. Show screw keep-outs and Scroll mounting holes separately from solid envelopes.

- [ ] **Step 3: Review the component-only layout**

Render the component references in the proposed 124 × 88 mm base and 124 × 90 mm lid envelopes. Inspect whether CardKB plus the 24 mm Scroll width, battery near the hinge, XT60 lead, and two hinge mounts can fit with wall and fit clearances, and verify the lid covers the Scroll when closed. If not, adjust the envelope parameters before designing shells.

### Task 2: Shared geometry and test coupons

**Files:**
- Create: `hardware/enclosure/lib.scad`
- Create: `hardware/enclosure/coupons.scad`

**Interfaces:**
- Consumes: `params.scad`.
- Produces: `rounded_shell()`, `mounting_boss()`, `hinge_barrel()`, `wire_channel()`, `reed_pocket()`, and `magnet_pocket()` primitives; compact fit coupons.

- [ ] **Step 1: Add reusable shell and mounting primitives**

Implement rounded shell/box helpers and a boss primitive parameterized by outer diameter, screw clearance, height, and wall thickness. Keep RLCD M2.5 and Scroll fastener dimensions independently parameterized.

- [ ] **Step 2: Add hinge and wire-channel primitives**

Implement paired hinge barrels with an adjustable 180° stop and a separate insulated cable passage; leave no wire path through the pivot pin. Size the passages from the planned conductor bundle, including battery leads and both I²C pairs.

- [ ] **Step 3: Add fit coupons**

Create a small coupon with M2.5 boss/hole fits, Scroll mount-hole fit, and hinge-pin/clearance variants so printer tolerances can be chosen before the full shells are printed.

### Task 3: Display lid and board access

**Files:**
- Create: `hardware/enclosure/case_lid_front.scad`
- Create: `hardware/enclosure/case_lid_back.scad`

**Interfaces:**
- Consumes: `params.scad`, `components.scad`, and helpers from `lib.scad`.
- Produces: `case_lid_front()` and `case_lid_back()` with the RLCD fixed on its four M2.5 holes.

- [ ] **Step 1: Build the display bezel**

Create the screen opening from the active-area dimensions in the spec and leave a non-compressive retaining lip. Keep the screen/spacer from becoming a structural clamping surface.

- [ ] **Step 2: Add four RLCD bosses and rear-component clearances**

Place case bosses on the 85.5 × 62.1 mm hole pattern. Add adjustable keep-outs for the board revision, header, battery-holder remnants, screw heads, and other rear projections.

- [ ] **Step 3: Add service and sound openings**

Add the side-entry USB-C cutout, external PWR/BOOT/KEY actuators, two separate microphone channels, and a recessed speaker pocket with rear outlet. Keep the speaker outlet and microphone paths acoustically separate.

- [ ] **Step 4: Render and inspect the lid**

Render the front and back lid parts with the RLCD reference model. Inspect screen clearance, boss alignment, connector access, button travel, microphone openings, and speaker seating against the actual board drawing and measurements.

### Task 4: Keyboard base and controls

**Files:**
- Create: `hardware/enclosure/keyboard_base.scad`

**Interfaces:**
- Consumes: `params.scad`, `components.scad`, and helpers from `lib.scad`.
- Produces: `keyboard_base()` with CardKB and Scroll mounts, key-cap reference geometry, and a battery/XT60 compartment.

- [ ] **Step 1: Add the CardKB seat and cap envelope**

Seat the 88 × 54 mm CardKB and model removable caps over its keys. Expose cap height as a parameter so the key tops can be aligned close to the Scroll control after a physical height check.

- [ ] **Step 2: Mount Scroll through its factory holes**

Place Scroll to the right of the key field. Use two case bosses aligned to the module's actual holes; parameterize hole spacing/diameter and leave the wheel and push-button unobstructed.

- [ ] **Step 3: Add the rear battery and XT60 pockets**

Place the 18650 near the hinge edge, model the XT60 body and wire bend as keep-outs, and include a removable retention feature. If the original RLCD battery holder remains, keep its protrusion in the lid keep-out instead of deleting it from the model.

- [ ] **Step 4: Render and inspect the lower base**

Render CardKB, caps, Scroll, battery, XT60, and hinge references together. Inspect right-thumb reach and the top-surface alignment between the caps and wheel/button.

### Task 5: Hinges, wiring, and opening sensor

**Files:**
- Create: `hardware/enclosure/hinges.scad`

**Interfaces:**
- Consumes: `params.scad` and hinge/wire/sensor primitives from `lib.scad`.
- Produces: `hinge_pair()` with maximum opening angle 180°, cable paths, reed seat, and magnet seat.

- [ ] **Step 1: Add the two hinges and hard stops**

Place hinges near the left and right sides. Set the limit to 180° and expose hinge offset and barrel clearance as parameters.

- [ ] **Step 2: Route power and buses**

Route battery positive through one mount and negative through the other. Route the CardKB and Scroll SDA/SCL pairs through the hinge passages, with required peripheral supply/ground and a flexible service loop. Keep conductors insulated from screw bosses and clear of pinch surfaces.

- [ ] **Step 3: Add the reed/magnet pair**

Place the reed on the display half and magnet on the base near the edge opposite the hinge. In the closed pose they align; as the lid opens the reed releases. Keep the reed signal local to the RLCD side.

- [ ] **Step 4: Inspect full hinge motion**

Render closed, partially open, and fully open poses. Inspect clearances at both hinges and confirm the wire loop remains slack and outside all pinch zones through the complete 180° sweep.

### Task 6: Assembly, build guide, and print-ready outputs

**Files:**
- Create: `hardware/enclosure/assembly.scad`
- Create: `hardware/enclosure/render.sh`
- Create: `hardware/enclosure/README.md`

**Interfaces:**
- Consumes: all component and case modules from Tasks 1–5.
- Produces: closed/open preview, per-part STL outputs, and assembly instructions.

- [ ] **Step 1: Compose the assembly**

Show closed, 90°, and 180° poses using the same datum for all parts. Keep the component references available as a toggle for visual checking.

- [ ] **Step 2: Add the optional power-module reserve**

If VBUS does not provide 5 V on 18650 power, turn on the `boost_module_present` option and size its pocket from the selected converter before finalizing the lower shell. Keep that pocket optional so it does not consume space when unnecessary.

- [ ] **Step 3: Render all parts and inspect the final envelope**

Render assembly previews and STL parts. Inspect the 180° open pose, closed protection gap, all board access features, Scroll/key alignment, speaker/mic paths, wire loop, and screw access.

- [ ] **Step 4: Document printing and assembly**

In `README.md`, record printer orientation, fastener sizes, wire routing, reed/magnet installation, speaker adhesive seating, CardKB cap installation, Scroll mounting, and the measurements still specific to the user's board.

## Self-Review

- Spec coverage: board bosses/clearances and access features → Task 3; CardKB caps/Scroll mounts/battery placement → Task 4; 180° hinges, split battery leads, both I²C buses, and magnetic open detection → Task 5; speaker, power uncertainty, and closed/open assembly → Tasks 3 and 6.
- Step scan: each step creates one geometry group or one focused inspection artifact; unknown dimensions remain explicit parameters and are measured before final print.
- Interface consistency: all modules consume `params.scad`; component models are references only; `assembly.scad` composes `case_lid_front()`, `case_lid_back()`, `keyboard_base()`, and `hinge_pair()`.
- Review focus: board revision/projections are checked in Tasks 1 and 3; hinge sweep/wire relief in Task 5; Scroll/key alignment in Task 4; audio paths in Task 3; VBUS-dependent boost placement in Task 6.
- Proportion: six tasks separate parameterization, shared primitives, lid, base, hinge, and final assembly; no firmware work is included.
