#!/usr/bin/env bash
# Sample a running STARS process on macOS, without changing its playback state.
set -euo pipefail

usage() {
    cat <<'HELP'
Usage: ./bench.sh [--pid PID] [--seconds N] [--stacks] [--label TEXT]

Start STARS normally, then run this script in another terminal. Default: 120
seconds, sampled once per second. Ctrl-C stops early and keeps the samples.
--stacks adds a three-second macOS sample(1) trace five seconds into the run.
Use a label to record the facility, playback time, settings and workload.
Reports are saved in the temporary directory printed at startup.
HELP
}
pid='' seconds=120 stacks=0 label=''
while (($#)); do
    case "$1" in
        --pid|--seconds|--label)
            if (($# < 2)); then usage >&2; exit 2; fi
            case "$1" in
                --pid) pid=$2 ;;
                --seconds) seconds=$2 ;;
                --label) label=$2 ;;
            esac
            shift 2 ;;
        --stacks) stacks=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; exit 2 ;;
    esac
done
[[ $(uname -s) == Darwin ]] || { echo "Requires macOS." >&2; exit 1; }
[[ $seconds =~ ^[1-9][0-9]{0,5}$ ]] || { echo "Invalid duration." >&2; exit 2; }
if ((stacks && seconds < 9)); then echo "--stacks needs at least 9 seconds." >&2; exit 2; fi
if [[ -z $pid ]]; then
    pid=$(pgrep -x -u "$(id -u)" stars || true)
fi
[[ $pid =~ ^[1-9][0-9]*$ ]] && kill -0 "$pid" 2>/dev/null || {
    echo "Expected one running STARS process. Start the app or specify --pid PID." >&2
    exit 1
}
export LC_ALL=C
root=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/stars-bench.XXXXXXXX")
echo "Benchmark directory: $out"
identity=$(ps -p "$pid" -o lstart=)
{
    printf 'start_utc=%s\nlabel=%s\npid=%s\n' "$(date -u +%FT%TZ)" "$label" "$pid"
    printf 'executable=%s\n' "$(ps -p "$pid" -o comm=)"
    printf 'checkout_revision=%s\n' "$(git -C "$root" rev-parse HEAD 2>/dev/null || echo unknown)"
    printf 'macOS=%s\nmodel=%s\ncpu=%s\nlogical_cpus=%s\nram_bytes=%s\n' \
        "$(sw_vers -productVersion)" "$(sysctl -n hw.model)" \
        "$(sysctl -n machdep.cpu.brand_string)" "$(sysctl -n hw.logicalcpu)" "$(sysctl -n hw.memsize)"
    printf 'requested_seconds=%s\nstack_sampling=%s\n' "$seconds" "$stacks"
} > "$out/run.txt"
printf 'utc\tcpu_percent\tcpu_time\trss_KiB\tthreads\n' > "$out/samples.txt"
profiler=''
finish() {
    if [[ -n $profiler ]]; then
        kill "$profiler" 2>/dev/null || true
        wait "$profiler" 2>/dev/null || true
    fi
    printf 'end_utc=%s\n' "$(date -u +%FT%TZ)" >> "$out/run.txt"
}
trap finish EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
SECONDS=0
while ((SECONDS < seconds)); do
    [[ $(ps -p "$pid" -o lstart=) == "$identity" ]] || break
    if ((stacks && SECONDS >= 5)) && [[ -z $profiler ]]; then
        sample "$pid" 3 10 -file "$out/stacks.txt" > "$out/profiler.txt" 2>&1 &
        profiler=$!
    fi
    row=$(ps -M -p "$pid" -o time= 2>/dev/null | awk 'NR > 1 {count++} END {print count+0}') || row=0
    metrics=$(ps -p "$pid" -o %cpu=,time=,rss=) || break
    read -r cpu time rss <<< "$metrics"
    printf '%s\t%s\t%s\t%s\t%d\n' "$(date -u +%FT%TZ)" "$cpu" "$time" "$rss" "$row" >> "$out/samples.txt"
    sleep 1
done
