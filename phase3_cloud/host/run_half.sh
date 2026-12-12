#!/bin/bash
# Two-node run: one U280 per node, each node checks and times half of the
# test split with the unchanged host program. Both nodes wait for the same
# wall-clock second before the timed run, so the two halves run together.
#
# usage: run_half.sh HALF BDF START_EPOCH
#   HALF         0 -> tiles 0..16383, 1 -> tiles 16384..32767
#   BDF          this node's card, e.g. 0000:37:00.1 (from xbutil examine)
#   START_EPOCH  shared start time in seconds since the epoch, the same
#                number on both nodes (e.g. from: date -d '+4 min' +%s)
set -u
HALF=$1; BDF=$2; START=$3
source /opt/xilinx/xrt/setup.sh >/dev/null
cd /proj/octfpga-PG0/timtran/pcam_oct
X=link30c250/pcam_infer.xclbin
FIRST=$((HALF * 16384))
R=results_2node/$(hostname -s)_half$HALF
mkdir -p "$R"

xbutil reset --device "$BDF" --force
xbutil program --device "$BDF" --user "$X"
xbutil examine --device "$BDF" | tee "$R/after_program.txt"

A="--xclbin $X --artifacts artifacts --device 0 --first $FIRST --n-tiles 16384"
host/build/host $A --fresh-load-test 2>&1 | tee "$R/01_fresh_load.log"

echo "waiting for start $START ($(date -d @"$START"))"
while [ "$(date +%s)" -lt "$START" ]; do sleep 0.05; done
date +%s.%N | tee "$R/start_time.txt"
host/build/host $A --block 8192 --warmup 1 --reps 5 2>&1 | tee "$R/04_full.log"
date +%s.%N | tee "$R/end_time.txt"

echo "===== SUMMARY $(hostname -s) half $HALF ====="
grep -E "DATA_CLK|Xclbin UUID" "$R/after_program.txt"
for f in "$R"/0*.log; do
    echo "== $f"
    grep -E "slice|PASS:|FAIL|kernel exec  |run_kernel total  |pass wall" "$f"
done
echo "start $(cat "$R/start_time.txt")  end $(cat "$R/end_time.txt")"
