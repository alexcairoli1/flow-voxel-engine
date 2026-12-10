#!/bin/sh
# First map (jungle sinkhole) concept renders: one Blender process per shot.
# Usage: render_first_map.sh OUTDIR SAMPLES [shots...]
# Waits while the GPU is busy (>40%, e.g. engine benchmarks) before each shot.
cd "$(dirname "$0")/.."
B="/c/Program Files/Blender Foundation/Blender 4.5/blender.exe"
OUT=$1; SMP=$2; shift 2
SC=${*:-"section rim garden drowned dry lava"}
mkdir -p "$OUT"
for s in $SC; do
  n=0
  while :; do
    u=$(nvidia-smi --query-gpu=utilization.gpu --format=csv,noheader,nounits | head -1 | tr -d ' \r')
    if ls /c/Users/alexc/OneDrive/Desktop/Voxel/bench-*/RUNNING 2>/dev/null | grep -q . ; then u=100; fi
    if tasklist 2>/dev/null | grep -qi "^fve.exe"; then u=100; fi
    [ "${u:-0}" -lt 40 ] && break
    n=$((n+1)); [ $n -eq 1 ] && echo "GPU busy ($u%), waiting before $s"
    sleep 30
  done
  case $s in section) R="1440 2560";; *) R="1920 1080";; esac
  "$B" -b -P scripts/sinkhole.py -- --shot $s --out "$OUT" --samples $SMP --res $R 2>&1 \
    | grep -E "^\[|Error|Traceback|line [0-9]+" | grep -v "^Fra"
done
echo ALLDONE
