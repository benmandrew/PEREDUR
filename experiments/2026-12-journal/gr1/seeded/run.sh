#!/bin/bash
# GR(1) tools on the 46 tagged-unrealisable SYNTECH files (EVALUATION.md, RQ1).
# The 3 files of unreadable.txt fail to parse in the artifact (and in
# import_spectra.py); they are not run and appear in outcomes.tsv as unreadable.
# Pool 1: GLASS (UF) and JVTS-Repair (BFS) on the 43 readable files, 10 GB heap,
#         10 at once. Pool 2: AMT13 (ALUR), 25 GB heap, 4 at once.
# Every job: 7200 s cap (killed with its process group), stop at 1000 distinct
# repairs, depth -1. Driver: StreamRepairs, digest 2212f3c7c209.
set -u
ROOT=~/projects/tools/maoz-icse2019
HERE=$(cd "$(dirname "$0")" && pwd)
SPECS="$HERE/../specs"
[ "$(cat $ROOT/DIGEST.txt)" = 2212f3c7c209 ] || { echo "digest mismatch"; exit 1; }
mkdir -p "$HERE/out"
job() {
  alg=$1; heap=$2; f=$3; id=$(basename "$f" .spectra)
  base="$HERE/out/$alg.$id"
  [ -e "$base.done" ] && return
  s=$(date +%s.%N)
  ( cd "$ROOT" && exec setsid timeout -k 10 7200 java -Xmx${heap}g -cp "classes:RepairExporterExec.jar" \
      StreamRepairs "$SPECS/$f" "$alg" -1 1000 ) > "$base.out" 2> "$base.err"
  rc=$?
  e=$(date +%s.%N)
  printf '%s\t%s\t%s\t%d\t%.1f\n' "$alg" "$id" "$f" "$rc" "$(echo "$e - $s" | bc)" > "$base.done"
}
export -f job; export ROOT HERE SPECS
date -Is > "$HERE/started"
{ sed 's/^/UF 10 /' "$HERE/readable.txt"; sed 's/^/BFS 10 /' "$HERE/readable.txt"; } \
  | xargs -P 10 -L 1 bash -c 'job "$@"' _
date -Is > "$HERE/pool1-finished"
sed 's/^/ALUR 25 /' "$HERE/readable.txt" | xargs -P 4 -L 1 bash -c 'job "$@"' _
date -Is > "$HERE/finished"
python3 -I "$HERE/summarise.py" "$HERE"
