#!/usr/bin/env python3
"""ltsim command-line client (standard library only).

Examples
  set LTSIM_SERVER=http://simbox:8765
  ltsim_cli.py submit amp.asc --save "V(out)" --meas ".meas tran vpk MAX V(out)" \
      --sweep Rload=1k,10k,100k --sweep "Cc=dec:1p:1n:5" --wait -o results.csv
  ltsim_cli.py list
  ltsim_cli.py traces JOB 0 "V(out)" -o vout.csv
"""
from __future__ import annotations

import argparse
import base64
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

PROJECT_EXT = {".asc", ".asy", ".lib", ".sub", ".inc", ".cir", ".net", ".mod", ".txt", ".pwl",
               ".csv", ".wav", ".bead", ".jft", ".dio", ".bjt", ".mos", ".cap", ".ind", ".res"}
MAX_FILE = 64 << 20
INCLUDE_RE = re.compile(r"(?i)^(\s*\.(?:inc|include|lib)\s+)(\"[^\"]+\"|\S+)(.*)$")


# --------------------------------------------------------------------------- http
class Client:
    def __init__(self, base: str):
        self.base = base.rstrip("/")

    def _req(self, method, path, body=None, raw=False):
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(self.base + path, data=data, method=method,
                                     headers={"Content-Type": "application/json"} if data else {})
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                payload = r.read()
        except urllib.error.HTTPError as e:
            msg = e.read().decode(errors="replace")
            try:
                msg = json.loads(msg).get("error", msg)
            except ValueError:
                pass
            sys.exit(f"server error {e.code}: {msg}")
        except urllib.error.URLError as e:
            sys.exit(f"cannot reach {self.base}: {e.reason}")
        return payload if raw else json.loads(payload)

    def get(self, path, raw=False):
        return self._req("GET", path, raw=raw)

    def post(self, path, body):
        return self._req("POST", path, body)

    def delete(self, path):
        return self._req("DELETE", path)


# ------------------------------------------------------------------ project files
def _decode(data: bytes):
    if data.startswith(b"\xff\xfe"):
        return data[2:].decode("utf-16-le"), "utf-16-le-bom"
    if len(data) > 1 and data[0] and data[1] == 0:
        return data.decode("utf-16-le"), "utf-16-le"
    try:
        return data.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        return data.decode("latin-1"), "latin-1"


def _encode(text, enc):
    return (b"\xff\xfe" + text.encode("utf-16-le")) if enc == "utf-16-le-bom" else text.encode(enc)


def collect_project(main: Path, extra: list[Path]) -> tuple[str, dict[str, bytes]]:
    """Gather the schematic, its folder's model/symbol files, and any .include'd files
    that live elsewhere (those are uploaded flat and the directive is rewritten)."""
    main = main.resolve()
    root = main.parent
    files: dict[str, bytes] = {}
    for p in root.iterdir():
        if p.is_file() and p.suffix.lower() in PROJECT_EXT and p.stat().st_size <= MAX_FILE:
            if p.suffix.lower() == ".net" and p.with_suffix(".asc").exists():
                continue  # stale netlist of a schematic
            files[p.name] = p.read_bytes()
    for p in extra:
        files[p.name] = p.read_bytes()

    # rewrite .include/.lib paths that point outside the project folder
    def fix(text: str) -> str:
        out = []
        for line in text.split("\n"):
            if line.startswith("TEXT ") and "!" in line:
                head, _, body = line.partition("!")
                parts = body.split("\\n")
                for i, d in enumerate(parts):
                    m = INCLUDE_RE.match(d)
                    if not m:
                        continue
                    ref = m.group(2).strip('"')
                    cand = Path(ref) if Path(ref).is_absolute() else root / ref
                    if cand.is_file() and cand.parent.resolve() != root:
                        files.setdefault(cand.name, cand.read_bytes())
                        parts[i] = f"{m.group(1)}{cand.name}{m.group(3)}"
                        print(f"  bundling {cand} -> {cand.name}")
                line = head + "!" + "\\n".join(parts)
            out.append(line)
        return "\n".join(out)

    if main.suffix.lower() == ".asc":
        text, enc = _decode(files[main.name])
        files[main.name] = _encode(fix(text), enc)
    else:
        files.setdefault(main.name, main.read_bytes())
    return main.name, files


# ---------------------------------------------------------------------- sweeps
def parse_sweep(s: str):
    """Rload=1k,10k | Rload=lin:1k:10k:1k | Rload=dec:1k:1meg:10 | Rload=n:0:1:11"""
    name, _, val = s.partition("=")
    if not val:
        sys.exit(f"bad --sweep {s!r}")
    if ":" in val:
        kind, *a = val.split(":")
        if kind == "lin" and len(a) == 3:
            return name, {"start": a[0], "stop": a[1], "step": a[2]}
        if kind == "dec" and len(a) == 3:
            return name, {"start": a[0], "stop": a[1], "per_decade": a[2]}
        if kind == "n" and len(a) == 3:
            return name, {"start": a[0], "stop": a[1], "n": int(a[2])}
        sys.exit(f"bad --sweep {s!r}")
    return name, val.split(",")


def kv(items):
    out = {}
    for it in items or []:
        k, _, v = it.partition("=")
        out[k.strip()] = True if v == "" else v.strip()
    return out


# -------------------------------------------------------------------- commands
def cmd_submit(c: Client, a):
    spec = json.loads(Path(a.spec).read_text()) if a.spec else {}
    if a.analysis:
        spec["analysis"] = a.analysis
    if a.save:
        spec["save"] = spec.get("save", []) + a.save
    meas = list(a.meas or [])
    for mf in a.meas_file or []:
        meas += [l for l in Path(mf).read_text().splitlines() if l.strip() and not l.startswith("*")]
    if meas:
        spec["meas"] = spec.get("meas", []) + meas
    if a.param:
        spec.setdefault("params", {}).update(kv(a.param))
    if a.value:
        spec.setdefault("values", {}).update(kv(a.value))
    if a.option:
        spec.setdefault("options", {}).update(kv(a.option))
    if a.directive:
        spec["directives"] = spec.get("directives", []) + a.directive
    if a.sweep:
        sw = spec.setdefault("sweep", {"mode": a.sweep_mode, "vars": {}})
        sw["mode"] = a.sweep_mode
        for s in a.sweep:
            k, v = parse_sweep(s)
            sw.setdefault("vars", {})[k] = v
    if a.keep_step:
        spec["strip_step"] = False
    if a.timeout:
        spec["timeout_s"] = a.timeout

    main, files = collect_project(Path(a.schematic), [Path(p) for p in a.include or []])
    total = sum(len(b) for b in files.values())
    print(f"uploading {len(files)} files ({total / 1024:.0f} kB)")
    payload = {"name": a.name or Path(main).stem, "main": main, "priority": a.priority,
               "files": {k: base64.b64encode(v).decode() for k, v in files.items()}, "spec": spec}
    jid = c.post("/api/jobs", payload)["id"]
    print(f"job {jid}")
    if a.wait:
        cmd_wait(c, argparse.Namespace(job=jid, out=a.out))


def _progress(j):
    n = j["n_runs"]
    cnt = j["counts"]
    done = cnt.get("done", 0) + cnt.get("failed", 0) + cnt.get("cancelled", 0)
    bar = "#" * int(30 * done / n) if n else ""
    return (f"[{bar:<30}] {done}/{n}  running {cnt.get('running', 0)}  "
            f"failed {cnt.get('failed', 0)}  ({j['state']})")


def cmd_wait(c: Client, a):
    rev = -1
    while True:
        r = c.get(f"/api/jobs?since={rev}&wait=10")
        rev = r["rev"]
        j = next((x for x in r["jobs"] if x["id"] == a.job), None)
        if j is None:
            sys.exit("job disappeared")
        print("\r" + _progress(j), end="", flush=True)
        if j["state"] in ("done", "failed", "partial", "cancelled"):
            print()
            break
    d = c.get(f"/api/jobs/{a.job}")
    if d["error"]:
        print("job error:", d["error"])
    for r in d["runs"]:
        if r["status"] == "failed":
            print(f"  run {r['index']} {r['params']}: {r['message']}")
    if getattr(a, "out", None):
        Path(a.out).write_bytes(c.get(f"/api/jobs/{a.job}/results.csv", raw=True))
        print(f"results -> {a.out}")
    elif d["meas_names"]:
        sys.stdout.write(c.get(f"/api/jobs/{a.job}/results.csv", raw=True).decode())


def cmd_list(c: Client, a):
    for j in c.get("/api/jobs")["jobs"]:
        print(f"{j['id']}  {j['name']:<24} {j['state']:<10} {_progress(j)}")


def cmd_status(c: Client, a):
    d = c.get(f"/api/jobs/{a.job}")
    print(json.dumps(d, indent=1) if a.json else _progress(d))
    if not a.json:
        for r in d["runs"]:
            dt = (r["finished"] - r["started"]) if r["finished"] and r["started"] else 0
            ms = ", ".join(f"{k}={v['value'] if v['value'] is not None else v['text'] or 'FAIL'}"
                           for k, v in r["meas"].items())
            print(f"  {r['index']:>4} {r['status']:<9} {dt:6.1f}s {r['params']} {ms} {r['message']}")


def cmd_cancel(c: Client, a):
    c.delete(f"/api/jobs/{a.job}" + ("?purge=1" if a.purge else ""))
    print("ok")


def cmd_results(c: Client, a):
    data = c.get(f"/api/jobs/{a.job}/results.csv", raw=True)
    if a.out:
        Path(a.out).write_bytes(data)
    else:
        sys.stdout.write(data.decode())


def cmd_log(c: Client, a):
    sys.stdout.write(c.get(f"/api/jobs/{a.job}/runs/{a.run}/log", raw=True).decode())


def cmd_netlist(c: Client, a):
    path = f"/api/jobs/{a.job}/runs/{a.run}/net" if a.run is not None else f"/api/jobs/{a.job}/netlist"
    sys.stdout.write(c.get(path, raw=True).decode())


def cmd_raw(c: Client, a):
    out = a.out or f"{a.job}_run{a.run}.raw"
    Path(out).write_bytes(c.get(f"/api/jobs/{a.job}/runs/{a.run}/raw", raw=True))
    print(f"-> {out}")


def cmd_signals(c: Client, a):
    s = c.get(f"/api/jobs/{a.job}/runs/{a.run}/signals")
    print(f"{s['plot']}  axis={s['axis']}  points={s['n_points']}")
    for sig in s["signals"]:
        print(f"  {sig['name']:<20} {sig['type']}")


def cmd_traces(c: Client, a):
    q = urllib.parse.urlencode({"names": ";".join(a.names), "max_points": a.max_points})
    t = c.get(f"/api/jobs/{a.job}/runs/{a.run}/traces?{q}")
    cols, data = [t["axis"]], [t["x"]]
    for n, y in t["traces"].items():
        if t["complex"]:
            cols += [f"{n}.re", f"{n}.im"]
            data += [y["re"], y["im"]]
        else:
            cols.append(n)
            data.append(y)
    lines = [",".join(cols)] + [",".join("" if v is None else repr(v) for v in row) for row in zip(*data)]
    text = "\n".join(lines) + "\n"
    if a.out:
        Path(a.out).write_text(text)
        print(f"{len(lines) - 1} points -> {a.out}")
    else:
        sys.stdout.write(text)


def main():
    ap = argparse.ArgumentParser(description="ltsim client")
    ap.add_argument("--server", default=os.environ.get("LTSIM_SERVER", "http://localhost:8765"))
    sub = ap.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("submit", help="upload a schematic/netlist and queue it")
    s.add_argument("schematic")
    s.add_argument("--name")
    s.add_argument("--spec", help="JSON job spec file (CLI flags are merged on top)")
    s.add_argument("--analysis", help='replace analysis, e.g. ".tran 0 10m 0 1u"')
    s.add_argument("--save", action="append", help='signal to save, e.g. "V(out)" (repeatable)')
    s.add_argument("--meas", action="append", help="a .meas line (repeatable)")
    s.add_argument("--meas-file", action="append", help="file with .meas lines")
    s.add_argument("--param", action="append", help="NAME=VALUE .param override")
    s.add_argument("--value", action="append", help="R1=10k component value override")
    s.add_argument("--option", action="append", help="reltol=1e-4, method=gear, ...")
    s.add_argument("--directive", action="append", help="any extra SPICE line")
    s.add_argument("--sweep", action="append",
                   help="NAME=a,b,c | NAME=lin:start:stop:step | NAME=dec:start:stop:per_dec | NAME=n:start:stop:N")
    s.add_argument("--sweep-mode", choices=["grid", "zip"], default="grid")
    s.add_argument("--keep-step", action="store_true", help="keep the schematic's own .step lines")
    s.add_argument("--include", action="append", help="extra file to upload")
    s.add_argument("--priority", type=int, default=0)
    s.add_argument("--timeout", type=float, help="per-run timeout, seconds")
    s.add_argument("--wait", action="store_true")
    s.add_argument("-o", "--out", help="with --wait: write results CSV here")
    s.set_defaults(fn=cmd_submit)

    for name, fn, hlp in [("wait", cmd_wait, "wait for a job"), ("results", cmd_results, "measurement CSV")]:
        p = sub.add_parser(name, help=hlp)
        p.add_argument("job")
        p.add_argument("-o", "--out")
        p.set_defaults(fn=fn)
    p = sub.add_parser("list", help="list jobs")
    p.set_defaults(fn=cmd_list)
    p = sub.add_parser("status", help="job detail")
    p.add_argument("job")
    p.add_argument("--json", action="store_true")
    p.set_defaults(fn=cmd_status)
    p = sub.add_parser("cancel", help="cancel (and optionally delete) a job")
    p.add_argument("job")
    p.add_argument("--purge", action="store_true")
    p.set_defaults(fn=cmd_cancel)
    p = sub.add_parser("netlist", help="show base netlist, or a run's netlist")
    p.add_argument("job")
    p.add_argument("run", nargs="?", type=int)
    p.set_defaults(fn=cmd_netlist)
    for name, fn in [("log", cmd_log), ("signals", cmd_signals)]:
        p = sub.add_parser(name)
        p.add_argument("job")
        p.add_argument("run", type=int)
        p.set_defaults(fn=fn)
    p = sub.add_parser("raw", help="download .raw file")
    p.add_argument("job")
    p.add_argument("run", type=int)
    p.add_argument("-o", "--out")
    p.set_defaults(fn=cmd_raw)
    p = sub.add_parser("traces", help="export traces as CSV")
    p.add_argument("job")
    p.add_argument("run", type=int)
    p.add_argument("names", nargs="*")
    p.add_argument("--max-points", type=int, default=0)
    p.add_argument("-o", "--out")
    p.set_defaults(fn=cmd_traces)

    a = ap.parse_args()
    a.fn(Client(a.server), a)


if __name__ == "__main__":
    main()
