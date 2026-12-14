#!/usr/bin/env python3
# Mascot animator — cohesive 48x48 (24x24 chunky 2x2 texels) sitting calico cat
# + 2-paw Bongo/waving mode in lib/deck_core/cat48_anim.h:
#   0: sitting idle
#   1: sitting tail wag up
#   2: sitting tail wag out
#   3: sitting blink (- -)
#   4: sitting ear twitch
#   5: sitting happy purr (^ ^)
#   6: 2-paw bongo both UP
#   7: 2-paw bongo LEFT slap, right up
#   8: 2-paw bongo RIGHT slap, left up
#   9: 2-paw bongo both SLAP
#
# Usage: python3 tools/mascot/gen_anim.py --emit
import os, sys, json

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT  = os.path.join(ROOT, "lib", "deck_core", "cat48_anim.h")
GW, GH = 24, 24
W, H, STR = 48, 48, 6

IDLE = [
"........................", # 00
"........................", # 01
"........................", # 02
"....##............##....", # 03
"...####..........####...", # 04
"...#####........#####...", # 05
"...##..##########..##...", # 06
"...##..............##...", # 07
"..##................##..", # 08
"..##...##......##...##..", # 09
"..##...##..##..##...##..", # 10
"..##......####......##..", # 11
"...##..............##...", # 12
"....################....", # 13
"....##.....##.....##....", # 14
"...##..............##...", # 15
"...##..............##...", # 16
"...##..............##...", # 17
"...##...#......#...##...", # 18
"...##...#......#...#####", # 19
"...##...#......#...##.##", # 20
"...##...#......#...####.", # 21
"....##################..", # 22
"........................", # 23
]

BONGO_BOTH_UP = [
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"....##............##....",
"...####..........####...",
"...#####........#####...",
"...##...########...##...",
"..##................##..",
"..##...##......##...##..",
"..##...##..##..##...##..",
"..##......####......##..",
".####..............####.",
"##..##............##..##",
"#....#............#....#",
"##..##............##..##",
".####..............####.",
"..####################..",
"........................",
"........................",
]

BONGO_LEFT_SLAP = [
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"....##............##....",
"...####..........####...",
"...#####........#####...",
"...##...########...##...",
"..##................##..",
"..##...##......##...##..",
"..##...##..##..##...##..",
"..##......####......##..",
"..##...............####.",
"..##..............##..##",
"..##..####........#....#",
"..##.##..##.......##..##",
"..####....##.......####.",
"..####################..",
"........................",
"........................",
]

BONGO_RIGHT_SLAP = [
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"....##............##....",
"...####..........####...",
"...#####........#####...",
"...##...########...##...",
"..##................##..",
"..##...##......##...##..",
"..##...##..##..##...##..",
"..##......####......##..",
".####...............##..",
"##..##..............##..",
"#....#........####..##..",
"##..##.......##..##.##..",
".####.......##....####..",
"..####################..",
"........................",
"........................",
]

BONGO_BOTH_SLAP = [
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"........................",
"....##............##....",
"...####..........####...",
"...#####........#####...",
"...##...########...##...",
"..##................##..",
"..##...##......##...##..",
"..##......####......##..",
"..##................##..",
"..##................##..",
"..##..####....####..##..",
"..##.##..##..##..##.##..",
"..####....####....####..",
"..####################..",
"........................",
"........................",
]

def set_xy(g, x, y, ch='#'):
    if 0 <= x < GW and 0 <= y < GH:
        r = list(g[y]); r[x] = ch; g[y] = "".join(r)

def with_calico(g):
    out = list(g)
    for y, xs in [(4, [18,19]), (5, [17,18,19,20]), (6, [17,18,19])]:
        for x in xs: set_xy(out, x, y, '#')
    for y, xs in [(19, [21,22,23]), (20, [22])]:
        for x in xs: set_xy(out, x, y, '#')
    return out

def clear_tail(g):
    for y in range(18, 22):
        for x in range(19, 24): set_xy(g, x, y, '.')

def make_tail_up(base):
    g = list(base)
    clear_tail(g)
    for x, y in [(19,19),(19,20),(19,21),(20,19),(20,20),(21,18),(21,19),(22,16),(22,17),(22,18),(23,16),(23,17)]:
        set_xy(g, x, y, '#')
    return g

def make_tail_out(base):
    g = list(base)
    clear_tail(g)
    for x, y in [(19,20),(19,21),(20,20),(20,21),(21,20),(21,21),(22,20),(22,21),(23,19),(23,20)]:
        set_xy(g, x, y, '#')
    return g

def make_blink(base):
    g = list(base)
    for x in (7,8,15,16): set_xy(g, x, 9, '.')
    for x in (7,8,15,16): set_xy(g, x, 10, '#')
    return g

def make_ear_twitch(base):
    g = list(base)
    for y in (3, 4):
        for x in (17, 18, 19, 20): set_xy(g, x, y, '.')
    for x in (17, 18, 19, 20): set_xy(g, x, 5, '#')
    return g

def make_purr(base):
    g = list(base)
    for x in (7,8,15,16): set_xy(g, x, 9, '.'); set_xy(g, x, 10, '.')
    for x, y in [(6,10),(7,9),(8,9),(9,10), (14,10),(15,9),(16,9),(17,10)]:
        set_xy(g, x, y, '#')
    return make_tail_up(g)

def upscale2(grid24):
    g = [[0] * W for _ in range(H)]
    for y in range(GH):
        for x in range(GW):
            if grid24[y][x] == '#':
                g[y*2][x*2] = g[y*2][x*2+1] = g[y*2+1][x*2] = g[y*2+1][x*2+1] = 1
    return g

def build_frames():
    cal = with_calico(IDLE)
    raw = [
        cal,                    # 0: sitting idle
        make_tail_up(cal),      # 1: sitting tail wag up
        make_tail_out(cal),     # 2: sitting tail wag out
        make_blink(cal),        # 3: sitting blink
        make_ear_twitch(cal),   # 4: sitting ear twitch
        make_purr(cal),         # 5: sitting purr ^ ^
        BONGO_BOTH_UP,          # 6: 2-paw bongo both up
        BONGO_LEFT_SLAP,        # 7: 2-paw bongo left slap
        BONGO_RIGHT_SLAP,       # 8: 2-paw bongo right slap
        BONGO_BOTH_SLAP,        # 9: 2-paw bongo both slap
    ]
    return [upscale2(r) for r in raw]

def to_bytes(g):
    out = []
    for y in range(H):
        for bx in range(STR):
            b = 0
            for bit in range(8):
                x = bx * 8 + bit
                if x < W and g[y][x]: b |= (1 << (7 - bit))
            out.append(b)
    return out

def main():
    frames = build_frames()
    if "--emit" in sys.argv:
        with open(OUT, "w") as f:
            f.write("// AUTO-GENERATED by tools/mascot/gen_anim.py — do not edit.\n")
            f.write("// 48x48 (24x24 chunky 2x2) sitting calico cat + 2-paw bongo.\n")
            f.write("#pragma once\n#include <stdint.h>\n\n")
            f.write(f"#define CAT48_W 48\n#define CAT48_H 48\n#define CAT48_STRIDE {STR}\n")
            f.write(f"#define CAT48_FRAMES {len(frames)}\n\n")
            f.write("static const unsigned char cat48_anim[CAT48_FRAMES][CAT48_STRIDE*CAT48_H] = {\n")
            for g in frames:
                f.write("  {" + ",".join("0x%02x" % b for b in to_bytes(g)) + "},\n")
            f.write("};\n")
        print("wrote", OUT)
    elif "--json" in sys.argv:
        path = sys.argv[sys.argv.index("--json") + 1]
        json.dump({"w": W, "h": H, "frames": frames}, open(path, "w"))
    else:
        for i, g in enumerate(frames):
            print(f"--- frame {i} ---")
            print("\n".join("".join("#" if c else "." for c in r) for r in g))

if __name__ == "__main__":
    main()
