"""Inside of an iPod mini shell, in millimetres.

Apple never published these. Outer size: Apple's specification. The rest was
measured from PartsPlusPods' caliper-made 1:1 model of the aluminium tube
(thingiverse.com/thing:6886002), so allow a few tenths either way.

x runs from the centre line, y down from the top end, z back from the middle of
the thickness: the front of the shell is at -6.9, the back at +7.0.
"""
WIDTH, LENGTH = 51.2, 91.5
FRONT, BACK = -6.88, 7.02            # outer faces
SKIN_FRONT, SKIN_BACK = -6.1, 6.1    # inner faces
WINDOW = (-17.0, 6.1, 17.0, 32.4)    # screen opening, corners rounded by 1 mm
WHEEL = (0.0, 62.8, 38.15)           # wheel opening: centre x, y, diameter
CAP_TOP, CAP_BOTTOM = 2.2, 1.5       # room for the plastic end pieces (the bottom one is our choice)
RAIL = (21.4, -3.55, -3.05)          # a rib runs down each side: it starts at x, between these depths
RAIL_LENGTH = (5.75, 87.7)           # from y to y

# The original second-generation Click Wheel: one module on a metal plate, sliding in from the bottom in the slot
# between the front and the rails. Scaled from photographs of it, so +-1 mm; its thickness is not known.
MODULE = (21.6, 41.4, 84.5, 88.7)    # half width, top, bottom of the metal plate, bottom of the plastic tab
CABLE = (-16.1, 7.7)                 # its flat cable leaves at the bottom: centre x, width
CABLE_ROOM = 1.0                     # what the cable needs to turn round the end of the board

# half the inside width at a given depth; the corners are rounded
_PROFILE = [(0.0, 22.1), (3.55, 22.1), (4.0, 22.05), (4.5, 21.91), (5.0, 21.65), (5.2, 21.51), (5.4, 21.31), (5.6, 21.08), (5.8, 20.76), (6.0, 20.26), (6.1, 19.6)]
# the same for the outside
_OUTSIDE = [(0.0, 25.6), (2.0, 25.28), (3.0, 24.93), (3.55, 24.6), (4.0, 24.3), (4.5, 23.95), (5.0, 23.45), (5.5, 22.9), (6.0, 22.1), (6.5, 21.0), (6.88, 18.9)]


def _at(table, z):
    z = abs(z)
    for (a, p), (b, q) in zip(table, table[1:]):
        if z <= b: return p + (q - p) * (z - a) / (b - a)
    return 0.0


def half_width(z0, z1=None, rail=True):
    """widest thing that fits between depths z0 and z1, as a half width"""
    z1 = z0 if z1 is None else z1; w = min(_at(_PROFILE, z0), _at(_PROFILE, z1))
    return min(w, RAIL[0]) if rail and z0 < RAIL[2] and z1 > RAIL[1] else w


def tube(n=0):
    """cross-section outlines (outside, inside) as lists of (x, z), clockwise from the front"""
    def ring(t, scale=1.0):
        q = [(w, z) for z, w in t]; up = [(w, -z) for w, z in reversed(q)] + q[1:]                   # right side, front to back
        return up + [(-w, z) for w, z in reversed(up)]
    out, inn = ring(_OUTSIDE), ring(_PROFILE); r, a, b = RAIL; o = []
    for (x, z), (u, v) in zip(inn, inn[1:] + inn[:1]):
        o.append((x, z)); s = 1 if x > 0 else -1
        if x * u > 0 and min(z, v) <= a and max(z, v) >= b:
            e = [(s * 22.1, a), (s * r, a), (s * r, b), (s * 22.1, b)]; o += e if v > z else e[::-1]
    return out, o
