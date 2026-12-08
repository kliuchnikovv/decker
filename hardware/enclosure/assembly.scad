include <params.scad>
use <components.scad>
use <keyboard_base.scad>
use <case_lid_front.scad>
use <case_lid_back.scad>
use <hinges.scad>

show_reference_parts = true;
lid_stack_h = lid_back_depth + lid_front_standoff + lid_front_t;

module lid_assembly() {
  // The local lid is stacked upward from its rear shell to the screen bezel.
  // The 2× hinge offset places it above the base when flat and over the base when closed.
  translate([0,hinge_axis_y,base_rim_h])
    rotate([180-pose,0,0])
      translate([0,-hinge_axis_y,0])
        translate([0,2*hinge_axis_y,-lid_stack_h]) {
          case_lid_back();
          translate([0,0,lid_back_depth+lid_front_standoff]) case_lid_front();
          if (show_reference_parts) {
            // Screen glass faces the keyboard when closed and faces upward at 180°.
            translate([0,0,lid_back_depth-board_t/2]) rotate([180,0,0]) color("lightblue",0.6) rlcd_board(false);
            translate([speaker_center[0],speaker_center[1],speaker_t/2])
              color("tomato",0.85) speaker();
          }
  }
}

color("slategray") keyboard_base();
lid_assembly();
color("dimgray") hinge_pair();
if (show_reference_parts) {
  color("gold",0.8) translate([kbd_center_x,kbd_center_y,base_rim_h-kbd_pcb_t-kbd_existing_cap_h-kbd_added_cap_h]) cardkb();
  color("orange",0.8) translate([scroll_x,scroll_y,base_rim_h-scroll_body_h-scroll_recess_d]) scroll_unit();
  color("royalblue",0.75) translate([battery_x,battery_y,base_rim_h/2]) rotate([0,0,90]) battery_18650();
}
