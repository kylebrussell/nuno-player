"""Write lib/nuno.kicad_sym and lib/nuno.pretty: parts KiCad does not ship."""
import os, sys
from sexp import q
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = os.path.join(HERE, "..", "nuno-mini", "lib")
FONT = "(effects (font (size 1.27 1.27))%s)"


def prop(k, v, x, y, hide=False, just=""):
    return f'\t\t(property {q(k)} {q(v)} (at {x} {y} 0){" (hide yes)" if hide else ""} (effects (font (size 1.27 1.27)){f" (justify {just})" if just else ""}))'


def ic(name, left, right, top, bot, w, desc, ds, fp):
    """Each side is a list of (number, name, type) or None for a gap."""
    hw = w / 2; n = max(len(left), len(right)); hh = (n + 1) * 1.27
    if (round(hh / 1.27)) % 2: hh += 1.27
    o = [f'\t(symbol {q(name)}', '\t\t(pin_names (offset 1.016))', '\t\t(exclude_from_sim no) (in_bom yes) (on_board yes)',
         prop("Reference", "U", -hw, hh + 1.27, just="left"), prop("Value", name, -hw, -hh - 1.27 - (2.54 if bot else 0), just="left"),
         prop("Footprint", fp, 0, 0, True), prop("Datasheet", ds, 0, 0, True), prop("Description", desc, 0, 0, True),
         f'\t\t(symbol {q(name + "_0_1")} (rectangle (start {-hw} {hh}) (end {hw} {-hh}) (stroke (width 0.254) (type default)) (fill (type background))))', f'\t\t(symbol {q(name + "_1_1")}']
    def pin(p, x, y, a): o.append(f'\t\t\t(pin {p[2]} line (at {x} {y} {a}) (length 2.54) (name {q(p[1])} (effects (font (size 1.27 1.27)))) (number {q(p[0])} (effects (font (size 1.27 1.27)))))')
    for side, x, a in ((left, -hw - 2.54, 0), (right, hw + 2.54, 180)):
        for i, p in enumerate(side):
            if p: pin(p, x, round(hh - 2.54 * (i + 1), 2), a)
    for side, y, a in ((top, hh + 2.54, 270), (bot, -hh - 2.54, 90)):
        for i, p in enumerate(side):
            if p: pin(p, round((i - (len(side) - 1) // 2) * 2.54, 2), y, a)
    return "\n".join(o + ["\t\t)", "\t)"])


def rail(name):
    return "\n".join([f'\t(symbol {q(name)}', '\t\t(power) (pin_numbers (hide yes)) (pin_names (offset 0) (hide yes)) (exclude_from_sim no) (in_bom yes) (on_board yes)', prop("Reference", "#PWR", 0, -3.81, True), prop("Value", name, 0, 3.556),
        prop("Footprint", "", 0, 0, True), prop("Datasheet", "", 0, 0, True), prop("Description", f"Power rail {name}", 0, 0, True),
        f'\t\t(symbol {q(name + "_0_1")} (polyline (pts (xy -0.762 1.27) (xy 0 2.54) (xy 0.762 1.27)) (stroke (width 0) (type default)) (fill (type none))) (polyline (pts (xy 0 0) (xy 0 2.54)) (stroke (width 0) (type default)) (fill (type none))))',
        f'\t\t(symbol {q(name + "_1_1")} (pin power_in line (at 0 0 90) (length 0) (name "" (effects (font (size 1.27 1.27)))) (number "1" (effects (font (size 1.27 1.27))))))', "\t)"])


I, O, B, W, WO, PS, NC, OC = "input", "output", "bidirectional", "power_in", "power_out", "passive", "no_connect", "open_collector"
syms = [
    ic("CS43131", [("25", "VCP", W), ("26", "VP", W), ("4", "VD", W), ("31", "VL", W), ("7", "VA", W), None, ("1", "SCL", I), ("39", "SDA", B), ("30", "ADR", I), ("27", "~{INT}", OC), ("28", "~{RESET}", I), None,
                   ("34", "SCLK1", B), ("38", "LRCK1", B), ("2", "SDIN1", I), ("33", "CLKOUT", O), None, ("32", "DSDCLK/SCLK2", I), ("29", "DSDB/LRCK2", I), ("40", "DSDA/SDIN2", I), None, ("37", "XTI/MCLK", I), ("36", "XTO", O), ("3", "TSO", NC)],
       [("14", "HPOUTA", O), ("13", "HPREFA", I), ("16", "HPOUTB", O), ("17", "HPREFB", I), ("22", "HP_DETECT", I), ("12", "HPINA", I), ("15", "HPINB", I), None, ("5", "FILT+", PS), ("6", "FILT-", PS), ("9", "-VA", PS), ("10", "FLYP_VA", PS), ("11", "FLYN_VA", PS), None,
        ("24", "FLYP_VCP", PS), ("23", "FLYC_VCP", PS), ("20", "FLYN_VCP", PS), ("21", "VCP_FILT+", PS), ("18", "VCP_FILT-", PS), None, ("8", "GNDA", W), ("19", "GNDCP", W), ("35", "GNDD", W), ("41", "EP", PS)], [], [], 35.56,
       "130 dB audio DAC with integrated Class-H ground-centred headphone amplifier", "https://statics.cirrus.com/pubs/proDatasheet/CS43131_DS1155F2.pdf", "Package_DFN_QFN:VQFN-40-1EP_5x5mm_P0.4mm_EP3.5x3.5mm_ThermalVias"),
    ic("BQ25622", [("18", "VBUS", W), ("17", "PMID", PS), None, ("13", "SCL", I), ("12", "SDA", B), ("11", "~{INT}", OC), ("3", "~{PG}", OC), ("10", "STAT", OC), ("14", "~{CE}", I), ("7", "~{QON}", I)],
       [("16", "SW", PS), ("1", "BTST", PS), ("9", "SYS", WO), ("8", "BAT", PS), ("2", "REGN", PS), None, ("4", "ILIM", PS), ("5", "TS_BIAS", PS), ("6", "TS", I), ("15", "GND", W)], [], [], 25.4,
       "I2C 1-cell 3.5 A buck charger with NVDC power path", "https://www.ti.com/lit/ds/symlink/bq25622.pdf", "nuno:TI_WQFN-18_RYK_2.5x3.0mm"),
    ic("MAX17048", [("2", "CELL", I), ("3", "VDD", W), None, ("1", "CTG", PS), ("4", "GND", W)], [("7", "SCL", I), ("8", "SDA", B), ("5", "~{ALRT}", OC), ("6", "QSTRT", I), ("9", "EP", PS)], [], [], 17.78,
       "1-cell ModelGauge fuel gauge", "https://www.analog.com/media/en/technical-documentation/data-sheets/MAX17048-MAX17049.pdf", "Package_DFN_QFN:TDFN-8-1EP_2x2mm_P0.5mm_EP0.8x1.2mm")]
syms += [rail(n) for n in ("VBAT", "VSYS", "+1V8A", "+1V8_CP", "+3V3_SD", "+3V3_LCD", "+4V")]
os.makedirs(OUT + "/nuno.pretty", exist_ok=True)
open(OUT + "/nuno.kicad_sym", "w").write('(kicad_symbol_lib\n\t(version 20241209)\n\t(generator "nuno_gen")\n\t(generator_version "9.0")\n' + "\n".join(syms) + "\n)\n")


# ---------------------------------------------------------------- footprints
def fp(name, desc, body, attr="smd", ref_y=-3):
    t = [f'(footprint {q(name)}', '\t(version 20241229) (generator "nuno_gen") (generator_version "9.0") (layer "F.Cu")', f'\t(descr {q(desc)})',
         f'\t(property "Reference" "REF**" (at 0 {ref_y} 0) (layer "F.SilkS") (effects (font (size 0.8 0.8) (thickness 0.12))))',
         f'\t(property "Value" {q(name)} (at 0 {-ref_y} 0) (layer "F.Fab") (effects (font (size 0.8 0.8) (thickness 0.12))))'] + ([f'\t(attr {attr})'] if attr else [])
    open(f"{OUT}/nuno.pretty/{name}.kicad_mod", "w").write("\n".join(t + body) + "\n)\n")


SM = '(layers "F.Cu" "F.Mask" "F.Paste")'
def rpad(n, x, y, w, h): return f'\t(pad "{n}" smd roundrect (at {x:.4f} {y:.4f}) (size {w} {h}) {SM} (roundrect_rratio 0.2))'
def lpad(n, xv, yv, xh0, xh1, yh):
    """TI RYK corner pad: vertical leg centred (xv,yv) 0.2x0.7, horizontal leg y=yh from xh0 to xh1."""
    h = 0.1; top = yv - 0.35; bot = yv + 0.35; lo, hi = min(xh0, xh1), max(xh0, xh1); cx, cy = xv, yh
    pts = lambda a, b, c, d: f'(gr_poly (pts (xy {a-cx:.3f} {b-cy:.3f}) (xy {c-cx:.3f} {b-cy:.3f}) (xy {c-cx:.3f} {d-cy:.3f}) (xy {a-cx:.3f} {d-cy:.3f})) (width 0) (fill yes))'
    return (f'\t(pad "{n}" smd custom (at {cx:.4f} {cy:.4f}) (size 0.2 0.2) {SM} (options (clearance outline) (anchor rect)) (primitives {pts(xv-h, top, xv+h, bot)} {pts(lo, yh-h, hi, yh+h)}))')


# TI RYK0018A land pattern (datasheet figures are y-up; KiCad is y-down)
b = [lpad(1, -1.025, -1.1, -1.7, -0.925, -0.85), lpad(5, -1.025, 1.1, -1.7, -0.925, 0.85), lpad(14, 0.975, -1.1, 0.875, 1.7, -0.85), lpad(10, 0.975, 1.1, 0.875, 1.7, 0.85)]
for n, y in ((2, -0.393), (3, 0.007), (4, 0.407)): b.append(rpad(n, -1.388, y, 0.625, 0.2))
for n, y in ((13, -0.393), (12, 0.007), (11, 0.407)): b.append(rpad(n, 1.4, y, 0.6, 0.2))
b += [rpad(18, -0.625, -1.1405, 0.2, 0.619), rpad(17, -0.225, -1.15, 0.2, 0.6), rpad(16, 0.175, -0.95, 0.2, 1.0), rpad(15, 0.575, -0.95, 0.2, 1.0),
      rpad(6, -0.625, 1.15, 0.2, 0.6), rpad(7, -0.225, 1.15, 0.2, 0.6), rpad(8, 0.175, 0.95, 0.2, 1.0), rpad(9, 0.575, 0.95, 0.2, 1.0)]
line = lambda x0, y0, x1, y1, l, w: f'\t(fp_line (start {x0} {y0}) (end {x1} {y1}) (stroke (width {w}) (type solid)) (layer "{l}"))'
b += [f'\t(fp_rect (start -1.25 -1.5) (end 1.25 1.5) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))', '\t(fp_rect (start -1.95 -1.7) (end 1.95 1.7) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))',
      '\t(fp_circle (center -1.75 -1.45) (end -1.65 -1.45) (stroke (width 0.2) (type solid)) (fill yes) (layer "F.SilkS"))']
fp("TI_WQFN-18_RYK_2.5x3.0mm", "TI WQFN-HR 18 pin 2.5x3.0 mm, RYK0018A land pattern from the BQ25622 datasheet", b)

# Hirose FH34SRJ, 12 positions: catalogue drawing "Recommended PCB mounting pattern" (B 5.5, E 7.1, F 7.9). Cable enters from +y; contact 1 is at +x.
b = [rpad(i + 1, 2.75 - .5 * i, -1.25, 0.3, 0.8) for i in range(12)] + [rpad("MP", x, 1.25, 0.4, 0.8) for x in (-3.75, 3.75)]
b += ['\t(fp_rect (start -4 -2) (end 4 1.8) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))', '\t(fp_rect (start -4.25 -2.25) (end 4.25 2.05) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))',
      line(-4.05, -0.5, -4.05, 0.6, "F.SilkS", 0.12), line(4.05, -0.5, 4.05, 0.6, "F.SilkS", 0.12), line(-3.3, 1.9, 3.3, 1.9, "F.SilkS", 0.12),
      '\t(fp_circle (center 3.35 -1.35) (end 3.45 -1.35) (stroke (width 0.2) (type solid)) (fill yes) (layer "F.SilkS"))']
fp("Hirose_FH34SRJ-12S-0.5SH_1x12-1MP_P0.50mm_Horizontal", "Hirose FH34SRJ 12-position 0.5 mm FPC connector, top and bottom contact, 1.0 mm high", b)

# M1.6 clearance hole
fp("MountingHole_1.7mm", "M1.6 clearance hole", ['\t(pad "" np_thru_hole circle (at 0 0) (size 1.7 1.7) (drill 1.7) (layers "*.Cu" "*.Mask"))',
   '\t(fp_circle (center 0 0) (end 1.6 0) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))', '\t(fp_circle (center 0 0) (end 1.6 0) (stroke (width 0.05) (type solid)) (fill no) (layer "B.CrtYd"))'],
   attr="exclude_from_pos_files exclude_from_bom", ref_y=-2.4)

# Click Wheel port: pads for a castellated adapter board (its edge lies on the pads' centre line, towards +y) or for wires
b = [f'\t(pad "{i + 1}" smd roundrect (at {(i - 3.5) * 1.27:.3f} 0) (size 0.9 2) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.15))' for i in range(8)]
b += ['\t(fp_rect (start -5.1 0) (end 5.1 5) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))', '\t(fp_rect (start -5.15 -1.15) (end 5.15 5.05) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))']
fp("WheelPort_1x08_P1.27mm", "Solder pads for the Click Wheel adapter, 8 at 1.27 mm", b, attr="exclude_from_pos_files exclude_from_bom", ref_y=-2)
print("library written")
