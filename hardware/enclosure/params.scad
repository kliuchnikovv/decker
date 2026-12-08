// Decker clamshell enclosure parameters. Units: millimeters.
// Set values marked MEASURE from the actual hardware before final printing.

$fn = 48;
preview_components = false; // set true for the component-only layout preview
pose = 180; // hinge assembly preview: 0 closed, 90 upright, 180 flat-open

// ---- RLCD board ----
board_rev = 2; // 1 = V1, 2 = V2; default to the thicker V2 envelope
board_w = 92.5;
board_h = 70.1;
board_t_v1 = 13.5;
board_t_v2 = 14.1;
board_t = board_rev == 1 ? board_t_v1 : board_t_v2;
board_hole_pitch_x = 85.5;
board_hole_pitch_y = 62.1;
board_hole_d = 2.7; // MEASURE actual clearance through the board
board_hole_keepout_d = 8.0; // MEASURE bosses / metal stand-off envelope

screen_active_w = 84.8;
screen_active_h = 63.6;
screen_glass_w = 91.0;
screen_glass_h = 67.6;
screen_window_w = 86.0;
screen_window_h = 64.8;

// Rear projections and board controls: verify orientation against the actual board.
board_header_w = 20.0;
board_header_d = 5.5;
board_header_h = 9.0;
board_header_center = [0, 0]; // MEASURE exact location
battery_holder_present = false; // set true if the soldered holder remains on the RLCD
battery_holder_keepout = [68.0, 22.0, 5.0]; // MEASURE remnant dimensions
battery_holder_center = [0, -23.0]; // MEASURE exact location

usb_from_left_edge = 30.0; // MEASURE reference end and connector position
usb_edge = "left"; // side-entry cutout; never move this to the front/rear face
usb_cutout_w = 12.0; // MEASURE connector body and insertion clearance
usb_cutout_h = 6.5; // MEASURE connector body and insertion clearance
usb_plug_clearance = 4.0; // MEASURE width needed for the cable plug
button_from_left_edge = 35.0; // MEASURE reference end and button position
button_count = 3; // PWR / BOOT / KEY; verify physical arrangement
button_pitch = 6.0; // MEASURE
button_cap_d = 4.0;
mic_inset_from_corner = 12.0; // MEASURE against actual microphone ports
mic_port_d = 1.2;

// ---- Enclosure envelope ----
wall = 2.0;
fit_clearance = 0.30;
lid_outer_w = 124.0; // widened to cover the right-side Scroll when closed
lid_outer_d = 90.0;
lid_front_t = 2.0;
lid_back_t = 2.0;
lid_front_standoff = 0.0;
rear_projection_clearance = 2.0;
lid_back_depth = board_t + board_header_h + lid_back_t + rear_projection_clearance;
lid_rim_r = 3.0;
edge_chamfer = 1.0;
base_outer_w = 124.0;
base_outer_d = 88.0;
base_corner_r = 4.0;
base_floor_t = 2.0;

// ---- CardKB and added keycaps ----
kbd_w = 88.0;
kbd_h = 54.0;
kbd_pcb_t = 5.0;
kbd_existing_cap_h = 1.5;
kbd_added_cap_h = 2.0; // MEASURE; tune against Scroll control height
kbd_front_clearance = 3.0;
kbd_scroll_gap = 2.0;
kbd_group_w = kbd_w + kbd_scroll_gap + 24.0;
kbd_center_x = -kbd_group_w / 2 + kbd_w / 2;
kbd_center_y = -base_outer_d / 2 + wall + kbd_front_clearance + kbd_h / 2;

// Simplified cap grid is only a layout reference; exact per-key footprints are MEASURE.
kbd_cap_rows = 5;
kbd_cap_cols = 13;
kbd_cap_pitch_x = 6.0; // MEASURE key centers
kbd_cap_pitch_y = 9.0; // MEASURE key centers
kbd_cap_size_x = 5.2;
kbd_cap_size_y = 7.0;
kbd_cap_corner_r = 0.8;

// ---- M5Stack Unit Scroll ----
scroll_body_w = 32.0;
scroll_body_d = 24.0;
scroll_body_h = 18.9;
scroll_plan_w = 24.0; // rotate module so its 24 mm side is beside the keyboard
scroll_plan_d = 32.0;
scroll_hole_pitch = 16.0; // official outline; confirm on the received unit
scroll_hole_row_y = -4.0; // 12 mm from one end of the 32 mm side; verify orientation
scroll_hole_d = 2.8; // MEASURE actual hole diameter
scroll_hole_keepout_d = 5.0;
scroll_x = kbd_center_x + kbd_w / 2 + kbd_scroll_gap + scroll_plan_w / 2;
scroll_y = kbd_center_y;
scroll_recess_d = 0.0; // MEASURE needed recess to align wheel with added keycaps
base_rim_h = max(17.0, scroll_body_h + base_floor_t); // sized for the Scroll body's vertical envelope

// ---- Battery and XT60 ----
battery_d = 18.4;
battery_len = 65.0;
battery_hinge_clearance = 2.0;
battery_x = 0.0;
battery_y = base_outer_d / 2 - wall - battery_hinge_clearance - battery_d / 2;
xt60_envelope = [28.0, 14.0, 10.0]; // MEASURE connector and strain-relief dimensions
xt60_center = [battery_len / 2 + 5.0, battery_y]; // MEASURE cable exit/orientation

// ---- Recessed speaker pocket behind the display ----
speaker_w = 20.0;
speaker_h = 40.0;
speaker_t = 5.0;
speaker_center = [49.0, 0.0]; // MEASURE a clear rear-face location; avoid board projections
speaker_adhesive_h = 0.3; // MEASURE
speaker_pocket_clearance = 0.3;
speaker_recess_depth = 5.0; // keep the display centered; validate against rear projections
speaker_outlet_w = 8.0; // MEASURE outlet geometry; do not cover it with adhesive/solid wall
speaker_outlet_h = 24.0;

// ---- Hinge, wiring, and opening detector ----
max_open_angle = 180.0;
hinge_axis_y = base_outer_d / 2;
hinge_x_offset = base_outer_w / 2 - 7.0;
hinge_barrel_d = 7.0;
hinge_pin_d = 2.2; // MEASURE chosen pin/fastener
hinge_clearance = 0.35;
hinge_lug_w = 9.0;
wire_channel_w = 10.0;
wire_channel_h = 5.0;
battery_wire_d = 1.4; // MEASURE from current and wire insulation
signal_wire_d = 0.7;
reed_body_d = 3.2;
reed_body_l = 14.0;
reed_pocket_clearance = 0.2;
magnet_d = 6.0;
magnet_h = 2.0;
reed_magnet_center_x = 0.0;
reed_edge_offset = 8.0; // near the edge opposite the hinge

// ---- Optional peripheral 5 V boost pocket ----
boost_module_present = false; // enable only after confirming VBUS on battery
boost_module_envelope = [24.0, 18.0, 8.0]; // MEASURE selected module before enabling
boost_module_center = [0.0, 0.0];

// ---- Derived coordinates ----
board_hole_x = board_hole_pitch_x / 2;
board_hole_y = board_hole_pitch_y / 2;
base_inner_w = base_outer_w - 2 * wall;
base_inner_d = base_outer_d - 2 * wall;
lid_board_center_y = 0.0;

assert(board_rev == 1 || board_rev == 2, "board_rev must be 1 or 2");
assert(lid_outer_w >= base_outer_w, "closed lid must cover the base width");
assert(base_outer_w - 2 * wall >= kbd_w + kbd_scroll_gap + scroll_plan_w,
       "base width too small for CardKB and Scroll with case walls");
assert(base_outer_d - 2 * wall >= kbd_h + battery_d + 2 * fit_clearance,
       "base depth too small for CardKB and rear battery band");
