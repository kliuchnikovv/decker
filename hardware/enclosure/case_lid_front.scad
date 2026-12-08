include <lib.scad>
use <components.scad>

module case_lid_front() {
  difference() {
    chamfered_rounded_prism([lid_outer_w,lid_outer_d,lid_front_t],lid_rim_r,edge_chamfer);
    translate([0,0,-0.1]) cube([screen_window_w,screen_window_h,lid_front_t+0.2],center=true);
    // Button plungers and two isolated microphone apertures.
    for (i=[0:button_count-1]) translate([-lid_outer_w/2+button_from_left_edge+i*button_pitch, -lid_outer_d/2+wall+button_cap_d/2+2, lid_front_t/2])
      cylinder(h=lid_front_t+0.2,d=button_cap_d,center=true);
    for (x=[-1,1]) translate([x*(lid_outer_w/2-mic_inset_from_corner),-lid_outer_d/2+mic_inset_from_corner,lid_front_t/2])
      cylinder(h=lid_front_t+0.2,d=mic_port_d,center=true);
  }
  // Thin non-compressive retaining ledge; board screws carry the load.
  difference() {
    translate([0,0,-1.18]) linear_extrude(height=1.2) square([screen_window_w+2,screen_window_h+2],center=true);
    translate([0,0,-1.2]) linear_extrude(height=1.4) square([screen_window_w,screen_window_h],center=true);
  }
}
case_lid_front();
