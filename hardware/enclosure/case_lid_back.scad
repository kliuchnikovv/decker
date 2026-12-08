include <lib.scad>
use <components.scad>

module case_lid_back() {
  difference() {
    // Rear shell, with an internal volume sized for the board and its projections.
    shell_tray([lid_outer_w,lid_outer_d,lid_back_depth],wall,lid_back_t,lid_rim_r);
    // Recess the speaker into the rear wall; rear-facing outlet remains open.
    translate([speaker_center[0],speaker_center[1],speaker_t/2])
      cube([speaker_w+2*speaker_pocket_clearance,speaker_h+2*speaker_pocket_clearance,speaker_recess_depth+0.2],center=true);
    translate([speaker_center[0],speaker_center[1],lid_back_t/2])
      cube([speaker_outlet_w,speaker_outlet_h,lid_back_t+0.3],center=true);
    // Separate mic sound channels through the lower corners.
    for (x=[-1,1]) translate([x*(lid_outer_w/2-mic_inset_from_corner),-lid_outer_d/2+mic_inset_from_corner,lid_back_depth/2])
      cylinder(h=lid_back_depth+0.2,d=mic_port_d,center=true);
    // Keep side-entry USB edge clear for connector body and plug.
    translate([-lid_outer_w/2,0,lid_back_depth/2]) cube([wall+usb_cutout_w+usb_plug_clearance,usb_cutout_h+2,lid_back_depth+0.2],center=true);
  }
  // Four independent M2.5 bosses match the board's screw pattern.
  for (x=[-1,1],y=[-1,1]) translate([x*board_hole_x,y*board_hole_y,lid_back_t])
    mounting_boss(h=lid_back_depth-board_t-lid_back_t,od=board_hole_keepout_d,hole=board_hole_d);
  // Raised pocket walls retain the adhesive-backed speaker without loading it.
}
case_lid_back();
