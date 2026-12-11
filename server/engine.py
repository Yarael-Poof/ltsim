"""Job store, priority queue and worker pool that drives LTspice in batch mode."""
from __future__ import annotations

import base64
import itertools
import json
import os
import queue
import shutil
import subprocess
import threading
import time
import uuid
from dataclasses import dataclass, field, asdict
from pathlib import Path, PurePosixPath

from netlist import build_run_netlist, expand_sweep
from schematic import build_schematic
from spicefiles import read_text, encode_text, parse_log

NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)


@dataclass
class Run:
    index: int
    params: dict
    status: str = "queued"          # queued | running | done | failed | cancelled
    started: float | None = None
    finished: float | None = None
    returncode: int | None = None
    meas: dict = field(default_factory=dict)
    errors: list = field(default_factory=list)
    warnings: list = field(default_factory=list)
    has_raw: bool = False
    message: str = ""

    @property
    def stem(self) -> str:
        return f"run_{self.index:05d}"


@dataclass
class Job:
    id: str
    name: str
    main: str
    spec: dict
    priority: int = 0
    created: float = field(default_factory=time.time)
    state: str = "preparing"        # preparing | queued | running | done | failed | cancelled
    error: str = ""
    runs: list = field(default_factory=list)
    meas_names: list = field(default_factory=list)
    work_dir: str = ""              # dir (inside job dir) holding the netlists
    rev: int = 0

    def summary(self) -> dict:
        counts = {}
        for r in self.runs:
            counts[r.status] = counts.get(r.status, 0) + 1
        return {"id": self.id, "name": self.name, "main": self.main, "state": self.state,
                "priority": self.priority, "created": self.created, "error": self.error,
                "n_runs": len(self.runs), "counts": counts, "rev": self.rev}

    def detail(self) -> dict:
        d = self.summary()
        d.update(spec=self.spec, meas_names=self.meas_names,
                 runs=[asdict(r) for r in self.runs])
        return d


class Engine:
    def __init__(self, ltspice_cmd: list[str], data_dir: str, workers: int,
                 default_timeout: float = 3600, sym_dirs: list | None = None):
        self.cmd = ltspice_cmd
        self.sym_dirs = [Path(p) for p in (sym_dirs or [])]
        self.data = Path(data_dir).resolve()
        (self.data / "jobs").mkdir(parents=True, exist_ok=True)
        self.workers = workers
        self.default_timeout = default_timeout
        self.jobs: dict[str, Job] = {}
        self.lock = threading.RLock()
        self.q: queue.PriorityQueue = queue.PriorityQueue()
        self.seq = itertools.count()
        self.procs: dict[tuple[str, int], subprocess.Popen] = {}
        self.rev = 0
        self.changed = threading.Condition(self.lock)
        self._load_existing()
        self.threads = [threading.Thread(target=self._worker, daemon=True, name=f"w{i}")
                        for i in range(workers)]
        for t in self.threads:
            t.start()

    # ------------------------------------------------------------------ util
    def job_dir(self, job_id: str) -> Path:
        return self.data / "jobs" / job_id

    def _touch(self, job: Job):
        with self.lock:
            self.rev += 1
            job.rev = self.rev
            self._save(job)
            self.changed.notify_all()

    def _save(self, job: Job):
        d = self.job_dir(job.id)
        if d.exists():
            tmp = d / "job.json.tmp"
            tmp.write_text(json.dumps(job.detail() | {"work_dir": job.work_dir}, indent=1))
            os.replace(tmp, d / "job.json")

    def _load_existing(self):
        for jf in sorted((self.data / "jobs").glob("*/job.json")):
            try:
                d = json.loads(jf.read_text())
                runs = [Run(**r) for r in d.pop("runs")]
                for r in runs:
                    if r.status in ("queued", "running"):
                        r.status, r.message = "failed", "server restarted"
                job = Job(id=d["id"], name=d["name"], main=d["main"], spec=d["spec"],
                          priority=d.get("priority", 0), created=d["created"], state=d["state"],
                          error=d.get("error", ""), runs=runs, meas_names=d.get("meas_names", []),
                          work_dir=d.get("work_dir", ""))
                if job.state in ("preparing", "queued", "running"):
                    job.state = "failed"
                    job.error = job.error or "server restarted"
                self.jobs[job.id] = job
            except Exception as e:  # noqa: BLE001
                print(f"[ltsim] could not load {jf}: {e}")

    def _update_state(self, job: Job):
        if job.state in ("cancelled", "preparing") or (job.state == "failed" and not job.runs):
            return
        st = {r.status for r in job.runs}
        if st & {"queued", "running"}:
            job.state = "running" if ("running" in st or st & {"done", "failed"}) else "queued"
        elif st == {"done"}:
            job.state = "done"
        elif "done" in st:
            job.state = "partial"
        else:
            job.state = "failed"

    # ------------------------------------------------------------ public API
    def submit(self, payload: dict) -> Job:
        main = payload["main"]
        files = payload.get("files") or {}
        if main not in files:
            raise ValueError(f"main file {main!r} not among uploaded files")
        spec = payload.get("spec") or {}
        job = Job(id=uuid.uuid4().hex[:10], name=payload.get("name") or PurePosixPath(main).stem,
                  main=main, spec=spec, priority=int(payload.get("priority", 0)))
        jd = self.job_dir(job.id)
        (jd / "files").mkdir(parents=True)
        self._write_files(jd / "files", files)
        with self.lock:
            self.jobs[job.id] = job
            self._touch(job)
        self.q.put((0, -job.priority, next(self.seq), "prepare", job.id, -1))
        return job

    def cancel(self, job_id: str, purge: bool = False):
        with self.lock:
            job = self.jobs[job_id]
            if job.state not in ("done", "failed", "partial"):
                job.state = "cancelled"
            for r in job.runs:
                if r.status == "queued":
                    r.status = "cancelled"
            procs = [p for (jid, _), p in self.procs.items() if jid == job_id]
        for p in procs:
            try:
                p.kill()
            except OSError:
                pass
        with self.lock:
            self._touch(job)
            if purge:
                del self.jobs[job_id]
        if purge:
            shutil.rmtree(self.job_dir(job_id), ignore_errors=True)

    def get(self, job_id: str) -> Job:
        with self.lock:
            return self.jobs[job_id]

    def list(self) -> list[dict]:
        with self.lock:
            return [j.summary() for j in sorted(self.jobs.values(), key=lambda j: j.created)]

    def wait_change(self, since: int, timeout: float) -> int:
        with self.lock:
            if self.rev <= since:
                self.changed.wait(timeout)
            return self.rev

    def run_file(self, job_id: str, run_index: int, ext: str) -> Path:
        job = self.get(job_id)
        run = job.runs[run_index]
        return self.job_dir(job_id) / "files" / job.work_dir / f"{run.stem}{ext}"

    def base_netlist_path(self, job_id: str) -> Path:
        job = self.get(job_id)
        return self.job_dir(job_id) / "files" / job.work_dir / "_base.net"

    # ------------------------------------------------------------- schematics
    def _write_files(self, root: Path, files: dict):
        for rel, b64 in files.items():
            dest = self._safe_path(root, rel)
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(base64.b64decode(b64))

    def schematic_for_upload(self, payload: dict) -> dict:
        """Netlist an uploaded (not yet submitted) schematic and return its geometry + nets."""
        main = payload["main"]
        if not main.lower().endswith(".asc"):
            raise ValueError("the schematic view needs an .asc file")
        tmp = self.data / "tmp" / uuid.uuid4().hex[:10]
        tmp.mkdir(parents=True)
        try:
            self._write_files(tmp, payload.get("files") or {})
            asc = self._safe_path(tmp, main)
            rc, out = self._ltspice(["-netlist", asc.name], asc.parent, ("schematic", tmp.name), 120)
            net = asc.with_suffix(".net")
            net_text = read_text(net)[0] if net.exists() else None
            result = build_schematic(asc, net_text, self.sym_dirs)
            if net_text is None:
                result["warnings"].insert(0, f"netlisting failed (rc={rc}); net names unknown {out.strip()[:200]}")
            return result
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def job_schematic(self, job_id: str) -> dict:
        job = self.get(job_id)
        if not job.main.lower().endswith(".asc"):
            raise KeyError("job was submitted as a netlist; no schematic")
        asc = self._safe_path(self.job_dir(job_id) / "files", job.main)
        base = self.base_netlist_path(job_id)
        net_text = read_text(base)[0] if base.exists() else None
        return build_schematic(asc, net_text, self.sym_dirs)

    # --------------------------------------------------------------- workers
    @staticmethod
    def _safe_path(root: Path, rel: str) -> Path:
        p = PurePosixPath(rel.replace("\\", "/"))
        if p.is_absolute() or ".." in p.parts or not p.parts:
            raise ValueError(f"illegal file path {rel!r}")
        return root.joinpath(*p.parts)

    def _worker(self):
        while True:
            _, _, _, kind, job_id, idx = self.q.get()
            try:
                with self.lock:
                    job = self.jobs.get(job_id)
                if job is None or job.state == "cancelled":
                    continue
                if kind == "prepare":
                    self._prepare(job)
                else:
                    self._run(job, job.runs[idx])
            except Exception as e:  # noqa: BLE001
                print(f"[ltsim] worker error on {job_id}/{idx}: {e!r}")
            finally:
                self.q.task_done()

    def _ltspice(self, args: list[str], cwd: Path, key, timeout: float) -> tuple[int | None, str]:
        p = subprocess.Popen(self.cmd + args, cwd=cwd, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, creationflags=NO_WINDOW)
        with self.lock:
            self.procs[key] = p
        try:
            out, _ = p.communicate(timeout=timeout)
            return p.returncode, out.decode(errors="replace")
        except subprocess.TimeoutExpired:
            p.kill()
            p.communicate()
            return None, "timeout"
        finally:
            with self.lock:
                self.procs.pop(key, None)

    def _prepare(self, job: Job):
        try:
            files = self.job_dir(job.id) / "files"
            main = self._safe_path(files, job.main)
            work = main.parent
            job.work_dir = str(work.relative_to(files)).replace("\\", "/")
            if job.work_dir == ".":
                job.work_dir = ""
            if main.suffix.lower() == ".asc":
                rc, out = self._ltspice(["-netlist", main.name], work, (job.id, -1), 300)
                net = main.with_suffix(".net")
                if not net.exists():
                    raise RuntimeError(f"netlisting failed (rc={rc}): {out.strip()[:500]}")
            else:
                net = main
            base_text, enc = read_text(net)
            (work / "_base.net").write_bytes(encode_text(base_text, enc))

            points = expand_sweep(job.spec.get("sweep"))
            runs = []
            for i, pt in enumerate(points):
                run = Run(index=i, params=pt)
                text, names = build_run_netlist(base_text, job.spec, pt)
                (work / f"{run.stem}.net").write_bytes(encode_text(text, enc))
                runs.append(run)
            with self.lock:
                if job.state == "cancelled":
                    return
                job.runs = runs
                job.meas_names = names if points else []
                job.state = "queued"
                self._touch(job)
            for r in runs:
                self.q.put((1, -job.priority, next(self.seq), "run", job.id, r.index))
        except Exception as e:  # noqa: BLE001
            with self.lock:
                job.state, job.error = "failed", str(e)
                self._touch(job)

    def _run(self, job: Job, run: Run):
        with self.lock:
            if run.status != "queued" or job.state == "cancelled":
                return
            run.status, run.started = "running", time.time()
            self._update_state(job)
            self._touch(job)
        work = self.job_dir(job.id) / "files" / job.work_dir
        timeout = float(job.spec.get("timeout_s") or self.default_timeout)
        for ext in (".raw", ".log", ".op.raw"):
            (work / f"{run.stem}{ext}").unlink(missing_ok=True)
        rc, out = self._ltspice(["-b", f"{run.stem}.net"], work, (job.id, run.index), timeout)

        log_path, raw_path = work / f"{run.stem}.log", work / f"{run.stem}.raw"
        info = parse_log(read_text(log_path)[0], job.meas_names) if log_path.exists() else \
            {"meas": {}, "errors": [], "warnings": [], "elapsed": None}
        with self.lock:
            run.finished, run.returncode = time.time(), rc
            run.meas, run.errors, run.warnings = info["meas"], info["errors"], info["warnings"]
            run.has_raw = raw_path.exists() and raw_path.stat().st_size > 0
            if job.state == "cancelled":
                run.status, run.message = "cancelled", "cancelled while running"
            elif rc is None:
                run.status, run.message = "failed", "timeout"
            elif not log_path.exists():
                run.status, run.message = "failed", f"no log produced (rc={rc}) {out.strip()[:300]}"
            elif run.errors or not run.has_raw:
                run.status = "failed"
                run.message = (run.errors or ["no .raw produced"])[0]
            else:
                run.status = "done"
            self._update_state(job)
            self._touch(job)
