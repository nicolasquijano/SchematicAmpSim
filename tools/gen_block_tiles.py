#!/usr/bin/env python3
"""Draws the tile of an amp-builder block (blocks/<kind>/<id>/tile.svg) from its fragment.net, in the look of the hand-made circuit drawings.

    py tools/gen_block_tiles.py blocks/gain/normal [blocks/stack/marshall ...]

A tile is 360 high and as wide as its block needs; the signal wire enters at (0, 250) and leaves at (width, 250), so the builder can lay the
tiles in a row. The values come from the fragment (by part name), so a tile always shows the block's own values. Ids, all with the `$`
placeholder the builder replaces per block (see docs/superpowers/specs/2026-11-30-amp-builder-design.md):
  wire_$STAGE            the signal wires (coloured with the stage's level); wire_static_$ the ground and supply wires
  tube_$KEY-<model>      the tube (glow_$STAGE its glow); a power block's second tube is $KEY_B / $STAGE_B
  pot_$<role>            a knob (pot_$gain, pot_$bass, ...), lbl_$<role> where its name and value go
  val<L|R|C>_<n>_<text>@R:$NAME / @C:$NAME   the value of a part, editable from the page
Every other id carries `$` too, so two tiles in one drawing never share an id. Parts and value labels never overlap and wires never cross
(both are checked here). The pi and power blocks draw their main path and show the other parts of the fragment as a row of parts with values,
as gen_circuits.py does for the generated power amps.
"""
import json
import math
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_circuits import Svg, bulb, cap, pot, resistor_h, resistor_v  # noqa: E402
from circuits_hand import cap_h  # noqa: E402

H, Y = 360, 250
STATIC, RAIL, GND = '#5a4d3a', '#7a6a4c', '#8c7a55'


class Tile(Svg):
    def __init__(self, w, frag):
        super().__init__(w, H)
        self.vals, self.tubes, self.nodes = frag
        self.boxes = []      # (what, x0, y0, x1, y1) of every part and value label
        self.signal, self.static = [], []
        self.drawn = set()   # the fragment's parts already on the drawing

    def gid(self):
        self.n += 1
        return '$grad%d' % self.n

    def lin(self, x1, y1, x2, y2, stops):
        """The parts' gradients run across one part: as fractions of the part's box they are the same for every part, so one definition per
        direction and colours is shared (a tile must stay under 16 kB)."""
        key = (x1 == x2, tuple(stops))
        cache = self.__dict__.setdefault('lins', {})
        if key not in cache:
            i = self.gid()
            s = ''.join('<stop offset="%s" stop-color="%s"/>' % (o, c) for o, c in stops)
            self.defs.append('<linearGradient id="%s" x1="0" y1="0" x2="%d" y2="%d">%s</linearGradient>' % (i, 0 if key[0] else 1, 1 if key[0] else 0, s))
            cache[key] = 'url(#%s)' % i
        return cache[key]

    def box(self, what, x0, y0, x1, y1):
        for o in self.boxes:
            if x0 < o[3] and o[1] < x1 and y0 < o[4] and o[2] < y1:
                raise SystemExit('tile: %s overlaps %s' % (what, o[0]))
        self.boxes.append((what, x0, y0, x1, y1))

    def label(self, kind, x, y, name):
        """The value of part `name` at an anchor: L starts at x, R ends at x, C is centred on x."""
        k, text = self.vals[name]
        w = 5.5 * len(text)
        x0 = {'L': x, 'R': x - w, 'C': x - w / 2}[kind]
        self.box('value of ' + name, x0, y - 5, x0 + w, y + 5)
        self.val(kind, x, y, text, '%s:$%s' % (k, name))
        self.drawn.add(name)


def read_fragment(path):
    """name -> (R|C, value) of the fragment's resistors and capacitors, name -> model of its tubes, and name -> nodes of both (names
    without the `$`; a pentode's nodes are grid, plate, screen, cathode)."""
    vals, tubes, nodes = {}, {}, {}
    with open(path, encoding='utf-8') as f:
        for ln in f:
            t = ln.split()
            if not t or t[0].startswith('*'):
                continue
            if t[0] in ('R', 'C') and len(t) >= 5:
                vals[t[1].lstrip('$')] = (t[0], t[4])
                nodes[t[1].lstrip('$')] = t[2:4]
            elif t[0] == 'T' and len(t) >= 6:
                tubes[t[1].lstrip('$')] = t[5].replace('ECC83', '12AX7')
                nodes[t[1].lstrip('$')] = t[2:5]
            elif t[0] == 'P' and len(t) >= 7:
                tubes[t[1].lstrip('$')] = t[6]
                nodes[t[1].lstrip('$')] = t[2:6]
    return vals, tubes, nodes


# ---- parts, each with its box and its value ----------------------------------------------------------------------------------------------

def res_v(t, cx, y0, name, side='L'):
    resistor_v(t, cx, y0, 'res_$' + name)
    t.box(name, cx - 7, y0, cx + 7, y0 + 36)
    t.label(side, cx + 12 if side == 'L' else cx - 12, y0 + 20, name)


def res_h(t, x0, cy, name):
    resistor_h(t, x0, cy, 'res_$' + name)
    t.box(name, x0, cy - 7, x0 + 36, cy + 7)
    t.label('C', x0 + 18, cy - 16, name)


def cap_s(t, cx, cy, name):
    """A capacitor in a horizontal wire (vertical plates), its value above."""
    cap(t, cx, cy, 'cap_$' + name)
    t.box(name, cx - 6, cy - 18, cx + 6, cy + 18)
    t.label('C', cx, cy - 24, name)


def cap_v(t, cx, cy, name, side='L'):
    """A capacitor in a vertical wire (horizontal plates), its value beside."""
    cap_h(t, cx, cy, 'cap_$' + name)
    t.box(name, cx - 12, cy - 6, cx + 12, cy + 6)
    t.label(side, cx + 18 if side == 'L' else cx - 18, cy, name)


def gnd(t, cx, y):
    t.path('ground_$%d_%d' % (cx, y), 'M%g,%g H%g M%g,%g H%g M%g,%g H%g' % (cx - 8, y, cx + 8, cx - 4.8, y + 5, cx + 4.8, cx - 2, y + 10, cx + 2), GND, 2)
    t.box('ground', cx - 8, y, cx + 8, y + 10)


def knob(t, cx, cy, role, ax, ay, value=0.5):
    pot(t, cx, cy, '$' + role, 1.0, value)
    t.box('pot ' + role, cx - 18, cy - 18, cx + 18, cy + 18)
    t.ellipse('lbl_$%s' % role, ax, ay, 1, 1, 'none', 'none', 0)


def tube(t, cx, cy, key, stage, model, pi=False):
    bulb(t, cx, cy, 1.0, key, stage, pi=pi, label=model)
    t.box('tube ' + key, cx - 32, cy - 32, cx + 32, cy + (32 if pi else 42))


def tap(t, x, y, name):
    t.ellipse('tap_%s_$' % name, x, y, 4, 4, RAIL)


def strip(t, x0, names):
    """The parts not on the main drawing: a block of rows (three above the signal wire, one below), each part with short leads and its value."""
    rows = (40, 100, 160, 310)
    per = max(1, math.ceil(len(names) / len(rows)))
    for i, name in enumerate(names):
        cx, cy = x0 + 36 + 72 * (i % per), rows[i // per]
        if t.vals[name][0] == 'R':
            resistor_h(t, cx - 18, cy, 'res_$' + name)
            t.box(name, cx - 18, cy - 7, cx + 18, cy + 7)
            t.static.append('M%g,%g H%g M%g,%g H%g' % (cx - 26, cy, cx - 18, cx + 18, cy, cx + 26))
        else:
            cap(t, cx, cy, 'cap_$' + name)
            t.box(name, cx - 6, cy - 18, cx + 6, cy + 18)
            t.static.append('M%g,%g H%g M%g,%g H%g' % (cx - 20, cy, cx - 6, cx + 6, cy, cx + 20))
        t.label('C', cx, cy + 26, name)
    return x0 + 72 * per + 10


# ---- the blocks -----------------------------------------------------------------------------------------------------------------------------

def draw_input(t):
    t.signal.append('M0,250 H60 M96,250 H{W}')
    res_h(t, 60, Y, 'R2' if 'R2' in t.vals else 'RLINK')
    t.static.append('M30,250 V266 M30,302 V312')
    res_v(t, 30, 266, 'R1', 'R')
    gnd(t, 30, 312)
    if 'R3' in t.vals:
        t.static.append('M120,250 V266 M120,302 V312')
        res_v(t, 120, 266, 'R3', 'L')
        gnd(t, 120, 312)


def draw_gain(t):
    model = t.tubes['V']
    t.signal.append('M0,250 H16 M52,250 H78 M110,130 V218 M110,170 H184 M196,170 H240 V232 M258,250 H{W}')
    res_h(t, 16, Y, 'RS')
    t.static.append('M66,250 V262 M66,274 V290')
    cap_v(t, 66, 268, 'CIN', 'R')
    gnd(t, 66, 290)
    tube(t, 110, Y, '$KEY', '$STAGE', model)
    res_v(t, 110, 94, 'RA', 'L')
    t.path('rail_$', 'M20,60 H50', RAIL, 2, extra=' stroke-dasharray="6 5"')
    t.static.append('M86,60 H110 V94 M110,60 H150 V72 M150,84 V96')
    res_h(t, 50, 60, 'RD')
    cap_v(t, 150, 78, 'CD', 'L')
    gnd(t, 150, 96)
    if 'CK' in t.vals:
        t.static.append('M110,292 V296 M95,296 H125 M95,296 V300 M125,296 V310 M125,322 V340 M95,336 V340 M95,340 H125')
        res_v(t, 95, 300, 'RK', 'R')
        cap_v(t, 125, 316, 'CK', 'L')
        gnd(t, 110, 340)
    else:
        t.static.append('M110,292 V300 M110,336 V340')
        res_v(t, 110, 300, 'RK', 'L')
        gnd(t, 110, 340)
    cap_s(t, 190, 170, 'CC')
    t.static.append('M240,268 V290')
    knob(t, 240, Y, 'gain', 272, 222, 0.6)
    gnd(t, 240, 290)


def draw_stack(t):
    t.signal.append('M0,250 H30 V60 H64 M76,60 H150 V82 M168,100 H220 V250 H{W} M150,118 V182 M150,218 V272 '
                    'M30,160 H48 M84,160 H114 M126,160 H150 M100,160 V219 M100,231 V290 H132')
    cap_s(t, 70, 60, 'C10')
    knob(t, 150, 100, 'treble', 190, 76, 0.6)
    knob(t, 150, 200, 'bass', 190, 200)
    knob(t, 150, 290, 'middle', 190, 290)
    t.static.append('M150,308 V320')
    gnd(t, 150, 320)
    res_h(t, 48, 160, 'R15')
    cap_s(t, 120, 160, 'C11')
    cap_v(t, 100, 225, 'C12', 'R')


def draw_master(t):
    t.signal.append('M0,250 H30 V200 H70 V232 M88,250 H{W}')
    t.static.append('M70,268 V290')
    knob(t, 70, Y, 'master', 104, 222)
    gnd(t, 70, 290)


def draw_pi(t):
    t.signal.append('M0,250 H34 M46,250 H98 M130,218 V160 H194 M206,160 H260 V250 H{W} M130,282 V320 H194 M206,320 H240')
    cap_s(t, 40, Y, 'C9')
    tube(t, 130, Y, '$KEY', '$STAGE', t.tubes['V3A'], pi=True)
    cap_s(t, 200, 160, 'C14')
    cap_s(t, 200, 320, 'C16')
    tap(t, 244, 320, 'db')
    t.static.append('M50,328 V336')
    knob(t, 50, 310, 'presence', 76, 286)
    gnd(t, 50, 336)


def stopper(t, tube_name):
    """The grid stopper of a power tube: the resistor that ends on its grid."""
    grid = t.nodes[tube_name][0]
    found = [n for n, (k, _) in t.vals.items() if k == 'R' and grid in t.nodes[n]]
    if len(found) != 1:
        raise SystemExit('tile: the grid of %s has %d resistors (want its one stopper)' % (tube_name, len(found)))
    return found[0]


def draw_power(t):
    a, b = (n for n in t.tubes)
    t.signal.append('M0,250 H30 V150 H60 M96,150 H138 M24,310 H60 M96,310 H138 M170,118 V60 H300 V80 M170,278 V260 H300 M350,250 H{W}')
    tap(t, 20, 310, 'db')
    res_h(t, 60, 150, stopper(t, a))
    res_h(t, 60, 310, stopper(t, b))
    tube(t, 170, 150, '$KEY', '$STAGE', t.tubes[a])
    tube(t, 170, 310, '$KEY_B', '$STAGE_B', t.tubes[b])
    t.path('wire_$STAGE-ot', 'M300,80' + ' a15,15 0 0 1 0,30' * 6 + ' M350,130' + ' a15,15 0 0 0 0,30' * 4)
    t.path('ot_core_$', 'M322,80 V260 M328,80 V260', GND, 3)
    t.box('output transformer', 298, 80, 352, 260)
    t.static.append('M300,170 H260 M350,190 H380 M350,130 H372 V140 M400,250 V262 M400,298 V310')
    tap(t, 256, 170, 'a')
    tap(t, 384, 190, 'bk')
    gnd(t, 372, 140)
    res_v(t, 400, 262, 'RLOAD', 'L')
    gnd(t, 400, 310)


def draw_cathodyne(t):
    """The input cap, the triode, the plate phase through C3 to the out wire and the cathode phase through C4 to db; the plate and cathode
    loads and the grid return go to the row of parts."""
    t.signal.append('M0,250 H34 M46,250 H98 M130,218 V160 H194 M206,160 H260 V250 H{W} M130,292 V320 H194 M206,320 H240')
    cap_s(t, 40, Y, 'C2')
    tube(t, 130, Y, '$KEY', '$STAGE', t.tubes['V2B'])
    cap_s(t, 200, 160, 'C3')
    cap_s(t, 200, 320, 'C4')
    tap(t, 244, 320, 'db')


def diode_v(t, cx, y0, name, down):
    """A diode in a vertical wire, 26 high (wires end at y0 and y0 + 26); the triangle points down (anode at the top) or up."""
    a, b = (y0 + 4, y0 + 20) if down else (y0 + 20, y0 + 4)
    t.path('diode_$' + name, 'M%g,%g H%g L%g,%g Z M%g,%g H%g' % (cx - 7, a, cx + 7, cx, b, cx - 7, b, cx + 7), '#cdbd92', 2, '#2a251d')
    t.box('diode ' + name, cx - 7, y0 + 4, cx + 7, y0 + 20)


def draw_diodes(t):
    """The gain stage with R15 || C17 and the clipping diodes at its grid: the gain tile moved 100 to the right."""
    t.signal.append('M0,250 H20 M56,250 H178 M10,250 V200 H32 M44,200 H66 V250 '
                    'M210,130 V218 M210,170 H284 M296,170 H340 V232 M358,250 H{W}')
    res_h(t, 20, Y, 'R15')
    cap_s(t, 38, 200, 'C17')
    t.static.append('M70,250 V262 M70,274 V290 M100,250 V264 M126,250 V264 M100,290 V304 H126 V290 M210,296 H172 M160,296 H150 V250')
    cap_v(t, 70, 268, 'CIN', 'R')
    gnd(t, 70, 290)
    diode_v(t, 100, 264, 'CLIPP', True)
    diode_v(t, 126, 264, 'CLIPN', False)
    gnd(t, 113, 304)
    cap_s(t, 166, 296, 'C6')
    tube(t, 210, Y, '$KEY', '$STAGE', t.tubes['V'])
    res_v(t, 210, 94, 'RA', 'L')
    t.path('rail_$', 'M120,60 H150', RAIL, 2, extra=' stroke-dasharray="6 5"')
    t.static.append('M186,60 H210 V94 M210,60 H250 V72 M250,84 V96 M210,292 V300 M210,336 V340 M340,268 V290')
    res_h(t, 150, 60, 'RD')
    cap_v(t, 250, 78, 'CD', 'L')
    gnd(t, 250, 96)
    res_v(t, 210, 300, 'RK', 'L')
    gnd(t, 210, 340)
    cap_s(t, 290, 170, 'CC')
    knob(t, 340, Y, 'gain', 372, 222, 0.6)
    gnd(t, 340, 290)


def draw_follower(t):
    """Coupling cap, the bias divider from a decoupled node, the tube with its plate on the rail, the output from the cathode through
    CO with its leak RL."""
    t.signal.append('M0,250 H34 M46,250 H98 M130,292 V304 M130,298 H164 M176,298 H230 V250 H{W} M210,298 V304')
    cap_s(t, 40, Y, 'CI')
    t.path('rail_$', 'M10,20 H200', RAIL, 2, extra=' stroke-dasharray="6 5"')  # at the height of the builder's rail along a row
    t.static.append('M130,218 V20 M30,20 V52 M30,88 V100 H90 V112 M90,124 V136 M60,100 V160 M60,196 V250 M60,250 V264 M60,300 V310')
    res_v(t, 30, 52, 'RD', 'L')
    cap_v(t, 90, 118, 'CD', 'L')
    gnd(t, 90, 136)
    res_v(t, 60, 160, 'RB1', 'L')
    res_v(t, 60, 264, 'RB2', 'R')
    gnd(t, 60, 310)
    tube(t, 130, Y, '$KEY', '$STAGE', t.tubes['V'])
    res_v(t, 130, 304, 'R13', 'L')
    gnd(t, 130, 340)
    cap_s(t, 170, 298, 'CO')
    res_v(t, 210, 304, 'RL', 'L')
    gnd(t, 210, 340)


def draw_fender(t):
    """The Marshall layout without the middle pot's wiper: C9 goes to the bottom of the bass pot (the top of the middle rheostat)."""
    t.signal.append('M0,250 H30 V60 H64 M76,60 H150 V82 M168,100 H220 V250 H{W} M150,118 V182 M150,218 V272 '
                    'M30,160 H48 M84,160 H114 M126,160 H150 M100,160 V219 M100,231 V250 H150')
    cap_s(t, 70, 60, 'C7')
    knob(t, 150, 100, 'treble', 190, 76, 0.6)
    knob(t, 150, 200, 'bass', 190, 200, 0.6)
    knob(t, 150, 290, 'middle', 190, 290)
    t.static.append('M150,308 V320')
    gnd(t, 150, 320)
    res_h(t, 48, 160, 'R17')
    cap_s(t, 120, 160, 'C8')
    cap_v(t, 100, 225, 'C9', 'R')


def draw_vox(t):
    """Treble pot over the bass pot (wiper type, its wiper on R7); R35 / C4 / C5 from the input."""
    t.signal.append('M0,250 H30 V60 H64 M76,60 H150 V82 M168,100 H220 V250 H{W} M150,118 V182 '
                    'M30,160 H48 M84,160 H114 M126,160 H150 M100,160 V174 M100,186 V214 M100,200 H132')
    cap_s(t, 70, 60, 'C6')
    knob(t, 150, 100, 'treble', 190, 76, 0.6)
    knob(t, 150, 200, 'bass', 190, 200)
    t.static.append('M150,218 V232 M100,250 V262')
    gnd(t, 150, 232)
    res_h(t, 48, 160, 'R35')
    cap_s(t, 120, 160, 'C4')
    cap_v(t, 100, 180, 'C5', 'R')
    res_v(t, 100, 214, 'R7', 'R')
    gnd(t, 100, 262)


def draw_hiwatt(t):
    """Treble pot, R22A, the middle rheostat (C1000M beside it) and the bass rheostat in one column; R100L / C47A / C47B below."""
    t.signal.append('M0,250 H30 V60 H64 M76,60 H124 M136,60 H190 V82 M208,100 H250 V250 H{W} M110,60 V84 M110,120 V140 H190 '
                    'M190,118 V150 M190,186 V200 M190,192 H154 V212 M154,224 V244 H190 M190,236 V260 '
                    'M30,250 V290 H48 M84,290 H124 M136,290 H160 V250 H190 M100,290 V304')
    cap_s(t, 70, 60, 'C1000T')
    cap_s(t, 130, 60, 'C220T')
    res_v(t, 110, 84, 'R220', 'L')
    knob(t, 190, 100, 'treble', 226, 76, 0.6)
    res_v(t, 190, 150, 'R22A', 'L')
    knob(t, 190, 218, 'middle', 226, 200)
    cap_v(t, 154, 218, 'C1000M', 'R')
    knob(t, 190, 278, 'bass', 226, 278)
    t.static.append('M190,296 V308 M100,316 V326')
    gnd(t, 190, 308)
    res_h(t, 48, 290, 'R100L')
    cap_s(t, 130, 290, 'C47A')
    cap_v(t, 100, 310, 'C47B', 'R')
    gnd(t, 100, 326)


def draw_baxandall(t):
    """Bass pot below the signal wire (its two caps beside it, R22KA under it), treble pot at the top right, R26 between the wipers."""
    t.signal.append('M0,250 H34 M46,250 H84 M120,250 H176 V264 M70,250 V60 H104 M116,60 H260 V250 H{W} M230,60 V82 '
                    'M140,250 V264 M140,300 V312 M158,282 H176 M176,276 V294 M176,306 V310 H140 M230,118 V134 M212,100 H200 V150 '
                    'M200,186 V282 H176')
    cap_s(t, 40, Y, 'C7')
    res_h(t, 84, Y, 'R220A')
    cap_s(t, 110, 60, 'C47PA')
    knob(t, 230, 100, 'treble', 196, 72)
    knob(t, 140, 282, 'bass', 104, 290)
    cap_v(t, 176, 270, 'C001A', 'L')
    cap_v(t, 176, 300, 'C01A', 'L')
    res_v(t, 140, 312, 'R22KA', 'L')
    gnd(t, 140, 348)
    cap_v(t, 230, 140, 'C47NA', 'R')
    t.static.append('M230,146 V156')
    gnd(t, 230, 156)
    res_v(t, 200, 150, 'R26', 'R')


def draw_no_master(t):
    t.signal.append('M0,250 H22 M58,250 H{W}')
    res_h(t, 22, Y, 'RLINK')


KINDS = {'input': (draw_input, 130), 'gain': (draw_gain, 290), 'stack': (draw_stack, 260), 'master': (draw_master, 140),
         'pi': (draw_pi, 290), 'power': (draw_power, 440), 'follower': (draw_follower, 260)}
# Variants whose topology differs from their kind's first one.
VARIANTS = {('gain', 'diodes'): (draw_diodes, 390), ('stack', 'fender'): (draw_fender, 260), ('stack', 'vox'): (draw_vox, 260),
            ('stack', 'hiwatt'): (draw_hiwatt, 290), ('stack', 'baxandall'): (draw_baxandall, 290),
            ('master', 'none'): (draw_no_master, 80), ('pi', 'cathodyne'): (draw_cathodyne, 290)}


# ---- checks -----------------------------------------------------------------------------------------------------------------------------------

def segments(d):
    """The straight segments of a path made of absolute M / H / V commands."""
    out, x, y = [], 0.0, 0.0
    for cmd, num in re.findall(r'([MHV])\s*([-\d.]+(?:,[-\d.]+)?)', d):
        if cmd == 'M':
            x, y = (float(v) for v in num.split(','))
        elif cmd == 'H':
            out.append((x, y, float(num), y))
            x = float(num)
        else:
            out.append((x, y, x, float(num)))
            y = float(num)
    return out


def check_wires(t):
    segs = [s for d in t.signal + t.static for s in segments(d)]
    for h in segs:
        if h[1] != h[3]:
            continue
        for v in segs:
            if v[0] != v[2] or v[1] == v[3]:
                continue
            x, y = v[0], h[1]
            inside_h = min(h[0], h[2]) < x < max(h[0], h[2])
            inside_v = min(v[1], v[3]) < y < max(v[1], v[3])
            if inside_h and inside_v:
                raise SystemExit('tile: wires cross at (%g, %g)' % (x, y))
    ends = [p for s in segments(' '.join(t.signal)) for p in ((s[0], s[1]), (s[2], s[3]))]
    for p in ((0, Y), (t.w, Y)):
        if p not in ends:
            raise SystemExit('tile: no signal wire ends at (%g, %g)' % p)


def make(folder):
    folder = os.path.normpath(folder)
    kind = os.path.basename(os.path.dirname(folder))
    with open(os.path.join(folder, 'block.json'), encoding='utf-8') as f:
        json.load(f)  # a folder without a valid block.json is not a block
    frag = read_fragment(os.path.join(folder, 'fragment.net'))
    draw, width = VARIANTS.get((kind, os.path.basename(folder).split('@')[0]), KINDS[kind])
    if kind == 'input' and 'R3' in frag[0]:
        width = 160
    t = Tile(width, frag)
    draw(t)
    rest = [n for n in frag[0] if n not in t.drawn and not n.startswith('VR')]
    if rest:  # the pi and power blocks: the other parts as a row of parts
        if kind not in ('pi', 'power'):
            raise SystemExit('tile: %s does not draw %s' % (folder, ', '.join(rest)))
        t.w = strip(t, width, rest)
    t.signal = [d.replace('{W}', '%d' % t.w) for d in t.signal]
    check_wires(t)
    parts, t.body = t.body, []
    t.path('wire_$STAGE', ' '.join(t.signal))  # the wires first: the parts are drawn over their ends
    t.path('wire_static_$', ' '.join(t.static), STATIC, 3)
    t.body += parts
    with open(os.path.join(folder, 'tile.svg'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(t.text())
    print('%s: %d x %d' % (os.path.join(folder, 'tile.svg'), t.w, H))


if __name__ == '__main__':
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    for a in sys.argv[1:]:
        make(a)
