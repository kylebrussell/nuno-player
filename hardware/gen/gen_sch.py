"""Generate the KiCad schematic (root + one sheet per subsystem) from design.py."""
import copy, os, uuid
from collections import defaultdict
from sexp import parse, dump, q, uq, kids, kid
import design as D
HERE = os.path.dirname(os.path.abspath(__file__)); PRJ = os.path.join(HERE, "..", "nuno-mini"); NAME = "nuno-mini"
LIB = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/symbols/"
NS = uuid.UUID("6d1f3a52-4a1e-4a55-9d0e-6e756e6f0001"); U = lambda *a: str(uuid.uuid5(NS, "/".join(map(str, a))))
_c = {}
STD_RAILS = {"GND": "power:GND", "VBUS": "power:VBUS", "+3V3": "power:+3V3", "+1V8": "power:+1V8", "VDDA": "power:VDDA"}
rail_lib = lambda n: STD_RAILS.get(n, "nuno:" + n)


def libsym(lid):
    """Flattened library symbol, renamed to its full lib id."""
    if lid in _c: return _c[lid]
    lib, name = lid.split(":")
    key = "file:" + lib
    if key not in _c:
        path = os.path.join(PRJ, "lib", "nuno.kicad_sym") if lib == "nuno" else LIB + lib + ".kicad_sym"
        _c[key] = {uq(s[1]): s for s in kids(parse(open(path).read())[0], "symbol")}
    s = copy.deepcopy(_c[key][name]); ext = kid(s, "extends")
    if ext:
        par = copy.deepcopy(_c[key][uq(ext[1])]); pn = uq(par[1]); props = {uq(p[1]): p for p in kids(s, "property")}
        out = ["symbol", q(name)]; seen = set()
        for e in par[2:]:
            if isinstance(e, list) and e[0] == "property":
                seen.add(uq(e[1])); out.append(props.get(uq(e[1]), e))
            elif isinstance(e, list) and e[0] == "symbol": e[1] = q(name + uq(e[1])[len(pn):]); out.append(e)
            else: out.append(e)
        for k, p in props.items():
            if k not in seen: out.insert(3, p)
        s = out
    s[1] = q(lid)
    s = [e for e in s if not (isinstance(e, list) and e[0] == "embedded_fonts")]
    _c[lid] = s
    return s


def pins(lid):
    r = []
    for u in kids(libsym(lid), "symbol"):
        for p in kids(u, "pin"):
            at = [float(v) for v in kid(p, "at")[1:]]
            hidden = kid(p, "hide") is not None and "yes" in kid(p, "hide") or "hide" in p
            r.append((uq(kid(p, "number")[1]), at[0], at[1], int(at[2]) % 360, p[1], hidden))
    return r


def body(lid):
    xs, ys = [], []
    def walk(e):
        if isinstance(e, list):
            if e[0] in ("start", "end", "xy", "mid", "center"): xs.append(float(e[1])); ys.append(float(e[2]))
            for c in e[1:]: walk(c)
    for u in kids(libsym(lid), "symbol"):
        for e in u[2:]:
            if isinstance(e, list) and e[0] != "pin": walk(e)
    for p in pins(lid): xs.append(p[1]); ys.append(p[2])
    return (min(xs or [0]), min(ys or [0]), max(xs or [0]), max(ys or [0]))


net_sheets = defaultdict(set); part_sheet = {}
for sh, _, refs, _ in D.BLOCKS:
    for r in refs:
        part_sheet[r] = sh
        for n in D.PARTS[r].nets.values():
            if n != "~": net_sheets[n].add(sh)
ROOT = U("root"); SU = {s: U("sheet", s) for s in D.SHEETS}
G = 1.27; snap = lambda v: round(round(v / G) * G, 4)
f = lambda v: f"{v:.4f}".rstrip("0").rstrip(".") if "." in f"{v:.4f}" else str(v)
eff = lambda just="", size=1.27, hide=False: f'(effects (font (size {size} {size})){f" (justify {just})" if just else ""}{" (hide yes)" if hide else ""})'


class Sheet:
    def __init__(s, name): s.name, s.items, s.used, s.n = name, [], set(), 0

    def uid(s, *a): s.n += 1; return U(s.name, s.n, *a)
    def wire(s, a, b): s.items.append(f'(wire (pts (xy {f(a[0])} {f(a[1])}) (xy {f(b[0])} {f(b[1])})) (stroke (width 0) (type default)) (uuid "{s.uid("w")}"))')

    def rail(s, net, x, y, ang, vert=False):
        """ang: direction (deg, 0=right, 90=up) the symbol body extends."""
        lid = rail_lib(net); s.used.add(lid); s.n += 1; ref = f"#PWR{s.idx}{s.n:03d}"
        rot = (ang - (270 if net == "GND" else 90)) % 360
        dx, dy = {0: (1, 0), 90: (0, -1), 180: (-1, 0), 270: (0, 1)}[ang]; off = 3.4 if net != "GND" else 3.8
        tx, ty = x + dx * off, y + dy * off
        # a field on a rotated symbol is mirrored back to readable, which flips its justification
        j2 = "left" if ang in (0, 180) else ""; trot = 90 if rot in (90, 270) else 0
        if vert and ang == 90: tx, ty, trot, j2 = x, y - 2.9, 90, "left"
        hide = net == "GND"
        s.sym(lid, ref, net, "", x, y, rot, [("Reference", ref, x, y, True, ""), ("Value", net, tx, ty, hide, j2, trot)], bom=False, pin1=True)

    def label(s, net, x, y, ang):
        glob = len(net_sheets[net]) > 1; just = "right" if ang in (180, 270) else "left"
        if glob:
            s.items.append(f'(global_label {q(net)} (shape bidirectional) (at {f(x)} {f(y)} {ang}) (fields_autoplaced yes) {eff(just)} (uuid "{s.uid("gl")}") (property "Intersheetrefs" "${{INTERSHEET_REFS}}" (at {f(x)} {f(y)} 0) {eff("", 1.27, True)}))')
        else: s.items.append(f'(label {q(net)} (at {f(x)} {f(y)} {ang}) {eff(just + " bottom")} (uuid "{s.uid("l")}"))')

    def sym(s, lid, ref, val, fp, x, y, rot, props, bom=True, extra=(), pin1=False, dnp=False):
        s.used.add(lid); path = f"/{ROOT}/{SU[s.name]}"; uid = U("sym", s.name, ref)
        o = [f'(symbol (lib_id {q(lid)}) (at {f(x)} {f(y)} {rot}) (unit 1) (exclude_from_sim no) (in_bom {"yes" if bom else "no"}) (on_board yes) (dnp no) (uuid "{uid}")']
        for p in props:
            k, v, px, py, hide, just = p[:6]; r = p[6] if len(p) > 6 else 0
            o.append(f'  (property {q(k)} {q(v)} (at {f(px)} {f(py)} {r}) {eff(just, 1.27, hide)})')
        for k, v in extra: o.append(f'  (property {q(k)} {q(v)} (at {f(x)} {f(y)} 0) {eff("", 1.27, True)})')
        for p in pins(lid): o.append(f'  (pin {q(p[0])} (uuid "{U("pin", s.name, ref, p[0])}"))')
        o.append(f'  (instances (project "{NAME}" (path "{path}" (reference {q(ref)}) (unit 1)))))')
        s.items.append("\n".join(o))


def textw(t): return len(t) * 1.15 + 1.5


def extent(ref):
    """bounding box (l, t, r, b) in sheet mm relative to the symbol origin, with labels."""
    p = D.PARTS[ref]; x0, y0, x1, y1 = body(p.sym); l, t, r, b = x0, -y1, x1, -y0
    for num, px, py, a, _, hid in pins(p.sym):
        net = p.nets.get(num, "~"); w = 3 if net == "~" else (8 if net in D.RAILS else textw(net) + 6)
        if len(kids(libsym(p.sym), "x")): pass
        if a == 0: l = min(l, px - 2.54 - w)
        if a == 180: r = max(r, px + 2.54 + w)
        if a == 90: b = max(b, -py + 2.54 + min(w, 24))
        if a == 270: t = min(t, -py - 2.54 - min(w, 24))
    return l, t, r, b


SMALL = ("Device:R", "Device:C", "Device:L", "Device:Fuse", "Device:FerriteBead", "Device:D_Zener", "Device:D_TVS", "Device:D_Schottky", "Device:Crystal")


def draw_part(sh, ref, x, y):
    p = D.PARTS[ref]; nets = p.nets; lid = p.sym; two = lid in SMALL
    horiz = lid in ("Device:D_Zener", "Device:D_TVS", "Device:D_Schottky", "Device:Crystal")
    rot = 270 if lid in ("Device:D_Zener", "Device:D_TVS", "Device:Crystal", "Device:D_Schottky") else 0
    lp = pins(lid); lo = {n[0] for n in lp}
    missing = lo - set(nets) - ({"1"} if False else set())
    assert not (set(nets) - lo), (ref, set(nets) - lo)
    x0, y0, x1, y1 = body(lid); extra = [(k, v) for k, v in (("MPN", p.mpn),) if v]
    ds = next((uq(e[2]) for e in kids(libsym(lid), "property") if uq(e[1]) == "Datasheet"), "")
    desc = p.desc or next((uq(e[2]) for e in kids(libsym(lid), "property") if uq(e[1]) == "Description"), "")
    if two: rp, vp, j = (x + 2.9, y - 1.27), (x + 2.9, y + 1.27), "left"
    else: rp, vp, j = (x + x0 + (2.54 if x1 - x0 > 15 else 0), y - y1 - 2.0), (x + x0 + (2.54 if x1 - x0 > 15 else 0), y - y0 + 2.6), "left"
    if lid in ("Connector:TestPoint",): rp, vp = (x + 2, y - 4.4), (x + 2, y - 2)
    if lid.startswith("Mechanical"): rp, vp = (x + 2.6, y - 1.2), (x + 2.6, y + 1.2)
    if lid == "Device:Crystal_GND24": rp, vp = (x + 5.5, y - 5.6), (x + 5.5, y - 3.2)
    if lid == "Switch:SW_Push": rp, vp = (x - 4, y - 4.6), (x - 4, y + 2.6)
    tr = (360 - rot) % 180
    sh.sym(lid, ref, p.value, p.fp, x, y, rot, [("Reference", ref, *rp, False, j, tr), ("Value", p.value, *vp, False, j, tr), ("Footprint", p.fp, x, y, True, ""), ("Datasheet", ds, x, y, True, ""), ("Description", desc, x, y, True, "")], bom=p.bom, extra=extra)
    done = set(); crowded = sum(1 for n in lp if n[3] == 270) > 4
    for num, px, py, a, typ, hid in lp:
        if rot == 270: px, py, a = py, -px, (a + 270) % 360
        X, Y = round(x + px, 4), round(y - py, 4); net = nets.get(num, "~")
        if (X, Y) in done: continue
        done.add((X, Y))
        out = (a + 180) % 360           # direction away from the body, 0=right 90=up
        dx, dy = {0: (1, 0), 90: (0, -1), 180: (-1, 0), 270: (0, 1)}[out]
        if net == "~":
            if typ != "no_connect" or lid != "Regulator_Linear:TPS7A20xxxDBV": sh.items.append(f'(no_connect (at {f(X)} {f(Y)}) (uuid "{sh.uid("nc")}"))')
            continue
        L = 1.27 if two else 2.54; e = (round(X + dx * L, 4), round(Y + dy * L, 4))
        if two and net in D.RAILS: sh.rail(net, X, Y, out); continue
        sh.wire((X, Y), e)
        if net in D.RAILS: sh.rail(net, *e, out, vert=crowded)
        else: sh.label(net, *e, out)


def cell(ref):
    p = D.PARTS[ref]
    if p.sym in SMALL:
        labs = [n for n in p.nets.values() if n not in D.RAILS and n != "~"]
        w = max(textw(p.value) + 5, textw(ref) + 5, 14); h = 8 + sum((textw(n) + (6 if len(net_sheets[n]) > 1 else 3)) if n not in D.RAILS and n != "~" else 6 for n in p.nets.values())
        up = p.nets["1"]; t = 4 + (6 if up in D.RAILS else textw(up) + (6 if len(net_sheets[up]) > 1 else 3))
        return 3.5, t, w - 3.5, h - t + 1
    l, t, r, b = extent(ref); return -l + 1, -t + 5, max(r, textw(p.value)) + 1, b + 5


def build():
    out = {}
    for i, (sname, title) in enumerate(D.SHEETS.items(), 1):
        sh = Sheet(sname); sh.idx = i; blocks = [b for b in D.BLOCKS if b[0] == sname]
        W, H, paper = (420, 297, "A3"); mx, my = 14, 14; placed = []
        # lay out each block: big parts first left to right, small parts in rows to the right/below
        laid = []
        for _, bt, refs, note in blocks:
            big = [r for r in refs if D.PARTS[r].sym not in SMALL]; small = [r for r in refs if D.PARTS[r].sym in SMALL]
            maxw = 200 if sname in ("audio",) else (250 if len(small) > 14 else 185); pos = {}; x = y = 0; rowh = 0; tw = 0
            for group in (big, small):
                sizes = {r: cell(r) for r in group}
                k = 0
                while k < len(group):
                    row = []; cx = x
                    while k < len(group):
                        l, t, r_, b = sizes[group[k]]
                        if row and cx + l + r_ > maxw: break
                        row.append((group[k], cx)); cx += l + r_ + 1.5; k += 1
                    T = max(sizes[r][1] for r, _ in row); B = max(sizes[r][3] for r, _ in row)
                    if group is small and big and x == 0 and y and tw + 40 < 0: pass
                    for r, cx0 in row: pos[r] = (cx0 + sizes[r][0], y + T)
                    y += T + B + 1; tw = max(tw, cx)
            laid.append((bt, note, pos, max(tw, textw(bt) * 1.4, len(note) * 1.05 + 4), y))
        # shelf-pack blocks
        x, y, rowh = mx, my, 0; need = 0
        order = laid
        # simple column packing: place each at the lowest available spot
        rects = []
        for bt, note, pos, w, h in order:
            w, h = w + 6, h + 14; best = None
            for cx in sorted({mx} | {r[0] + r[2] + 4 for r in rects}):
                if cx + w > W - 12 and rects: continue
                cy = my
                for r in sorted(rects, key=lambda r: r[1]):
                    if cx < r[0] + r[2] + 4 and cx + w + 4 > r[0] and cy < r[1] + r[3] + 4 and cy + h + 4 > r[1]: cy = r[1] + r[3] + 4
                if best is None or cy + 0.02 * cx < best[1] + 0.02 * best[0]: best = (cx, cy)
            rects.append((best[0], best[1], w, h)); need = max(need, best[1] + h)
            bx, by = snap(best[0]), snap(best[1]); w, h = snap(w), snap(h)
            sh.items.append(f'(rectangle (start {f(bx)} {f(by)}) (end {f(bx+w)} {f(by+h)}) (stroke (width 0.15) (type dash) (color 120 120 120 1)) (fill (type none)) (uuid "{sh.uid("r")}"))')
            sh.items.append(f'(text {q(bt)} (exclude_from_sim no) (at {f(bx+2)} {f(by+3.4)} 0) (effects (font (size 2 2) bold) (justify left)) (uuid "{sh.uid("t")}"))')
            if note: sh.items.append(f'(text {q(note)} (exclude_from_sim no) (at {f(bx+2)} {f(by+6.6)} 0) (effects (font (size 1.27 1.27) (italic yes)) (justify left)) (uuid "{sh.uid("n")}"))')
            for r, (px, py) in pos.items(): draw_part(sh, r, snap(bx + 3 + px), snap(by + 10 + py))
        # PWR_FLAGs sit on the first sheet that uses the net
        flags = [n for n in D.FLAGS if next(x for x in D.SHEETS if x in net_sheets[n]) == sname]
        fx, fy = W - 34 - 14 * len(flags), H - 52
        for n in flags:
            fx = snap(fx + 14); Y = snap(fy); sh.n += 1; ref = f"#FLG{i}{sh.n:03d}"
            sh.sym("power:PWR_FLAG", ref, "PWR_FLAG", "", fx, Y, 0, [("Reference", ref, fx, Y, True, ""), ("Value", "PWR_FLAG", fx, Y - 5, True, "")], bom=False)
            if n in D.RAILS: sh.rail(n, fx, Y, 270)
            else: sh.wire((fx, Y), (fx, Y + 2.54)); sh.label(n, fx, Y + 2.54, 270)
        if need > H - 12: print("  sheet", sname, "needs height", round(need)); 
        size = paper if need <= H - 40 else ("A2" if need > 297 - 12 else paper)
        out[sname] = (sh, size, title)
    return out


def emit(sheets):
    for sname, (sh, size, title) in sheets.items():
        libs = "\n".join(dump(libsym(l), 2) for l in sorted(sh.used))
        open(f"{PRJ}/{sname}.kicad_sch", "w").write(f'(kicad_sch (version 20250114) (generator "nuno_gen") (generator_version "9.0") (uuid "{U("file", sname)}") (paper "{size}")\n'
            f'(title_block (title {q("nuno-mini: " + title)}) (date "2026-12-23") (rev "D") (company "nuno-player"))\n(lib_symbols\n{libs}\n)\n' + "\n".join(sh.items) + "\n(embedded_fonts no)\n)\n")
    o = [f'(kicad_sch (version 20250114) (generator "nuno_gen") (generator_version "9.0") (uuid "{ROOT}") (paper "A4")\n(title_block (title "nuno-mini: overview") (date "2026-12-23") (rev "D") (company "nuno-player"))\n(lib_symbols)']
    for i, (sname, title) in enumerate(D.SHEETS.items()):
        x, y = 25.4 + (i % 3) * 83.82, 38.1 + (i // 3) * 50.8
        o.append(f'(sheet (at {f(x)} {f(y)}) (size 71.12 30.48) (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no) (stroke (width 0.1524) (type solid)) (fill (color 0 0 0 0)) (uuid "{SU[sname]}")'
                 f' (property "Sheetname" {q(title)} (at {f(x)} {f(y-0.7)} 0) {eff("left bottom", 1.8)}) (property "Sheetfile" "{sname}.kicad_sch" (at {f(x)} {f(y+31.1)} 0) {eff("left top")})'
                 f' (instances (project "{NAME}" (path "/{ROOT}" (page "{i+2}")))))')
        names = [b[1] for b in D.BLOCKS if b[0] == sname]
        for k, n in enumerate(names): o.append(f'(text {q("- " + n)} (exclude_from_sim no) (at {f(x+2)} {f(y+4+k*3.2)} 0) (effects (font (size 1.4 1.4)) (justify left)) (uuid "{U("rt", sname, k)}"))')
    o.append('(text "Signals cross sheets on global labels. Generated by hardware/gen/gen_sch.py from design.py." (exclude_from_sim no) (at 25.4 140 0) (effects (font (size 1.5 1.5)) (justify left)) (uuid "%s"))' % U("rtnote"))
    o.append('(sheet_instances (path "/" (page "1")))\n(embedded_fonts no)\n)')
    open(f"{PRJ}/{NAME}.kicad_sch", "w").write("\n".join(o) + "\n")
    lt = lambda kind, typ, uri: f'({kind}\n  (version 7)\n  (lib (name "nuno")(type "KiCad")(uri "{uri}")(options "")(descr "nuno-mini parts not in the KiCad libraries"))\n)\n'
    pro = f"{PRJ}/{NAME}.kicad_pro"
    if not os.path.exists(pro): open(pro, "w").write('{"meta": {"filename": "nuno-mini.kicad_pro", "version": 3}}\n')
    open(f"{PRJ}/sym-lib-table", "w").write(lt("sym_lib_table", "", "${KIPRJMOD}/lib/nuno.kicad_sym"))
    open(f"{PRJ}/fp-lib-table", "w").write(lt("fp_lib_table", "", "${KIPRJMOD}/lib/nuno.pretty"))


if __name__ == "__main__":
    s = build(); emit(s); print("schematic written:", {k: v[1] for k, v in s.items()})
