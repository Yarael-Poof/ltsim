#!/bin/sh
# Builds the headless client and captures UI screenshots against the real server driven
# by the fake LTspice. Needs only cmake, g++, git and python3-numpy (no X server or GPU).
#   sh ci/screenshots.sh [output_dir]
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=$(mkdir -p "${1:-$ROOT/docs/screenshots}" && cd "${1:-$ROOT/docs/screenshots}" && pwd)
BUILD=${BUILD:-$ROOT/build-headless}
PORT=${PORT:-18800}

[ -n "$PREBUILT" ] || cmake -S "$ROOT/client_imgui" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DLTSIM_GLFW=OFF
[ -n "$PREBUILT" ] || cmake --build "$BUILD" -j"$(nproc 2>/dev/null || echo 4)" --target ltsim_client_headless

DATA=$(mktemp -d)
python3 "$ROOT/server/ltsim_server.py" --port $PORT --workers 4 --data "$DATA" \
    --cmd "python3 $ROOT/tests/fake_ltspice.py" --symdir "$ROOT/tests/fixtures/sym" &
SRV=$!
trap 'kill $SRV 2>/dev/null; rm -rf "$DATA"' EXIT
sleep 1

FIX=$ROOT/tests/fixtures/rc2
run() {
    echo "=== $1"
    "$BUILD/ltsim_client_headless" --size 1600x1000 \
        --server "http://127.0.0.1:$PORT" --script "$2"
}

run "new job + schematic hover" \
    "wait:connected; open:$FIX/rc2.asc; wait:schematic; save:V(out); hover:20,80; sleep:0.5;
     screenshot:$OUT/1_new_job_schematic.png; quit"

run "sweep, waveforms, sweep plot" \
    "wait:connected; open:$FIX/rc2.asc; wait:schematic; sweep:R=500,1k,2k,4k;
     meas:.meas tran vpk MAX V(out); submit; wait:jobdone; select-runs:all; probe:V(out); probe:V(n001);
     wait:traces; mode:job; wait:schematic; hover:-56,70; sleep:0.5; screenshot:$OUT/2_sweep_waveforms.png;
     hover:-; focus:Sweep Plot; sleep:0.3; screenshot:$OUT/3_sweep_plot.png; mode:new; tab:Sweep;
     sleep:0.3; screenshot:$OUT/4_new_job_sweep_tab.png; tab:Measure; sleep:0.3; screenshot:$OUT/5_measure_tab.png; quit"

ls -l "$OUT"
