include <params.scad>

module rounded_prism(size=[10,10,2], r=2) {
  linear_extrude(height=size[2]) offset(r=r) offset(delta=-r)
    square([size[0], size[1]], center=true);
}

module chamfered_rounded_prism(size=[10,10,2], r=2, c=edge_chamfer) {
  c=min(c,size[2]/2-0.01);
  union() {
    hull() {
      translate([0,0,0]) linear_extrude(height=0.01) offset(r=r) offset(delta=-(r+c)) square([size[0],size[1]],center=true);
      translate([0,0,c]) linear_extrude(height=0.01) offset(r=r) offset(delta=-r) square([size[0],size[1]],center=true);
    }
    translate([0,0,c]) linear_extrude(height=max(0.01,size[2]-2*c)) offset(r=r) offset(delta=-r) square([size[0],size[1]],center=true);
    hull() {
      translate([0,0,size[2]-c]) linear_extrude(height=0.01) offset(r=r) offset(delta=-r) square([size[0],size[1]],center=true);
      translate([0,0,size[2]-0.01]) linear_extrude(height=0.01) offset(r=r) offset(delta=-(r+c)) square([size[0],size[1]],center=true);
    }
  }
}

module shell_tray(size=[100,80,15], wall_t=wall, floor_t=2, r=4) {
  difference() {
    translate([0,0,size[2]/2]) chamfered_rounded_prism(size,r,edge_chamfer);
    translate([0,0,floor_t+(size[2]-floor_t)/2])
      rounded_prism([size[0]-2*wall_t,size[1]-2*wall_t,size[2]-floor_t+0.02],max(0.1,r-wall_t));
  }
}

module mounting_boss(h=5, od=7, hole=2.7, wall_t=1.2) {
  difference() {
    cylinder(h=h,d=od);
    translate([0,0,-0.01]) cylinder(h=h+0.02,d=hole);
  }
  // Radial gussets support the boss without making a solid plastic plug.
  for (a=[0:90:270]) rotate([0,0,a]) translate([od/2,0,h/2])
    cube([od,wall_t,h],center=true);
}

module hinge_barrel(length=hinge_lug_w, outer_d=hinge_barrel_d, pin_d=hinge_pin_d) {
  difference() {
    rotate([0,90,0]) cylinder(h=length,d=outer_d,center=true);
    rotate([0,90,0]) cylinder(h=length+0.2,d=pin_d+2*hinge_clearance,center=true);
  }
}

module wire_channel(path=[[0,0,0],[10,0,0]], d=wire_channel_w, h=wire_channel_h) {
  for (i=[0:len(path)-2]) hull()
    for (p=[path[i],path[i+1]]) translate(p) cube([d,d,h],center=true);
}

module reed_pocket() { cylinder(h=reed_body_l+2*reed_pocket_clearance,d=reed_body_d+2*reed_pocket_clearance,center=true); }
module magnet_pocket() { cylinder(h=magnet_h+0.3,d=magnet_d+0.3,center=true); }

module base_outline_2d() { offset(r=base_corner_r) offset(delta=-base_corner_r) square([base_outer_w,base_outer_d],center=true); }
module lid_outline_2d() { offset(r=lid_rim_r) offset(delta=-lid_rim_r) square([lid_outer_w,lid_outer_d],center=true); }
