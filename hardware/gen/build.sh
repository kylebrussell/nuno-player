#!/bin/bash
# Rebuild the whole project from design.py + place.py. OVERWRITES ../nuno-mini. macOS, KiCad 10, Freerouting 2.6 CLI.
#   ./build.sh            everything (schematic, board, autoroute, fab files)
#   ./build.sh fab        only re-export manufacturing files from the current board
set -e
cd "$(dirname "$0")"; K=/Applications/KiCad/KiCad.app/Contents; CLI=$K/MacOS/kicad-cli; PY=$K/Frameworks/Python.framework/Versions/3.9/bin/python3
export KICAD10_SYMBOL_DIR=$K/SharedSupport/symbols KICAD10_FOOTPRINT_DIR=$K/SharedSupport/footprints KICAD10_3DMODEL_DIR=$K/SharedSupport/3dmodels PYTHONDONTWRITEBYTECODE=1
FR=${FREEROUTING:-$HOME/.local/opt/freerouting/freerouting-cli}; P=../nuno-mini/nuno-mini; T=${TMPDIR:-/tmp}/nuno-mini-build; mkdir -p "$T"
# Use a private KiCad profile with the stock libraries, so this also works before KiCad has ever been opened.
export KICAD_CONFIG_HOME=$T/config; mkdir -p "$KICAD_CONFIG_HOME/10.0"; cp $K/SharedSupport/template/{fp,sym}-lib-table "$KICAD_CONFIG_HOME/10.0/"
if [ "$1" != fab ]; then
  python3 gen_lib.py; python3 gen_sch.py; python3 project.py
  $CLI sch erc --severity-all --exit-code-violations -o "$T/erc.rpt" $P.kicad_sch
  $CLI sch export netlist --format kicadsexpr -o "$T/n.net" $P.kicad_sch
  $PY build_pcb.py "$T/n.net" "$T/n.dsn"
  "$FR" -de "$T/n.dsn" -do "$T/n.ses" -mp 20 -l en --router.optimizer.enabled=false > "$T/route.log"
  $PY finish_pcb.py "$T/n.ses"
fi
$CLI pcb drc --schematic-parity --severity-all --exit-code-violations -o "$T/drc.rpt" $P.kicad_pcb
$PY check_fit.py $P.kicad_pcb ../images/fit.svg
F=../fab; mkdir -p $F/gerbers
$CLI pcb export gerbers --layers F.Cu,In1.Cu,In2.Cu,In3.Cu,In4.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts --subtract-soldermask -o $F/gerbers/ $P.kicad_pcb
$CLI pcb export drill --format excellon --excellon-separate-th --generate-map --map-format gerberx2 -o $F/gerbers/ $P.kicad_pcb
$CLI pcb export pos --format csv --units mm --side both --exclude-dnp -o $F/nuno-mini-positions.csv $P.kicad_pcb
$CLI sch export bom --fields 'Reference,Value,Footprint,MPN,Description,${QUANTITY}' --labels 'Refs,Value,Footprint,MPN,Notes,Qty' --group-by 'Value,Footprint,MPN,Description' --ref-range-delimiter '' -o $F/nuno-mini-bom.csv $P.kicad_sch
$CLI sch export pdf -o $F/nuno-mini-schematic.pdf $P.kicad_sch
mkdir -p ../images
for side in top bottom; do $CLI pcb render --side $side -w 1100 -h 1900 --quality high --background opaque -o ../images/$side.png $P.kicad_pcb > /dev/null & done; wait
(cd $F && rm -f nuno-mini-gerbers.zip && zip -qr nuno-mini-gerbers.zip gerbers)
echo done
