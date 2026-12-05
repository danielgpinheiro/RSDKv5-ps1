#!/bin/bash
# MA-228 variant B: tools/play/super/oneup_super_b.sh OUTDIR "R0 JF YF RF"... : Super first, then the 1-up
# (oneup_super_b.gdb.in), once per case, on the current BOOT=1,0 build (EMU= as tools/play_test.sh). Prints each run's
# last F line and END (or HANG).
set -u
cd "$(dirname "$0")/../../.."
out=$1; shift
mkdir -p "$out"
for c in "$@"; do
  set -- $c
  tag="r$1_j$2_y$3_f$4"
  sed "s/@R0@/$1/g; s/@JF@/$2/g; s/@YF@/$3/g; s/@RF@/$4/g" tools/play/super/oneup_super_b.gdb.in > "$out/$tag.gdb"
  TIMEOUT=${TIMEOUT:-500} tools/play_test.sh "$out/$tag.gdb" "$out/$tag" > /dev/null 2>&1
  end=$(grep -a "^END\|^OOM" "$out/$tag.log" | head -1)
  echo "$tag $(grep -a '^F ' "$out/$tag.log" | tail -1) ${end:-HANG}"
done
