"""Placement in front-view millimetres. x = 22 is the centre line, y = 0 the top edge. Rotation: for 2-pin parts a letter says which way pad 1 points."""
import shell as SH
D = {"L": 0, "D": 90, "R": 180, "U": 270}
X0, X1, H = 0.2, 43.8, 87.5              # board edges: left, right, bottom
MID, TOP = 22.0, 2.5                     # where the board sits in the shell: its x = 22 on the centre line, its top edge this far down
FRONT = SH.RAIL[2]                       # its front face rests against the back of the shell's side rails
WC = (MID + SH.WHEEL[0], round(SH.WHEEL[1] - TOP, 3))     # wheel centre
MX, MY = 28.0, 31.0                      # MCU centre
AX, AY = 20.6, 8.3                       # DAC centre
STEP = (10.9, SH.LENGTH - SH.CAP_BOTTOM - SH.CABLE_ROOM - TOP - .2)     # the board ends higher left of this x, for the wheel's cable
MODULE = (MID - SH.MODULE[0], SH.MODULE[1] - TOP, MID + SH.MODULE[0], SH.MODULE[3] - TOP)     # x0, y0, x1, y1 of the Click Wheel in front of the board
B = {}                                   # ref -> (x, y, rot, side)
def b(ref, x, y, r=0): B[ref] = (x, y, D.get(r, r), "B")
def t(ref, x, y, r=0): B[ref] = (x, y, D.get(r, r), "F")

# ---- display: active area centred in the shell's window; the glass outline follows from the panel drawing
_wx, _wy = MID + (SH.WINDOW[0] + SH.WINDOW[2]) / 2, (SH.WINDOW[1] + SH.WINDOW[3]) / 2 - TOP
AA = (round(_wx - 16.315, 3), round(_wy - 13.985, 3), 32.63, 27.97)      # active area x, y, w, h (landscape, cable at the left)
PANEL = (AA[0] - 3.6, round(AA[1] - 1.05, 3), 37.43, 30.07)              # glass outline x, y, w, h
DY = PANEL[1]                            # the cable, its slot and J4 move with the panel
SLOT = (9.7, DY + 14.385, 11.2, DY + 22.135)     # x0, y0, x1, y1: the cable folds behind the panel, drops through and loops back into J4

# ---- fixed by the enclosure
b("SW6", 8.5, 2.2); b("J3", 35.2, 6.55, 270); b("J1", 22, H - 3.675, 180); b("J2", 35.65, H - 8.9, 180); b("J4", 4.6, DY + 18.345, 270); b("J5", 14.05, H - 4.1, 270); b("J7", 6.1, H - 6.2, 180)
t("H2", 41.9, 2.1)
b("FID1", 41.9, 14.6); b("FID2", 1.6, 14.3); b("FID3", 16.5, 70.5)

# ---- MCU and decoupling
b("U1", MX, MY)
for ref, p, side in (("C21", 38, "T"), ("C22", 49, "T"), ("C23", 59, "T"), ("C24", 73, "R"), ("C25", 84, "R"), ("C30", 95, "R"), ("C26", 121, "B"), ("C31", 130, "B"), ("C27", 144, "B"), ("C20", 17, "L")):
    if side == "T": b(ref, MX - 8.75 + (p - 37) * .5 - .25, MY - 12.15, "R")
    if side == "R": b(ref, MX + 12.15, MY - 8.75 + (p - 73) * .5 - .25, "D")
    if side == "B": b(ref, MX + 8.75 - (p - 109) * .5 + .25, MY + 12.15, "L")
    if side == "L": b(ref, MX - 12.15, MY + 8.75 - (p - 1) * .5 + .25, "U")
b("C24", MX + 12.15, MY - 8.95, "D"); b("C27", 18.9, MY + 12.15, "L"); b("C40", 21.0, MY + 12.15, "L")
b("C33", MX + 12.15, 38.95, "U"); b("C28", MX + 11.9, 41.1, "U"); b("C34", MX - 12.15, 37.7, "U"); b("C29", 24.0, 43.4, "L"); b("C32", 28.6, 43.15, "L")
b("C36", MX - 12.15, 24.75, "U"); b("C35", MX - 12.15, 22.8, "U"); b("FB1", MX - 12.15, 20.8, "U")
b("L5", 33.0, 16.9, "R"); b("C38", 35.5, 18.85, "L"); b("C37", 36.0, 17.45, "L"); b("C39", 37.7, 18.85, "L")
b("Y1", 13.6, 28.55, 90); b("C41", 13.6, 30.6, "R"); b("C42", 14.0, 26.5, "R")
b("Y2", 14.0, 35.6, "U"); b("C43", 12.2, 36.9, "D"); b("C44", 12.2, 34.4, "U")
b("J6", 5.0, 10.2); b("C45", 15.6, 27.0, "U"); b("R12", 20.6, 44.4, "L"); b("TP1", 17.6, 45.0)
b("TP2", 1.6, 52.1); b("TP3", 1.6, 54.4); b("TP4", 12.6, 46.2); b("TP5", 1.6, 29.9); b("TP6", 1.6, 56.8); b("TP7", 1.6, 59.2)

# ---- DAC
def a(ref, x, y, r=0): b(ref, AX + x, AY + y, r)
a("U2", 0, 0); a("C57", -4.1, -1.75, "R"); a("C56", -4.1, -.7, "R"); a("C51", -4.1, .95, "R"); a("C55", -6.25, -.75, "D"); a("C54", -6.25, 2.5, "D")
a("C58", -3.3, -3.25, "L"); a("C61", 1.8, -3.65, "L"); a("C60", 4.05, -2.0, "L"); a("C63", 6.3, -1.9, "D"); a("C62", 4.8, -.5, "D")
a("C59", 4.75, .92, "L"); a("C52", 4.75, 1.9, "L"); a("C66", 7.2, .55, "L"); a("C53", 7.2, 2.1, "L"); a("FB2", 6.6, 3.6, "R")
a("C50", 2.0, 4.15, "U"); a("Y3", -.4, 5.6, 0); a("C64", -2.9, 5.0, "R"); a("C65", 2.15, 6.2, "L")
a("R13", 4.4, 3.4, "R"); a("R14", 4.4, 4.5, "L"); a("R15", -3.9, 3.4, "L"); a("R16", -3.9, 6.5, "L")
b("NT1", 28.9, 2.4, 0); b("D2", 29.1, 12.0, "R"); b("D3", 28.6, 5.2, "L"); b("D4", 41.4, 11.5, "L")
b("U7", 11.3, 9.4, 90); b("C16", 11.0, 12.3, "R"); b("C17", 11.6, 6.3, "R")

# ---- display
b("C81", 1.6, DY + 19.285, "U"); b("C82", 1.6, DY + 17.185, "U"); b("R39", 1.6, DY + 15.085, "U")
b("Q1", 6.2, 27.2, 0); b("R37", 2.6, 27.1, "D"); b("R38", 9.0, 27.6, "D"); b("R40", 10.4, 27.6, "D")

# ---- regulators (three copies of one macro)
for u, l, ci, co, y in (("U6", "L4", "C14", "C15", 32.5), ("U4", "L2", "C10", "C11", 38.9), ("U5", "L3", "C12", "C13", 45.3)):
    b(u, 5.0, y); b(l, 8.55, y, "D"); b(co, 8.7, y - 2.4, "L"); b(ci, 8.5, y + 2.15, "L")
b("R10", 2.1, 31.5, "R"); b("R11", 2.1, 34.2, "R"); b("R8", 2.1, 37.9, "R"); b("R9", 2.1, 47.0, "R")

# ---- charger, battery, USB
CX, CY = 7.4, H - 11.9                      # charger, turned so VBUS/SW face up and BAT/SYS face the battery connector
def c(ref, x, y, r=0): b(ref, CX + x, CY + y, r)
c("U3", 0, 0, 180); c("C3", -.175, -2.45, "R"); c("C2", 1.0, -4.9, "D"); c("L1", -4.35, -1.3, "U"); c("C4", 3.0, -1.2, "L"); c("C1", 3.6, -2.75, "L"); c("C5", 3.5, .45, "L")
c("R3", 3.5, 1.7, "L"); c("R4", 2.9, 2.7, "L"); c("R5", 5.5, 2.7, "L"); c("C6", -3.9, 1.75, "R"); c("C7", -3.9, 3.3, "R"); c("C8", .1, 3.0, "R")
b("R6", 15.0, 47.7, "L"); b("R7", 15.0, 48.8, "L")
b("U8", 3.6, H - 19.4, 0); b("C9", 3.6, H - 21.4, "L")
b("D1", 17.2, H - 10.1, "R"); b("U11", 22.25, H - 10.4, 270); b("R1", 24.8, H - 9.8, "D"); b("R2", 20.1, H - 9.8, "D")

# ---- storage
b("U10", 37.3, 45.4, 0); b("C70", 37.4, 43.15, "L"); b("C73", 34.2, 46.4, "R"); b("R20", 34.2, 45.3, "R"); b("R27", 37.2, 47.8, "L"); b("R26", 34.6, 43.2, "L")
for i, r in enumerate(("R21", "R22", "R23", "R24", "R25")): b(r, 34.3 + i * 1.05, H - 19.6, "U")
b("C72", 40.6, H - 19.6, "U"); b("C71", 42.0, H - 19.8, "U")

# ---- Click Wheel power switch and line resistors, under the battery
def w(ref, x, y, r=0): b(ref, 15.0 + x, 56.5 + y, r)
w("U12", 0, 0); w("C83", .1, -2.25, "L"); w("C84", -3.1, 1.0, "R"); w("R32", -3.1, -.1, "R"); w("R31", -.1, 2.4, "L"); w("R30", 3.9, -.95, "L"); w("C85", 3.9, .6, "L")
for i, r in enumerate(("R41", "R42", "R43", "R44", "R45")): w(r, -2.6 + 1.3 * i, 5.4, "U")
w("R33", -2.6, 7.6, "D"); w("R34", -1.3, 7.6, "D"); w("C86", -3.9, 7.6, "D")
b("R35", 31.0, 44.5, "L"); b("R36", 31.0, 45.6, "L")
