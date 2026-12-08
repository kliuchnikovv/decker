include <lib.scad>
use <components.scad>

module keyboard_base() {
  difference() {
    shell_tray([base_outer_w,base_outer_d,base_rim_h],wall,base_floor_t,base_corner_r);
    // CardKB key field stays exposed through a top opening.
    translate([kbd_center_x,kbd_center_y,base_rim_h-wall/2])
      cube([kbd_w+0.6,kbd_h+0.6,wall+0.3],center=true);
    // Scroll wheel/control opening, with separate fastener holes through its factory mounts.
    translate([scroll_x,scroll_y,base_rim_h-wall/2]) cube([scroll_plan_w+0.5,scroll_plan_d+0.5,wall+0.3],center=true);
    for (x=[-1,1]) translate([scroll_x+x*scroll_hole_pitch/2,scroll_y+scroll_hole_row_y,base_rim_h/2])
      cylinder(h=base_rim_h+0.2,d=scroll_hole_d,center=true);
    // Battery pocket and XT60/cable relief near hinge.
    translate([battery_x,battery_y,base_rim_h/2]) rotate([0,90,0])
      cylinder(h=battery_len+2*fit_clearance,d=battery_d+2*fit_clearance,center=true);
    translate([xt60_center[0],xt60_center[1],base_rim_h/2])
      cube([xt60_envelope[0]+2,xt60_envelope[1]+2,xt60_envelope[2]+2],center=true);
    // Wire lanes separated between left/right hinge passages.
    translate([0,hinge_axis_y-9,base_rim_h/2]) cube([wire_channel_w,18,wire_channel_h],center=true);
    // Magnet pocket is on the outside front wall, opposite the hinge.
    translate([reed_magnet_center_x,-base_outer_d/2+wall/2,base_rim_h-1]) rotate([90,0,0]) magnet_pocket();
  }
  // CardKB support ledge and discrete snap/cover lips.
  translate([kbd_center_x,kbd_center_y,base_floor_t])
    difference() {
      cube([kbd_w+2,kbd_h+2,1.2],center=true);
      cube([kbd_w,kbd_h,1.4],center=true);
    }
  // Independent Scroll bosses align to the factory holes; height is adjustable with recess.
  for (x=[-1,1]) translate([scroll_x+x*scroll_hole_pitch/2,scroll_y+scroll_hole_row_y,base_floor_t])
    mounting_boss(h=base_rim_h-base_floor_t-1,od=scroll_hole_keepout_d,hole=scroll_hole_d);
  // Cell cradle rails instead of a closed bore, allowing removable battery retention.
  for (y=[-1,1]) translate([battery_x,battery_y+y*(battery_d/2+1.5),base_floor_t+3])
    cube([battery_len,2,6],center=true);
  // Reference-only caps and modules are intentionally disabled in print geometry.
}

if (is_undef(preview_components) || !preview_components) keyboard_base();
if (!is_undef(preview_components) && preview_components) {
  color("silver") keyboard_base();
  color("gold",0.65) translate([kbd_center_x,kbd_center_y,base_rim_h-kbd_pcb_t-kbd_existing_cap_h-kbd_added_cap_h]) cardkb();
  color("orange",0.7) translate([scroll_x,scroll_y,base_rim_h-scroll_body_h-scroll_recess_d]) scroll_unit();
  color("blue",0.7) translate([battery_x,battery_y,base_rim_h/2]) rotate([0,0,90]) battery_18650();
}
