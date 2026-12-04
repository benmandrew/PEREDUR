#!/usr/bin/env bash
# Solve a syntcomp_fret_check.py queries file on a lab host. Never solve on
# this machine.
#   syntcomp_fret_remote.sh run  <queries.json> [host] [jobs] [timeout]  solve now, wait, pull
#   syntcomp_fret_remote.sh push <queries.json> [host] [jobs] [timeout]  solve in the background
#   syntcomp_fret_remote.sh pull <queries.json> [host]                   copy results back
# Results land in <queries>.results.jsonl beside the queries file; solve skips
# queries already answered there, so a changed translation is re-solved and an
# unchanged one is not.
set -euo pipefail
verb=$1 q=$2 host=${3:-av2} jobs=${4:-4} timeout=${5:-300}
here=$(cd "$(dirname "$0")" && pwd)
base=$(basename "$q" .json)
res="${q%.json}.results.jsonl"
rdir=scratch/syntcomp-fret
black='$HOME/projects/counter/build-release/third_party/black/black'
cmd="cd $rdir && PATH=/usr/local/bin:\$PATH python3 syntcomp_fret_check.py solve $base.json $base.results.jsonl --black $black --jobs $jobs --timeout $timeout"

upload() {
    ssh -n "$host" "mkdir -p $rdir"
    rsync -a "$here/syntcomp_fret_check.py" "$q" "$host:$rdir/"
    if [ -f "$res" ]; then rsync -a "$res" "$host:$rdir/"; fi
}
case $verb in
run)
    upload
    ssh -n "$host" "bash -c '$cmd'"
    rsync -a "$host:$rdir/$base.results.jsonl" "$res"
    ;;
push)
    upload
    ssh -n -f "$host" "bash -c '(${cmd/python3/setsid nohup python3}) > $rdir/$base.log 2>&1 < /dev/null &'"
    echo "started $base on $host ($jobs jobs, ${timeout}s per query per tool)"
    ;;
pull)
    rsync -a "$host:$rdir/$base.results.jsonl" "$res"
    ssh -n "$host" "bash -c 'pgrep -u \$USER -f \"[s]yntcomp_fret_check.py solve $base.json\" >/dev/null && echo running || echo finished'"
    wc -l < "$res"
    ;;
esac
