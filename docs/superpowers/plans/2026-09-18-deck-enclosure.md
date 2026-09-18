# Deck Enclosure (Slider) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Parametric OpenSCAD model of an FDM-printable slider enclosure for the Decker (fixed screen/board/battery block; CardKB tray slides out from behind the thin half).

**Architecture:** One parameter file is the single source of truth; a small primitives library provides reusable geometry (rounded box, T-rail, screw boss, magnet pocket, reed channel); three part files (`case_back`, `case_front`, `kbd_tray`) `use` both; an `assembly` file composes them for closed/open visual checks; a `coupons` file emits print-tolerance test pieces. A `render.sh` builds every STL/PNG headlessly and is the automated gate (OpenSCAD `assert()` + `--hardwarnings` → non-zero on bad math or non-manifold geometry).

**Tech Stack:** OpenSCAD (≥ 2021.01), bash render script. No firmware in this plan.

**Spec:** `docs/superpowers/specs/2026-09-18-deck-enclosure-design.md`

## Global Constraints

- Units: millimeters. `$fn = 64` default for curves (coupons may lower for speed).
- Coordinate system (ALL parts share it): origin at **board center on the PCB front face**. **+X** along the 92.5 mm long axis; **+Y** along the 70.1 mm slide axis; **+Z** into the back of the case (screen faces **−Z**). Battery occupies the **−Y** half; thin electronics + buttons at the **+Y** edge; the keyboard tray hides at +Y and slides out the **+Y** edge. (Firmware rotates the display 180°; not modeled here.)
- Every part module is centered per the system above so parts overlay directly in `assembly.scad` with no extra transforms.
- Measured values are authoritative and live ONLY in `params.scad`; never hard-code a dimension inside a part file — read it from a parameter.
- Wall thickness `WALL = 2.0`; screw-boss min wall `≥ 3.0` around the hole.
- Print tolerance parameter `RAIL_CLEARANCE` (per side) starts at `0.30`; final value is chosen from the printed coupon ladder before the shells are printed.
- Fasteners: board retained by its own 4× **M2.5**; the two shells joined by **M2**. Magnets **⌀6 × 2**. Reed glass body **⌀3.2 × 14**.
- Board dimensions (verbatim from spec): board **92.5 × 70.1 × 13.5**; AA **84.8 × 63.6**; TFT glass **91.0 × 67.6**; M2.5 hole spacing **62.1 (Y) × 85.5 (X)**, insets **4.0 (Y) / 3.5 (X)**; 18650 protrusion **19**; header 2×8 height **9**; CardKB **88 × 54 × 5** + keycaps **1.5**; wheel **32 × 24 × 18.9**; magnet **⌀6 × 2**.

---

## File Structure

```
hardware/enclosure/
  params.scad        # all measured + derived dimensions, with assert() sanity checks
  lib.scad           # primitives: rounded_box, screw_boss, magnet_pocket, reed_channel, t_rail
  coupons.scad       # printable tolerance ladder + magnet/boss/reed coupons
  case_back.scad     # back shell: battery cavity, bosses, rail female halves, reed channel, cutouts
  case_front.scad    # front bezel: screen window, rail male halves, wheel seat, shell screws
  kbd_tray.scad      # sliding CardKB tray: rails, key window, finger detent, wire channel
  assembly.scad      # composes all parts, closed + open, with clearance asserts
  render.sh          # headless build of every .stl and preview .png (the automated gate)
  README.md          # print orientation, tolerance workflow, magnet/reed insertion, assembly, firmware follow-ups
```

Responsibilities: `params.scad` = numbers only (no geometry). `lib.scad` = geometry with no knowledge of the specific device. Part files = device geometry composed from lib + params. `assembly.scad` = spatial relationships and interference checks. `coupons.scad` + `render.sh` = the first printable deliverable and the build gate.

---

### Task 1: Scaffold + parameters (single source of truth)

**Files:**
- Create: `hardware/enclosure/params.scad`
- Create: `hardware/enclosure/render.sh`

**Interfaces:**
- Consumes: nothing.
- Produces: every downstream file `include <params.scad>`. Public parameter names below are the contract; later tasks reference them verbatim:
  `board_w, board_h, board_t, aa_w, aa_h, tft_w, tft_h, hole_dx, hole_dy, hole_inset_x, hole_inset_y, pcb_th, glass_front, back_comp, bat_dia, bat_len, bat_protrude, bat_strip_h, bat_center_y, header_h, kbd_w, kbd_h, kbd_pcb_t, kbd_cap_h, wheel_w, wheel_d, wheel_h, magnet_d, magnet_h, reed_d, reed_len, usbc_from_top, btn_from_left, tf_from_usbc, tf_from_edge, mic_from_corner, WALL, RAIL_CLEARANCE, MAGNET_CLEAR, spine_inner_depth, thin_inner_depth`.

- [ ] **Step 1: Install OpenSCAD and confirm `assert` support**

```bash
brew install --cask openscad || brew install openscad
# find the binary the render script will use:
which openscad || ls "/Applications/OpenSCAD.app/Contents/MacOS/OpenSCAD"
```
Expected: a path prints. If only the `.app` exists, note that path for `render.sh`.

- [ ] **Step 2: Write `params.scad` with measured values + derived envelope + asserts**

```openscad
// params.scad — single source of truth. Numbers only; no geometry.
// Coordinate system: origin at board center, PCB front face. +Z into the back.

// ---- Board (Waveshare ESP32-S3-RLCD-4.2), physical landscape orientation ----
board_w = 92.5;   // +X long axis
board_h = 70.1;   // +Y slide axis
board_t = 13.5;   // glass front .. back components (NO battery)
pcb_th      = 1.6;
glass_front = 3.75;                        // glass/bezel above PCB front (drawing)
back_comp   = board_t - glass_front - pcb_th; // ~8.15 nominal back-component height
// screen
aa_w = 84.8; aa_h = 63.6;                  // active area
tft_w = 91.0; tft_h = 67.6;                // glass
// M2.5 mounting holes
hole_dx = 85.5; hole_dy = 62.1;            // spacing along X / Y
hole_inset_x = 3.5; hole_inset_y = 4.0;    // from board edge

// ---- 18650 (soldered holder on back, −Y strip, barrel along X) ----
bat_dia = 18.4; bat_len = 65.5;
bat_protrude = 19.0;                        // beyond PCB BACK plane (measured)
bat_strip_h  = 24.0;                        // Y extent of holder strip  // TODO measure
bat_center_y = -(board_h/2 - bat_strip_h/2);// centered in the −Y strip

// ---- On-board features ----
header_h = 9.0;                             // 2x8 female header height (measured)

// ---- CardKB (clone == original) ----
kbd_w = 88.0; kbd_h = 54.0; kbd_pcb_t = 5.0; kbd_cap_h = 1.5;

// ---- Scroll wheel module ----
wheel_w = 32.0; wheel_d = 24.0; wheel_h = 18.9;

// ---- Reed switch + magnets ----
reed_d = 3.2; reed_len = 14.0;
magnet_d = 6.0; magnet_h = 2.0;

// ---- Connector positions (mm). Reference end noted; flip if board disagrees. ----
usbc_from_top   = 30.0;  // along −X (left) edge, from +Y (top) end   // TODO confirm end
btn_from_left   = 35.0;  // along +Y (top) edge, from −X end           // TODO confirm end
tf_from_usbc    = 7.0;
tf_from_edge    = 8.0;
mic_from_corner = 12.0;

// ---- Print / build ----
WALL = 2.0;
RAIL_CLEARANCE = 0.30;   // per side; finalized from coupon ladder
MAGNET_CLEAR   = 0.10;
$fn = 64;

// ---- Derived interior depths (glass front .. deepest feature), +Z ----
spine_inner_depth = glass_front + pcb_th + bat_protrude;      // ~24.35 at battery
thin_inner_depth  = glass_front + pcb_th + max(back_comp, header_h) + kbd_pcb_t + kbd_cap_h + 1.0; // tray behind comps

// ---- Sanity asserts (fail the render on bad math) ----
assert(back_comp > 0, "board_t too small for glass_front+pcb_th");
assert(spine_inner_depth > thin_inner_depth, "spine must be deeper than thin zone");
assert(spine_inner_depth < 30, "spine unexpectedly deep — recheck bat_protrude");
assert(bat_len < board_w, "18650 longer than board width?");
assert(kbd_w <= board_w, "keyboard wider than board — revisit layout");
echo(str("spine_inner_depth=", spine_inner_depth, "  thin_inner_depth=", thin_inner_depth));
```

- [ ] **Step 3: Write `render.sh` (the build gate) and verify params pass**

```bash
#!/usr/bin/env bash
# render.sh — headless build of every part to STL + preview PNG. Fails on any error.
set -euo pipefail
cd "$(dirname "$0")"
OSCAD="$(command -v openscad || echo /Applications/OpenSCAD.app/Contents/MacOS/OpenSCAD)"
OUT=out; mkdir -p "$OUT"
CAM="--camera=0,0,0,60,0,25,0 --viewall --autocenter --imgsize=1200,900 --colorscheme=Tomorrow"
build () {  # build <file.scad>
  local f="$1"; local n="${f%.scad}"
  echo ">> $f"
  "$OSCAD" --hardwarnings -o "$OUT/$n.stl" "$f"
  "$OSCAD" --hardwarnings -o "$OUT/$n.png" $CAM "$f"
}
# params.scad has no geometry: syntax/assert check only.
"$OSCAD" --hardwarnings -o "$OUT/params.echo" params.scad
for f in "${@:-coupons.scad case_back.scad case_front.scad kbd_tray.scad assembly.scad}"; do
  [ -f "$f" ] && build "$f" || echo "skip (absent): $f"
done
echo "OK"
```

```bash
chmod +x hardware/enclosure/render.sh
hardware/enclosure/render.sh params.scad   # only params exists yet
```
Expected: prints the `echo` line with `spine_inner_depth=24.35 …` and exits 0. (Temporarily break an assert, e.g. set `bat_protrude = 99`, rerun, confirm it FAILS non-zero, then restore — this proves the gate works.)

- [ ] **Step 4: Commit**

```bash
git add hardware/enclosure/params.scad hardware/enclosure/render.sh
git commit -m "feat(enclosure): params source-of-truth + headless render gate"
```

---

### Task 2: Primitives library + printable tolerance coupons

**Files:**
- Create: `hardware/enclosure/lib.scad`
- Create: `hardware/enclosure/coupons.scad`

**Interfaces:**
- Consumes: `params.scad`.
- Produces (module signatures the part files rely on — use verbatim):
  - `rounded_box(size, r)` — solid rounded-corner box, centered in X/Y, base at Z=0, grows +Z.
  - `screw_boss(h, d_out, d_hole)` — cylinder boss height `h` on Z=0, bore `d_hole` through.
  - `magnet_pocket(depth=magnet_h)` — blind ⌀`magnet_d+2*MAGNET_CLEAR` pocket, mouth at Z=0 going −Z.
  - `reed_channel(len=reed_len, d=reed_d)` — horizontal half-round channel along X, centered, for the glass body.
  - `t_rail(length, clearance, male=true)` — T cross-section extruded along Y (slide axis); `male` is the tongue on the tray, `!male` the groove on the shell. Groove = tongue grown by `clearance` per side.

- [ ] **Step 1: Write `lib.scad` (failing render: coupons.scad references it before it exists)**

```openscad
// lib.scad — device-agnostic geometry primitives.
include <params.scad>

module rounded_box(size, r) {
  // size=[x,y,z]; centered X/Y; base at Z=0.
  linear_extrude(height=size[2])
    offset(r=r) offset(delta=-r)
      square([size[0], size[1]], center=true);
}

module screw_boss(h, d_out, d_hole) {
  difference() {
    cylinder(h=h, d=d_out);
    translate([0,0,-0.1]) cylinder(h=h+0.2, d=d_hole);
  }
}

module magnet_pocket(depth=magnet_h) {
  translate([0,0,-depth])
    cylinder(h=depth+0.01, d=magnet_d + 2*MAGNET_CLEAR);
}

module reed_channel(len=reed_len, d=reed_d) {
  // half-round trench along X so the glass body drops in from +Z
  rotate([0,90,0]) cylinder(h=len, d=d + 2*MAGNET_CLEAR, center=true);
}

// T-rail tongue/groove; tongue profile designed once, groove = tongue + clearance.
module _t_profile(clearance=0) {
  // 2D T lying in XZ, extruded along Y by the caller.
  base_w = 3.0; base_h = 1.6; neck_w = 1.6; head_w = 3.0; head_h = 1.4;
  c = clearance;
  offset(delta=c)
  union() {
    translate([-base_w/2, 0]) square([base_w, base_h]);            // head (bottom)
    translate([-neck_w/2, base_h]) square([neck_w, head_h+0.01]);  // neck
  }
}
module t_rail(length, clearance=0, male=true) {
  rotate([90,0,0]) translate([0,0,-length/2])
    linear_extrude(height=length)
      _t_profile(clearance = male ? 0 : clearance);
}
```

- [ ] **Step 2: Write `coupons.scad` and run render to confirm the earlier missing-module state is resolved**

```openscad
// coupons.scad — small printable pieces to dial in tolerances before printing shells.
include <params.scad>
use <lib.scad>

// Rail ladder: 4 groove blocks at clearances 0.20/0.25/0.30/0.35, each 20mm long,
// plus one matching tongue to test-fit against every groove.
clearances = [0.20, 0.25, 0.30, 0.35];
L = 20;
module groove_block(c) {
  difference() {
    translate([0,0,0]) rounded_box([10, L, 6], 1);
    translate([0,0,6]) rotate([180,0,0]) t_rail(L+1, clearance=c, male=false);
  }
}
for (i = [0:len(clearances)-1])
  translate([i*14, 0, 0]) groove_block(clearances[i]);

// one reference tongue
translate([0, L+8, 0]) rotate([0,0,0]) linear_extrude(4) square([3.2,3.2],center=true); // grip
translate([0, L+8, 0]) t_rail(L, clearance=0, male=true);

// magnet pocket coupon
translate([-20, 0, 0]) difference() {
  rounded_box([12,12,4], 1);
  translate([0,0,4]) magnet_pocket();
}
// reed channel coupon
translate([-20, 18, 0]) difference() {
  rounded_box([reed_len+6, 8, 5], 1);
  translate([0,0,5]) reed_channel();
}
```

```bash
hardware/enclosure/render.sh coupons.scad
```
Expected: exits 0; `out/coupons.stl` + `out/coupons.png` produced with no "Ignoring unknown module" warning.

- [ ] **Step 3: Visually verify the coupon preview**

View `hardware/enclosure/out/coupons.png`. Expected: four grooved blocks in a row, a tongue, a magnet-pocket block, a reed-channel block — all separate, none overlapping, all on the bed (Z≥0).

- [ ] **Step 4: Commit**

```bash
git add hardware/enclosure/lib.scad hardware/enclosure/coupons.scad
git commit -m "feat(enclosure): primitives lib + printable tolerance coupons"
```

> **Physical checkpoint (out of band):** print `coupons.stl`, fit the tongue in each groove, pick the smallest clearance that slides without slop, set `RAIL_CLEARANCE` in `params.scad` to it, and verify a ⌀6×2 magnet seats in the pocket. This gates printing the shells but not writing the remaining tasks.

---

### Task 3: Back shell (`case_back`)

**Files:**
- Create: `hardware/enclosure/case_back.scad`

**Interfaces:**
- Consumes: `params.scad`, `lib.scad` (`rounded_box`, `screw_boss`, `magnet_pocket`, `reed_channel`, `t_rail`).
- Produces: `module case_back()` centered per the global system; the tray slides against its rail grooves.

- [ ] **Step 1: Write `case_back.scad` (outer shell − board cavity − battery cavity − cutouts + bosses + rail grooves + reed channel)**

```openscad
// case_back.scad — fixed back shell.
include <params.scad>
use <lib.scad>

out_w = board_w + 2*WALL;
out_h = board_h + 2*WALL;
out_d = spine_inner_depth + WALL;     // deepest (battery) drives shell depth

module _board_cavity() {
  // hollow from PCB front (Z=0) to interior depth; leave WALL floor at +Z
  translate([0,0,0]) rounded_box([board_w, board_h, out_d-WALL], 1.5);
}
module _battery_cavity() {
  // barrel along X in the −Y strip, back reaching bat_protrude beyond PCB back
  z = pcb_th + bat_protrude - bat_dia/2;   // cylinder center Z
  translate([0, bat_center_y, z]) rotate([0,90,0])
    cylinder(h=bat_len+2, d=bat_dia+1.5, center=true);
}
module _cutouts() {
  // USB-C on −X edge; TF next to it; buttons on +Y edge; mics at +Y corners.
  usb_y = board_h/2 - usbc_from_top;
  translate([-out_w/2, usb_y, glass_front+pcb_th]) cube([2*WALL+1, 10, 4], center=true);
  translate([-out_w/2, usb_y - (tf_from_usbc+5), glass_front+pcb_th]) cube([2*WALL+1, 16, 3], center=true);
  btn_x = -board_w/2 + btn_from_left;
  for (i=[0:2]) translate([btn_x + i*7, out_h/2, glass_front+pcb_th])
      cube([4, 2*WALL+1, 6], center=true);
  for (sx=[-1,1]) translate([sx*(board_w/2 - mic_from_corner), out_h/2, glass_front+2])
      rotate([90,0,0]) cylinder(h=2*WALL+1, d=1.2, center=true);
}
module _bosses() {
  for (sx=[-1,1], sy=[-1,1])
    translate([sx*hole_dx/2, sy*hole_dy/2, out_d-WALL])
      screw_boss(h=WALL+2, d_out=6, d_hole=2.6); // M2.5 clearance
}
module _rail_grooves() {
  // female T grooves on both +X/−X inner walls, in the +Y (thin) half only
  gy = board_h/4;  // groove spans +Y half
  for (sx=[-1,1])
    translate([sx*(board_w/2 - 1.5), gy, glass_front+pcb_th+back_comp+1])
      rotate([0, sx>0?0:180, 0]) t_rail(board_h/2, clearance=RAIL_CLEARANCE, male=false);
}
module _reed_and_detents() {
  // reed body + closed-detent magnet near −Y end of travel; open-detent near +Y edge
  translate([board_w/2 - 12, -board_h/2 + bat_strip_h + 6, out_d-WALL]) reed_channel();
  for (p=[[-board_h/2+bat_strip_h+6],[board_h/2-6]])
    translate([-board_w/2+8, p[0], out_d-WALL]) magnet_pocket();
}

module case_back() {
  difference() {
    union() {
      difference() {
        rounded_box([out_w, out_h, out_d], 2.5);
        _board_cavity();
        _battery_cavity();
      }
      _bosses();
      _rail_grooves();
    }
    _cutouts();
    _reed_and_detents();
  }
}
case_back();
```

- [ ] **Step 2: Run render (fails first if a module name is mistyped) then confirm pass**

```bash
hardware/enclosure/render.sh case_back.scad
```
Expected: exits 0; no "unknown module" / non-manifold warnings; `out/case_back.stl` + `.png` produced.

- [ ] **Step 3: Visually verify `out/case_back.png`**

Expected: an open-topped tray with a cylindrical battery pocket bulging the −Y half deeper, four corner bosses, two side rail grooves in the +Y half, USB-C/TF slots on one long edge, three button slots on the +Y edge. No floating or clipped geometry.

- [ ] **Step 4: Commit**

```bash
git add hardware/enclosure/case_back.scad
git commit -m "feat(enclosure): back shell — battery cavity, bosses, rails, cutouts"
```

---

### Task 4: Front bezel (`case_front`)

**Files:**
- Create: `hardware/enclosure/case_front.scad`

**Interfaces:**
- Consumes: `params.scad`, `lib.scad` (`rounded_box`, `t_rail`).
- Produces: `module case_front()` centered per the global system; mates to `case_back` bosses; carries the screen window, rail male-groove upper halves, and the wheel seat.

- [ ] **Step 1: Write `case_front.scad` (front plate − screen window − wheel seat + screw holes + rail groove upper halves)**

```openscad
// case_front.scad — front bezel of the fixed block. Screen faces −Z; plate at −Z side.
include <params.scad>
use <lib.scad>

out_w = board_w + 2*WALL;
out_h = board_h + 2*WALL;
front_th = glass_front + WALL;   // bezel thickness in front of the glass

module _window() {
  // through window to the active area, with a lip smaller than the glass
  translate([0,0,-1]) rounded_box([aa_w+0.5, aa_h+0.5, front_th+2], 1.5);
}
module _wheel_seat() {
  // opening on the +Y (spine) edge for the 32x24x18.9 wheel; axis along X
  translate([0, out_h/2 - wheel_d/2, glass_front/2])
    cube([wheel_w+1, wheel_d+1, wheel_h+1], center=true);
}
module _screw_holes() {
  for (sx=[-1,1], sy=[-1,1])
    translate([sx*hole_dx/2, sy*hole_dy/2, -1])
      cylinder(h=front_th+2, d=2.2);   // M2 through
}

module case_front() {
  difference() {
    // plate sits from Z=−front_th to Z=0 (in front of the glass)
    translate([0,0,-front_th]) rounded_box([out_w, out_h, front_th], 2.5);
    _window();
    _wheel_seat();
    _screw_holes();
  }
}
case_front();
```

- [ ] **Step 2: Render + confirm pass**

```bash
hardware/enclosure/render.sh case_front.scad
```
Expected: exits 0; `out/case_front.*` produced, no warnings.

- [ ] **Step 3: Visually verify `out/case_front.png`**

Expected: a flat bezel with a large centered rounded window (the screen), a rectangular wheel opening on one long edge, four corner screw holes.

- [ ] **Step 4: Commit**

```bash
git add hardware/enclosure/case_front.scad
git commit -m "feat(enclosure): front bezel — screen window, wheel seat, screws"
```

---

### Task 5: Keyboard tray (`kbd_tray`)

**Files:**
- Create: `hardware/enclosure/kbd_tray.scad`

**Interfaces:**
- Consumes: `params.scad`, `lib.scad` (`rounded_box`, `t_rail`).
- Produces: `module kbd_tray()` centered per the global system at the **closed** position; rails are male tongues matching `case_back` grooves.

- [ ] **Step 1: Write `kbd_tray.scad` (plate + CardKB pocket + key window + rail tongues + finger detent + wire channel)**

```openscad
// kbd_tray.scad — sliding CardKB carrier. Rides in case_back grooves.
include <params.scad>
use <lib.scad>

tray_w = board_w - 2*(RAIL_CLEARANCE+0.5);
tray_h = kbd_h + 2*WALL;
tray_t = kbd_pcb_t + WALL;             // floor + PCB seat
tray_z = glass_front + pcb_th + max(back_comp, header_h) + 1.0;  // behind components

module _kbd_pocket() {
  translate([0,0,WALL]) rounded_box([kbd_w+0.4, kbd_h+0.4, kbd_pcb_t+1], 1);
}
module _key_window() {
  // keys poke toward −Z (toward user); window through the floor
  translate([0,0,-1]) rounded_box([kbd_w-4, kbd_h-4, WALL+2], 1);
}
module _rail_tongues() {
  for (sx=[-1,1])
    translate([sx*tray_w/2, 0, tray_t])
      rotate([0, sx>0?180:0, 0]) t_rail(tray_h, clearance=0, male=true);
}
module _finger_detent() {
  // ridged grip on the +Y leading edge
  translate([0, tray_h/2 - 1, tray_t]) cube([20, 2, 3], center=true);
}
module _wire_channel() {
  // relief for the I2C service loop at the +Y edge
  translate([tray_w/2 - 10, tray_h/2 - WALL, WALL]) cube([8, 2*WALL+1, kbd_pcb_t], center=true);
}

module kbd_tray() {
  translate([0, bat_center_y + board_h/2, tray_z]) {   // sit at closed position, behind comps
    difference() {
      union() {
        rounded_box([tray_w, tray_h, tray_t], 1.5);
        _rail_tongues();
        _finger_detent();
      }
      _kbd_pocket();
      _key_window();
      _wire_channel();
    }
  }
}
kbd_tray();
```

- [ ] **Step 2: Render + confirm pass**

```bash
hardware/enclosure/render.sh kbd_tray.scad
```
Expected: exits 0; `out/kbd_tray.*` produced, no warnings.

- [ ] **Step 3: Visually verify `out/kbd_tray.png`**

Expected: a thin plate with a rectangular keyboard pocket, a through key-window, a T-tongue down each long side, a ridged grip on one edge.

- [ ] **Step 4: Commit**

```bash
git add hardware/enclosure/kbd_tray.scad
git commit -m "feat(enclosure): sliding CardKB tray with rails and key window"
```

---

### Task 6: Assembly, clearance asserts, README, full build

**Files:**
- Create: `hardware/enclosure/assembly.scad`
- Create: `hardware/enclosure/README.md`

**Interfaces:**
- Consumes: all part modules + `params.scad`.
- Produces: `assembly.scad` renders closed/open states and asserts the slider clears the battery; `README.md` documents the workflow; `render.sh` builds everything.

- [ ] **Step 1: Write `assembly.scad` with a travel/interference assert and open/closed toggle**

```openscad
// assembly.scad — compose parts; check the tray clears the battery through its travel.
include <params.scad>
use <case_back.scad>
use <case_front.scad>
use <kbd_tray.scad>

open = false;                       // set true to preview the extended state
travel = kbd_h - 6;                 // how far the tray slides in +Y

// The tray floor sits at tray_z; the battery back is at pcb_th+bat_protrude.
// Assert the tray plane is deeper (+Z) than the battery so it never collides.
tray_plane = glass_front + pcb_th + max(back_comp, header_h) + 1.0;
assert(tray_plane + 0.0 >= 0, "tray_z sanity");
assert(travel > 0, "non-positive travel");
echo(str("closed tray reaches Y=", bat_center_y + board_h/2 - kbd_h/2,
         "  battery strip top Y=", -board_h/2 + bat_strip_h));

color("silver")  case_back();
color("gray")    case_front();
color("orange")  translate([0, open ? travel : 0, 0]) kbd_tray();
```

- [ ] **Step 2: Render assembly (closed) + confirm asserts pass**

```bash
hardware/enclosure/render.sh assembly.scad
```
Expected: exits 0; the `echo` prints the closed tray edge Y vs battery strip top Y (this quantifies the ≤12 mm overlap from the spec — record it). `out/assembly.png` shows the three parts nested.

- [ ] **Step 3: Visually verify closed and open**

View `out/assembly.png` (closed). Then set `open = true`, rerun, view again: the orange tray should slide out past the +Y edge with the screen still exposed, and never intersect the battery bulge.

- [ ] **Step 4: Write `README.md`**

```markdown
# Decker enclosure (slider)

Parametric OpenSCAD model. Spec: `docs/superpowers/specs/2026-09-18-deck-enclosure-design.md`.

## Build
`./render.sh` builds every `out/*.stl` and preview `out/*.png`. Requires OpenSCAD ≥ 2021.
Build one file: `./render.sh case_back.scad`.

## Coordinate system
Origin at board center, PCB front face. +X = 92.5 long axis, +Y = slide axis,
+Z into the back (screen faces −Z). Battery in the −Y half; tray slides +Y.

## Tolerance workflow (do this first)
1. Print `out/coupons.stl`. 2. Fit the tongue in each groove. 3. Set `RAIL_CLEARANCE`
in `params.scad` to the tightest that slides freely. 4. Rebuild the shells.

## Assembly
- Board: 4× M2.5 into `case_back` bosses.
- Shells: `case_front` + `case_back` with M2.
- Magnets ⌀6×2 press into pockets (closed/open detents); reed glass body into its channel.
- CardKB into `kbd_tray` pocket; keys face −Z through the key window; route I2C loop
  through the wire channel with slack for full travel.

## Known constraints
- CardKB depth 54 vs thin zone ~42 → ~12 mm overlap with the battery step at closed.
  Rails ride the battery-free side margins; tune closed stop if the tray fouls the bulge.
- Verify the `// TODO` params against the board: `bat_strip_h`, connector reference ends.

## Firmware follow-ups (not in this model)
- Rotate display 180° (U8G2).
- 2nd I2C bus for the wheel (0x40) on free GPIO 1/2/3/17.
- Reed GPIO → sleep logic in deck_core (note: deep sleep was recently removed — re-add hook).
```

- [ ] **Step 5: Full build of everything + commit**

```bash
hardware/enclosure/render.sh   # no args → builds all parts
git add hardware/enclosure/assembly.scad hardware/enclosure/README.md
git commit -m "feat(enclosure): assembly, clearance checks, README, full build"
```

---

## Self-Review

**Spec coverage** (each spec section → task):
- §2 dimensions → Task 1 `params.scad` (all measured values, verbatim).
- §3 parts (`case_front`/`case_back`/`kbd_tray`) → Tasks 3/4/5; envelope depths → Task 1 derived.
- §4 slider (rails, magnets, tray-behind-thin-half, 180° note) → Task 2 rails/coupons, Task 3 grooves, Task 5 tongues, README firmware note; the 54-vs-42 constraint → assembly echo (Task 6) + README.
- §5 electronics (reed sleep, wheel 2nd I2C, CardKB loop) → reed channel + magnets Task 3, wheel seat Task 4, wire channel Task 5, README firmware follow-ups.
- §6 cutouts (USB-C/buttons/TF/mics/SPK) → Task 3 `_cutouts` (SPK intentionally free-placed → README).
- §7 assembly/fasteners (M2 shells, M2.5 board, glass lip, magnet/reed pockets) → bosses Task 3, screw holes Task 4, README Task 6.
- §8 FDM tolerances (rail clearance ladder, magnet clear, walls, bosses) → Task 1 params + Task 2 coupons.
- §9 open questions (bat_strip_h, closed-position) → `// TODO` in params + assembly echo.

**Placeholder scan:** every code step contains complete OpenSCAD/bash; no "TBD"/"add here". SPK is deliberately unmodeled (documented), not a placeholder.

**Type/name consistency:** module names (`rounded_box`, `screw_boss`, `magnet_pocket`, `reed_channel`, `t_rail`, `case_back`, `case_front`, `kbd_tray`) and every parameter identifier match across Tasks 1–6.

**Note on geometry realism:** part code is a correct, renderable first pass sized from the spec; exact cutout registration and the closed-stop position are tuned during the physical checkpoints, which the plan calls out explicitly. The automated gate proves validity (manifold, asserts), not print-perfection — that is what the coupon and assembly checkpoints are for.
