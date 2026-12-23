"""Build the board for DOCK_BOARD. Run with KiCad's own Python.
pcb.py build <netlist> <out.dsn>    outline, parts, planes and the hand-routed USB pairs and power
pcb.py finish <session.ses>         take the autorouter's work, pour and stitch ground, tidy the silkscreen, set the stackup"""
import math, os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(1, os.path.join(HERE, "..", "..", "..", "hardware", "gen"))
import design as DS, place as PL, build_pcb as BP
from build_pcb import p, mm, V, F, I1, I2, Bk
BP.PRJ = os.path.join(HERE, "..", DS.BOARD); BP.OUT = OUT = os.path.join(BP.PRJ, DS.BOARD + ".kicad_pcb")
BP.DS_FILE = {f"/{t}/": f"{k}.kicad_sch" for k, t in DS.SHEETS.items()}
X1, H = PL.X1, PL.H; W, G = .15, .15; P2 = (W + G) / 2                    # USB pair: track, gap, half pitch
ALL = (F, I1, I2, Bk)


def off(pts, d):
    """a polyline moved sideways by d; positive is to the right of travel as seen on screen"""
    n = [(-(b[1] - a[1]) / math.dist(a, b), (b[0] - a[0]) / math.dist(a, b)) for a, b in zip(pts, pts[1:])]; out = []
    for q, u, v in zip(pts, [n[0]] + n, n + [n[-1]]): k = d / (1 + u[0] * v[0] + u[1] * v[1]); out.append((q[0] + (u[0] + v[0]) * k, q[1] + (u[1] + v[1]) * k))
    return out


class Dock(BP.Board):
    def __init__(s, net):
        s.pin, s.comp = BP.netlist(net)
        if os.path.exists(OUT): os.remove(OUT)
        s.b = p.NewBoard(OUT); s.b.SetCopperLayerCount(4); s.nets = {}
        s.b.GetDesignSettings().SetBoardThickness(mm(PL.THICK))
        for l in (I1, I2): s.b.SetLayerType(l, p.LT_POWER)
        for nm in sorted(set(s.pin.values())): n = p.NETINFO_ITEM(s.b, nm); s.b.Add(n); s.nets[nm] = n
        s.short = {k.split("/")[-1]: k for k in s.nets}

    def place(s):
        super().place()
        for r, n in (("U1", 11), ("U2", 17), ("U7", 37)):
            for d in s.fp[r].Pads() if r in s.fp and PL.MAIN else (): d.GetNumber() == str(n) and d.SetLocalZoneConnection(p.ZONE_CONNECTION_FULL)      # heat path: no thermal spokes

    def edge(s, pts, r):
        """closed outline through pts with corner radii r (one per point)"""
        n = len(pts); seg = []
        for i, q in enumerate(pts):
            a, b = pts[i - 1], pts[(i + 1) % n]; u = [(a[k] - q[k]) / math.dist(a, q) for k in (0, 1)]; v = [(b[k] - q[k]) / math.dist(b, q) for k in (0, 1)]; t = r[i]
            p0, p1 = (q[0] + u[0] * t, q[1] + u[1] * t), (q[0] + v[0] * t, q[1] + v[1] * t); c = (q[0] + (u[0] + v[0]) * t, q[1] + (u[1] + v[1]) * t); m = math.dist(c, q)
            seg.append((p0, (c[0] + (q[0] - c[0]) / m * t, c[1] + (q[1] - c[1]) / m * t) if t else q, p1))
        for i, (p0, m, p1) in enumerate(seg):
            for a, c, mid in ((p0, p1, m), (p1, seg[(i + 1) % n][0], None)):
                if math.dist(a, c) < 1e-6: continue
                sh = p.PCB_SHAPE(s.b); sh.SetLayer(p.Edge_Cuts); sh.SetWidth(mm(.1))
                if mid: sh.SetShape(p.SHAPE_T_ARC); sh.SetArcGeometry(V(*a), V(*mid), V(*c))
                else: sh.SetShape(p.SHAPE_T_SEGMENT); sh.SetStart(V(*a)); sh.SetEnd(V(*c))
                s.b.Add(sh)

    def outline(s):
        if PL.MAIN: s.edge([(0, 0), (X1, 0), (X1, H), (0, H)], [2] * 4)
        else:       # the tongue that slides between the plug's two rows of contacts, drawn as in the maker's footprint
            s.edge([(0, 0), (6.95, 0), (6.95, -.96), (13.05, -.96), (13.05, 0), (X1, 0), (X1, H), (0, H)], [1, .3, .3, .3, .3, 1, 1, 1])

    def pair(s, dm, dp, pts, dp_left, ends=((None, None), (None, None))):
        """a USB pair along the centre line pts; ends = ((dm start, dp start), (dm end, dp end)) join it to pads"""
        k = -P2 if dp_left else P2
        for net, d, i in ((dp, k, 1), (dm, -k, 0)):
            q = off(pts, d); a, b = ends[0][i], ends[1][i]; s.track(net, F, W, ([a] if a else []) + q + ([b] if b else []))

    def fan(s, net, x, y, n, dx, dy, d=.6, h=.3):
        for i in range(n): s.via(net, x + i * dx, y + i * dy, d, h)

    def preroute(s): (s.main if PL.MAIN else s.plug)()

    def main(s):
        P, T, vi, z = s.pad, s.track, s.via, s.zone
        # drive pair: hub port 1 -> USB-A pins 2 and 3
        a, b, c, d = P("U7", 1), P("U7", 2), P("J2", 2), P("J2", 3)
        s.pair("DRIVE_DM", "DRIVE_DP", [(62.0, 13.75), (69.7, 13.75), (70.45, 13.0), (71.5, 13.0)], True, ((a, b), (c, d)))
        # player pair: hub port 2 -> protection -> flat cable
        a, b, u1, u2 = P("U7", 3), P("U7", 4), P("U9", 2), P("U9", 1)
        s.pair("PLAYER_DM", "PLAYER_DP", [(62.0, 12.75), (64.1, 12.75), (64.9, 11.95), (64.9, 4.3), (64.1, 3.5), (49.8, 3.5), (49.0, 4.3), (49.0, 8.8)], True, ((a, b), (u1, u2)))
        for net, u, j in (("PLAYER_DM", 9, 5), ("PLAYER_DP", 10, 4)): T(net, F, W, [P("U9", 2 if u == 9 else 1), P("U9", u), P("J3", j)])
        # upstream pair: hub -> processor. The two chips count the pair the opposite way round, so D+ hops under D- once, just before the processor.
        a, b, m, q = P("U7", 30), P("U7", 31), P("U6", 44), P("U6", 45); y = m[1] - .25; v1, v2 = (32.2, y + .45), (30.3, y - .35)
        s.pair("USB_DM", "USB_DP", [(57.25, 16.2), (57.25, 21.6), (56.45, 22.4), (37.6, 22.4), (37.6 - (y - 22.4), y), (33.2, y)], True, ((a, b), ((31.5, y - P2), v1)))
        T("USB_DM", F, W, [(31.5, y - P2), (31.1, m[1]), m]); vi("USB_DP", *v1); T("USB_DP", Bk, W, [v1, v2]); vi("USB_DP", *v2); T("USB_DP", F, W, [v2, (v2[0] - .1, q[1]), q])
        for x, k in ((33.1, .95), (30.4, -1.0)): vi("GND", x, y + k)
        def solid(net, l, name, pts, guard=True):
            """a power pour joined solidly to its pads; guard keeps the router from cutting it in two"""
            z(net, l, pts, prio=6, clr=.15, minw=.25, name=name).SetPadConnection(p.ZONE_CONNECTION_FULL)
            if guard: s.area(name + "_whole", (l,), pts, tracks=True)
        many = lambda net, *at: [vi(net, x, y, .6, .3) for x, y in at]
        # VBUS: both socket contacts, clamp, converter input
        solid("VBUS", F, "VBUS_IN", guard=False, pts=[(81.75, 6.4), (87.9, 6.4), (87.9, 11.6), (95.2, 11.6), (95.2, 17.3), (92.0, 17.3), (92.0, 18.95), (89.45, 18.95), (89.45, 17.3), (88.95, 17.3), (88.95, 14.2), (82.6, 14.2), (81.2, 12.4), (80.75, 11.9), (80.75, 10.4), (81.75, 10.0)])
        many("VBUS", (77.3, 9.1), (77.3, 9.9), (82.9, 9.1), (82.9, 9.9)); T("VBUS", F, .5, [P("J1", "A9"), (77.6, 8.6), (77.3, 9.1), (77.3, 9.9)]); solid("VBUS", Bk, "VBUS_LINK", guard=False, pts=[(76.8, 8.6), (83.4, 8.6), (83.4, 11.3), (76.8, 11.3)])
        many("GND", (92.6, 19.4), (93.6, 19.4), (94.4, 18.6), (94.4, 17.8))
        # 5 V converter
        solid("SW_5V", F, "SW", [(83.9, 17.4), (87.5, 17.4), (87.5, 18.85), (86.2, 18.85), (85.4, 21.2), (83.9, 21.2)])
        solid("+5V", F, "5V_OUT", [(76.4, 17.6), (82.7, 17.6), (82.7, 22.0), (84.2, 22.0), (84.2, 23.9), (76.4, 23.9)]); many("+5V", *[(x, y) for x in (77.2, 78.4, 79.6) for y in (18.4, 19.6, 20.8)])
        many("GND", *[(x, 26.4) for x in (77.3, 78.3, 79.9, 80.9, 82.5, 83.5)]); [T("GND", F, .5, [(x, 25.2), (x, 26.4)]) for x in (77.8, 80.4, 83.0)]; [T("GND", F, .5, [(x, 26.4), (x + 1, 26.4)]) for x in (77.3, 79.9, 82.5)]
        # drive port
        solid("+5V_DRIVE", F, "DRIVE", [(64.9, 15.4), (74.9, 15.4), (74.9, 20.9), (72.6, 20.9), (72.6, 17.9), (66.9, 17.9), (66.9, 21.6), (69.4, 23.0), (69.4, 25.0), (67.6, 25.0), (64.9, 21.6), (64.9, 20.3), (62.8, 20.3), (62.8, 19.4), (64.9, 19.4)])
        solid("+5V", F, "DRIVE_IN", [(67.0, 25.8), (69.4, 25.8), (69.4, 27.6), (73.4, 27.6), (73.4, 29.0), (67.0, 29.0)]); many("+5V", (67.6, 26.6), (67.6, 27.5), (67.6, 28.4), (68.6, 28.4), (69.6, 28.4), (70.6, 28.4))
        many("GND", (67.9, 20.95), (74.4, 22.9), (73.2, 22.9)); T("GND", F, .5, [P("C13", 2), (67.9, 20.95)]); T("GND", F, .5, [P("C12", 2), (73.7, 22.9), (73.2, 22.9), (74.4, 22.9)])
        # player port: the current goes under the flat-cable socket to reach contacts 1, 2 and 11, 12
        solid("+5V", F, "PLAYER_IN", [(57.6, 26.1), (59.4, 26.1), (59.4, 27.8), (63.2, 27.8), (63.2, 29.2), (57.6, 29.2)]); many("+5V", (58.1, 27.6), (58.1, 28.6), (59.2, 28.6), (60.3, 28.6))
        solid("+5V_PLAYER", F, "PLAYER_OUT", [(57.3, 22.9), (59.4, 22.9), (59.4, 25.2), (57.3, 25.2)]); many("+5V_PLAYER", (57.8, 23.4), (57.8, 24.4), (58.8, 23.3))
        solid("+5V_PLAYER", Bk, "PLAYER", [(41.9, 12.7), (52.6, 12.7), (52.6, 19.6), (59.4, 19.6), (59.4, 25.2), (50.0, 25.2), (50.0, 20.2), (41.9, 20.2)])
        solid("+5V_PLAYER", F, "PLAYER_1_2", [(50.05, 13.1), (52.4, 13.1), (52.4, 15.2), (50.05, 15.2)]); many("+5V_PLAYER", (51.2, 13.6), (52.0, 13.6), (51.6, 14.5))
        solid("+5V_PLAYER", F, "PLAYER_11_12", [(43.2, 13.1), (45.95, 13.1), (45.95, 15.2), (45.0, 15.9), (40.6, 15.9), (40.6, 14.85), (43.2, 14.85)]); many("+5V_PLAYER", (43.7, 13.6), (44.6, 13.6), (45.5, 13.6))
        # 3.3 V converter
        T("SW_3V3", F, .5, [P("L2", 1), (67.6, 38.95), P("U3", 3)]); solid("+3V3", F, "3V3_OUT", [(62.6, 38.0), (66.2, 38.0), (66.2, 40.7), (62.6, 40.7)]); many("+3V3", (63.2, 40.1), (64.2, 40.1), (65.2, 40.1))
        T("+5V", F, .5, [P("U3", 4), P("C8", 1), (74.6, 40.0), (73.6, 40.0)]); many("+5V", (74.6, 40.0), (73.6, 40.0))
        # processor's own converter
        a, b = P("U6", 28), P("L3", 1); T("SMPS_LX", F, .2, [a, (a[0], 33.6), (23.3, 34.05), (23.3, 35.6), b]); a, b = P("U6", 31), P("L3", 2); T("VDD11", F, .25, [a, (a[0], 33.5), (25.85, 34.1), (25.85, 35.6), b])

    def plug(s):
        P, T, vi, z = s.pad, s.track, s.via, s.zone; dp, dm = P("J4", 4), P("J4", 5); y = 10.9
        for net, a, x, c, k in (("USB_DP", P("J5", "A6"), dp[0] + .05, dp, P2), ("USB_DM", P("J5", "A7"), dm[0] - .05, dm, -P2)):
            q = off([(10, 1.3), (10, 9.0), (11, 10.0), (11, 10.2)], -k); T(net, Bk, W, [a] + q + [(x, 10.7), (x, y)]); vi(net, x, y); T(net, F, W, [(x, y), (x, 11.6), c])
        for x in (10.0, 12.0): vi("GND", x, y)
        z("VBUS", F, [(6.6, .8), (13.4, .8), (13.4, 9.8), (13.05, 12.8), (12.1, 12.8), (12.1, 11.5), (12.6, 10.2), (7.9, 10.2), (7.9, 12.8), (6.95, 12.8), (6.6, 9.8)], prio=6, clr=.15, minw=.25).SetPadConnection(p.ZONE_CONNECTION_FULL)

    def areas(s):
        if not PL.MAIN: return
        ring = lambda x, y, r: [(x + r * math.cos(math.radians(d)), y + r * math.sin(math.radians(d))) for d in range(0, 360, 20)]
        for h in ("H1", "H2", "H3", "H4"): s.area(f"{h}_boss", (F, Bk), ring(*PL.B[h][:2], 3.4), vias=True, tracks=True)         # deck bosses above, screw heads below
        for f in ("FID1", "FID2", "FID3"): s.area(f"{f}_clear", (F,), ring(*PL.B[f][:2], 1.0), tracks=True, vias=True)
        s.area("under_J2_shell", (Bk,), [(60.3, 5.6), (72.1, 5.6), (72.1, 20.4), (60.3, 20.4)], vias=True, tracks=True)          # the socket's metal shell lies here

    def full(s, e=.4): return [(e, e), (X1 - e, e), (X1 - e, H - e), (e, H - e)]

    def planes(s):
        s.zone("GND", I1, s.full())
        if not PL.MAIN: s.zone("GND", I2, s.full()); return
        v3 = [(.4, .4), (72.6, .4), (72.6, 21.6), (54.6, 21.6), (54.6, 33.4), (68.0, 33.4), (68.0, 46.6), (.4, 46.6)]
        v5 = [(X1 - .4, .4), (X1 - .4, H - .4), (.4, H - .4), (.4, 46.9), (68.3, 46.9), (68.3, 33.1), (54.9, 33.1), (54.9, 21.9), (72.9, 21.9), (72.9, .4)]
        s.zone("+3V3", I2, v3, prio=3); s.zone("+5V", I2, v5, prio=3)

    def rest(s): s.zone("GND", F, s.full(), clr=.2); s.zone("GND", Bk, s.full(), clr=.2)


def stitch(b, s):
    """ground vias on a grid wherever every layer has room, denser along the edges"""
    b.BuildConnectivity(); f = p.ToMM; r = .225; obst = []; pads = []
    for t in b.GetTracks():
        w = f(t.GetWidth(F) if t.Type() == p.PCB_VIA_T else t.GetWidth()) / 2; a, c = t.GetStart(), t.GetEnd(); obst.append((f(a.x), f(a.y), f(c.x), f(c.y), w))
    for m in b.GetFootprints():
        for d in m.Pads(): q = d.GetBoundingBox(); pads.append((f(q.GetLeft()), f(q.GetTop()), f(q.GetRight()), f(q.GetBottom()), .3 if d.GetAttribute() == p.PAD_ATTRIB_NPTH else .16))
    areas = [z.Outline() for z in b.Zones() if z.GetIsRuleArea() and z.GetDoNotAllowVias()] + [z.Outline() for m in b.GetFootprints() for z in m.Zones() if z.GetDoNotAllowVias()]
    power = [z.Outline() for z in b.Zones() if not z.GetIsRuleArea() and z.GetLayer() in (F, Bk) and z.GetNetname() != "GND"]        # do not perforate the power pours
    def ok(x, y):
        if not (.8 < x < X1 - .8 and .8 < y < H - .8): return False
        if any(o.Collide(V(x, y), mm(.35)) for o in areas + power): return False
        for x0, y0, x1, y1, w in obst:
            dx, dy = x1 - x0, y1 - y0; L = dx * dx + dy * dy; u = 0 if L == 0 else max(0, min(1, ((x - x0) * dx + (y - y0) * dy) / L))
            if math.hypot(x - x0 - u * dx, y - y0 - u * dy) < r + w + .16: return False
        return all(math.hypot(max(x0 - x, 0, x - x1), max(y0 - y, 0, y - y1)) >= r + c for x0, y0, x1, y1, c in pads)
    done = []; step = 1.5
    for i in range(int((X1 - 2) / step) + 1):
        for j in range(int((H - 2) / step) + 1):
            for ox, oy in ((0, 0), (.4, 0), (-.4, 0), (0, .4), (0, -.4)):
                x, y = 1 + i * step + ox, 1 + j * step + oy; edge = min(x, X1 - x, y, H - y) < 2
                if all(math.hypot(x - a, y - c) > (2.4 if edge else 3.4) for a, c in done) and ok(x, y): done.append((x, y)); s.via("GND", x, y, lock=False); break
    return len(done)


def build(net, dsn):
    b = Dock(net); b.place(); b.outline(); b.preroute(); b.areas(); b.planes(); p.SaveBoard(OUT, b.b)
    b2 = p.LoadBoard(OUT); assert p.ExportSpecctraDSN(b2, dsn)
    # Keep vias out of solder pads, where they would drain the solder: the router needs to be told pad by pad.
    keep = "".join(f'    (via_keepout "" (rect F.Cu {q.GetLeft() / 1e3 - 60:.0f} {-q.GetBottom() / 1e3 - 60:.0f} {q.GetRight() / 1e3 + 60:.0f} {-q.GetTop() / 1e3 + 60:.0f}))\n'
                   for f in b2.GetFootprints() for d in f.Pads() if d.GetAttribute() == p.PAD_ATTRIB_SMD and d.IsOnLayer(F) and d.GetNumber() for q in [d.GetBoundingBox()])
    t = open(dsn).read(); i = t.index("    (via "); open(dsn, "w").write(t[:i] + keep + t[i:])
    p.ZONE_FILLER(b2).Fill(b2.Zones()); p.SaveBoard(OUT, b2)


# JLC04161H-3313 (main board) and JLC04081H-3313 (plug board): the pairs run 0.0994 mm above a ground plane on both
STACK = """		(stackup
			(layer "F.SilkS" (type "Top Silk Screen"))
			(layer "F.Paste" (type "Top Solder Paste"))
			(layer "F.Mask" (type "Top Solder Mask") (thickness 0.015))
			(layer "F.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 1" (type "prepreg") (thickness 0.0994) (material "FR4 3313") (epsilon_r 4.1) (loss_tangent 0.02))
			(layer "In1.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 2" (type "core") (thickness %s) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
			(layer "In2.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 3" (type "prepreg") (thickness 0.0994) (material "FR4 3313") (epsilon_r 4.1) (loss_tangent 0.02))
			(layer "B.Cu" (type "copper") (thickness 0.035))
			(layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.015))
			(layer "B.Paste" (type "Bottom Solder Paste"))
			(layer "B.SilkS" (type "Bottom Silk Screen"))
			(copper_finish "ENIG")
			(dielectric_constraints yes)
		)
""" % ("1.265" if PL.MAIN else "0.45")

LABELS = [("NUNO DISC RIPPER", 48, 39.6, 1.6, "F"), ("main board  rev A  2026-12", 48, 42.0, 1.0, "F"), ("RIP / EJECT", 12, 58.6, .9, "F"), ("BACK: USB-C POWER IN", 63, 1.4, .8, "F"), ("TO PLUG BOARD", 48, 20.0, .7, "F"), ("SWD", 7.2, 46.4, .8, "F"),
          ("NUNO DISC RIPPER  main board  rev A", 44, 44, 1.2, "B"), ("the CD drive sits under here: nothing may stand proud", 44, 47, 1.0, "B"), ("TO CD DRIVE", 66, 23.0, 1.0, "B")] if PL.MAIN else \
         [("NUNO DOCK", 3.4, 9.2, .7, "F"), ("plug rev A", 3.4, 10.3, .6, "F"), ("FRONT", 3.4, 3.0, .7, "F"), ("0.8 mm board", 10, 14.6, .8, "B"), ("BACK", 3.4, 3.0, .7, "B")]


def silk(b):
    from finish_pcb import text
    small = re.compile(r"^(R|C|FB|L|FID|H|D|TP|Y)\d")
    for f in b.GetFootprints():
        r = f.GetReference(); ref = f.Reference(); back = f.IsFlipped(); fab, sk = (p.B_Fab, p.B_SilkS) if back else (p.F_Fab, p.F_SilkS); f.Value().SetLayer(fab); c = f.GetPosition()
        ref.SetTextSize(p.VECTOR2I(mm(.7), mm(.7))); ref.SetTextThickness(mm(.11)); ref.SetTextAngleDegrees(0)
        if small.match(r): ref.SetLayer(fab); ref.SetPosition(c); ref.SetTextSize(p.VECTOR2I(mm(.4), mm(.4))); ref.SetTextThickness(mm(.06))
        elif r in SPOT: ref.SetPosition(V(*SPOT[r]))
        for g in list(f.GraphicalItems()):                    # small body lines add clutter; outlines over the board's edge cannot be printed
            q = g.GetBoundingBox()
            if g.GetLayer() == sk and (re.match(r"^(R|C|FB|FID|H)\d", r) or p.ToMM(q.GetTop()) < .3 or p.ToMM(q.GetBottom()) > H - .3): g.SetLayer(fab)
        if r.startswith("TP"): text(b, f.GetValue(), p.ToMM(c.x), p.ToMM(c.y) + 1.35, p.F_SilkS, .6)
    for t, x, y, k, l in LABELS: text(b, t, x, y, p.F_SilkS if l == "F" else p.B_SilkS, k)


SPOT = {"J1": (72.6, 3.4), "J2": (74.6, 22.9), "J3": (54.4, 19.6), "J6": (10.6, 46.4), "SW1": (7.6, 51.0), "U1": (76.6, 13.2), "U2": (86.6, 15.6), "U3": (71.0, 40.9), "U4": (71.6, 30.0), "U5": (61.6, 30.0), "U6": (29.6, 19.6), "U7": (54.4, 4.6), "U8": (22, 52.6), "U9": (45.6, 9.6)} if PL.MAIN else {"J4": (15.4, 12.2), "J5": (15.2, 2.4)}


def finish(ses):
    import finish_pcb as FP
    b = p.LoadBoard(OUT); assert p.ImportSpecctraSES(b, ses); s = Dock.__new__(Dock); s.__dict__.update(FP.attach(b).__dict__)
    for t in [t for t in b.GetTracks() if t.Type() == p.PCB_TRACE_T and t.GetLength() < mm(.002)]: b.Delete(t)
    for t in b.GetTracks():
        if t.Type() == p.PCB_TRACE_T and t.GetWidth() < mm(.1): t.SetWidth(mm(.1))
    while True:                          # stubs that lead nowhere
        b.BuildConnectivity(); c = b.GetConnectivity(); dead = [t for t in b.GetTracks() if t.Type() == p.PCB_TRACE_T and not t.IsLocked() and c.TestTrackEndpointDangling(t, False)]
        if not dead: break
        [b.Delete(t) for t in dead]
    silk(b); print("stitching vias:", stitch(b, s)); s.rest(); p.SaveBoard(OUT, b); t = open(OUT).read()
    if "(stackup" not in t: open(OUT, "w").write(t.replace("\t(setup\n", "\t(setup\n" + STACK, 1))
    b = p.LoadBoard(OUT); p.ZONE_FILLER(b).Fill(b.Zones()); p.SaveBoard(OUT, b)
    tr = list(b.GetTracks()); print("tracks", sum(t.Type() == p.PCB_TRACE_T for t in tr), "vias", sum(t.Type() == p.PCB_VIA_T for t in tr))


if __name__ == "__main__": build(*sys.argv[2:4]) if sys.argv[1] == "build" else finish(sys.argv[2])
