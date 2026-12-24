"""Write the schematic and project file for DOCK_BOARD with the player's generators."""
import glob, json, os, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(1, os.path.join(HERE, "..", "..", "..", "hardware", "gen"))
import design as D, gen_sch as G, project as PJ
NAME = D.BOARD; PRJ = os.path.join(HERE, "..", NAME); os.makedirs(PRJ, exist_ok=True)
G.PRJ, G.NAME = PRJ, NAME; G.STD_RAILS["+5V"] = "power:+5V"; G.SMALL += ("Device:C_Polarized",)
G.emit(G.build())
for f in glob.glob(PRJ + "/*.kicad_sch"):       # the titles in gen_sch.py are the player's
    t = open(f).read().replace("nuno-mini:", NAME + ":").replace('(rev "D")', '(rev "A")').replace("hardware/gen/gen_sch.py", "dock/hardware/gen/sch.py"); open(f, "w").write(t)
for f in ("sym-lib-table", "fp-lib-table"): t = open(f"{PRJ}/{f}").read().replace("nuno-mini parts", "dock parts"); open(f"{PRJ}/{f}", "w").write(t)

# Widths in mm. The USB pairs are 0.15 / 0.15 over the ground plane 0.1 mm below (stackup in pcb.py), about 90 ohm.
PJ.PRO = os.path.join(PRJ, NAME + ".kicad_pro")
PJ.CLASSES = [PJ.nc("Default", 0.15, 0.127, prio=2147483647), PJ.nc("Power", 0.5, 0.15, via=0.6, drill=0.3, prio=0), PJ.nc("USB_HS", 0.15, 0.127, prio=1), PJ.nc("Rail", 0.25, 0.127, prio=2)]
PJ.PAT = {"Power": ["VBUS", "*SW_5V", "*5V_DRIVE", "*5V_PLAYER"], "USB_HS": ["*USB_D?", "*DRIVE_D?", "*PLAYER_D?"], "Rail": ["+5V", "+3V3", "VDDA", "*VDD11", "*SMPS_LX", "*SW_3V3", "GND"]}
PJ.main(); d = json.load(open(PJ.PRO)); d["meta"]["filename"] = NAME + ".kicad_pro"; json.dump(d, open(PJ.PRO, "w"), indent=2)
if NAME == "nuno-dock-plug":            # the plug's own contact pattern is finer than the rest of the board needs
    open(os.path.join(PRJ, NAME + ".kicad_dru"), "w").write("""(version 1)
(rule "copper to a routed edge"
	(constraint edge_clearance (min 0.2mm)))
(rule "USB-C plug contacts, as drawn by Molex"
	(condition "A.memberOfFootprint('J5')")
	(constraint clearance (min 0.1mm))
	(constraint edge_clearance (min 0.1mm)))
""")
print(NAME, "schematic written:", len(D.PARTS), "parts")
