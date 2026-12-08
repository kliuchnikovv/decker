include <lib.scad>

// Print the plate flat. Separate fit regions make it easy to compare tolerances.
module fit_coupon() {
  difference() {
    rounded_prism([62,34,3],2);
    for (i=[0:4]) translate([-24+i*12,-8,0]) cylinder(h=3.2,d=2.5+i*0.15,center=true);
    for (i=[0:3]) translate([-18+i*12,8,0]) cylinder(h=3.2,d=1.8+i*0.2,center=true);
  }
  for (i=[0:3]) translate([-18+i*12,-17,0]) hinge_barrel(length=8,outer_d=7,pin_d=1.8+i*0.2);
}
fit_coupon();
