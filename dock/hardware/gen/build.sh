#!/bin/bash
# Rebuild both dock boards from design.py + place.py. OVERWRITES ../nuno-dock and ../nuno-dock-plug. macOS, KiCad 10, Freerouting 2.6 CLI.
#   ./build.sh            everything (schematics, boards, autoroute, fab files)
#   ./build.sh fab        only re-check the current boards and export their manufacturing files
set -e
cd "$(dirname "$0")"; K=/Applications/KiCad/KiCad.app/Contents; CLI=$K/MacOS/kicad-cli; PY=$K/Frameworks/Python.framework/Versions/3.9/bin/python3
export KICAD10_SYMBOL_DIR=$K/SharedSupport/symbols KICAD10_FOOTPRINT_DIR=$K/SharedSupport/footprints KICAD10_3DMODEL_DIR=$K/SharedSupport/3dmodels PYTHONDONTWRITEBYTECODE=1
FR=${FREEROUTING:-$HOME/.local/opt/freerouting/freerouting-cli}; T=${TMPDIR:-/tmp}/nuno-dock-build; mkdir -p "$T" ../images
# A private KiCad profile with the stock libraries, so this also works before KiCad has ever been opened.
export KICAD_CONFIG_HOME=$T/config; mkdir -p "$KICAD_CONFIG_HOME/10.0"; cp $K/SharedSupport/template/{fp,sym}-lib-table "$KICAD_CONFIG_HOME/10.0/"
[ "$1" = fab ] || python3 gen_lib.py
for B in nuno-dock nuno-dock-plug; do
  export DOCK_BOARD=$B; P=../$B/$B; F=../fab/$B
  if [ "$1" != fab ]; then
    python3 sch.py
    $CLI sch erc --severity-all --exit-code-violations -o "$T/$B-erc.rpt" $P.kicad_sch
    $CLI sch export netlist --format kicadsexpr -o "$T/$B.net" $P.kicad_sch
    $PY pcb.py build "$T/$B.net" "$T/$B.dsn"
    "$FR" -de "$T/$B.dsn" -do "$T/$B.ses" -mp 25 -l en --router.optimizer.enabled=false > "$T/$B-route.log"
    $PY pcb.py finish "$T/$B.ses"
  fi
  $CLI pcb drc --schematic-parity --severity-all --exit-code-violations -o "$T/$B-drc.rpt" $P.kicad_pcb
  rm -rf "$F"; mkdir -p $F/gerbers
  $CLI pcb export gerbers --layers F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts --subtract-soldermask -o $F/gerbers/ $P.kicad_pcb
  $CLI pcb export drill --format excellon --excellon-separate-th --generate-map --map-format gerberx2 -o $F/gerbers/ $P.kicad_pcb
  $CLI pcb export pos --format csv --units mm --side both --exclude-dnp -o $F/$B-positions.csv $P.kicad_pcb
  $CLI sch export bom --fields 'Reference,Value,Footprint,MPN,Description,${QUANTITY}' --labels 'Refs,Value,Footprint,MPN,Notes,Qty' --group-by 'Value,Footprint,MPN,Description' --ref-range-delimiter '' -o $F/$B-bom.csv $P.kicad_sch
  $CLI sch export pdf -o $F/$B-schematic.pdf $P.kicad_sch
  $CLI pcb export step --subst-models --no-dnp -f -o $F/$B.step $P.kicad_pcb > "$T/$B-step.log" 2>&1 || cat "$T/$B-step.log"
  (cd $F && zip -qr $B-gerbers.zip gerbers)
  [ $B = nuno-dock ] && W="-w 1900 -h 1250" || W="-w 1000 -h 900"
  for side in top bottom; do $CLI pcb render --side $side $W --quality high --background opaque -o ../images/$B-$side.png $P.kicad_pcb > /dev/null & done; wait
done
DOCK_BOARD=nuno-dock $PY check_dims.py
echo done
