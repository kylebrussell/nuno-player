"""Single source of truth for the dock's two boards: every part, pin and net. Numbers and names follow ../../DESIGN.md.

DOCK_BOARD picks the board: nuno-dock (default) or nuno-dock-plug, the small upright one that carries the USB-C plug.
The player's gen_sch.py turns this into a KiCad schematic; pcb.py places the same parts.
A net starting with "~" is an intentional no-connect.
"""
import os
from collections import OrderedDict

BOARD = os.environ.get("DOCK_BOARD", "nuno-dock")
RAILS = ["GND", "VBUS", "+5V", "+3V3", "VDDA"]
C04, C06, C08 = ("Capacitor_SMD:C_0402_1005Metric", "Capacitor_SMD:C_0603_1608Metric", "Capacitor_SMD:C_0805_2012Metric")
R04 = "Resistor_SMD:R_0402_1005Metric"
L20, L40 = "Inductor_SMD:L_Murata_DFE201610P", "Inductor_SMD:L_Coilcraft_XxL4020"
FFC = "nuno:Hirose_FH34SRJ-12S-0.5SH_1x12-1MP_P0.50mm_Horizontal"

PARTS = OrderedDict()
BLOCKS = []            # (sheet, title, [refs], note)


class Part:
    def __init__(s, ref, sym, value, fp, nets, mpn="", desc="", bom=True):
        s.ref, s.sym, s.value, s.fp, s.nets, s.mpn, s.desc, s.bom = ref, sym, value, fp, nets, mpn, desc, bom


def P(ref, sym, value, fp, nets, mpn="", desc="", bom=True):
    assert ref not in PARTS, ref
    PARTS[ref] = Part(ref, sym, value, fp, {str(k): v for k, v in nets.items()}, mpn, desc, bom)
    return ref


def two(ref, sym, value, fp, a, b, **k): return P(ref, sym, value, fp, {1: a, 2: b}, **k)


def C(n, value, a, b="GND", fp=C04, desc=""):
    d = desc or {"100nF": "X7R 16V", "1uF": "X5R 10V", "2.2uF": "X5R 10V", "10uF": "X5R 10V", "22uF": "X5R 10V", "10nF": "X7R 25V"}.get(value, "C0G 50V")
    return two(f"C{n}", "Device:C", value, fp, a, b, desc=d)


def R(n, value, a, b="GND", desc="1%"): return two(f"R{n}", "Device:R", value, R04, a, b, desc=desc)


def block(sheet, title, refs, note=""): BLOCKS.append((sheet, title, refs, note))


def TP(i, net): return P(f"TP{i}", "Connector:TestPoint", net, "TestPoint:TestPoint_Pad_D1.0mm", {1: net}, bom=False)


# The flat cable, the same at both ends. Turned round, power still meets power and ground still meets ground.
CABLE = lambda v, dp, dm, cc: {1: v, 2: v, 3: "GND", 4: dp, 5: dm, 6: "GND", 7: "GND", 8: cc, 9: "~", 10: "GND", 11: v, 12: v, "MP": "GND"}


def main_board():
    # -------------------------------------------------------------- POWER
    block("power", "USB-C power in", [
        P("J1", "Connector:USB_C_Receptacle_USB2.0_16P", "USB-C 2.0", "Connector_USB:USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
          {**{p: "GND" for p in ("A1", "A12", "B1", "B12", "SH")}, **{p: "VBUS" for p in ("A4", "A9", "B4", "B9")},
           "A5": "IN_CC1", "B5": "IN_CC2", "A6": "IN_DP", "B6": "IN_DP", "A7": "IN_DM", "B7": "IN_DM", "A8": "~", "B8": "~"}, mpn="GCT USB4105-GF-A"),
        two("D6", "Device:D_Zener", "SMF12A", "Diode_SMD:D_SOD-123F", "VBUS", "GND", mpn="SMF12A", desc="VBUS surge clamp, 19.9 V, below U2's 20 V limit"),
        P("U1", "Interface_USB:HUSB238_xxxDD", "HUSB238_002DD", "Package_DFN_QFN:WDFN-10-1EP_3x3mm_P0.5mm_EP1.8x2.5mm_ThermalVias",
          {1: "VBUS", 2: "IN_DP", 3: "IN_DM", 4: "IN_CC1", 5: "IN_CC2", 6: "SDA", 7: "SCL", 8: "PD_VSET", 9: "PD_ISET", 10: "~", 11: "GND"}, mpn="Hynetek HUSB238_002DD"),
        C(1, "1uF", "VBUS", desc="X5R 25V", fp=C06), R(1, "6.04k", "PD_VSET", desc="1% - asks for 9 V"), R(2, "7.5k", "PD_ISET", desc="1% - wants 1.75 A or more"),
        R(3, "4.7k", "+3V3", "SDA"), R(4, "4.7k", "+3V3", "SCL")],
        "Asks a charger for 9 V. From a plain 5 V source everything still runs, with less to spare. I2C address 0x08.")
    block("power", "5.1 V, 3 A", [
        P("U2", "Regulator_Switching:TPS62130", "TPS62130", "Package_DFN_QFN:VQFN-16-1EP_3x3mm_P0.5mm_EP1.68x1.68mm_ThermalVias",
          {**{p: "SW_5V" for p in (1, 2, 3)}, 4: "PG_5V", 5: "FB_5V", 6: "GND", 7: "PG_5V", 8: "GND", 9: "SS_5V", 10: "VBUS", 11: "VBUS", 12: "VBUS", 13: "VBUS", 14: "+5V", 15: "GND", 16: "GND", 17: "GND"}, mpn="TI TPS62130RGTR"),
        two("L1", "Device:L", "2.2uH", L40, "SW_5V", "+5V", desc="Isat >= 3.7 A, 4 x 4 x 2.1 mm", mpn="Coilcraft XFL4020-222MEB"),
        C(2, "10uF", "VBUS", fp=C08, desc="X5R 25V"), C(3, "100nF", "VBUS", desc="X7R 25V"), C(4, "10nF", "SS_5V"),
        R(5, "402k", "+5V", "FB_5V"), R(6, "75k", "FB_5V"), C(5, "22uF", "+5V", fp=C08), C(6, "22uF", "+5V", fp=C08), C(7, "22uF", "+5V", fp=C08), R(7, "47k", "+3V3", "PG_5V")],
        "0.8 V x (1 + 402/75) = 5.09 V. FSW follows PG: starts at 2.5 MHz, then runs cooler at 1.25 MHz.")
    block("power", "3.3 V", [
        P("U3", "Regulator_Switching:TLV62569DDC", "TLV62569PDDC", "Package_TO_SOT_SMD:SOT-23-6", {1: "+5V", 2: "GND", 3: "SW_3V3", 4: "+5V", 5: "~", 6: "FB_3V3"}, mpn="TI TLV62569PDDCR"),
        two("L2", "Device:L", "2.2uH", L20, "SW_3V3", "+3V3", desc="Isat >= 2 A, 2016", mpn="Murata DFE201610E-2R2M=P2"),
        C(8, "10uF", "+5V", fp=C06), C(9, "22uF", "+3V3", fp=C08), C(10, "6.8pF", "+3V3", "FB_3V3"), R(8, "453k", "+3V3", "FB_3V3"), R(9, "100k", "FB_3V3")], "0.6 V x (1 + 453/100) = 3.32 V.")

    def switch(u, name, rail, ilim, r, cin, note):
        """USB power switch: r = first of three resistor numbers"""
        return [P(u, "nuno:TPS25221DBV", "TPS25221DBV", "Package_TO_SOT_SMD:SOT-23-6", {1: "+5V", 2: "GND", 3: f"{name}_EN", 4: f"{name}_FAULT_N", 5: f"{name}_ILIM", 6: rail}, mpn="TI TPS25221DBVR"),
                R(r, ilim, f"{name}_ILIM", desc=f"1% - {note}"), R(r + 1, "100k", f"{name}_EN"), R(r + 2, "10k", "+3V3", f"{name}_FAULT_N"), C(cin, "10uF", "+5V", fp=C06)]

    # -------------------------------------------------------------- PORTS
    block("ports", "To the CD drive", switch("U4", "DRIVE", "+5V_DRIVE", "20k", 10, 11, "2.7 A limit") + [
        P("J2", "Connector:USB_A", "USB-A drive", "Connector_USB:USB_A_Stewart_SS-52100-001_Horizontal",
          {1: "+5V_DRIVE", 2: "DRIVE_DM", 3: "DRIVE_DP", 4: "GND", "SH": "GND"}, mpn="Stewart SS-52100-001"),
        C(12, "22uF", "+5V_DRIVE", fp=C08), two("C13", "Device:C_Polarized", "100uF", "Capacitor_Tantalum_SMD:CP_EIA-3528-21_Kemet-B", "+5V_DRIVE", "GND", desc="Polymer 6.3V, ESR 40 mohm or less", mpn="KEMET T520B107M006ATE040"),
        R(19, "1k", "+5V_DRIVE")],
        "Holds the 5 V up while the disc spins up (1.6 to 1.8 A). R19 empties the capacitors when the port is off.")
    block("ports", "To the player", switch("U5", "PLAYER", "+5V_PLAYER", "33k", 13, 14, "about 1.65 A limit") + [
        P("J3", "Connector_Generic_MountingPin:Conn_01x12_MountingPin", "PLUG BOARD", FFC, CABLE("+5V_PLAYER", "PLAYER_DP", "PLAYER_DM", "CC_SENSE"), mpn="Hirose FH34SRJ-12S-0.5SH(50)", desc="0.5 mm flat cable, contacts on both sides"),
        P("U9", "Power_Protection:TPD4E05U06DQA", "TPD4E05U06DQA", "Package_SON:USON-10_2.5x1.0mm_P0.5mm",
          {1: "PLAYER_DP", 2: "PLAYER_DM", 3: "GND", 4: "CC_SENSE", 5: "~", 6: "~", 7: "CC_SENSE", 8: "GND", 9: "PLAYER_DM", 10: "PLAYER_DP"}, mpn="TI TPD4E05U06DQAR"),
        C(15, "10uF", "+5V_PLAYER", fp=C06), R(18, "4.7k", "+5V_PLAYER"), R(16, "36k", "+3V3", "CC_SENSE"), R(17, "18k", "CC_1A5", "CC_SENSE"), C(16, "330pF", "CC_SENSE")],
        "R16 alone offers 500 mA; CC_1A5 high adds R17 and offers 1.5 A. Switch power on only once the player's 5.1k shows on CC_SENSE.")

    # -------------------------------------------------------------- HUB
    HUB = {1: "DRIVE_DM", 2: "DRIVE_DP", 3: "PLAYER_DM", 4: "PLAYER_DP", 5: "+3V3", 6: "HUB_OFF3M", 7: "HUB_OFF3P", 8: "HUB_OFF4M", 9: "HUB_OFF4P", 10: "+3V3", 11: "GND",
           12: "~", 13: "HUB_OCS_N", 14: "HUB_CRFILT", 15: "+3V3", 16: "~", 17: "HUB_OCS_N", 18: "~", 19: "HUB_OCS_N", 20: "~", 21: "HUB_OCS_N", 22: "HUB_NR1", 23: "+3V3", 24: "HUB_CFG0", 25: "HUB_CFG1",
           26: "HUB_RESET_N", 27: "+3V3", 28: "HUB_NR0", 29: "+3V3", 30: "USB_DM", 31: "USB_DP", 32: "HUB_XO", 33: "HUB_XI", 34: "HUB_PLLFILT", 35: "HUB_RBIAS", 36: "+3V3", 37: "GND"}
    block("hub", "USB 2.0 hub: port 1 drive, port 2 player", [
        P("U7", "Interface_USB:USB2514B_Bi", "USB2514B", "Package_DFN_QFN:QFN-36-1EP_6x6mm_P0.5mm_EP3.7x3.7mm_ThermalVias", HUB, mpn="Microchip USB2514B-I/M2"),
        R(20, "12k", "HUB_RBIAS", desc="1% - 12.0k, sets the USB drive level"), R(21, "100k", "HUB_RESET_N"), R(22, "10k", "+3V3", "HUB_OCS_N"),
        R(23, "100k", "HUB_CFG0"), R(24, "100k", "HUB_CFG1"), R(25, "100k", "HUB_NR0"), R(26, "100k", "HUB_NR1"),
        R(27, "10k", "+3V3", "HUB_OFF3M"), R(28, "10k", "+3V3", "HUB_OFF3P"), R(29, "10k", "+3V3", "HUB_OFF4M"), R(30, "10k", "+3V3", "HUB_OFF4P"),
        C(17, "100nF", "HUB_CRFILT"), C(18, "100nF", "HUB_PLLFILT")] + [C(n, "100nF", "+3V3") for n in range(19, 25)] + [C(25, "10uF", "+3V3", fp=C06)],
        "Straps: CFG_SEL 00, all ports removable. Pull-ups on both data lines switch ports 3 and 4 off. Held in reset until the firmware is ready.")
    XT = "Device:Crystal_GND24"; X20 = "Crystal:Crystal_SMD_2016-4Pin_2.0x1.6mm"
    block("hub", "Hub clock", [P("Y2", XT, "24MHz", X20, {1: "HUB_XI", 2: "GND", 3: "HUB_XO", 4: "GND"}, mpn="NDK NX2016SA-24MHz", desc="CL 8 pF, 50 ppm or better"), C(26, "10pF", "HUB_XI"), C(27, "10pF", "HUB_XO")])

    # -------------------------------------------------------------- MCU
    MCU = {1: "+3V3", 5: "HSE_IN", 6: "HSE_OUT", 7: "NRST", 8: "DRIVE_EN", 9: "DRIVE_FAULT_N", 10: "PLAYER_EN", 11: "PLAYER_FAULT_N", 12: "GND", 13: "VDDA",
           14: "VIN_SENSE", 15: "CC_SENSE", 16: "DBG_TX", 17: "DBG_RX", 18: "GND", 19: "+3V3", 23: "LED_DATA", 28: "SMPS_LX", 29: "+3V3", 30: "GND", 31: "VDD11", 32: "GND", 33: "+3V3",
           37: "HUB_RESET_N", 38: "CC_1A5", 39: "PG_5V", 40: "BUTTON_N", 44: "USB_DM", 45: "USB_DP", 46: "SWDIO", 47: "GND", 48: "+3V3", 49: "SWCLK", 58: "SCL", 59: "SDA", 60: "BOOT0", 62: "VDD11", 63: "GND", 64: "+3V3"}
    for p in range(1, 65): MCU.setdefault(p, "~")
    block("mcu", "STM32U5A5 - Cortex-M33, 4 MB flash, 2.5 MB SRAM, USB HS PHY", [
        P("U6", "MCU_ST_STM32U5:STM32U5A5RJTxQ", "STM32U5A5RJT6Q", "Package_QFP:LQFP-64_10x10mm_P0.5mm", MCU, mpn="ST STM32U5A5RJT6Q")])
    block("mcu", "Core supply (internal SMPS) and decoupling", [
        two("L3", "Device:L", "2.2uH", L20, "SMPS_LX", "VDD11", desc="Isat >= 1 A, 2016", mpn="Murata DFE201610E-2R2M=P2"), C(28, "2.2uF", "VDD11"), C(29, "2.2uF", "VDD11"),
        C(30, "10uF", "+3V3", fp=C06), C(31, "100nF", "+3V3"), C(32, "100nF", "+3V3"), C(33, "100nF", "+3V3"), C(34, "100nF", "+3V3"), C(35, "100nF", "+3V3"), C(36, "100nF", "+3V3"),
        two("FB1", "Device:FerriteBead", "600R@100MHz", "Inductor_SMD:L_0402_1005Metric", "+3V3", "VDDA", mpn="Murata BLM15AX601SN1D"), C(37, "1uF", "VDDA"), C(38, "100nF", "VDDA")],
        "C30/C31 VDDSMPS, C32-C34 one per VDD pin, C35 VDDUSB, C36 VBAT.")
    block("mcu", "Clock", [
        P("Y1", XT, "16MHz", X20, {1: "HSE_IN", 2: "GND", 3: "HSE_OUT", 4: "GND"}, mpn="NDK NX2016SA-16MHz", desc="CL 8 pF, 20 ppm - needed by the USB HS PHY"), C(39, "10pF", "HSE_IN"), C(40, "10pF", "HSE_OUT")])
    block("mcu", "Input voltage", [R(31, "100k", "VBUS", "VIN_SENSE"), R(32, "16.9k", "VIN_SENSE"), C(41, "10nF", "VIN_SENSE")], "VBUS x 0.1446: 9 V reads 1.30 V, 5 V reads 0.72 V.")
    block("mcu", "Debug, reset, boot, test points", [
        P("J6", "Connector:Conn_ARM_SWD_TagConnect_TC2030-NL", "SWD", "Connector:Tag-Connect_TC2030-IDC-NL_2x03_P1.27mm_Vertical", {1: "+3V3", 2: "SWDIO", 3: "NRST", 4: "SWCLK", 5: "GND", 6: "~"}, bom=False),
        C(42, "100nF", "NRST"), R(33, "10k", "BOOT0")] + [TP(i, n) for i, n in enumerate(["BOOT0", "+5V", "+3V3", "GND", "DBG_TX", "DBG_RX", "SWDIO", "SWCLK", "NRST"], 1)],
        "First programming: SWD, or short TP1 (BOOT0) to +3V3 at reset and use the ROM's UART on TP5 and TP6.")

    # -------------------------------------------------------------- LIGHTS AND BUTTON
    LED = lambda i: P(f"D{i}", "LED:SK6812MINI", "SK6812MINI", "LED_SMD:LED_SK6812MINI_PLCC4_3.5x3.5mm_P1.75mm", {1: f"LED_{i}" if i < 5 else "~", 2: "GND", 3: f"LED_{i - 1}" if i > 1 else "LED_IN", 4: "+5V"}, mpn="Opsco SK6812MINI")
    block("ui", "Progress lights", [
        P("U8", "74xGxx:74AHCT1G125", "74AHCT1G125", "Package_TO_SOT_SMD:SOT-23-5", {1: "GND", 2: "LED_DATA", 3: "GND", 4: "LED_DRV", 5: "+5V"}, mpn="Nexperia 74AHCT1G125GV,125"),
        R(34, "33", "LED_DRV", "LED_IN"), R(35, "100k", "LED_DATA"), C(43, "100nF", "+5V")] + [LED(i) for i in range(1, 6)] + [C(43 + i, "100nF", "+5V") for i in range(1, 6)] + [C(49, "10uF", "+5V", fp=C06)],
        "U8 lifts the 3.3 V data to the 5 V the lights expect. D1 is on the left.")
    block("ui", "Button", [P("SW1", "Switch:SW_Push", "RIP / EJECT", "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A", {1: "BUTTON_N", 2: "GND"}, mpn="XKB TS-1187A-B-A-B"), R(36, "10k", "+3V3", "BUTTON_N"), C(50, "100nF", "BUTTON_N")])
    block("ui", "Mechanical", [P(f"H{i}", "Mechanical:MountingHole", "M2.5", "MountingHole:MountingHole_2.7mm_M2.5", {}, bom=False) for i in range(1, 5)] +
          [P(f"FID{i}", "Mechanical:Fiducial", "Fiducial", "Fiducial:Fiducial_1mm_Mask2mm", {}, bom=False) for i in range(1, 4)])
    return OrderedDict([("power", "Power"), ("ports", "Drive and player ports"), ("hub", "USB hub"), ("mcu", "Microcontroller"), ("ui", "Lights and button")]), ["VBUS", "GND", "+5V", "+3V3", "VDD11", "VDDA", "SMPS_LX"]


def plug_board():
    v = "VBUS"
    block("plug", "USB-C plug for the player", [
        P("J5", "Connector:USB_C_Plug_USB2.0", "USB-C plug", "Connector_USB:USB_C_Plug_Molex_105444",
          {**{p: "GND" for p in ("A1", "A12", "B1", "B12", "SH")}, **{p: v for p in ("A4", "A9", "B4", "B9")}, "A5": "CC", "A6": "USB_DP", "A7": "USB_DM", "B5": "~"}, mpn="Molex 105444-0001"),
        P("J4", "Connector_Generic_MountingPin:Conn_01x12_MountingPin", "MAIN BOARD", FFC, CABLE(v, "USB_DP", "USB_DM", "CC"), mpn="Hirose FH34SRJ-12S-0.5SH(50)", desc="0.5 mm flat cable, contacts on both sides"),
        C(1, "100nF", v, desc="X7R 25V", fp=C06), *[P(f"H{i}", "Mechanical:MountingHole", "M2", "MountingHole:MountingHole_2.2mm_M2", {}, bom=False) for i in (1, 2)]],
        "J4 is on the face towards the front of the case, so pin n meets pin n of J3 when the cable bends up from the main board.")
    return OrderedDict([("plug", "Plug board")]), ["VBUS", "GND"]


SHEETS, FLAGS = main_board() if BOARD == "nuno-dock" else plug_board()      # FLAGS: nets fed through passives; tell ERC they are driven
