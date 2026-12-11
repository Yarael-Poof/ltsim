#!/usr/bin/env python3
"""ltsim server: runs LTspice simulations for clients on the local network.

    python ltsim_server.py --workers 8 --port 8765

Only needs Python 3.10+ and numpy. See docs/API.md for the HTTP protocol.
"""
from __future__ import annotations

import argparse
import csv
import io
import json
import math
import os
import re
import shutil
import sys
import threading
from collections import OrderedDict
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse, parse_qs

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np  # noqa: E402

from engine import Engine  # noqa: E402
from schematic import default_sym_dirs  # noqa: E402
from spicefiles import RawFile, read_text  # noqa: E402

VERSION = "0.2.0"
MAX_BODY = 1 << 30  # 1 GiB upload cap

DEFAULT_LTSPICE = [
    r"C:\Program Files\ADI\LTspice\LTspice.exe",
    r"C:\Program Files\LTC\LTspiceXVII\XVIIx64.exe",
    os.path.expandvars(r"%LOCALAPPDATA%\Programs\ADI\LTspice\LTspice.exe"),
    "/Applications/LTspice.app/Contents/MacOS/LTspice",
]


class RawCache:
    """Keep a few parsed .raw files around; clients fetch several traces in a row."""

    def __init__(self, size=6):
        self.size, self.d, self.lock = size, OrderedDict(), threading.Lock()

    def get(self, path: Path) -> RawFile:
        key = (str(path), path.stat().st_mtime_ns)
        with self.lock:
            if key in self.d:
                self.d.move_to_end(key)
                return self.d[key]
        rf = RawFile(path)
        with self.lock:
            self.d[key] = rf
            while len(self.d) > self.size:
                self.d.popitem(last=False)
        return rf


def _clean(a: np.ndarray) -> list:
    return [None if not math.isfinite(x) else float(x) for x in a.tolist()]


def make_handler(engine: Engine, raw_cache: RawCache):
    routes = []

    def route(method, pattern):
        def deco(fn):
            routes.append((method, re.compile("^" + pattern + "$"), fn))
            return fn
        return deco

    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        server_version = f"ltsim/{VERSION}"

        def log_message(self, fmt, *args):  # quieter log
            if os.environ.get("LTSIM_VERBOSE"):
                super().log_message(fmt, *args)

        # -- response helpers ------------------------------------------------
        def send_json(self, obj, code=200):
            body = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()
            self.wfile.write(body)

        def send_text(self, text: str, ctype="text/plain; charset=utf-8", code=200):
            body = text.encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def send_file(self, path: Path, name: str):
            if not path.exists():
                return self.send_json({"error": "file not found"}, 404)
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(path.stat().st_size))
            self.send_header("Content-Disposition", f'attachment; filename="{name}"')
            self.end_headers()
            with open(path, "rb") as f:
                shutil.copyfileobj(f, self.wfile, 1 << 20)

        def read_json(self):
            n = int(self.headers.get("Content-Length") or 0)
            if n > MAX_BODY:
                raise ValueError("request too large")
            return json.loads(self.rfile.read(n) or b"{}")

        # -- dispatch --------------------------------------------------------
        def _dispatch(self, method):
            u = urlparse(self.path)
            q = {k: v[-1] for k, v in parse_qs(u.query).items()}
            for m, rx, fn in routes:
                if m != method:
                    continue
                mt = rx.match(u.path)
                if mt:
                    try:
                        return fn(self, q, *mt.groups())
                    except KeyError as e:
                        return self.send_json({"error": f"not found: {e}"}, 404)
                    except IndexError:
                        return self.send_json({"error": "run index out of range"}, 404)
                    except (ValueError, json.JSONDecodeError) as e:
                        return self.send_json({"error": str(e)}, 400)
                    except (BrokenPipeError, ConnectionResetError):
                        return
                    except Exception as e:  # noqa: BLE001
                        return self.send_json({"error": repr(e)}, 500)
            self.send_json({"error": "no such endpoint"}, 404)

        def do_GET(self):
            self._dispatch("GET")

        def do_POST(self):
            self._dispatch("POST")

        def do_DELETE(self):
            self._dispatch("DELETE")

    # ------------------------------------------------------------------ routes
    @route("GET", r"/api/health")
    def health(h, q):
        exe = engine.cmd[-1]
        ok = Path(exe).exists() or shutil.which(exe) is not None
        h.send_json({"version": VERSION, "workers": engine.workers, "ltspice": engine.cmd,
                     "ltspice_found": ok, "rev": engine.rev,
                     "symbol_dirs": [str(p) for p in engine.sym_dirs]})

    @route("GET", r"/api/jobs")
    def list_jobs(h, q):
        since = int(q.get("since", -1))
        wait = min(float(q.get("wait", 0)), 30)
        rev = engine.wait_change(since, wait) if since >= 0 and wait > 0 else engine.rev
        h.send_json({"rev": rev, "jobs": engine.list()})

    @route("POST", r"/api/jobs")
    def submit(h, q):
        job = engine.submit(h.read_json())
        h.send_json({"id": job.id}, 201)

    @route("GET", r"/api/jobs/(\w+)")
    def job_detail(h, q, jid):
        h.send_json(engine.get(jid).detail())

    @route("DELETE", r"/api/jobs/(\w+)")
    def job_cancel(h, q, jid):
        engine.cancel(jid, purge=q.get("purge") in ("1", "true", "yes"))
        h.send_json({"ok": True})

    @route("GET", r"/api/jobs/(\w+)/netlist")
    def job_netlist(h, q, jid):
        h.send_text(read_text(engine.base_netlist_path(jid))[0])

    @route("GET", r"/api/jobs/(\w+)/results\.csv")
    def job_csv(h, q, jid):
        job = engine.get(jid)
        pnames = sorted({k for r in job.runs for k in r.params})
        buf = io.StringIO()
        w = csv.writer(buf, lineterminator="\n")
        w.writerow(["run", "status"] + pnames + job.meas_names + ["message"])
        for r in job.runs:
            row = [r.index, r.status] + [r.params.get(p, "") for p in pnames]
            for m in job.meas_names:
                v = r.meas.get(m) or {}
                row.append(v.get("value") if v.get("value") is not None else v.get("text", ""))
            w.writerow(row + [r.message])
        h.send_text(buf.getvalue(), "text/csv; charset=utf-8")

    @route("POST", r"/api/schematic")
    def schematic_upload(h, q):
        h.send_json(engine.schematic_for_upload(h.read_json()))

    @route("GET", r"/api/jobs/(\w+)/schematic")
    def job_schematic(h, q, jid):
        h.send_json(engine.job_schematic(jid))

    @route("GET", r"/api/jobs/(\w+)/runs/(\d+)/log")
    def run_log(h, q, jid, idx):
        p = engine.run_file(jid, int(idx), ".log")
        h.send_text(read_text(p)[0] if p.exists() else "")

    @route("GET", r"/api/jobs/(\w+)/runs/(\d+)/net")
    def run_net(h, q, jid, idx):
        h.send_text(read_text(engine.run_file(jid, int(idx), ".net"))[0])

    @route("GET", r"/api/jobs/(\w+)/runs/(\d+)/raw")
    def run_raw(h, q, jid, idx):
        p = engine.run_file(jid, int(idx), ".raw")
        h.send_file(p, f"{engine.get(jid).name}_{p.name}")

    @route("GET", r"/api/jobs/(\w+)/runs/(\d+)/signals")
    def run_signals(h, q, jid, idx):
        rf = raw_cache.get(engine.run_file(jid, int(idx), ".raw"))
        h.send_json({"plot": rf.plotname, "axis": rf.axis_name, "complex": rf.is_complex,
                     "n_points": rf.n_points, "steps": [int(s) for s in rf.steps],
                     "signals": [{"name": n, "type": t} for n, t in rf.variables[1:]]})

    @route("GET", r"/api/jobs/(\w+)/runs/(\d+)/traces")
    def run_traces(h, q, jid, idx):
        rf = raw_cache.get(engine.run_file(jid, int(idx), ".raw"))
        names = [n for n in q.get("names", "").split(";") if n.strip()] or rf.names[1:]
        maxp = int(q.get("max_points", 0) or 0)
        sl = slice(None)
        if maxp and rf.n_points > maxp:
            sl = slice(None, None, math.ceil(rf.n_points / maxp))
        x = rf.axis[sl]
        out = {"axis": rf.axis_name, "complex": rf.is_complex, "n_points": rf.n_points,
               "decimation": sl.step or 1, "x": _clean(x.real), "traces": {}}
        for n in names:
            y = rf.get(n)[sl]
            out["traces"][rf.variables[rf.index_of(n)][0]] = (
                {"re": _clean(y.real), "im": _clean(y.imag)} if rf.is_complex else _clean(y))
        h.send_json(out)

    return H


def find_ltspice() -> str | None:
    for p in DEFAULT_LTSPICE:
        if p and Path(p).exists():
            return p
    return shutil.which("LTspice") or shutil.which("LTspice.exe")


def main():
    ap = argparse.ArgumentParser(description="LTspice simulation server")
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--data", default=str(Path.cwd() / "ltsim_data"), help="job storage folder")
    ap.add_argument("--ltspice", help="path to LTspice.exe (auto-detected on Windows)")
    ap.add_argument("--wine", action="store_true", help="run LTspice through wine")
    ap.add_argument("--cmd", help="full launcher command, e.g. 'python fake_ltspice.py' (testing)")
    ap.add_argument("--timeout", type=float, default=3600, help="default per-run timeout, s")
    ap.add_argument("--symdir", action="append",
                    help="LTspice symbol folder (lib/sym); repeatable. Auto-detected if omitted")
    a = ap.parse_args()

    if a.cmd:
        cmd = a.cmd.split()
    else:
        exe = a.ltspice or find_ltspice()
        if not exe:
            sys.exit("LTspice not found; pass --ltspice PATH")
        cmd = (["wine"] if a.wine else []) + [exe]
    # runs execute inside each job's folder, so make any relative paths absolute
    cmd = [str(Path(t).resolve()) if Path(t).exists() else t for t in cmd]

    sym_dirs = [Path(p) for p in a.symdir] if a.symdir else default_sym_dirs()
    if not sym_dirs:
        print("warning: no LTspice symbol folder found; schematic view will show boxes. Use --symdir")
    engine = Engine(cmd, a.data, a.workers, a.timeout, sym_dirs)
    srv = ThreadingHTTPServer((a.host, a.port), make_handler(engine, RawCache()))
    srv.daemon_threads = True
    print(f"ltsim {VERSION}: {a.workers} workers, LTspice = {' '.join(cmd)}")
    print(f"symbols: {', '.join(map(str, sym_dirs)) or '(none)'}")
    print(f"listening on http://{a.host}:{a.port}  data: {engine.data}")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("bye")


if __name__ == "__main__":
    main()
