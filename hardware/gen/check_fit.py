"""Does the finished board, with its display and battery, fit inside an iPod mini shell? Run with KiCad's own Python.
usage: check_fit.py <board> [drawing.svg]      exits with 1 if anything touches the shell"""
import sys, math
import pcbnew as p
import shell as SH, place as PL
mm = p.ToMM
T = 1.0                                          # board thickness
Z_F, Z_B = PL.FRONT, PL.FRONT + T                # depth of the board's front and back faces
# how far each part stands off the board, from its datasheet, rounded up; anything not listed is an 0402/0603 passive or a flat pad
# J5 includes the plug and bent wires. Check the full height of the adapter and socket at J7
# against the curved wall, which gets narrower towards the back of the shell.
TALL = {"J1": 3.3, "J2": 1.9, "J3": 5.1, "J4": 1.1, "J5": 6.5, "J7": 7.0, "SW6": 1.5, "U1": 1.6, "U2": 1.0, "U3": 0.8, "U7": 1.45, "U10": 1.45, "U12": 1.45, "Q1": 1.25, "D1": 1.1, "L1": 1.2, "C2": 1.45, "C11": 1.45, "C13": 1.45, "C15": 1.45, "Y1": .5, "Y2": .9, "Y3": .5}
FLAT = ("TP", "FID", "NT", "H", "J6"); SMALL = 1.0
FOAM, GLASS = 0.5, 1.6                           # display: foam, then the panel
BATTERY = (34.0, 62.0, 5.3)                      # a common 1200 mAh cell (sold as 34 x 62 x 5 mm), with 0.3 mm of thickness for swelling
BAT_Y = 14.0                                     # its top edge on the board; it lies on the parts, on 0.3 mm of tape
CARD = 9.73                                      # a seated card's edge, from the middle of J2 (it comes out another 4 mm when released)
WINDOW_MARGIN = 0.3                              # how far the board may end up off centre


def boxes(b):
    """(ref, x0, x1, y0, y1, height, on the front) for each part, from its real outline where it has one"""
    for f in b.GetFootprints():
        r = f.GetReference()
        if r.startswith(FLAT): continue
        fab = p.B_Fab if f.IsFlipped() else p.F_Fab; bb = None
        for d in list(f.GraphicalItems()):
            if d.GetLayer() == fab and isinstance(d, p.PCB_SHAPE) and not (r == "J2" and mm(d.GetEnd().y) > PL.H): q = d.GetBoundingBox(); bb = q if bb is None else (bb.Merge(q), bb)[1]
        for d in f.Pads():
            q = d.GetBoundingBox(); bb = q if bb is None else (bb.Merge(q), bb)[1]
        yield r, mm(bb.GetLeft()) - PL.MID, mm(bb.GetRight()) - PL.MID, mm(bb.GetTop()), mm(bb.GetBottom()), TALL.get(r, SMALL), not f.IsFlipped()


def main(path, svg=None):
    b = p.LoadBoard(path); bad = []; rows = []
    def side(name, x0, x1, z0, z1, need=.1):
        w = SH.half_width(z0, z1); gap = w - max(-x0, x1); rows.append((name, gap)); (gap < need) and bad.append(f"{name}: {gap:.2f} mm to the side wall, wanted {need}")
    def depth(name, gap, need):
        rows.append((name, gap)); (gap < need) and bad.append(f"{name}: {gap:.2f} mm, wanted {need}")
    e = b.GetBoardEdgesBoundingBox(); x0, x1 = mm(e.GetLeft()) + .05 - PL.MID, mm(e.GetRight()) - .05 - PL.MID; L = mm(e.GetBottom()) - .05
    side("board, each side", x0, x1, Z_F, Z_B); depth("board to the bottom end piece", SH.LENGTH - PL.TOP - L - SH.CAP_BOTTOM, 0); depth("board to the top end piece", PL.TOP - SH.CAP_TOP, .2)
    parts = list(boxes(b)); worst = {}
    for r, a, c, y0, y1, h, front in parts:
        z0, z1 = (Z_F - h, Z_F) if front else (Z_B, Z_B + h); w = SH.half_width(z0, z1 - 1e-6 if front else z1, rail=True)
        if w - max(-a, c) < .1: bad.append(f"{r}: {w - max(-a, c):.2f} mm to the side wall")
        k = "front" if front else "back"; worst[k] = min(worst.get(k, (9, "")), (round(w - max(-a, c), 2), r))
    for k, (g, r) in worst.items(): rows.append((f"nearest part to a side wall, {k} ({r})", g))
    gx0, gy0 = PL.PANEL[0] - PL.MID, PL.PANEL[1]; z = Z_F - FOAM - GLASS
    side("display glass to a side rail", gx0, gx0 + PL.PANEL[2], z, Z_F); depth("display to the window skin (room for a clear lens)", z - SH.SKIN_FRONT, .3)
    depth("display glass to the top end piece", gy0 + PL.TOP - SH.CAP_TOP, .2)
    wx, wy = (SH.WINDOW[0] + SH.WINDOW[2]) / 2, (SH.WINDOW[1] + SH.WINDOW[3]) / 2; ax, ay = PL.AA[0] + PL.AA[2] / 2 - PL.MID, PL.AA[1] + PL.AA[3] / 2 + PL.TOP
    (math.hypot(ax - wx, ay - wy) > .1) and bad.append("the picture is not centred in the window")
    cx, cy = PL.WC[0] - PL.MID, PL.WC[1] + PL.TOP; (math.hypot(cx - SH.WHEEL[0], cy - SH.WHEEL[1]) > .1) and bad.append("the wheel is not centred in its hole")
    # the original wheel, whose size is known to about 1 mm
    half, top, plate, tab = SH.MODULE; cl, cr = SH.CABLE[0] - SH.CABLE[1] / 2, SH.CABLE[0] + SH.CABLE[1] / 2
    depth("display glass to the Click Wheel", top - PL.TOP - (gy0 + PL.PANEL[3]), 1.0); depth("Click Wheel's slot in front of the rails to the board", Z_F - SH.RAIL[1], 0)
    for q in parts:
        if q[6] and q[4] > top - PL.TOP - 1: bad.append(f"{q[0]} is on the front, behind the Click Wheel")
    depth("wheel cable round the end of the board", SH.LENGTH - SH.CAP_BOTTOM - PL.TOP - PL.STEP[1], SH.CABLE_ROOM); depth("wheel cable to the step in the board", PL.STEP[0] - PL.MID - cr, .5)
    j7 = next(q for q in parts if q[0] == "J7")
    depth("wheel adapter to the back of the shell", SH.SKIN_BACK - Z_B - j7[5], .3)
    if not (j7[1] < cl - 1 and j7[2] > cr):
        bad.append("the wheel's adapter does not line up with its cable")
    under = [q for q in parts if not q[6] and q[4] > BAT_Y and q[3] < BAT_Y + BATTERY[1] and q[2] > -BATTERY[0] / 2 and q[1] < BATTERY[0] / 2]; lift = max(q[5] for q in under); bz = Z_B + lift + .3
    side("battery, each side", -BATTERY[0] / 2, BATTERY[0] / 2, bz, bz + BATTERY[2]); depth("battery to the back of the shell", SH.SKIN_BACK - bz - BATTERY[2], .3)
    card = PL.B["J2"][1] + CARD; depth("memory card, pushed in, to the end of the shell", SH.LENGTH - PL.TOP - card, .3)
    depth("battery to the headphone jack", BAT_Y - max(q[4] for q in parts if q[0] == "J3"), .5)
    depth("battery to the USB, battery and wheel connectors", min(q[3] for q in parts if q[0] in ("J1", "J5", "J7")) - BAT_Y - BATTERY[1], .5)
    hidden = (PL.AA[3] - (SH.WINDOW[3] - SH.WINDOW[1])) / 2; px = 240 / PL.AA[3]
    print("Gaps, in mm:"); [print(f"  {g:6.2f}  {n}") for n, g in rows]
    print(f"The window hides {hidden:.2f} mm of the picture at the top and at the bottom: {hidden * px:.1f} rows, or {(hidden + WINDOW_MARGIN) * px:.1f} if the board sits {WINDOW_MARGIN} mm off centre.")
    if svg: draw(svg, parts, x0, x1, L, bz)
    if bad: print("DOES NOT FIT:\n  " + "\n  ".join(bad)); return 1
    print("Fits.")


def draw(out, parts, x0, x1, L, bz):
    """front view, side section and cross-section at the display, 6 px per mm"""
    k = 6.0; o = []; W2 = SH.WIDTH / 2
    def group(tx, ty): o.append(f'<g transform="translate({tx * k:.1f} {ty * k:.1f}) scale({k})">')
    def rect(x, y, w, h, c, r=0): o.append(f'<rect class="{c}" x="{x:.2f}" y="{y:.2f}" width="{w:.2f}" height="{h:.2f}" rx="{r}"/>')
    def text(x, y, s, c="t"): o.append(f'<text class="{c}" x="{x:.2f}" y="{y:.2f}">{s}</text>')
    group(W2 + 3, 8)                                                                        # front view
    text(-W2, -3, "Front, shell cut away"); rect(-W2, 0, SH.WIDTH, SH.LENGTH, "shell", 1); rect(-22.1, 0, 44.2, SH.LENGTH, "in"); rect(x0, PL.TOP, x1 - x0, L, "pcb", 1)
    for s in (-1, 1): rect(min(s * SH.RAIL[0], s * 22.1), SH.RAIL_LENGTH[0], .7, SH.RAIL_LENGTH[1] - SH.RAIL_LENGTH[0], "shell")
    for r, a, c, y0, y1, h, front in parts:
        if r in ("J1", "J2", "J3", "J5", "J7", "SW6"): rect(a, y0 + PL.TOP, c - a, y1 - y0, "part")
    rect(-BATTERY[0] / 2, BAT_Y + PL.TOP, BATTERY[0], BATTERY[1], "bat", 1)
    rect(PL.PANEL[0] - PL.MID, PL.PANEL[1] + PL.TOP, PL.PANEL[2], PL.PANEL[3], "glass"); rect(PL.AA[0] - PL.MID, PL.AA[1] + PL.TOP, PL.AA[2], PL.AA[3], "aa", 5)
    h, m0, _, m1 = SH.MODULE; rect(-h, m0, 2 * h, m1 - m0, "mod", 1); rect(SH.CABLE[0] - SH.CABLE[1] / 2, m1 - 5, SH.CABLE[1], 5.8, "cab")
    a, c, d, e = SH.WINDOW; rect(a, c, d - a, e - c, "cut", 1); o.append(f'<circle class="cut" cx="{SH.WHEEL[0]}" cy="{SH.WHEEL[1]}" r="{SH.WHEEL[2] / 2}"/>')
    text(-15, 36, "window", "s"); text(-5, 63.5, "wheel hole", "s"); o.append("</g>")
    group(W2 * 2 + 18, 8); text(-7, -3, "Side"); rect(SH.FRONT, 0, SH.BACK - SH.FRONT, SH.LENGTH, "shell", 1); rect(SH.SKIN_FRONT, 0, SH.SKIN_BACK - SH.SKIN_FRONT, SH.LENGTH, "in")
    for a, c in ((SH.WINDOW[1], SH.WINDOW[3]), (SH.WHEEL[1] - SH.WHEEL[2] / 2, SH.WHEEL[1] + SH.WHEEL[2] / 2)): rect(SH.FRONT, a, SH.SKIN_FRONT - SH.FRONT, c - a, "in")
    rect(Z_F, PL.TOP, T, L, "pcb"); rect(bz, BAT_Y + PL.TOP, BATTERY[2], BATTERY[1], "bat", .5); rect(Z_F - FOAM - GLASS, PL.PANEL[1] + PL.TOP, GLASS, PL.PANEL[3], "glass")
    rect(SH.SKIN_FRONT, m0, SH.RAIL[1] - SH.SKIN_FRONT, m1 - m0, "mod")
    for r, a, c, y0, y1, h, front in parts: rect(Z_F - h if front else Z_B, y0 + PL.TOP, h, y1 - y0, "part")
    o.append("</g>"); group(W2 * 3 + 32, 8 + 9); text(-W2, -12, "Across the display"); outside, inside = SH.tube()
    for q, c in ((outside, "shell"), (inside, "in")): o.append(f'<polygon class="{c}" points="{" ".join(f"{x:.2f},{z:.2f}" for x, z in q)}"/>')
    rect(SH.WINDOW[0], SH.FRONT - .1, SH.WINDOW[2] - SH.WINDOW[0], SH.SKIN_FRONT - SH.FRONT + .2, "in"); rect(x0, Z_F, x1 - x0, T, "pcb"); rect(PL.PANEL[0] - PL.MID, Z_F - FOAM - GLASS, PL.PANEL[2], GLASS, "glass")
    rect(PL.MX - PL.MID - 10, Z_B, 20, 1.6, "part"); rect(-BATTERY[0] / 2, bz, BATTERY[0], BATTERY[2], "bat", .5); text(-4, bz + 3.3, "battery", "s"); text(-3.5, Z_F - 1.0, "display", "s"); o.append("</g>")
    y = 40
    for c, s in (("shell", "iPod mini shell"), ("pcb", "circuit board"), ("glass", "display glass"), ("aa", "lit picture"), ("bat", "battery"), ("mod", "Click Wheel (approximate)"), ("cab", "its cable"), ("part", "tall parts"), ("cut", "openings in the shell")):
        group(W2 * 2 + 40, y); rect(0, 0, 4, 2.6, c); text(6, 2.2, s, "s"); o.append("</g>"); y += 5
    w, h = (W2 * 4 + 38) * k, (SH.LENGTH + 12) * k
    style = ".shell{fill:#b9bec6}.in{fill:#fff}.pcb{fill:#2f7d4f}.glass{fill:#2b3440;fill-opacity:.55}.aa{fill:#6fb1ff;fill-opacity:.75}.bat{fill:#e9b44c;fill-opacity:.6}.part{fill:#3b3f46}.mod{fill:#c9a0dc;fill-opacity:.45;stroke:#7b4397;stroke-width:.2}.cab{fill:#7b4397;fill-opacity:.8}.cut{fill:none;stroke:#d6336c;stroke-width:.35}text{font-family:Helvetica,Arial,sans-serif;fill:#222}.t{font-size:3px;font-weight:bold}.s{font-size:2.3px}"
    open(out, "w").write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w:.0f} {h:.0f}" width="{w:.0f}" height="{h:.0f}"><style>{style}</style><rect width="100%" height="100%" fill="#fff"/>' + "\n".join(o) + "</svg>\n")


if __name__ == "__main__": sys.exit(main(*sys.argv[1:]))
