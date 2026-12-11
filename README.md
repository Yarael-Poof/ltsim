# ltsim: LTspice simulation server for the local network

Phase 1 of the remote-sim project: **server + command-line client**. The Dear ImGui
client (phase 2) talks to the same HTTP API, documented in `docs/API.md`.

```
ltsim/
  server/ltsim_server.py   HTTP server + entry point
  server/engine.py         job store, priority queue, parallel LTspice workers
  server/netlist.py        netlist editing, sweep expansion
  server/spicefiles.py     .raw / .log readers, SPICE number parsing
  client/ltsim_cli.py      CLI client (standard library only)
  tests/                   test suite + fake_ltspice.py (no LTspice needed)
  docs/API.md              protocol reference
```

## Server (Windows box with LTspice)

Needs Python 3.10+ and numpy (`pip install numpy`).

```
python server\ltsim_server.py --workers 8
```

* LTspice is auto-detected in the usual install folders; otherwise pass
  `--ltspice "C:\path\LTspice.exe"`. On Linux add `--wine`.
* `--workers`: parallel LTspice processes. Start at physical cores − 1.
* `--symdir`: LTspice's `lib\sym` folder for the schematic view. Auto-detected in
  the usual places (`%LOCALAPPDATA%\LTspice\lib\sym`, `Documents\LTspiceXVII\lib\sym`).
  Check the startup line `symbols: ...`.
* `--data`: where jobs are stored (default `.\ltsim_data`). Jobs survive restarts;
  runs that were in flight are marked failed.
* Allow inbound TCP 8765 in Windows Firewall (private networks only).
* Clean up with `ltsim_cli.py cancel JOB --purge`; nothing is auto-deleted yet.

## Client

```
set LTSIM_SERVER=http://simbox:8765

:: one-off run, measure, get CSV
python client\ltsim_cli.py submit amp.asc --save "V(out)" ^
    --meas ".meas tran vpk MAX V(out)" --wait

:: 3 x 16 grid sweep of .params used as {Rload} and {Cc} in the schematic
python client\ltsim_cli.py submit amp.asc --sweep Rload=1k,10k,100k ^
    --sweep "Cc=dec:1p:1n:5" --option method=gear --option reltol=1e-4 ^
    --meas-file meas.txt --wait -o results.csv

python client\ltsim_cli.py list
python client\ltsim_cli.py status JOB
python client\ltsim_cli.py signals JOB 0
python client\ltsim_cli.py traces JOB 0 "V(out)" "I(R1)" -o run0.csv
python client\ltsim_cli.py raw JOB 0 -o run0.raw      :: opens in LTspice's waveform viewer
python client\ltsim_cli.py netlist JOB 3              :: exactly what was simulated
python client\ltsim_cli.py log JOB 3
```

Sweep syntax: `NAME=a,b,c` · `NAME=lin:start:stop:step` · `NAME=dec:start:stop:per_decade`
· `NAME=n:start:stop:count`. `--sweep-mode zip` pairs values instead of
multiplying them out. `--spec job.json` loads a full spec (see API.md); flags merge on top.

**What gets uploaded:** the schematic plus every model/symbol-type file in its folder
(`.asy .lib .sub .inc .mod .txt .pwl …`). `.include`/`.lib` directives pointing at
files elsewhere on your machine are uploaded too, and the directive is rewritten to
the bundled copy. Standard LTspice libraries aren't uploaded; the server's own
install supplies them. Anything else: `--include path`.

## Tests

```
python tests/test_ltsim.py
```

Runs parser/netlist unit tests and a full server+client test against
`fake_ltspice.py`, including parallel execution, a failing run, cancel and purge.

## Not tested against real LTspice yet

Everything was verified against the fake. Things to check on the first real run:

1. `LTspice -netlist amp.asc` produces `amp.net` next to the schematic (`ltsim_cli.py netlist JOB`).
2. A run's .log is parsed. If .meas values show as FAIL while LTspice clearly measured
   them, send me a .log sample; the formats differ a bit between LTspice XVII and 24.
3. That the default-install auto-detect finds your LTspice version.

## Next phases

* **Phase 2: Dear ImGui client.** Done, see `client_imgui/README.md`.
* **Phase 3: schematic view + click-to-probe.** Done: `server/schematic.py`, the
  client's Schematic window, and a GLFW/OpenGL build with scripted screenshots
  (`ci/screenshots.sh`, also run by GitHub Actions together with a Windows MSVC build).
* Later: min/max envelope decimation, auto-cleanup, saving and re-running a job's spec.
