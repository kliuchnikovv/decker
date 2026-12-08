// Simplified non-printing hardware envelopes for layout and clearance review.
include <params.scad>

module rounded_2d_box(w, d, r) {
  offset(r = r) square([w - 2 * r, d - 2 * r], center = true);
}

module rlcd_board(show_mount_keepouts = true) {
  // Transparent overall envelope preserves the full board thickness in previews.
  color([0.20, 0.30, 0.36, 0.30])
    cube([board_w, board_h, board_t], center = true);

  // Screen glass and active-area reference on the front face.
  color([0.14, 0.17, 0.18, 0.85])
    translate([0, 0, -board_t / 2 - 0.1])
      linear_extrude(height = 0.8)
        rounded_2d_box(screen_glass_w, screen_glass_h, 1.0);
  color([0.32, 0.34, 0.34, 0.65])
    translate([0, 0, -board_t / 2 - 0.1])
      linear_extrude(height = 0.15)
        square([screen_active_w, screen_active_h], center = true);

  // Four mounting holes and their separate screw/boss keep-out envelopes.
  for (sx = [-1, 1], sy = [-1, 1]) {
    translate([sx * board_hole_x, sy * board_hole_y, 0]) {
      color([0.05, 0.05, 0.05, 0.8])
        cylinder(d = board_hole_d, h = board_t + 0.4, center = true);
      if (show_mount_keepouts)
        color([1.0, 0.25, 0.05, 0.16])
          cylinder(d = board_hole_keepout_d, h = board_t + 3.0, center = true);
    }
  }

  // Rear connector/component envelopes. Positions remain adjustable until measured.
  color([0.90, 0.45, 0.10, 0.55])
    translate([board_header_center[0], board_header_center[1],
               board_t / 2 + board_header_h / 2 - 1.0])
      cube([board_header_w, board_header_d, board_header_h], center = true);

  if (battery_holder_present)
    color([0.85, 0.20, 0.16, 0.45])
      translate([battery_holder_center[0], battery_holder_center[1],
                 board_t / 2 + battery_holder_keepout[2] / 2])
        cube(battery_holder_keepout, center = true);
}

module cardkb() {
  color([0.12, 0.18, 0.20, 0.9])
    translate([0, 0, kbd_pcb_t / 2])
      cube([kbd_w, kbd_h, kbd_pcb_t], center = true);

  // Simplified 5 × 13 reference grid; actual key centers are MEASURE values.
  for (row = [0 : kbd_cap_rows - 1], col = [0 : kbd_cap_cols - 1]) {
    x = (col - (kbd_cap_cols - 1) / 2) * kbd_cap_pitch_x;
    y = ((kbd_cap_rows - 1) / 2 - row) * kbd_cap_pitch_y;
    color([0.74, 0.76, 0.70, 0.92])
      translate([x, y, kbd_pcb_t + (kbd_existing_cap_h + kbd_added_cap_h) / 2])
        linear_extrude(height = kbd_existing_cap_h + kbd_added_cap_h,
                       center = true)
          rounded_2d_box(kbd_cap_size_x, kbd_cap_size_y, kbd_cap_corner_r);
  }
}

module scroll_mount_holes() {
  for (sx = [-1, 1])
    translate([sx * scroll_hole_pitch / 2, scroll_hole_row_y, scroll_body_h / 2])
      cylinder(d = scroll_hole_d, h = scroll_body_h + 1, center = true);
}

module scroll_unit() {
  difference() {
    color([0.08, 0.10, 0.12, 0.92])
      translate([0, 0, scroll_body_h / 2])
        cube([scroll_plan_w, scroll_plan_d, scroll_body_h], center = true);
    scroll_mount_holes();
  }

  // Wheel and push button reference features; their exact projection is MEASURE.
  color([0.38, 0.40, 0.40, 1.0])
    translate([0, scroll_plan_d / 2 - 7.0, scroll_body_h - 6.0])
      rotate([90, 0, 0])
        cylinder(d = 12.0, h = 8.0, center = true);
  color([0.75, 0.75, 0.70, 1.0])
    translate([0, -scroll_plan_d / 2 + 5.0, scroll_body_h - 1.5])
      cylinder(d = 4.0, h = 1.5, center = false);
}

module battery_18650() {
  color([0.16, 0.32, 0.20, 0.9])
    translate([0, 0, battery_d / 2])
      rotate([0, 90, 0])
        cylinder(d = battery_d, h = battery_len, center = true);
}

module xt60_connector() {
  color([0.92, 0.54, 0.08, 0.95])
    translate([0, 0, xt60_envelope[2] / 2])
      cube(xt60_envelope, center = true);
}

module speaker() {
  color([0.20, 0.22, 0.24, 0.92])
    translate([0, 0, speaker_t / 2])
      cube([speaker_w, speaker_h, speaker_t], center = true);
}

module hinge_reference(xpos) {
  color([0.82, 0.22, 0.13, 0.75])
    translate([xpos, 0, hinge_barrel_d / 2])
      rotate([0, 90, 0])
        cylinder(d = hinge_barrel_d, h = hinge_lug_w, center = true);
}

module lower_component_layout() {
  // Thin transparent base outline for a plan-view fit check.
  color([0.18, 0.22, 0.24, 0.20])
    translate([0, 0, -base_floor_t / 2])
      cube([base_outer_w, base_outer_d, base_floor_t], center = true);

  translate([kbd_center_x, kbd_center_y, 0]) cardkb();
  translate([scroll_x, scroll_y, 0]) scroll_unit();
  translate([battery_x, battery_y, 0]) battery_18650();
  translate([xt60_center[0], xt60_center[1], 0]) xt60_connector();

  for (sx = [-1, 1])
    hinge_reference(sx * hinge_x_offset);
}

module upper_component_layout() {
  color([0.18, 0.22, 0.24, 0.12])
    cube([lid_outer_w, lid_outer_d, 1.0], center = true);
  translate([0, 0, 1.0 + board_t / 2]) rlcd_board();
  translate([speaker_center[0], speaker_center[1], 1.0 + board_t + 0.8])
    speaker();
}

module component_layout_preview() {
  lower_component_layout();
  translate([0, base_outer_d / 2 + lid_outer_d / 2 + 12.0, 0])
    upper_component_layout();
}

if (preview_components)
  component_layout_preview();
