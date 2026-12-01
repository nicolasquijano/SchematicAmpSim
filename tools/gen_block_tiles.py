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
        self.vals, self.tubes = frag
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
    """name -> (R|C, value) of the fragment's resistors and capacitors, and name -> model of its tubes (names without the `$`)."""
    vals, tubes = {}, {}
    with open(path, encoding='utf-8') as f:
        for ln in f:
            t = ln.split()
            if not t or t[0].startswith('*'):
                continue
            if t[0] in ('R', 'C') and len(t) >= 5:
                vals[t[1].lstrip('$')] = (t[0], t[4])
            elif t[0] == 'T' and len(t) >= 6:
                tubes[t[1].lstrip('$')] = t[5].replace('ECC83', '12AX7')
            elif t[0] == 'P' and len(t) >= 7:
                tubes[t[1].lstrip('$')] = t[6]
    return vals, tubes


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
    res_h(t, 60, Y, 'R2')
    t.static.append('M30,250 V266 M30,302 V312')
    res_v(t, 30, 266, 'R1', 'R')
    gnd(t, 30, 312)
    if 'R3' in t.vals:
        t.static.append('M120,250 V266 M120,302 V312')
        res_v(t, 120, 266, 'R3', 'L')
        gnd(t, 120, 312)


def draw_gain(t):
    model = t.tubes['V']
    t.signal.append('M0,250 H78 M110,130 V218 M110,170 H184 M196,170 H240 V232 M258,250 H{W}')
    t.static.append('M30,250 V262 M30,274 V290')
    cap_v(t, 30, 268, 'CIN', 'L')
    gnd(t, 30, 290)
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


def draw_power(t):
    a, b = (n for n in t.tubes)
    t.signal.append('M0,250 H30 V150 H60 M96,150 H138 M24,310 H60 M96,310 H138 M170,118 V60 H300 V80 M170,278 V260 H300 M350,250 H{W}')
    tap(t, 20, 310, 'db')
    res_h(t, 60, 150, 'R31')
    res_h(t, 60, 310, 'R32')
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


KINDS = {'input': (draw_input, 130), 'gain': (draw_gain, 290), 'stack': (draw_stack, 260), 'master': (draw_master, 140),
         'pi': (draw_pi, 290), 'power': (draw_power, 440)}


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
    draw, width = KINDS[kind]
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
