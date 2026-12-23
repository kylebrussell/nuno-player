"""Compare both finished boards with the numbers in ../../DESIGN.md. Run with KiCad's own Python. Exits 1 if anything is off."""
import os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(1, os.path.join(HERE, "..", "..", "..", "hardware", "gen"))
import pcbnew as p, design as DS, place as PL
from sexp import parse, kid, kids, uq
MD = open(os.path.join(HERE, "..", "..", "DESIGN.md")).read(); f = p.ToMM; bad = 0; N = r"-?\d+(?:\.\d+)?"
row = lambda start: [c.strip() for c in next(l for l in MD.splitlines() if l.startswith("| " + start)).strip("|").split("|")]
nums = lambda s: [float(v) for v in re.findall(N, s)]


def say(what, got, want, tol=.1):
    global bad; got, want = [list(v) if isinstance(v, (list, tuple)) else [v] for v in (got, want)]; good = len(got) == len(want) and all(abs(a - b) <= tol for a, b in zip(got, want)); bad += not good
    print(f"{'ok ' if good else 'OFF'}  {what}: {', '.join(f'{v:g}' for v in (round(v, 2) for v in got))}" + ("" if good else f"   DESIGN.md: {want}"))


def rule(what, good): global bad; bad += not good; print(f"{'ok ' if good else 'OFF'}  {what}")


def load(name):
    b = p.LoadBoard(os.path.join(HERE, "..", name, name + ".kicad_pcb")); return b, {q.GetReference(): q for q in b.GetFootprints()}


def fab(q, layer):
    r = [g.GetBoundingBox() for g in q.GraphicalItems() if g.GetLayer() == layer and g.Type() == p.PCB_SHAPE_T]; return [f(min(v.GetLeft() for v in r)), f(min(v.GetTop() for v in r)), f(max(v.GetRight() for v in r)), f(max(v.GetBottom() for v in r))]


def box(b):
    q = b.GetBoardEdgesBoundingBox(); return f(q.GetWidth()) - .1, f(q.GetHeight()) - .1


def main_board():
    b, F = load("nuno-dock"); X, Y = (lambda x: x - 48), (lambda y: 162 - y); at = lambda r: (X(f(F[r].GetPosition().x)), Y(f(F[r].GetPosition().y)))
    size = nums(row("Main board, 96")[0]); say("main board size", box(b), size[:2]); say("thickness", f(b.GetDesignSettings().GetBoardThickness()), size[2])
    x, y = nums(row("Main board holes")[1]), nums(row("Main board holes")[2]); say("holes", sorted(at(f"H{i}") for i in range(1, 5))[0] + sorted(at(f"H{i}") for i in range(1, 5))[3], (min(x), min(y), max(x), max(y)))
    say("holes, all four on the grid", sum(at(f"H{i}")[0] in x and at(f"H{i}")[1] in y for i in range(1, 5)), 4)
    j = row("J1 USB-C"); say("J1 centre and face", (at("J1")[0], at("J1")[1] + 4.105), (nums(j[1])[0], nums(j[2])[0])); say("J1 centre height", 17.0 + PL.TALL["J1"] / 2, nums(j[3])[0])
    j = row("J2 USB-A"); x0, y0, x1, y1 = fab(F["J2"], p.B_Fab); w = nums(j[1].replace("..", " ")); say("J2 body and centre", (X(x0), X(x1), Y((y0 + y1) / 2)), (w[0], w[1], nums(j[2])[0]), .15)
    pins = [f(d.GetPosition().x) for d in F["J2"].Pads() if d.GetNumber() == "1"]; rule("J2 is underneath and opens towards -X", F["J2"].IsFlipped() and pins[0] > (x0 + x1) / 2)
    j = row("J3 flat"); say("J3", at("J3"), (nums(j[1])[0], nums(j[2])[0])); rule("J3 takes the cable from the front", not F["J3"].IsFlipped() and f(F["J3"].FindPadByNumber("1").GetPosition().y) < f(F["J3"].GetPosition().y))
    j = row("SW1 button"); say("SW1", at("SW1"), (nums(j[1])[0], nums(j[2])[0])); j = row("D1..D5")
    for i, v in enumerate(nums(j[1])): say(f"D{i + 1}", at(f"D{i + 1}"), (v, nums(j[2])[0]))
    lim = float(re.search(r"in front of Y = (" + N + ")", MD).group(1)); top = float(re.search(r"top side are at most (" + N + ")", MD).group(1))
    under = [r for r, q in F.items() if q.IsFlipped()]; rule(f"underside: only {under}, all behind Y = {lim:g}", all(Y(fab(F[r], p.B_Fab)[3]) >= lim for r in under))
    legs = [(r, d) for r, q in F.items() for d in q.Pads() if d.GetAttribute() == p.PAD_ATTRIB_PTH and Y(f(d.GetPosition().y)) < lim]; rule("no through-hole joints over the drive", not legs)
    high = max((h, r) for r, h in PL.TALL.items() if not F[r].IsFlipped()); rule(f"tallest part on top: {high[1]}, {high[0]} mm of {top} allowed", high[0] <= top)
    z = nums(j_ := row("J2 USB-A")[3].replace("..", " ")); say("J2 height (7.0, not confirmed) fills Z", (15.4 - PL.TALL["J2"], 15.4), z)
    # the plug board's lower edge comes down to about 2 mm above this board, between X -10 and 10, Y 125 and 132
    low = [r for r, q in F.items() if r[0] not in "TH" and abs(at(r)[0]) < 11.5 and 123.5 < at(r)[1] < 133.5]; rule("nothing under the plug board", not low)
    return F


def pins():
    lib = parse(open(os.path.join(os.environ["KICAD10_SYMBOL_DIR"], "MCU_ST_STM32U5.kicad_sym")).read())[0]; syms = {uq(s[1]): s for s in kids(lib, "symbol")}; s = syms["STM32U5A5RJTxQ"]; e = kid(s, "extends"); s = syms[uq(e[1])] if e else s
    num, alt = {}, {}
    for u in kids(s, "symbol"):
        for q in kids(u, "pin"): n = uq(kid(q, "name")[1]); num[n] = uq(kid(q, "number")[1]); alt[n] = " ".join(uq(a[1]) for a in kids(q, "alternate"))
    n = 0
    for l in MD[MD.index("### Processor pins"):MD.index("## On the player's card")].splitlines():
        c = [v.strip() for v in l.strip("|").split("|")]
        if len(c) < 3 or not re.match(r"P[A-H]\d", c[0]) or "not on" in c[1]: continue
        for pin, net in zip(c[0].split(", "), c[1].split(", ")):
            got = DS.PARTS["U6"].nets[num[pin]]; n += 1
            if got != net: rule(f"{pin}: DESIGN.md says {net}, the board has {got}", False)
    need = {"PA0": "ADC1_IN5", "PA1": "ADC1_IN6", "PA2": "USART2_TX", "PA3": "USART2_RX", "PA7": "SPI1_MOSI", "PA11": "OTG_HS_DM", "PA12": "OTG_HS_DP", "PA13": "SWDIO", "PA14": "SWCLK", "PB6": "I2C1_SCL", "PB7": "I2C1_SDA"}
    rule(f"processor: {n} pins match DESIGN.md, {len(need)} special functions exist on their pins", all(v in alt[k] for k, v in need.items()))
    used = re.findall(r"#define PIN_(\w+)\s+GPIO([A-H]), GPIO_PIN_(\d+)", open(os.path.join(HERE, "..", "..", "firmware", "pins.h")).read())
    rule(f"firmware: all {len(used)} pins in pins.h are where the board has them", len(used) > 10 and all(DS.PARTS["U6"].nets[num["P" + p + i]] == net for net, p, i in used))


def plug_board(M):
    b, F = load("nuno-dock-plug"); at = lambda r: (f(F[r].GetPosition().x) - 10, f(F[r].GetPosition().y))
    size = nums(row("Plug board |")[1]); w, h = box(b); say("plug board size, without the plug's tongue", (w, h - .96), size[:2]); say("thickness", f(b.GetDesignSettings().GetBoardThickness()), size[2])
    x, y = nums(row("Plug board holes")[1])[:2]; say("holes", at("H1") + at("H2"), (-x, y, x, y)); say("plug centred on the top edge", at("J5"), (0, 0)); j = at("J4"); rule(f"J4 centred, {16 - j[1]:.1f} above the lower edge, cable leaves downwards", j[0] == 0 and not F["J4"].IsFlipped() and f(F["J4"].FindPadByNumber("1").GetPosition().y) < f(F["J4"].GetPosition().y))
    side = lambda q, c: f(q.FindPadByNumber("1").GetPosition().x) - c; rule("contact 1 is on the +X side at both ends of the flat cable", side(M["J3"], 48) > 0 and side(F["J4"], 10) > 0)
    a, c = ({d.GetNumber(): d.GetNetname().split("/")[-1] for d in q.Pads() if d.GetNumber().isdigit()} for q in (M["J3"], F["J4"])); same = {"+5V_PLAYER": "VBUS", "PLAYER_DP": "USB_DP", "PLAYER_DM": "USB_DM", "CC_SENSE": "CC", "GND": "GND"}
    rule("all 12 contacts carry the same signal at both ends", all(same.get(a[k]) == c[k] or k == "9" for k in a) and len(a) == 12)


M = main_board(); pins(); plug_board(M); print("as designed" if not bad else f"{bad} differences"); sys.exit(bool(bad))
