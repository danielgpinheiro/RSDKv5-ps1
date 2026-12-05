#!/bin/bash
# MA-228: tools/play/super/oneup_super.sh OUTDIR YF... : the 1-up + Super combo (oneup_super.gdb.in) once per Super-button
# frame YF, on the current BOOT=1,0 build (EMU= as tools/play_test.sh). Prints each run's last F line and END (or HANG).
set -u
cd "$(dirname "$0")/../../.."
out=$1; shift
mkdir -p "$out"
for yf in "$@"; do
  sed "s/@YF@/$yf/g" tools/play/super/oneup_super.gdb.in > "$out/y$yf.gdb"
  TIMEOUT=${TIMEOUT:-240} tools/play_test.sh "$out/y$yf.gdb" "$out/y$yf" > /dev/null 2>&1
  end=$(grep -a "^END\|^OOM" "$out/y$yf.log" | head -1)
  echo "YF=$yf $(grep -a '^F ' "$out/y$yf.log" | tail -1) ${end:-HANG}"
done
