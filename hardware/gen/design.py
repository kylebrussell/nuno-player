"""Single source of truth for the nuno-mini board: every part, pin and net.

gen_sch.py turns this into the KiCad schematic; build_pcb.py places the same parts.
A net starting with "~" is an intentional no-connect.
"""
from collections import OrderedDict

RAILS = ["GND", "VBUS", "VBAT", "VSYS", "+3V3", "+1V8", "+1V8A", "+1V8_CP", "+4V", "+3V3_SD", "+3V3_LCD", "VDDA"]
C04, C06, C08 = ("Capacitor_SMD:C_0402_1005Metric", "Capacitor_SMD:C_0603_1608Metric", "Capacitor_SMD:C_0805_2012Metric")
R04, R06 = "Resistor_SMD:R_0402_1005Metric", "Resistor_SMD:R_0603_1608Metric"
L20 = "Inductor_SMD:L_Murata_DFE201610P"
L25 = "Inductor_SMD:L_1008_2520Metric"
FB04 = "Inductor_SMD:L_0402_1005Metric"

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
    d = desc or {"100nF": "X7R 16V", "1uF": "X5R 10V", "2.2uF": "X5R 10V", "4.7uF": "X5R 6.3V", "10uF": "X5R 10V",
                 "22uF": "X5R 10V", "15uF": "X5R 6.3V"}.get(value, "C0G 50V")
    return two(f"C{n}", "Device:C", value, fp, a, b, desc=d)


def R(n, value, a, b="GND", desc="1%", fp=R04): return two(f"R{n}", "Device:R", value, fp, a, b, desc=desc)


def block(sheet, title, refs, note=""): BLOCKS.append((sheet, title, refs, note))


# ------------------------------------------------------------------ POWER
block("power", "USB-C input", [
    P("J1", "Connector:USB_C_Receptacle_USB2.0_16P", "USB-C 2.0", "Connector_USB:USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
      {**{p: "GND" for p in ("A1", "A12", "B1", "B12", "SH")}, **{p: "VBUS" for p in ("A4", "A9", "B4", "B9")},
       "A5": "USB_CC1", "B5": "USB_CC2", "A6": "USB_DP", "B6": "USB_DP", "A7": "USB_DM", "B7": "USB_DM", "A8": "~", "B8": "~"},
      mpn="GCT USB4105-GF-A"),
    P("U11", "Power_Protection:TPD4E05U06DQA", "TPD4E05U06DQA", "Package_SON:USON-10_2.5x1.0mm_P0.5mm",
      {1: "USB_DP", 2: "USB_DM", 3: "GND", 4: "USB_CC1", 5: "USB_CC2", 6: "USB_CC2", 7: "USB_CC1", 8: "GND", 9: "USB_DM", 10: "USB_DP"}, mpn="TI TPD4E05U06DQAR"),
    two("D1", "Device:D_Zener", "SMF15A", "Diode_SMD:D_SOD-123F", "VBUS", "GND", mpn="SMF15A", desc="VBUS surge clamp, below the charger's 26 V limit"),
    C(1, "1uF", "VBUS", desc="X5R 25V", fp=C06), R(1, "5.1k", "USB_CC1"), R(2, "5.1k", "USB_CC2")],
    "Sink-only. CC1/CC2 also go to the MCU ADC so firmware can read the source's 0.5/1.5/3 A advertisement.")
block("power", "Charger and power path", [
    P("U3", "nuno:BQ25622", "BQ25622", "nuno:TI_WQFN-18_RYK_2.5x3.0mm", {
        1: "CHG_BTST", 2: "CHG_REGN", 3: "CHG_PG_N", 4: "CHG_ILIM", 5: "CHG_TSBIAS", 6: "BAT_NTC", 7: "CHG_QON", 8: "VBAT", 9: "VSYS",
        10: "~", 11: "CHG_INT_N", 12: "I2C1_SDA", 13: "I2C1_SCL", 14: "GND", 15: "GND", 16: "CHG_SW", 17: "CHG_PMID", 18: "VBUS"}, mpn="TI BQ25622RYKR"),
    two("L1", "Device:L", "1uH", L25, "CHG_SW", "VSYS", desc="Isat >= 3.5 A, 2520", mpn="Murata DFE252012F-1R0M=P2"),
    C(2, "10uF", "CHG_PMID", fp=C08, desc="X5R 25V"), C(3, "100nF", "CHG_PMID", desc="X7R 25V", fp=C06), C(4, "47nF", "CHG_BTST", "CHG_SW", desc="X7R 25V"),
    C(5, "4.7uF", "CHG_REGN", desc="X5R 10V", fp=C06), C(6, "10uF", "VSYS", fp=C06), C(7, "10uF", "VSYS", fp=C06), C(8, "10uF", "VBAT", fp=C06),
    R(3, "1.69k", "CHG_ILIM", desc="1% - 1.5 A input clamp"), R(4, "5.23k", "CHG_TSBIAS", "BAT_NTC"), R(5, "30.1k", "BAT_NTC"),
    R(6, "10k", "+3V3", "CHG_INT_N"), R(7, "10k", "+3V3", "CHG_PG_N")],
    "For a full power cycle, unplug USB and short TP7 (/QON) to TP6 (GND) for about 12 s.")
block("power", "Battery and fuel gauge", [
    P("J5", "Connector_Generic_MountingPin:Conn_01x03_MountingPin", "BATTERY", "Connector_JST:JST_SH_BM03B-SRSS-TB_1x03-1MP_P1.00mm_Vertical",
      {1: "VBAT", 2: "BAT_NTC", 3: "GND", "MP": "GND"}, mpn="JST BM03B-SRSS-TB(LF)(SN)", desc="1 BAT+, 2 NTC (10k 103AT), 3 BAT-"),
    P("U8", "nuno:MAX17048", "MAX17048G+", "Package_DFN_QFN:TDFN-8-1EP_2x2mm_P0.5mm_EP0.8x1.2mm",
      {1: "GND", 2: "VBAT", 3: "VBAT", 4: "GND", 5: "GAUGE_ALRT_N", 6: "GND", 7: "I2C1_SCL", 8: "I2C1_SDA", 9: "GND"}, mpn="ADI MAX17048G+T10"),
    C(9, "100nF", "VBAT"), R(35, "4.7k", "+3V3", "I2C1_SCL"), R(36, "4.7k", "+3V3", "I2C1_SDA")], "I2C1 is shared with the charger. 1S Li-Po with NTC, about 1200 mAh in the mini envelope.")


def buckboost(u, l, cin, cout, rail, en, cfg3, note, title):
    n = rail.strip("+")
    refs = [P(u, "Regulator_Switching:TPS63900", "TPS63900", "Package_SON:WSON-10-1EP_2.5x2.5mm_P0.5mm_EP1.2x2mm_ThermalVias",
              {1: en, 2: "GND", 3: "GND", 4: "GND", 5: cfg3, 6: rail, 7: f"LX2_{n}", 8: "GND", 9: f"LX1_{n}", 10: "VSYS", 11: "GND"}, mpn="TI TPS63900DSKR"),
            two(l, "Device:L", "2.2uH", L20, f"LX1_{n}", f"LX2_{n}", desc="Isat >= 2 A, 2016", mpn="Murata DFE201610E-2R2M=P2"),
            C(cin, "10uF", "VSYS", fp=C06), C(cout, "22uF", rail, fp=C08)]
    return refs


block("power", "3.3 V system rail", buckboost("U4", "L2", 10, 11, "+3V3", "VSYS", "CFG3_3V3", "", "") + [R(8, "16.2k", "CFG3_3V3", desc="1% - selects 3.3 V")], "Always on. 75 nA quiescent.")
block("power", "1.8 V audio digital and MCU VDDIO2", buckboost("U5", "L3", 12, 13, "+1V8", "EN_1V8", "GND", "", "") + [R(9, "100k", "EN_1V8")], "CFG3 grounded selects 1.8 V.")
block("power", "4 V display backlight rail", buckboost("U6", "L4", 14, 15, "+4V", "EN_4V", "CFG3_4V", "", "") + [R(10, "24.9k", "CFG3_4V", desc="1% - selects 4.0 V"), R(11, "100k", "EN_4V")])
block("power", "1.8 V analog (DAC VA only)", [
    P("U7", "Regulator_Linear:TPS7A20xxxDBV", "TPS7A2018PDBV", "Package_TO_SOT_SMD:SOT-23-5", {1: "+3V3", 2: "GND", 3: "EN_1V8", 4: "~", 5: "+1V8A"}, mpn="TI TPS7A2018PDBVR"),
    C(16, "1uF", "+3V3"), C(17, "1uF", "+1V8A")])

# ------------------------------------------------------------------ MCU
MCU = {6: "+3V3", 30: "GND", 31: "VDDA", 32: "VDDA", 68: "SMPS_LX", 69: "+3V3", 70: "GND", 71: "VDD11", 142: "VDD11", 95: "+1V8", 130: "+1V8", 106: "+3V3",
       25: "NRST", 137: "BOOT0", 8: "LSE_IN", 9: "LSE_OUT", 23: "HSE_IN", 24: "HSE_OUT",
       105: "SWDIO", 109: "SWCLK", 103: "USB_DM", 104: "USB_DP",
       # audio, all on the 1.8 V VDDIO2 bank except reset
       87: "I2S_SCLK", 88: "I2S_LRCK", 90: "I2S_SDATA", 91: "DAC_INT_N", 92: "I2C3_SCL", 93: "I2C3_SDA", 86: "DAC_RESET_N",
       # storage
       98: "SD_D0", 99: "SD_D1", 111: "SD_D2", 112: "SD_D3", 113: "SD_CLK_MCU", 116: "SD_CMD", 114: "SD_PWR_EN", 115: "SD_DET_N",
       # display
       60: "LCD_TE", 61: "LCD_RST_N", 62: "LCD_CS_N", 63: "LCD_SCK", 65: "LCD_MOSI", 64: "LCD_DC", 66: "LCD_BL",
       # Click Wheel: clock and data on SPI3, which can wake the MCU from Stop 2
       132: "WHEEL_CLK", 133: "WHEEL_CMD", 134: "WHEEL_DATA", 135: "WHEEL_CFG", 136: "WHEEL_PWR_EN", 140: "WHEEL_BTN",
       # power, hold
       138: "I2C1_SCL", 139: "I2C1_SDA",
       1: "CHG_INT_N", 5: "CHG_PG_N", 20: "GAUGE_ALRT_N", 3: "EN_1V8", 4: "EN_4V", 28: "USB_CC1", 29: "USB_CC2",
       46: "HOLD_N"}
for p in (17, 38, 49, 59, 73, 84, 108, 121, 144): MCU[p] = "+3V3"
for p in (16, 37, 48, 58, 72, 83, 94, 107, 120, 129, 143): MCU[p] = "GND"
for p in range(1, 145): MCU.setdefault(p, "~")
block("mcu", "STM32U5A5 - Cortex-M33, 4 MB flash, 2.5 MB SRAM, USB HS PHY", [
    P("U1", "MCU_ST_STM32U5:STM32U5A5ZJTxQ", "STM32U5A5ZJT6Q", "Package_QFP:LQFP-144_20x20mm_P0.5mm", MCU, mpn="ST STM32U5A5ZJT6Q")])
block("mcu", "Core supply (internal SMPS) and decoupling",
      [two("L5", "Device:L", "2.2uH", L20, "SMPS_LX", "VDD11", desc="Isat >= 1 A, 2016", mpn="Murata DFE201610E-2R2M=P2"), C(39, "2.2uF", "VDD11"), C(40, "2.2uF", "VDD11"),
       C(37, "10uF", "+3V3", fp=C06), C(38, "100nF", "+3V3")] + [C(n, "100nF", "+3V3") for n in range(20, 29)] +
      [C(29, "10uF", "+3V3", fp=C06), C(33, "100nF", "+3V3"), C(34, "100nF", "+3V3"), C(30, "100nF", "+1V8"), C(31, "100nF", "+1V8"), C(32, "4.7uF", "+1V8"),
       two("FB1", "Device:FerriteBead", "600R@100MHz", FB04, "+3V3", "VDDA", mpn="Murata BLM15AX601SN1D"), C(35, "1uF", "VDDA"), C(36, "100nF", "VDDA")],
      "C20-C28 one per VDD pin, C33 VDDUSB, C34 VBAT, C30/C31 VDDIO2.")
XT = "Device:Crystal_GND24"
block("mcu", "Clocks", [
    P("Y1", XT, "16MHz", "Crystal:Crystal_SMD_2016-4Pin_2.0x1.6mm", {1: "HSE_IN", 2: "GND", 3: "HSE_OUT", 4: "GND"}, mpn="NDK NX2016SA-16MHz", desc="CL 8 pF, 20 ppm - needed by the USB HS PHY"),
    C(41, "10pF", "HSE_IN"), C(42, "10pF", "HSE_OUT"),
    two("Y2", "Device:Crystal", "32.768kHz", "Crystal:Crystal_SMD_3215-2Pin_3.2x1.5mm", "LSE_IN", "LSE_OUT", desc="CL 7 pF", mpn="Epson FC-135 32.768kHz 7pF"),
    C(43, "8.2pF", "LSE_IN"), C(44, "8.2pF", "LSE_OUT")])
TP = "TestPoint:TestPoint_Pad_D1.0mm"
block("mcu", "Debug, reset, boot, test points", [
    P("J6", "Connector:Conn_ARM_SWD_TagConnect_TC2030-NL", "SWD", "Connector:Tag-Connect_TC2030-IDC-NL_2x03_P1.27mm_Vertical",
      {1: "+3V3", 2: "SWDIO", 3: "NRST", 4: "SWCLK", 5: "GND", 6: "~"}, bom=False),
    C(45, "100nF", "NRST"), R(12, "10k", "BOOT0")] +
    [P(f"TP{i}", "Connector:TestPoint", n, TP, {1: n}, bom=False) for i, n in enumerate(["BOOT0", "VSYS", "+3V3", "+1V8", "+4V", "GND", "CHG_QON"], 1)],
    "Short TP1 (BOOT0) to +3V3 at reset for the ROM USB bootloader. No SWO: the Click Wheel needs that pin.")

# ------------------------------------------------------------------ AUDIO
DAC = {1: "I2C3_SCL", 2: "I2S_SDATA", 3: "~", 4: "+1V8", 5: "DAC_FILTP", 6: "DAC_FILTN", 7: "+1V8A", 8: "GND", 9: "DAC_NVA", 10: "DAC_FLYP_VA", 11: "DAC_FLYN_VA",
       12: "~", 13: "HP_REFA", 14: "HP_L", 15: "~", 16: "HP_R", 17: "HP_REFB", 18: "DAC_VCPN", 19: "GND", 20: "DAC_FLYN", 21: "DAC_VCPP", 22: "HP_DETECT",
       23: "DAC_FLYC", 24: "DAC_FLYP", 25: "+1V8_CP", 26: "VSYS", 27: "DAC_INT_N", 28: "DAC_RESET_N", 29: "GND", 30: "GND", 31: "+1V8", 32: "GND", 33: "~",
       34: "I2S_SCLK", 35: "GND", 36: "XTAL_OUT", 37: "XTAL_IN", 38: "I2S_LRCK", 39: "I2C3_SDA", 40: "GND", 41: "GND"}
block("audio", "CS43131 DAC and Class-H headphone amplifier (I2S master)", [
    P("U2", "nuno:CS43131", "CS43131-CNZ", "Package_DFN_QFN:VQFN-40-1EP_5x5mm_P0.4mm_EP3.5x3.5mm_ThermalVias", DAC, mpn="Cirrus Logic CS43131-CNZ"),
    C(50, "100nF", "+1V8"), C(51, "100nF", "+1V8"), C(52, "100nF", "VSYS"), C(53, "4.7uF", "VSYS", desc="X5R 10V", fp=C06),
    C(54, "15uF", "+1V8A", "DAC_FILTP", fp=C06), C(55, "15uF", "DAC_FILTN", "DAC_NVA", fp=C06), C(56, "2.2uF", "+1V8A"), C(57, "2.2uF", "DAC_NVA"),
    C(58, "2.2uF", "DAC_FLYP_VA", "DAC_FLYN_VA"), C(59, "2.2uF", "+1V8_CP"), C(60, "2.2uF", "DAC_VCPP"), C(61, "2.2uF", "DAC_VCPN"),
    C(62, "2.2uF", "DAC_FLYP", "DAC_FLYC"), C(63, "2.2uF", "DAC_FLYC", "DAC_FLYN"),
    two("FB2", "Device:FerriteBead", "120R@100MHz", FB04, "+1V8", "+1V8_CP", mpn="Murata BLM15PX121SN1D"), C(66, "10uF", "+1V8_CP", fp=C06),
    R(13, "47k", "+1V8", "DAC_INT_N"), R(14, "100k", "DAC_RESET_N"), R(15, "4.7k", "+1V8", "I2C3_SCL"), R(16, "4.7k", "+1V8", "I2C3_SDA")],
    "DAC runs the audio clock and the MCU's SAI2 is the slave, so converter jitter is set by Y3 alone.")
block("audio", "Audio crystal", [
    P("Y3", XT, "22.5792MHz", "Crystal:Crystal_SMD_2016-4Pin_2.0x1.6mm", {1: "XTAL_IN", 2: "GND", 3: "XTAL_OUT", 4: "GND"}, mpn="NDK NX2016SA 22.5792M EXS00A-CS09116"),
    C(64, "10pF", "XTAL_IN"), C(65, "10pF", "XTAL_OUT")], "44.1 kHz family direct; 48 kHz family through the DAC PLL.")
ESD = dict(mpn="onsemi ESD9B5.0ST5G", desc="Bidirectional 5 V ESD")
block("audio", "3.5 mm output", [
    P("J3", "Connector_Audio:AudioJack4", "3.5mm TRRS", "Connector_Audio:Jack_3.5mm_KoreanHropartsElec_PJ-320D-4A_Horizontal",
      {"T": "HP_L", "R1": "HP_R", "R2": "GND", "S": "HP_DETECT"}, mpn="Korean Hroparts PJ-320D-4A"),
    *[two(f"D{i}", "Device:D_TVS", "ESD9B5.0", "Diode_SMD:D_SOD-923", n, "GND", **ESD) for i, n in ((2, "HP_L"), (3, "HP_R"), (4, "HP_DETECT"))],
    P("NT1", "Device:NetTie_3", "HPREF star", "NetTie:NetTie-3_SMD_Pad0.5mm", {1: "HP_REFA", 2: "GND", 3: "HP_REFB"}, bom=False)],
    "A 3-pole plug bridges R2 and S, pulling HP_DETECT to ground = plugged. HPREFA/B return to the jack ground on their own traces.")

# ------------------------------------------------------------------ STORAGE
block("storage", "microSD (SDMMC1, 4-bit)", [
    P("J2", "Connector:Micro_SD_Card_Det_Hirose_DM3AT", "microSD", "Connector_Card:microSD_HC_Hirose_DM3AT-SF-PEJM5",
      {1: "SD_D2", 2: "SD_D3", 3: "SD_CMD", 4: "+3V3_SD", 5: "SD_CLK", 6: "GND", 7: "SD_D0", 8: "SD_D1", 9: "GND", 10: "SD_DET_N", "SH": "GND"}, mpn="Hirose DM3AT-SF-PEJM5"),
    C(71, "4.7uF", "+3V3_SD"), C(72, "100nF", "+3V3_SD"), R(26, "33", "SD_CLK_MCU", "SD_CLK")] +
    [R(21 + i, "47k", "+3V3_SD", n) for i, n in enumerate(["SD_CMD", "SD_D0", "SD_D1", "SD_D2", "SD_D3"])])
# The TPS22917 timing capacitor connects CT to VIN (U10 pins 4 and 1).
block("storage", "Card power switch", [
    P("U10", "Power_Management:TPS22917DBV", "TPS22917", "Package_TO_SOT_SMD:SOT-23-6", {1: "+3V3", 2: "GND", 3: "SD_PWR_EN", 4: "SD_CT", 5: "SD_QOD", 6: "+3V3_SD"}, mpn="TI TPS22917DBVR"),
    C(70, "1uF", "+3V3"), C(73, "1nF", "SD_CT", "+3V3"), R(27, "100", "+3V3_SD", "SD_QOD"), R(20, "100k", "SD_PWR_EN")], "Cuts card idle current to zero between track buffers.")

# ------------------------------------------------------------------ UI
# Display cable, in the panel's own pin order. The cable folds twice on its way to J4, so J4 pin n meets panel pin 13 - n.
PANEL = {1: "LCD_TE", 2: "GND", 3: "LCD_DC", 4: "LCD_RST_N", 5: "LCD_MOSI", 6: "LCD_SCK", 7: "LCD_CS_N", 8: "+3V3_LCD", 9: "+3V3_LCD", 10: "+4V", 11: "LCD_LEDK", 12: "GND"}
block("ui", "EastRising ER-TFT1.69-3 colour IPS display (240 x 280, ST7789)", [
    P("J4", "Connector_Generic_MountingPin:Conn_01x12_MountingPin", "LCD", "nuno:Hirose_FH34SRJ-12S-0.5SH_1x12-1MP_P0.50mm_Horizontal",
      {**{13 - k: v for k, v in PANEL.items()}, "MP": "GND"}, mpn="Hirose FH34SRJ-12S-0.5SH(50)", desc="0.5 mm FPC, contacts on both sides. J4 pin n = display pin 13 - n"),
    P("Q1", "Transistor_FET:AO3400A", "AO3400A", "Package_TO_SOT_SMD:SOT-23", {1: "LCD_BL", 2: "GND", 3: "LCD_LEDSW"}, mpn="AOS AO3400A"),
    R(39, "10", "+3V3", "+3V3_LCD", desc="1% - filter; keeps the panel below its 3.3 V limit"), C(81, "1uF", "+3V3_LCD"), C(82, "1uF", "+3V3_LCD"),
    R(37, "22", "LCD_LEDK", "LCD_LEDSW", desc="1% 0.1 W - 45 mA typical, 57 mA worst case (panel limit 60 mA)", fp=R06), R(38, "100k", "LCD_BL"), R(40, "100k", "LCD_RST_N")],
    "J4 pin n = display pin 13 - n: the cable folds twice. Backlight dims by PWM on LCD_BL (TIM2 channel 3).")
# Original iPod mini (2nd generation) Click Wheel. Apple's socket and pin order are not published, so J7 is a row of
# pads for a small adapter carrying the socket, or for wires. F1 opens on a sustained supply short.
WHEEL_PORT = ["WHEEL_3V3", "GND", "WHEEL_CLK_J", "WHEEL_DATA_J", "WHEEL_CFG_J", "WHEEL_CMD_J", "WHEEL_BTN_J", "GND"]
block("ui", "Click Wheel port", [
    P("J7", "Connector_Generic:Conn_01x08", "CLICK WHEEL", "nuno:WheelPort_1x08_P1.27mm", {i + 1: n for i, n in enumerate(WHEEL_PORT)}, bom=False),
    *[R(n, "220", w, w + "_J") for n, w in ((41, "WHEEL_CLK"), (42, "WHEEL_DATA"), (43, "WHEEL_CFG"), (44, "WHEEL_CMD"), (45, "WHEEL_BTN"))],
    R(33, "10k", "WHEEL_3V3", "WHEEL_CLK_J"), R(34, "10k", "WHEEL_3V3", "WHEEL_DATA_J"), C(86, "100nF", "WHEEL_3V3")],
    "The wheel drives the clock (55 kHz) and data. CFG high: it speaks only when touched or pressed. CMD and BTN are spare.")
block("ui", "Click Wheel power switch", [
    P("U12", "Power_Management:TPS22917DBV", "TPS22917", "Package_TO_SOT_SMD:SOT-23-6", {1: "+3V3", 2: "GND", 3: "WHEEL_PWR_EN", 4: "WHEEL_CT", 5: "WHEEL_QOD", 6: "WHEEL_SW"}, mpn="TI TPS22917DBVR"),
    C(83, "1uF", "+3V3"), C(84, "1nF", "WHEEL_CT", "+3V3"), R(31, "100", "WHEEL_SW", "WHEEL_QOD"), R(32, "100k", "WHEEL_PWR_EN"),
    two("F1", "Device:Fuse", "35mA", "Fuse:Fuse_0603_1608Metric", "WHEEL_SW", "WHEEL_3V3",
        mpn="Schurter 3-124-964", desc="USL 0603, 63 V DC, super-quick-acting (FF), non-resettable"),
    C(85, "1uF", "WHEEL_3V3")], "Hold cuts wheel power. Verify pin order and inrush before connecting J7.")
block("ui", "Hold switch", [
    P("SW6", "Switch:SW_SPDT", "HOLD", "Button_Switch_SMD:SW_SPDT_PCM12", {1: "GND", 2: "HOLD_N", 3: "~"}, mpn="C&K PCM12SMTR")],
    "Low while on, MCU pull-up.")
block("ui", "Mechanical", [P("H2", "Mechanical:MountingHole", "M1.6", "nuno:MountingHole_1.7mm", {}, bom=False)] +
      [P(f"FID{i}", "Mechanical:Fiducial", "Fiducial", "Fiducial:Fiducial_0.5mm_Mask1mm", {}, bom=False) for i in range(1, 4)])

FLAGS = ["+3V3_LCD", "VBUS", "GND", "VBAT", "VDD11", "SMPS_LX", "VDDA", "+1V8_CP"]   # nets fed through passives: tell ERC they are driven
SHEETS = OrderedDict([("power", "Power, USB and battery"), ("mcu", "Microcontroller"), ("audio", "Audio"), ("storage", "microSD storage"), ("ui", "Display, Click Wheel and hold")])
