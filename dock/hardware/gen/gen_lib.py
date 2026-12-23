"""Write <project>/lib: the parts KiCad does not ship. The drawing helpers and the flat-cable footprint are the player's."""
import os, shutil, sys
HERE = os.path.dirname(os.path.abspath(__file__)); PLAYER = os.path.join(HERE, "..", "..", "..", "hardware"); sys.path.insert(1, os.path.join(PLAYER, "gen"))
FFC = "Hirose_FH34SRJ-12S-0.5SH_1x12-1MP_P0.50mm_Horizontal.kicad_mod"
# The player's gen_lib.py writes its own library when imported, so take only its helper functions.
ns = {"__file__": os.path.join(PLAYER, "gen", "gen_lib.py")}; exec(open(ns["__file__"]).read().split("\nI, O, B, W")[0], ns)
SYM = ns["ic"]("TPS25221DBV", [("1", "IN", "power_in"), ("3", "EN", "input"), ("2", "GND", "power_in")], [("6", "OUT", "power_out"), ("4", "~{FAULT}", "open_collector"), ("5", "ILIM", "passive")], [], [], 15.24,
               "USB power switch, adjustable 0.28 to 2.7 A limit", "https://www.ti.com/lit/ds/symlink/tps25221.pdf", "Package_TO_SOT_SMD:SOT-23-6")
for board in ("nuno-dock", "nuno-dock-plug"):
    out = os.path.join(HERE, "..", board, "lib"); os.makedirs(out + "/nuno.pretty", exist_ok=True)
    open(out + "/nuno.kicad_sym", "w").write('(kicad_symbol_lib\n\t(version 20241209)\n\t(generator "nuno_gen")\n\t(generator_version "9.0")\n' + SYM + "\n)\n")
    shutil.copy(os.path.join(PLAYER, "nuno-mini", "lib", "nuno.pretty", FFC), out + "/nuno.pretty/" + FFC)
print("libraries written")
