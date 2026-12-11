#!/bin/sh
# Builds the GLFW client and captures UI screenshots against the real server driven by
# the fake LTspice. Needs: cmake, g++, git, libglfw3-dev, libgl1-mesa-dev, xvfb, python3-numpy.
#   sh ci/screenshots.sh [output_dir]
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=$(mkdir -p "${1:-$ROOT/docs/screenshots}" && cd "${1:-$ROOT/docs/screenshots}" && pwd)
BUILD=${BUILD:-$ROOT/build-glfw}
PORT=${PORT:-18800}

cmake -S "$ROOT/client_imgui" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" -j"$(nproc 2>/dev/null || echo 4)" --target ltsim_client_glfw

DATA=$(mktemp -d)
python3 "$ROOT/server/ltsim_server.py" --port $PORT --workers 4 --data "$DATA" \
    --cmd "python3 $ROOT/tests/fake_ltspice.py" --symdir "$ROOT/tests/fixtures/sym" &
SRV=$!
trap 'kill $SRV 2>/dev/null; rm -rf "$DATA"' EXIT
sleep 1

FIX=$ROOT/tests/fixtures/rc2
run() {
    echo "=== $1"
    xvfb-run -a -s "-screen 0 1600x1000x24" "$BUILD/ltsim_client_glfw" --size 1600x1000 \
        --server "http://127.0.0.1:$PORT" --script "$2"
}

run "new job + schematic hover" \
    "wait:connected; open:$FIX/rc2.asc; wait:schematic; save:V(out); hover:20,80; sleep:0.5;
     screenshot:$OUT/1_new_job_schematic.png; quit"

run "sweep, waveforms, sweep plot" \
    "wait:connected; open:$FIX/rc2.asc; wait:schematic; sweep:R=500,1k,2k,4k;
     meas:.meas tran vpk MAX V(out); submit; wait:jobdone; select-runs:all; probe:V(out); probe:V(n001);
     wait:traces; mode:job; wait:schematic; hover:-56,70; sleep:0.5; screenshot:$OUT/2_sweep_waveforms.png;
     focus:Sweep Plot; sleep:0.3; screenshot:$OUT/3_sweep_plot.png; quit"

ls -l "$OUT"
