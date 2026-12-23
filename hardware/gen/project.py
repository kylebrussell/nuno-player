"""Write nuno-mini.kicad_pro: design rules, net classes and ERC/DRC severities."""
import json, os
PRO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "nuno-mini", "nuno-mini.kicad_pro")
def nc(name, w, clr, via=0.45, drill=0.2, prio=0, dpw=0.15, dpg=0.15):
    return {"name": name, "track_width": w, "clearance": clr, "via_diameter": via, "via_drill": drill, "microvia_diameter": 0.3, "microvia_drill": 0.1, "diff_pair_width": dpw,
            "diff_pair_gap": dpg, "diff_pair_via_gap": 0.25, "line_style": 0, "wire_width": 6, "bus_width": 12, "pcb_color": "rgba(0, 0, 0, 0.000)", "schematic_color": "rgba(0, 0, 0, 0.000)", "priority": prio}
CLASSES = [nc("Default", 0.127, 0.127, prio=2147483647), nc("Power", 0.3, 0.127, prio=0), nc("Audio", 0.25, 0.15, prio=1), nc("USB_HS", 0.15, 0.127, prio=2), nc("Rail", 0.2, 0.127, prio=3)]
PAT = {"Power": ["VBUS", "VSYS", "VBAT", "*CHG_SW", "*CHG_PMID", "*LX1_*", "*LX2_*"], "Audio": ["*HP_L", "*HP_R"], "USB_HS": ["USB_D?"],
       "Rail": ["+3V3", "+1V8", "+1V8A", "+1V8_CP", "+4V", "+3V3_SD", "+3V3_LCD", "*WHEEL_3V3", "*WHEEL_SW", "*LCD_LEDK", "*LCD_LEDSW", "VDDA", "*VDD11", "*SMPS_LX", "*DAC_FLY*", "*DAC_VCP*", "*DAC_NVA", "*CHG_REGN", "GND"]}
def main():
    d = {"board": {"design_settings": {"defaults": {"board_outline_line_width": 0.1, "silk_line_width": 0.12, "silk_text_size_h": 0.7, "silk_text_size_v": 0.7, "silk_text_thickness": 0.11},
         "rules": {"min_clearance": 0.1, "min_track_width": 0.1, "min_via_diameter": 0.4, "min_via_annular_width": 0.1, "min_through_hole_diameter": 0.2, "min_hole_clearance": 0.19, "min_hole_to_hole": 0.25,
                   "min_copper_edge_clearance": 0.25, "min_resolved_spokes": 1, "min_silk_clearance": 0.0, "min_text_height": 0.5, "min_text_thickness": 0.08, "solder_mask_clearance": 0.0, "solder_mask_min_width": 0.0, "solder_mask_to_copper_clearance": 0.0},
         "rule_severities": {"lib_footprint_mismatch": "ignore"}, "track_widths": [0.0, 0.127, 0.2, 0.3, 0.5], "via_dimensions": [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.45, "drill": 0.2}]}},
         "meta": {"filename": "nuno-mini.kicad_pro", "version": 3},
         "net_settings": {"classes": CLASSES, "meta": {"version": 5}, "net_colors": None, "netclass_assignments": None, "netclass_patterns": [{"netclass": k, "pattern": p} for k, v in PAT.items() for p in v]}}
    json.dump(d, open(PRO, "w"), indent=2)
if __name__ == "__main__": main()
