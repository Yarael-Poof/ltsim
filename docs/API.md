# ltsim HTTP API (v0.2)

Plain HTTP + JSON on the LAN, default port **8765**. No auth (LAN only). Everything
the ImGui client needs goes through these endpoints.

## Job lifecycle

```
POST /api/jobs ──► preparing ──► queued ──► running ──► done | partial | failed
                    (netlist,      (runs        (≥1 run       partial = some runs failed
                     sweep          waiting)     executing)
                     expansion)                 cancelled at any time via DELETE
```

Each job = one schematic + one spec. A sweep expands into N **runs**; each run is
one `LTspice -b run_NNNNN.net` process. Runs from all jobs share one worker pool,
ordered by job `priority` (higher first), then submission order.

## Endpoints

| Method | Path | Returns |
|---|---|---|
| GET | `/api/health` | `{version, workers, ltspice, ltspice_found, rev}` |
| GET | `/api/jobs[?since=REV&wait=S]` | `{rev, jobs:[summary]}` — long-poll: blocks up to S s (max 30) until `rev > REV` |
| POST | `/api/jobs` | `{id}` (201). Body below |
| GET | `/api/jobs/{id}` | full job: summary + `spec`, `meas_names`, `runs[]` |
| DELETE | `/api/jobs/{id}[?purge=1]` | cancel; `purge` also deletes files |
| GET | `/api/jobs/{id}/netlist` | base netlist text (from `-netlist`, before edits) |
| GET | `/api/jobs/{id}/results.csv` | `run,status,<params…>,<meas…>,message` |
| GET | `/api/jobs/{id}/runs/{n}/net` | the exact netlist simulated |
| GET | `/api/jobs/{id}/runs/{n}/log` | LTspice .log text |
| GET | `/api/jobs/{id}/runs/{n}/raw` | the .raw file (binary) |
| GET | `/api/jobs/{id}/runs/{n}/signals` | `{plot, axis, complex, n_points, steps, signals:[{name,type}]}` |
| GET | `/api/jobs/{id}/runs/{n}/traces?names=A;B&max_points=N` | `{axis, complex, x:[], traces:{name: [..] or {re,im}}, decimation}` |
| POST | `/api/schematic` | schematic geometry + nets for an uploaded `.asc` (body: `{main, files}`; nothing is queued) |
| GET | `/api/jobs/{id}/schematic` | same, for a submitted job's `.asc` |

Trace names are separated by `;` because names like `V(a,b)` contain commas.
Non-finite numbers come back as `null`. `max_points` currently decimates by
stride (min/max envelope decimation is a planned improvement).

**Polling pattern for a UI:** keep one `GET /api/jobs?since=<last rev>&wait=10`
outstanding; when it returns with a new `rev`, refetch details of the job(s) whose
`rev` changed.

## POST /api/jobs body

```json
{
  "name": "amp_load_sweep",
  "main": "amp.asc",
  "priority": 0,
  "files": { "amp.asc": "<base64>", "opamp.lib": "<base64>", "sub/x.asy": "<base64>" },
  "spec": { ... }
}
```

`files` keys are relative paths (no `..`, no absolute). `main` may be `.asc`
(server netlists it with `LTspice -netlist`) or `.net`/`.cir`.

## Spec

All fields optional.

```json
{
  "analysis": ".tran 0 10m 0 1u",
  "options":  { "reltol": "1e-4", "abstol": "1e-12", "method": "gear", "plotwinsize": 0, "noopiter": true },
  "save":     ["V(out)", "I(R1)"],
  "meas":     [".meas tran vpk MAX V(out)", ".meas tran trise TRIG V(out) VAL=0.1 RISE=1 TARG V(out) VAL=0.9 RISE=1"],
  "params":   { "Vin": "12" },
  "values":   { "R1": "10k", "V1": "PULSE(0 5 0 1n 1n 5u 10u)" },
  "directives": [".ic V(out)=0"],
  "sweep":    { "mode": "grid", "vars": {
                  "Rload": ["1k", "10k", "100k"],
                  "Cc":    { "start": "1p", "stop": "1n", "per_decade": 5 },
                  "Vin":   { "start": 10, "stop": 14, "step": 1 },
                  "k":     { "start": 0, "stop": 1, "n": 11 } } },
  "strip_step": true,
  "timeout_s": 600
}
```

| Field | Effect on each run's netlist |
|---|---|
| `analysis` | existing `.tran/.ac/.dc/.op/.noise/.tf` lines commented out, this one added |
| `options` | one `.options` line; `true` → bare flag, `false`/`null` → omitted |
| `save` | `.save …`. Signals referenced by any `.meas` are added automatically (LTspice measures from saved data only) |
| `meas` | appended verbatim; names parsed from `.meas [type] NAME …` |
| `params` + sweep point | existing `.param` assignments rewritten in place; unknown names get a new `.param` |
| `values` | replaces everything after the 2 nodes on R/C/L/V/I lines |
| `sweep.mode` | `grid` = cartesian product (max 20 000 runs); `zip` = element-wise |
| `strip_step` | comment out the schematic's own `.step` lines (default: true when sweeping) |

Values are SPICE strings (`10k`, `1meg`, `4.7u`). Swept parameters must be used
in the schematic as `{Name}`.

## Run object

```json
{ "index": 3, "params": {"Rload": "10k"}, "status": "done",
  "started": 1733870000.1, "finished": 1733870002.4, "returncode": 0,
  "meas": { "vpk": {"value": 4.98, "text": "4.98 FROM 0 TO 0.01", "failed": false} },
  "errors": [], "warnings": ["WARNING: Less than two connections to node N003."],
  "has_raw": true, "message": "" }
```

`value` is `null` when LTspice printed a non-scalar result (AC meas like
`(20dB,-45°)`); the text is always in `text`.

## Schematic

Used by the client's schematic view and click-to-probe. The server parses the
`.asc`, resolves each symbol's `.asy` (project folder first, then the LTspice
`lib/sym` folders, see `--symdir`) and returns geometry already rotated and placed,
in LTspice units (y points down). It also runs `LTspice -netlist`. Each netlist
instance line lists its nodes in the symbol's `SpiceOrder`, so every drawn pin,
and with it every wire, gets the node name LTspice uses in the `.raw`
(`N001` → `V(n001)`).

```json
{
  "bbox": [x0, y0, x1, y1],
  "wires":  [{"pts": [x1, y1, x2, y2], "net": 2}],
  "nets":   [{"name": "N001", "signal": "V(n001)", "ground": false}],
  "flags":  [{"x": 0, "y": 0, "name": "out", "net": 3, "ground": false}],
  "junctions": [[64, 80]],
  "symbols": [{
     "inst": "R1", "value": "{R}", "symbol": "res", "missing": false,
     "lines": [[x1, y1, x2, y2]], "rects": [[x0, y0, x1, y1]], "circles": [[x0, y0, x1, y1]],
     "arcs": [[bx0, by0, bx1, by1, sx, sy, ex, ey]],
     "texts": [{"x": -56, "y": 64, "align": "Bottom", "size": 2, "text": "R1", "attr": "InstName"}],
     "pins": [{"x": -16, "y": 80, "name": "A", "order": 1, "net": 2, "current": "I(R1)"}],
     "current": "I(R1)"}],
  "texts": [{"x": -160, "y": 200, "align": "Left", "size": 2, "text": ".tran 5m", "directive": true}],
  "warnings": ["symbol not found: mystery (U9)"],
  "has_netlist": true
}
```

* `signal` is `null` for ground and for nets whose name couldn't be determined.
* `current`: `I(name)` for two-terminal parts; for transistors each pin carries
  `Ic/Ib/Ie(Q1)` or `Id/Ig/Is(M1)`; for subcircuits `Ix(XU1:PIN)`.
* Text `align` is already adjusted for the symbol's rotation; draw it horizontally
  (`Left` = text starts at the point, `Bottom` = text sits above it, …).
* Arcs run counter-clockwise on screen from the start point to the end point.
* Not handled yet: hierarchical sheets, bus wires, `IOPIN`.
