#!/bin/sh
# Builds the client core with g++ and tests it against the real Python server + fake LTspice.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
TMP=$(mktemp -d)
trap 'kill $SRV 2>/dev/null; rm -rf "$TMP"' EXIT

${CXX:-g++} -std=c++17 -O1 -Wall -Wextra -o "$TMP/test_core" "$HERE/test_core.cpp" \
    "$HERE"/../src/core/*.cpp -pthread

PORT=18765
python3 "$ROOT/server/ltsim_server.py" --port $PORT --workers 4 --data "$TMP/data" \
    --cmd "python3 $ROOT/tests/fake_ltspice.py" --symdir "$ROOT/tests/fixtures/sym" >"$TMP/server.log" 2>&1 &
SRV=$!
sleep 1
"$TMP/test_core" "http://127.0.0.1:$PORT" "$TMP/scratch" "$ROOT/tests/fixtures"

echo "syntax-checking GUI sources against stub headers..."
for f in "$HERE"/../src/app/*.cpp; do
    ${CXX:-g++} -std=c++17 -fsyntax-only -Wall -Wextra -I"$HERE/stub" "$f"
done
echo "GUI syntax OK"
