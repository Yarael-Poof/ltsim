# ltsim client (Dear ImGui)

Native Windows client for the ltsim server: a single `.exe`, no installer and
no runtime DLLs.

## Build (Windows)

Needs Visual Studio 2022 (with the "Desktop development with C++" workload),
CMake 3.20+ and git. Dear ImGui (docking branch) and ImPlot are downloaded
automatically.

```
cd client_imgui
cmake -B build
cmake --build build --config Release
build\Release\ltsim_client.exe
```

Or open the folder in Visual Studio ("Open a local folder") and build `ltsim_client`.

The CMake file tracks the latest `docking` ImGui and `master` ImPlot. Once it
builds, pin them so future builds don't break:
`cmake -B build -DLTSIM_IMGUI_TAG=<commit> -DLTSIM_IMPLOT_TAG=<commit>`
(the commits are in `build/_deps/*-src`, run `git rev-parse HEAD` there).

## Using it

* **Server** box (top right): `simbox:8765` or `http://192.168.1.20:8765`. Hover
  "online" to see the worker count and the server's LTspice path.
* **New Job**: drop an `.asc` on the window (or Ctrl+O). It lists every file that
  will be uploaded, including `.include`d models from elsewhere.
  * *Analysis*: keep the schematic's command or build a new one.
  * *Solver*: tick the `.options` to set (method, reltol, abstol, gmin, …).
  * *Signals*: what to `.save`. Empty means everything. Once a run has finished,
    its signals appear as quick-pick buttons.
  * *Measure*: `.meas` builder (MAX/MIN/AVG/RMS/PP/INTEG, FIND…AT, FIND…WHEN,
    TRIG/TARG) or paste your own lines.
  * *Params*: `.param` overrides and component values (`R1` → `10k`).
  * *Sweep*: list, linear, log or count ranges; grid or zip. The run count is shown live.
  * *Advanced*: keep/remove the schematic's `.step`, timeout, extra SPICE lines,
    and the spec as JSON (same format as `ltsim_cli.py --spec`).
  * File > Save/Load job spec stores these settings. The editor also remembers
    them between sessions.
* **Queue**: every job on the server, with live progress. Right-click to cancel,
  delete, show the netlist, or copy the job's settings back into New Job.
* **Results**: one row per run, with parameters and `.meas` values. Click a
  column header to sort. Ctrl/Shift-click selects several runs. Right-click a run
  for its log, netlist or `.raw` download.
* **Waveforms**: tick signals on the left. Several selected runs overlay, labelled
  by their parameters. Currents go on a second Y axis. AC results show as
  magnitude (dB) and phase. A schematic's own `.step` shows each step.
  Scroll to zoom, right-drag to box-zoom, double-click to fit.
* **Schematic**: the schematic as LTspice draws it. Hover a wire to highlight the
  whole net, hover a part for its current. Click to probe:
  * mode *New job*: adds `V(net)` / `I(part)` to the job's `.save` list
    (orange = already saved);
  * mode *Selected job*: plots it in Waveforms for the selected runs.

  Mouse wheel zooms, right/middle-drag pans, double-click or Fit re-centres.
  Opening a schematic switches to *New job*, selecting a job switches to *Selected job*.
  The server netlists the schematic to learn LTspice's node names (`N001` …), so it
  must be online.
* **Sweep Plot**: any `.meas` against any swept parameter, one line per
  combination of the other parameters, with optional log axes.

Settings and the window layout are kept in `%APPDATA%\ltsim\`.
File > Reset layout restores the default arrangement.

## Linux build, scripting and screenshots

The same UI also builds with GLFW + OpenGL (`ltsim_client_glfw`, built automatically
on non-Windows when `libglfw3-dev` is installed). With `--script` it drives itself,
which is how screenshots and smoke tests are made:

```
./ltsim_client_glfw --server http://127.0.0.1:8765 --script \
  "wait:connected; open:rc2.asc; wait:schematic; hover:20,80; screenshot:shot.png; quit"
```

The commands are listed at the top of `src/app/automation.cpp`. `ci/screenshots.sh`
builds everything, starts the server with the fake LTspice and captures the standard
screenshots under Xvfb. GitHub Actions (`.github/workflows/ci.yml`) runs all tests,
the screenshots, and a Windows MSVC build, and uploads both as artifacts.

## Code layout

```
src/core/      portable, no GUI: json, http (Winsock/BSD sockets), api, spec, project, schematic, png, util
src/app/       App state + background threads (app.cpp), windows (ui_*.cpp), file dialogs
src/main_win32.cpp   Win32 + DirectX 11 host, DPI scaling, drag-and-drop
src/main_glfw.cpp    GLFW + OpenGL 3 host (Linux/macOS), --script, PNG screenshots
tests/         core tests against the real Python server; stub headers for syntax checks
```

Network calls never run on the UI thread. A detached poller long-polls
`/api/jobs`, and other requests run on short-lived threads. Results come back to
the UI thread through a queue, so the window never stalls on a slow or offline
server.

## Tests

Linux/WSL, needs g++ and python3 + numpy:

```
sh tests/run_tests.sh
```

This builds the core, starts the real server with `fake_ltspice.py`, and runs
the JSON, encoding, spec, project-bundling, API and schematic hit-testing tests (88 checks). The GUI
files are syntax-checked against `tests/stub/` headers, which mirror the ImGui
and ImPlot functions used.
