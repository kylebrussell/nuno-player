"""Stage 2: import the autorouted session, pour ground, stitch it, tidy the silkscreen and set the stackup.
usage: finish_pcb.py <session.ses>"""
import sys, re, math
from build_pcb import *
import shell as SH


def text(b, s, x, y, layer, size=.8, bold=False, just=None, rot=0):
    t = p.PCB_TEXT(b); t.SetText(s); t.SetPosition(V(x, y)); t.SetLayer(layer); t.SetTextSize(p.VECTOR2I(mm(size), mm(size))); t.SetTextThickness(mm(size * (.2 if bold else .15))); t.SetTextAngleDegrees(rot)
    if layer in (p.B_SilkS, p.B_Fab, p.B_Cu): t.SetMirrored(True)
    if just: t.SetHorizJustify(just)
    b.Add(t)


def silk(b):
    keep = re.compile(r"^(U|J|Q|SW|TP|Y|D1$)")
    for f in b.GetFootprints():
        r = f.GetReference(); back = f.IsFlipped(); ref = f.Reference(); ref.SetTextSize(p.VECTOR2I(mm(.7), mm(.7))); ref.SetTextThickness(mm(.11)); f.Value().SetLayer(p.B_Fab if back else p.F_Fab)
        if not keep.match(r):
            ref.SetLayer(p.B_Fab if back else p.F_Fab); ref.SetPosition(f.GetPosition()); ref.SetTextSize(p.VECTOR2I(mm(.4), mm(.4))); ref.SetTextThickness(mm(.06))
            for g in list(f.GraphicalItems()):          # 0402/0603 body lines add clutter, not information
                if g.GetLayer() in (p.F_SilkS, p.B_SilkS) and re.match(r"^(R|C|F|FB|L|NT|FID|H)\d", r): g.SetLayer(p.B_Fab if back else p.F_Fab)
    for r, (x, y) in {"U1": (28, 31), "U2": (25.6, 4.6), "U3": (8.0, H - 7.8), "U4": (5.0, 36.9), "U5": (5.0, 43.3), "U6": (5.0, 30.6), "U7": (9.0, 12.2), "U8": (3.6, H - 17.4), "U12": (17.6, 58.4), "U10": (39.6, 47.2), "U11": (25.6, H - 11.4), "J1": (22, H - 3.4), "J2": (35.7, H - 8),
                      "J3": (35.2, 7), "J4": (4.6, PL.DY + 13.4), "Q1": (6.2, 25.0), "J5": (13.3, H - 4.1), "J7": (2.4, H - 1.75), "J6": (5, 7.5), "SW6": (8.5, 5.3), "Y1": (13.6, 31.8), "Y2": (11.0, 35.6), "Y3": (20.2, 16.0), "D1": (17.2, H - 8.5)}.items():
        ref = b.FindFootprintByReference(r).Reference(); ref.SetPosition(V(x, y)); ref.SetTextAngleDegrees(0)
    for i, s in enumerate(("BOOT0", "VSYS", "3V3", "1V8", "4V", "GND", "QON"), 1):
        f = b.FindFootprintByReference(f"TP{i}"); q = f.GetPosition(); f.Reference().SetLayer(p.B_Fab); text(b, s, p.ToMM(q.x) + (1.1 if i != 1 else 0), p.ToMM(q.y) + (0 if i != 1 else 1.3), p.B_SilkS, .7, just=p.GR_TEXT_H_ALIGN_RIGHT if i != 1 else None)
    for r in ("J3", "SW6"):              # connector outlines that overhang the board edge belong on the fab layer
        for g in b.FindFootprintByReference(r).GraphicalItems():
            if g.GetLayer() == p.B_SilkS and p.ToMM(g.GetBoundingBox().GetTop()) < .6: g.SetLayer(p.B_Fab)
    # front: display outline, viewing area, names
    for (x, y, w, h), l in ((PL.PANEL, p.F_SilkS), (PL.AA, p.Dwgs_User)):
        # stay off the locating holes of the hold switch, headphone jack and debug connector
        top, left = ([(6.3, 10.7), (34.2, 36.2)], [(9.3, 11.1)]) if l == p.F_SilkS else ([], [])
        cuts = lambda a, c, gaps: list(zip([a] + [g[1] for g in gaps], [g[0] for g in gaps] + [c]))
        for a, c in [((u, y), (v, y)) for u, v in cuts(x, x + w, top)] + [((x, u), (x, v)) for u, v in cuts(y, y + h, left)] + [((x + w, y), (x + w, y + h)), ((x + w, y + h), (x, y + h))]:
            r = p.PCB_SHAPE(b); r.SetShape(p.SHAPE_T_SEGMENT); r.SetStart(V(*a)); r.SetEnd(V(*c)); r.SetWidth(mm(.12)); r.SetLayer(l); b.Add(r)
    text(b, "ER-TFT1.69-3 on 0.5 mm foam, cable through slot", 22, 34.4, p.F_SilkS, .9); text(b, "nuno-mini  rev D", 22, 37.2, p.F_SilkS, 1.2, True)
    text(b, "nuno-mini rev D  2026-12", 22, PL.WC[1] - 9.85, p.B_SilkS, .8)
    for s, y in (("+", H - 7.15), ("-", H - 1.0)): text(b, s, 15.4, y, p.B_SilkS, .8)
    for i, s in enumerate(("3V3", "GND", "CLK", "DATA", "CFG", "CMD", "BTN", "GND")): text(b, s, p.ToMM(b.FindFootprintByReference("J7").FindPadByNumber(str(i + 1)).GetPosition().x), H - 3.9, p.B_SilkS, .6, rot=90)
    text(b, "CLICK WHEEL", 7.4, H - 1.75, p.B_SilkS, .7); text(b, "Click Wheel in front: insulate, nothing may stand proud", 22, 44, p.F_SilkS, .8)
    text(b, "HOLD", 8.5, 6.4, p.B_SilkS, .7)


def shell(b):
    """the iPod mini shell on its own layer, to check the fit by eye; nothing on it is manufactured"""
    l = p.User_1; ls = b.GetEnabledLayers(); ls.AddLayer(l); b.SetEnabledLayers(ls); b.SetLayerName(l, "iPod mini shell"); vis = b.GetVisibleLayers(); vis.AddLayer(l); b.SetVisibleLayers(vis); X, Y = PL.MID, -PL.TOP
    def add(shape, a, c, w=.12):
        r = p.PCB_SHAPE(b); r.SetShape(shape); r.SetWidth(mm(w)); r.SetLayer(l); r.SetFilled(False)
        if shape == p.SHAPE_T_CIRCLE: r.SetCenter(V(*a)); r.SetEnd(V(*c))
        else: r.SetStart(V(*a)); r.SetEnd(V(*c))
        b.Add(r)
    R, C = p.SHAPE_T_RECT, p.SHAPE_T_CIRCLE; h = SH.WIDTH / 2; add(R, (X - h, Y), (X + h, Y + SH.LENGTH)); add(R, (X - 22.1, Y), (X + 22.1, Y + SH.LENGTH))
    for s in (-1, 1): add(R, (X + s * SH.RAIL[0], Y + SH.RAIL_LENGTH[0]), (X + s * 22.1, Y + SH.RAIL_LENGTH[1]))
    a, c, d, e = SH.WINDOW; add(R, (X + a, Y + c), (X + d, Y + e), .2); x, y, d = SH.WHEEL; add(C, (X + x, Y + y), (X + x + d / 2, Y + y), .2)
    for y in (SH.CAP_TOP, SH.LENGTH - SH.CAP_BOTTOM): add(p.SHAPE_T_SEGMENT, (X - 22.1, Y + y), (X + 22.1, Y + y))
    x0, y0, x1, y1 = PL.MODULE; add(R, (x0, y0), (x1, y1)); add(R, (X + SH.CABLE[0] - SH.CABLE[1] / 2, y1 - 6), (X + SH.CABLE[0] + SH.CABLE[1] / 2, y1))
    for s, x, y in (("iPod mini shell: outside, inside, side rails", 22, Y - 1.6), ("window", 22, 5.2), ("wheel hole", 22, PL.WC[1] - 17.6), ("Click Wheel", 22, y0 + 1), ("its cable", X + SH.CABLE[0], y1 - 7)): text(b, s, x, y, l, 1.0)


def stitch(b, s):
    """GND vias on a 3 mm grid wherever all layers have room, plus a denser row along the edges"""
    b.BuildConnectivity(); obst = []; r = .225
    for t in b.GetTracks():
        w = p.ToMM(t.GetWidth(p.F_Cu) if t.Type() == p.PCB_VIA_T else t.GetWidth()) / 2; a, c = t.GetStart(), t.GetEnd(); obst.append((p.ToMM(a.x), p.ToMM(a.y), p.ToMM(c.x), p.ToMM(c.y), w))
    pads = []
    for f in b.GetFootprints():
        for d in f.Pads():
            bb = d.GetBoundingBox(); pads.append((p.ToMM(bb.GetLeft()), p.ToMM(bb.GetTop()), p.ToMM(bb.GetRight()), p.ToMM(bb.GetBottom()), d.GetAttribute() == p.PAD_ATTRIB_NPTH))
    keep = [z.GetBoundingBox() for f in b.GetFootprints() for z in f.Zones() if z.GetDoNotAllowVias()]; keep = [(p.ToMM(k.GetLeft()) - .25, p.ToMM(k.GetTop()) - .25, p.ToMM(k.GetRight()) + .25, p.ToMM(k.GetBottom()) + .25) for k in keep]
    planes = [z for z in b.Zones() if not z.GetIsRuleArea() and z.GetLayer() == I2 and z.GetNetname() != "GND"]
    def ok(x, y):
        if x < PL.STEP[0] + .75 and y > PL.STEP[1] - .75: return False
        if not (1.25 < x < 42.75 and .75 < y < H - .75): return False
        if PL.SLOT[0] - .6 < x < PL.SLOT[2] + .6 and PL.SLOT[1] - .6 < y < PL.SLOT[3] + .6: return False
        if any(a <= x <= c and t <= y <= d for a, t, c, d in keep): return False
        for x0, y0, x1, y1, w in obst:
            dx, dy = x1 - x0, y1 - y0; L = dx * dx + dy * dy; u = 0 if L == 0 else max(0, min(1, ((x - x0) * dx + (y - y0) * dy) / L))
            if math.hypot(x - x0 - u * dx, y - y0 - u * dy) < r + w + .16: return False
        for x0, y0, x1, y1, n in pads:
            if math.hypot(max(x0 - x, 0, x - x1), max(y0 - y, 0, y - y1)) < r + (.3 if n else .16): return False
        return True
    n = 0; step = 1.5
    cand = [(1.3 + i * step, 1.0 + j * step) for i in range(int((X1 - 1.3) / step) + 1) for j in range(int((H - 2) / step) + 1)]; placed = []
    for x, y in cand:
        for ox, oy in ((0, 0), (.4, 0), (-.4, 0), (0, .4), (0, -.4)):
            X, Y = x + ox, y + oy; edge = min(X - X0, X1 - X, Y, H - Y) < 2
            if ok(X, Y) and all(math.hypot(X - a, Y - c) > (2.4 if edge else 3.4) for a, c in placed): placed.append((X, Y)); s.via("GND", X, Y, lock=False); n += 1; break
    return n


STACK = '''		(stackup
			(layer "F.SilkS" (type "Top Silk Screen"))
			(layer "F.Paste" (type "Top Solder Paste"))
			(layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))
			(layer "F.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 1" (type "prepreg") (thickness 0.0994) (material "FR4 3313") (epsilon_r 4.1) (loss_tangent 0.02))
			(layer "In1.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 2" (type "core") (thickness 0.3) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
			(layer "In2.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 3" (type "prepreg") (thickness 0.0704) (material "FR4") (epsilon_r 4.3) (loss_tangent 0.02))
			(layer "In3.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 4" (type "core") (thickness 0.3) (material "FR4") (epsilon_r 4.5) (loss_tangent 0.02))
			(layer "In4.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 5" (type "prepreg") (thickness 0.0994) (material "FR4 3313") (epsilon_r 4.1) (loss_tangent 0.02))
			(layer "B.Cu" (type "copper") (thickness 0.035))
			(layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.01))
			(layer "B.Paste" (type "Bottom Solder Paste"))
			(layer "B.SilkS" (type "Bottom Silk Screen"))
			(copper_finish "ENIG")
			(dielectric_constraints yes)
		)
'''


def attach(b):
    """wrap a loaded board in the Board helper"""
    s = Board.__new__(Board); s.b = b; s.nets = {str(n.GetNetname()): n for n in b.GetNetInfo().NetsByNetcode().values()}; s.short = {k.split("/")[-1]: k for k in s.nets if k}; s.fp = {f.GetReference(): f for f in b.GetFootprints()}; return s


def main(ses):
    b = p.LoadBoard(OUT); assert p.ImportSpecctraSES(b, ses); s = attach(b)
    for t in [t for t in b.GetTracks() if t.Type() == p.PCB_TRACE_T and t.GetLength() < mm(.002)]: b.Delete(t)      # zero-length leftovers
    for t in b.GetTracks():              # the router leaves a few sub-0.1 mm slivers where it necks into pads
        if t.Type() == p.PCB_TRACE_T and t.GetWidth() < mm(.1): t.SetWidth(mm(.1))
    silk(b); shell(b); print("stitching vias:", stitch(b, s)); s.rest()
    p.SaveBoard(OUT, b); t = open(OUT).read()
    if "(stackup" not in t: t = t.replace("\t(setup\n", "\t(setup\n" + STACK, 1); open(OUT, "w").write(t)
    b = p.LoadBoard(OUT); p.ZONE_FILLER(b).Fill(b.Zones()); p.SaveBoard(OUT, b)
    tr = [t for t in b.GetTracks()]; print("tracks", sum(t.Type() == p.PCB_TRACE_T for t in tr), "vias", sum(t.Type() == p.PCB_VIA_T for t in tr))


if __name__ == "__main__": main(sys.argv[1])
