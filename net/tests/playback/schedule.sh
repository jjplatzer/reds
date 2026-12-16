#!/bin/bash
# Serial, private, population replay. WORK contains the #233 inputs and reducer.
set -euo pipefail
export STARS_CONTINUITY_DIR=${WORK:?}
export STARS_SITE=${1:?facility}
export STARS_FUSION_TEST_AT=${2:?UTC}
window=$WORK/$1${2:8:2}
export STARS_CONTINUITY_TRACES=$window/traces
shift 2
for mode in "$@"; do
  unset STARS_LOCAL_LOCK
  export STARS_RANK=order STARS_POLICY=recorded STARS_CAP=256 STARS_LEAD=0
  case $mode in
    repeat) STARS_CAP=256;;
    cap*) STARS_CAP=${mode#cap};;
    gap|cache) STARS_RANK=$mode;;
    lead*) STARS_LEAD=${mode#lead}; STARS_RANK=cache;;
    overlap) STARS_POLICY=reuse;;
    lock) export STARS_LOCAL_LOCK=1;;
    locked) export STARS_LOCAL_LOCK=1; STARS_POLICY=reuse;;
    stable) STARS_POLICY=reuse; STARS_RANK=stable; STARS_LEAD=10;;
    joint) STARS_POLICY=reuse; STARS_RANK=cache; STARS_LEAD=10;;
    *) exit 2;;
  esac
  output=$window/$mode.summary.gz
  /usr/bin/time -l build/stars/stars_fusion_tests continuityReplay -maxwarnings 100000 2>"$window/$mode.perf" |
    "$WORK/schedreduce" | gzip -1 >"$output.tmp"
  mv "$output.tmp" "$output"
  gzip -dc "$output" | awk -v mode="$mode" '/^audit/{print mode,$0} /^hold/{h++} /^denied/{d[$2]++} /^moving/{m++} /^resume/{r++} END{print h/2,d[1]+0,d[2]+0,d[3]+0,d[4]+0,m/2,r}'
done
