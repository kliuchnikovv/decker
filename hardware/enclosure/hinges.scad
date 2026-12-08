include <lib.scad>

hinge_lid_stack_h = lid_back_depth + lid_front_standoff + lid_front_t;

module hinge_leaf(x, y, z, lid=false) {
  translate([x,y,z]) {
    cube([hinge_lug_w,8,4],center=true);
    translate([0,0,lid ? 2 : 2]) hinge_barrel(length=hinge_lug_w);
    // Stop tabs meet at the 180° limit; tune their overlap after printing the coupon.
    translate([0,-4,lid ? -4 : 4]) cube([hinge_lug_w,2,2],center=true);
  }
}

module hinge_base_pair() {
  for (x=[-hinge_x_offset,hinge_x_offset]) {
    hinge_leaf(x,hinge_axis_y,base_rim_h-2,false);
  }
  // Two insulated routes, one per hinge zone. Battery positive/negative remain split.
  for (x=[-hinge_x_offset,hinge_x_offset]) translate([x,hinge_axis_y,base_rim_h/2])
    difference() { cube([wire_channel_w,12,wire_channel_h],center=true); cube([wire_channel_w-2,14,wire_channel_h-2],center=true); }
  // Magnet is on the outside front wall, opposite the hinge.
  translate([reed_magnet_center_x,-base_outer_d/2+wall/2,base_rim_h-1]) rotate([90,0,0]) magnet_pocket();
}

module hinge_lid_pair() {
  for (x=[-hinge_x_offset,hinge_x_offset])
    hinge_leaf(x,-hinge_axis_y,hinge_lid_stack_h-2,true);
  // Reed stays in the lid and swings with it; it aligns with the base magnet when closed.
  translate([0,lid_outer_d/2-wall/2,hinge_lid_stack_h-2]) rotate([90,0,0]) reed_pocket();
}

module hinge_pair() {
  hinge_base_pair();
  translate([0,hinge_axis_y,base_rim_h])
    rotate([180-pose,0,0])
      translate([0,-hinge_axis_y,0])
        translate([0,2*hinge_axis_y,-hinge_lid_stack_h]) hinge_lid_pair();
}

hinge_pair();
