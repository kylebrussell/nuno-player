"""Stage 1: outline, parts, nets, rule areas and hand-routed critical copper. Run with KiCad's own Python."""
import os, sys, math, json
import pcbnew as p
from sexp import parse, kid, kids, uq
import design as DS, place as PL
HERE = os.path.dirname(os.path.abspath(__file__)); PRJ = os.path.join(HERE, "..", "nuno-mini"); OUT = os.path.join(PRJ, "nuno-mini.kicad_pcb")
FPD = os.environ["KICAD10_FOOTPRINT_DIR"]; mm = p.FromMM; V = lambda x, y: p.VECTOR2I(mm(x), mm(y))
F, I1, I2, I3, I4, Bk = p.F_Cu, p.In1_Cu, p.In2_Cu, p.In3_Cu, p.In4_Cu, p.B_Cu
X0, X1, H = PL.X0, PL.X1, PL.H


def netlist(path):
    t = parse(open(path).read())[0]; pin = {}; comp = {}
    for n in kids(kid(t, "nets"), "net"):
        for nd in kids(n, "node"): pin[(uq(kid(nd, "ref")[1]), uq(kid(nd, "pin")[1]))] = uq(kid(n, "name")[1])
    for c in kids(kid(t, "components"), "comp"):
        sp = kid(c, "sheetpath"); f = {uq(kid(x, "name")[1]): uq(x[2]) if len(x) > 2 else "" for x in kids(kid(c, "fields"), "field")} if kid(c, "fields") else {}
        comp[uq(kid(c, "ref")[1])] = dict(path=uq(kid(sp, "tstamps")[1]) + uq(kid(c, "tstamps")[1]), sheet=uq(kid(sp, "names")[1]), fields=f, value=uq(kid(c, "value")[1]), fp=uq(kid(c, "footprint")[1]),
                                      ds=uq(kid(c, "datasheet")[1]) if kid(c, "datasheet") else "", desc=uq(kid(c, "description")[1]) if kid(c, "description") else "")
    return pin, comp


class Board:
    def __init__(s, net):
        s.pin, s.comp = netlist(net)
        if os.path.exists(OUT): os.remove(OUT)
        s.b = p.NewBoard(OUT); s.b.SetCopperLayerCount(6); s.nets = {}
        ds = s.b.GetDesignSettings(); ds.SetBoardThickness(mm(1.0))
        for l, n in ((I1, "In1.Cu"), (I4, "In4.Cu"), (I2, "In2.Cu")): s.b.SetLayerType(l, p.LT_POWER)
        for nm in sorted(set(s.pin.values())):
            n = p.NETINFO_ITEM(s.b, nm); s.b.Add(n); s.nets[nm] = n
        s.short = {k.split("/")[-1]: k for k in s.nets}

    def net(s, n): return s.nets[s.short[n]]

    def place(s):
        s.fp = {}
        for ref, part in DS.PARTS.items():
            lib, name = part.fp.split(":"); d = os.path.join(PRJ, "lib", "nuno.pretty") if lib == "nuno" else f"{FPD}/{lib}.pretty"
            f = p.FootprintLoad(d, name); assert f, part.fp
            f.SetFPID(p.LIB_ID(lib, name)); f.SetReference(ref); f.SetValue(part.value); c = s.comp[ref]; f.SetPath(p.KIID_PATH(c["path"])); f.SetSheetname(c["sheet"]); f.SetSheetfile(DS_FILE[c["sheet"]])
            for k, v in (("Datasheet", c["ds"]), ("Description", c["desc"]), ("MPN", part.mpn)):
                if k == "MPN" and not v: continue
                f.SetField(k, v); fld = f.GetField(k); fld.SetVisible(False); fld.SetLayer(p.F_Fab)
            if not part.bom: f.SetExcludedFromBOM(True)
            else: f.SetExcludedFromBOM(False)
            s.b.Add(f); x, y, r, side = PL.B[ref]
            if side == "B": f.Flip(f.GetPosition(), p.FLIP_DIRECTION_LEFT_RIGHT)
            f.SetOrientationDegrees(r); f.SetPosition(V(x, y))
            for pad in f.Pads():
                k = (ref, pad.GetNumber())
                if k in s.pin: pad.SetNet(s.nets[s.pin[k]])
            s.fp[ref] = f

    def pad(s, ref, n):
        q = s.fp[ref].FindPadByNumber(str(n)).GetPosition(); return p.ToMM(q.x), p.ToMM(q.y)

    def track(s, net, layer, w, pts, lock=True):
        for a, c in zip(pts, pts[1:]):
            if abs(a[0] - c[0]) + abs(a[1] - c[1]) < 1e-6: continue
            t = p.PCB_TRACK(s.b); t.SetStart(V(*a)); t.SetEnd(V(*c)); t.SetWidth(mm(w)); t.SetLayer(layer); t.SetNet(s.net(net)); t.SetLocked(lock); s.b.Add(t)

    def via(s, net, x, y, d=0.45, h=0.2, lock=True):
        v = p.PCB_VIA(s.b); v.SetPosition(V(x, y)); v.SetWidth(mm(d)); v.SetDrill(mm(h)); v.SetNet(s.net(net)); v.SetLocked(lock); s.b.Add(v); return v

    def outline(s):
        r = 1.0; k = r * (1 - math.sqrt(.5)); x0, y0, x1, y1 = PL.SLOT; q = .5; e = q * (1 - math.sqrt(.5))
        L, R = X0, X1
        pts = [("L", (L + r, 0), (R - r, 0)), ("A", (R - r, 0), (R - k, k), (R, r)), ("L", (R, r), (R, H - r)), ("A", (R, H - r), (R - k, H - k), (R - r, H)), ("L", (R - r, H), (L + r, H)), ("A", (L + r, H), (L + k, H - k), (L, H - r)),
               ("L", (L, H - r), (L, r)), ("A", (L, r), (L + k, k), (L + r, 0)),
               # slot for the display cable
               ("L", (x0 + q, y0), (x1 - q, y0)), ("A", (x1 - q, y0), (x1 - e, y0 + e), (x1, y0 + q)), ("L", (x1, y0 + q), (x1, y1 - q)), ("A", (x1, y1 - q), (x1 - e, y1 - e), (x1 - q, y1)),
               ("L", (x1 - q, y1), (x0 + q, y1)), ("A", (x0 + q, y1), (x0 + e, y1 - e), (x0, y1 - q)), ("L", (x0, y1 - q), (x0, y0 + q)), ("A", (x0, y0 + q), (x0 + e, y0 + e), (x0 + q, y0))]
        for q in pts:
            sh = p.PCB_SHAPE(s.b); sh.SetLayer(p.Edge_Cuts); sh.SetWidth(mm(.1))
            if q[0] == "L": sh.SetShape(p.SHAPE_T_SEGMENT); sh.SetStart(V(*q[1])); sh.SetEnd(V(*q[2]))
            else: sh.SetShape(p.SHAPE_T_ARC); sh.SetArcGeometry(V(*q[1]), V(*q[2]), V(*q[3]))
            s.b.Add(sh)

    def area(s, name, layers, pts, vias=False, tracks=False, pour=False):
        z = p.ZONE(s.b); z.SetIsRuleArea(True); z.SetZoneName(name); ls = p.LSET()
        for l in layers: ls.AddLayer(l)
        z.SetLayerSet(ls); z.SetDoNotAllowVias(vias); z.SetDoNotAllowTracks(tracks); z.SetDoNotAllowZoneFills(pour); z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)
        o = z.Outline(); o.NewOutline()
        for x, y in pts: o.Append(mm(x), mm(y))
        s.b.Add(z); return z

    def zone(s, net, layer, pts, prio=0, clr=.15, hatch=False, minw=.15, name=""):
        z = p.ZONE(s.b); z.SetLayer(layer); z.SetNet(s.net(net)); z.SetAssignedPriority(prio); z.SetLocalClearance(mm(clr)); z.SetMinThickness(mm(minw)); z.SetPadConnection(p.ZONE_CONNECTION_THERMAL)
        z.SetThermalReliefGap(mm(.15)); z.SetThermalReliefSpokeWidth(mm(.2)); z.SetIslandRemovalMode(p.ISLAND_REMOVAL_MODE_ALWAYS); z.SetZoneName(name or f"{net}_{s.b.GetLayerName(layer)}")
        if hatch: z.SetFillMode(p.ZONE_FILL_MODE_HATCH_PATTERN); z.SetHatchThickness(mm(.2)); z.SetHatchGap(mm(1.2)); z.SetHatchOrientation(p.EDA_ANGLE(45, p.DEGREES_T))
        o = z.Outline(); o.NewOutline()
        for x, y in pts: o.Append(mm(x), mm(y))
        s.b.Add(z); return z


    # ------------------------------------------------------------ critical copper
    def preroute(s):
        T, vi, P = s.track, s.via, s.pad
        # electrode taps: out of the ring on F.Cu, one via each inside the hub
        for i, n in enumerate(DS.EL):
            a = math.radians(-90 + 90 * i); x, y = P("TW1", i + 1); vx, vy = PL.WC[0] + 6.6 * math.cos(a), PL.WC[1] + 6.6 * math.sin(a)
            T(n, F, .25, [(x, y), (vx, vy)]); vi(n, vx, vy)
        # wheel controller: supplies stay on B.Cu, bus pins drop straight to vias
        hx, hy = PL.WC
        for pin, c1, c2, net, y in ((1, "C84", "C83", "+3V3", .775), (2, "C86", "C85", "IQS_VREGD", -.375), (4, "C88", "C87", "IQS_VREGA", -1.55)):
            a, q, r = P("U9", pin), P(c1, 1), P(c2, 1); T(net, Bk, .15, [a, (hx - 2.0, a[1]), (hx - 2.0 - abs(a[1] - q[1]), q[1]) if abs(a[1] - q[1]) < .75 else (hx - 2.55, q[1]), q])
            T(net, Bk, .15, [q, (q[0], hy + y), (r[0], hy + y), r])
        a = P("U9", 3); T("GND", Bk, .2, [a, (hx - .6, a[1])])
        for pin, net, dx, dy in ((19, "I2C1_SDA", -.55, 2.4), (18, "I2C1_SCL", 0, 2.95), (17, "TOUCH_RDY", .6, 2.4)):
            a = P("U9", pin); T(net, Bk, .127, [a, (a[0], hy + 1.95), (hx + dx, hy + dy - .25 if pin != 18 else hy + dy), (hx + dx, hy + dy)]); vi(net, hx + dx, hy + dy)
        vi("GND", *P("C88", 2))      # boxed in by the regulator caps, so the via goes in the pad (order filled and capped vias)
        # south electrode: between the pads of R33, then down the unused side of U9
        a = next(P("R32", k) for k in (1, 2) if s.fp["R32"].FindPadByNumber(str(k)).GetNetname().endswith("WHEEL_S")); m = (P("R33", 1)[1] + P("R33", 2)[1]) / 2; dy = m - a[1]
        v = min((t.GetPosition() for t in s.b.GetTracks() if t.Type() == p.PCB_VIA_T and t.GetNetname().endswith("WHEEL_S")), key=lambda q: -q.y); vx, vy = p.ToMM(v.x), p.ToMM(v.y); x = hx + 2.75
        T("WHEEL_S", Bk, .127, [a, (a[0] + abs(dy), m), (x - 1.0, m), (x, m + 1.0), (x, vy - (x - vx)), (vx, vy)])
        # USB high-speed pair on B.Cu over the solid In4 ground: 0.15/0.15 mm, about 90 ohm
        (dmx, dmy), (dpx, dpy) = P("U1", 103), P("U1", 104); e = .15 * (2 ** .5)
        jdp, jdm, jdp2, jdm2 = P("J1", "B6"), P("J1", "A7"), P("J1", "A6"), P("J1", "B7"); g = 2 * e; D = H + 9     # the pair runs down the diagonal x + y = D
        T("USB_DP", Bk, .15, [(dpx, dpy), (40.65, dpy), (41.1, dpy + .45), (41.1, 42.4), (40.1, 43.4), (40.1, D - 40.1), (jdp[0], D - jdp[0]), jdp])
        T("USB_DM", Bk, .15, [(dmx, dmy), (40.9, dmy), (41.4, dmy + .5), (41.4, 83.5 + g - 41.4), (40.4, 83.5 + g - 40.4), (40.4, D + g - 40.4), (21.55, D + g - 21.55), (21.55, H - 11.65), (21.75, H - 11.45), jdm])
        T("USB_DP", Bk, .15, [jdp, (jdp[0], H - 6.45), (jdp2[0], H - 6.45), jdp2]); T("USB_DM", Bk, .15, [(jdm[0], H - 8.4), (jdm2[0], H - 8.4), jdm2])
        c1 = P("U11", 7); T("USB_CC1", Bk, .15, [P("U11", 4), c1, (c1[0], H - 9.6), (23.25, H - 9.1), P("J1", "A5")]); T("USB_CC2", Bk, .15, [P("U11", 5), P("U11", 6)])
        # buck-boost converters
        for u, l, ci, co, rail in (("U6", "L4", "C14", "C15", "+4V"), ("U4", "L2", "C10", "C11", "+3V3"), ("U5", "L3", "C12", "C13", "+1V8")):
            n = rail.strip("+"); y = P(u, 8)[1]; l1, l2 = P(l, 1), P(l, 2); cop, cip = P(co, 1), P(ci, 1); a = P(u, 7)
            T(f"LX2_{n}", Bk, .25, [a, (7.5, a[1]), (7.8, l2[1]), l2]); a = P(u, 9); T(f"LX1_{n}", Bk, .25, [a, (7.5, a[1]), (7.8, l1[1]), l1])
            a = P(u, 6); T(rail, Bk, .25, [a, (6.75, a[1])]); T(rail, Bk, .4, [(6.75, a[1]), (7.35, a[1] - .6), cop])
            a = P(u, 10); T("VSYS", Bk, .25, [a, (6.75, a[1])]); T("VSYS", Bk, .4, [(6.75, a[1]), (7.35, a[1] + .6), cip])
            T("VSYS", Bk, .4, [cip, (6.5, cip[1])]); vi("VSYS", 6.5, cip[1]); vi("VSYS", 5.9, cip[1]); T("VSYS", Bk, .4, [(6.5, cip[1]), (5.9, cip[1])])
            for q in (8, 2, 3, 4): b = P(u, q); T("GND", Bk, .2, [b, (5.0 + (.4 if q == 8 else -.4), b[1])])
            if rail == "+1V8": b = P(u, 5); T("GND", Bk, .2, [b, (4.55, y - .8)])
            if rail == "+3V3": T(rail, Bk, .4, [cop, (6.85, cop[1]), (6.25, cop[1])]); vi(rail, 6.85, cop[1]); vi(rail, 6.25, cop[1])
            gx, gy = P(co, 2); T("GND", Bk, .4, [(gx, gy), (gx + 1.1, gy)]); vi("GND", gx + 1.1, gy); T("GND", Bk, .4, [(gx, gy), (gx + 1.1, gy + .6)]); vi("GND", gx + 1.1, gy + .6)
            gx, gy = P(ci, 2); T("GND", Bk, .4, [(gx, gy), (gx + 1.0, gy)]); vi("GND", gx + 1.0, gy)
        # charger: positions are relative to U3 so the block can move as one
        X, Y = (lambda v: PL.CX + v), (lambda v: PL.CY + v)
        c3p, c3g, c2p = P("C3", 1), P("C3", 2), P("C2", 1); pm, sw, gn, vb = P("U3", 17), P("U3", 16), P("U3", 15), P("U3", 18); l1, l2 = P("L1", 1), P("L1", 2); c1v = P("C1", 1); d1 = P("D1", 1); ja = P("J1", "A9")
        T("CHG_PMID", Bk, .2, [pm, (pm[0], c3p[1] + .2)]); T("CHG_PMID", Bk, .8, [c3p, c2p])
        T("GND", Bk, .2, [gn, (gn[0], c3g[1])]); T("GND", Bk, .3, [(X(-.975), Y(-1.3)), (X(-.975), c3g[1])])
        T("CHG_SW", Bk, .2, [sw, (sw[0], Y(-1.6))]); T("CHG_SW", Bk, .33, [(sw[0], Y(-1.6)), (sw[0], Y(-3.45)), (X(-1.2), Y(-3.45)), (X(-3.6), Y(-3.45)), l1])
        c4s = P("C4", 2); vx, vy = X(3.36), Y(-.46); vi("CHG_SW", X(-1.2), Y(-3.45)); T("CHG_SW", I3, .25, [(X(-1.2), Y(-3.45)), (X(1.79), vy), (vx, vy)]); vi("CHG_SW", vx, vy); T("CHG_SW", Bk, .25, [(vx, vy), (vx, c4s[1])])
        for y in (Y(-2.65), Y(-2.0)): T("GND", Bk, .3, [c3g, (X(-1.9), y)]); vi("GND", X(-1.9), y)
        T("VBUS", Bk, .25, [vb, (vb[0], Y(-1.71)), (X(1.35), Y(-1.71)), (X(1.6), Y(-1.9))]); T("VBUS", Bk, .5, [(X(1.6), Y(-1.9)), (X(2.2), Y(-2.2)), c1v])
        T("VBUS", Bk, .8, [c1v, (c1v[0], Y(-4.3)), (13.2, Y(-4.3)), (13.7, Y(-3.8)), (13.7, H - 13.3), (14.3, H - 12.7), (17.6, H - 12.7), (d1[0], H - 11.7), d1]); T("VBUS", Bk, .5, [d1, (ja[0], H - 8.6), ja])
        bt, sy, c8, c6, c7 = P("U3", 8), P("U3", 9), P("C8", 1), P("C6", 1), P("C7", 1)
        T("VSYS", Bk, .2, [sy, (sy[0], Y(1.65)), (X(-.8), Y(1.85))]); T("VSYS", Bk, .4, [(X(-.8), Y(1.85)), (c6[0], Y(1.85))]); T("VSYS", Bk, .8, [l2, (c6[0], Y(1.0)), c6, c7])
        for x, y in ((X(-2.1), Y(2.65)), (X(-2.1), c7[1]), (l2[0] - 1.05, Y(.5)), (l2[0] - 1.65, Y(.5))): vi("VSYS", x, y)
        T("VSYS", Bk, .5, [c7, (X(-2.1), c7[1]), (X(-2.1), Y(2.65)), (c6[0], Y(2.4))]); T("VSYS", Bk, .5, [l2, (l2[0] - 1.05, Y(.5)), (l2[0] - 1.65, Y(.5))])
        T("VBAT", Bk, .2, [bt, (bt[0], Y(1.8)), (X(.05), Y(2.1))]); T("VBAT", Bk, .5, [(X(.05), Y(2.1)), c8]); j5 = P("J5", 1)
        T("VBAT", Bk, .8, [c8, (c8[0], c8[1] + .7), (6.4, c8[1] + .7 + c8[0] - 6.4), (6.4, H - 2.8), (7.35, H - 1.85), j5])
        # DAC outputs: each on its own path, left crosses right on F.Cu
        x, y = P("U2", 14); t_ = P("J3", "T"); T("HP_L", Bk, .2, [(x, y), (x, 5.2)]); T("HP_L", Bk, .25, [(x, 5.2), (x, 3.4), (20.4, 3.0), (29.6, 3.0), (29.9, 3.3)]); vi("HP_L", 29.9, 3.3); T("HP_L", F, .25, [(29.9, 3.3), (29.9, 10.4)]); vi("HP_L", 29.9, 10.4)
        T("HP_L", Bk, .3, [(29.9, 10.4), t_]); d = P("D2", 1); T("HP_L", Bk, .25, [(29.9, 10.4), (d[0], 11.0), d])
        x, y = P("U2", 16); d = P("D3", 1); r1 = P("J3", "R1"); T("HP_R", Bk, .2, [(x, y), (x, 5.2)]); T("HP_R", Bk, .25, [(x, 5.2), (x, 4.1), (21.3, 3.6), (27.6, 3.6), (d[0], 4.2), d, (d[0], 5.95), (28.65, 6.4), r1])
        x, y = P("U2", 13); T("HP_REFA", Bk, .15, [(x, y), (x, 2.9), (20.1, 2.4), P("NT1", 1)])
        T("GND", Bk, .5, [P("NT1", 2), (28.9, 1.5), (30.2, 1.5), (31.4, 2.7), P("J3", "R2")])
        # 32 kHz crystal: short, uncrossed, no vias
        a, y1, y2, c1, c2 = P("U1", 8), P("Y2", 1), P("Y2", 2), P("C43", 1), P("C44", 1)
        T("LSE_IN", Bk, .15, [a, (15.3, a[1]), (15.3 - (y1[1] - a[1]), y1[1]), y1]); T("LSE_IN", Bk, .15, [(y1[0], c1[1]), c1])
        a = P("U1", 9); T("LSE_OUT", Bk, .15, [a, (15.4, a[1]), (y2[0], a[1] - 15.4 + y2[0]), y2]); T("LSE_OUT", Bk, .15, [(y2[0], c2[1]), c2])
        x, y = P("U1", 68); T("SMPS_LX", Bk, .2, [(x, y), (x, 19.5), (34.3, 19.05), (34.3, 17.5), P("L5", 1)])

    def areas(s):
        x0, y0, x1, y1 = PL.SLOT; m = .3; s.area("cable_slot", (F, I1, I2, I3, I4, Bk), [(x0 - m, y0 - m), (x1 + m, y0 - m), (x1 + m, y1 + m), (x0 - m, y1 + m)], vias=True, tracks=True)
        for side, x0, x1 in (("left", X0, 1.0), ("right", 43.0, X1)): s.area(f"rail_{side}", (F,), [(x0, 0), (x1, 0), (x1, H), (x0, H)], tracks=True, pour=True)     # the shell's rails touch the front here
        for f in ("FID1", "FID2", "FID3"): x, y = PL.B[f][:2]; s.area(f"{f}_clear", (Bk,), [(x + .92 * math.cos(math.radians(d)), y + .92 * math.sin(math.radians(d))) for d in range(0, 360, 30)], tracks=True)     # bare ring the assembly camera looks for
        for k, (a0, a1) in enumerate(((0, 180), (180, 360))):
            s.area(f"wheel_no_vias_{k}", (F, I1, I2, I3, I4, Bk), ring(7.2, 15.4, a0, a1), vias=True)
            s.area(f"wheel_no_pour_{k}", (F, I1), ring(6.9, 15.7, a0, a1), pour=True)
            s.area(f"wheel_no_tracks_{k}", (F,), ring(14.6, 16.0, a0, a1), tracks=True)     # keep digital lines away from the electrodes

    def outer(s):
        e = .4; full = [(X0 + e, e), (X1 - e, e), (X1 - e, H - e), (X0 + e, H - e)]
        s.zone("GND", F, full, clr=.2); s.zone("GND", Bk, full, clr=.2)

    def planes(s):
        e = .4; full = [(X0 + e, e), (X1 - e, e), (X1 - e, H - e), (X0 + e, H - e)]
        s.zone("GND", I1, full); s.zone("GND", I4, full)
        ys = [PL.B[u][1] for u in ("U6", "U4", "U5")]; vs, v3 = [], []          # VSYS / 3V3 split on In2, 0.25 mm apart, bulging around the VIN vias
        for y in ys: vs += [(5.5, y + 1.4), (7.1, y + 1.4), (7.1, y + 2.9), (5.5, y + 2.9)]; v3 += [(5.75, y + 1.15), (7.35, y + 1.15), (7.35, y + 3.15), (5.75, y + 3.15)]
        s.zone("VSYS", I2, [(X0 + e, 28.9), (5.5, 28.9)] + vs + [(5.5, H - 11.4), (6.5, H - 10.4), (6.5, H - 8.0), (X0 + e, H - 8.0)], prio=5)
        arc = [(PL.WC[0] + 16.2 * math.cos(math.radians(d)), PL.WC[1] + 16.2 * math.sin(math.radians(d))) for d in range(0, -150, -5)]
        s.zone("+3V3", I2, [(X0 + e, e), (X1 - e, e), (X1 - e, H - 19.0), (38.2, H - 19.0)] + arc + [(5.75, PL.WC[1] - 9.75)] + v3[::-1] + [(5.75, 28.6), (X0 + e, 28.6)], prio=3)

    def rest(s):
        """added after routing: wheel shield, In2 leftovers and the outer pours"""
        e = .4; full = [(X0 + e, e), (X1 - e, e), (X1 - e, H - e), (X0 + e, H - e)]
        s.zone("GND", I2, [(PL.WC[0] + 15.9 * math.cos(math.radians(d)), PL.WC[1] + 15.9 * math.sin(math.radians(d))) for d in range(0, 360, 5)], prio=4, hatch=True, minw=.2, name="wheel_shield_hatch")
        s.zone("GND", I2, full, prio=1, minw=.4); s.outer()


def ring(r0, r1, a0, a1, n=36, c=PL.WC):
    g = lambda r, d: (c[0] + r * math.cos(math.radians(d)), c[1] + r * math.sin(math.radians(d)))
    return [g(r1, a0 + (a1 - a0) * i / n) for i in range(n + 1)] + [g(r0, a1 - (a1 - a0) * i / n) for i in range(n + 1)]


DS_FILE = {f"/{t}/": f"{k}.kicad_sch" for k, t in DS.SHEETS.items()}


def main(net, dsn):
    b = Board(net); b.place(); b.outline(); b.preroute(); b.areas(); b.planes(); p.SaveBoard(OUT, b.b)
    b2 = p.LoadBoard(OUT); assert p.ExportSpecctraDSN(b2, dsn)
    p.ZONE_FILLER(b2).Fill(b2.Zones()); p.SaveBoard(OUT, b2)


if __name__ == "__main__": main(sys.argv[1], sys.argv[2])
