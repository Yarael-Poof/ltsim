"""Netlist editing and sweep expansion.

A job spec (JSON) drives everything; see docs/API.md for the full schema.
"""
from __future__ import annotations

import itertools
import math
import re

from spicefiles import parse_spice_number, fmt_number

ANALYSES = {".tran", ".ac", ".dc", ".op", ".noise", ".tf"}
MAX_RUNS = 20000

# ---------------------------------------------------------------------------
# Sweep expansion
# ---------------------------------------------------------------------------

def expand_values(v) -> list[str]:
    """One sweep variable -> list of value strings.

    Accepts: list [..] | {"list": [..]} | {"start","stop","step"} (linear)
             | {"start","stop","n"} (linspace) | {"start","stop","per_decade"} (log)
    """
    if isinstance(v, (list, tuple)):
        return [str(x) for x in v]
    if not isinstance(v, dict):
        return [str(v)]
    if "list" in v:
        return [str(x) for x in v["list"]]
    a, b = parse_spice_number(v["start"]), parse_spice_number(v["stop"])
    if "step" in v:
        st = parse_spice_number(v["step"])
        if st == 0 or (b - a) / st < 0:
            raise ValueError("sweep step has wrong sign or is zero")
        n = int(math.floor((b - a) / st + 1e-9)) + 1
        return [fmt_number(a + i * st) for i in range(n)]
    if "n" in v:
        n = int(v["n"])
        if n == 1:
            return [fmt_number(a)]
        return [fmt_number(a + (b - a) * i / (n - 1)) for i in range(n)]
    if "per_decade" in v:
        if a <= 0 or b <= 0:
            raise ValueError("log sweep needs positive start/stop")
        ppd = float(v["per_decade"])
        n = int(math.floor(math.log10(b / a) * ppd + 1e-9)) + 1
        return [fmt_number(a * 10 ** (i / ppd)) for i in range(n)]
    raise ValueError(f"bad sweep definition: {v!r}")


def expand_sweep(sweep: dict | None) -> list[dict[str, str]]:
    """{"mode": "grid"|"zip", "vars": {name: def}} -> list of {name: value}."""
    if not sweep or not sweep.get("vars"):
        return [{}]
    names = list(sweep["vars"].keys())
    lists = [expand_values(sweep["vars"][n]) for n in names]
    mode = sweep.get("mode", "grid")
    if mode == "zip":
        if len({len(l) for l in lists}) != 1:
            raise ValueError("zip sweep: all variables need the same number of values")
        combos = list(zip(*lists))
    elif mode == "grid":
        total = math.prod(len(l) for l in lists)
        if total > MAX_RUNS:
            raise ValueError(f"sweep would create {total} runs (max {MAX_RUNS})")
        combos = list(itertools.product(*lists))
    else:
        raise ValueError(f"unknown sweep mode {mode!r}")
    return [dict(zip(names, c)) for c in combos]


# ---------------------------------------------------------------------------
# Netlist editing
# ---------------------------------------------------------------------------

def logical_lines(text: str) -> list[str]:
    """Split netlist into lines, joining '+' continuation lines."""
    out: list[str] = []
    for line in text.replace("\r", "").split("\n"):
        if line.startswith("+") and out:
            out[-1] = out[-1] + " " + line[1:].strip()
        else:
            out.append(line)
    while out and not out[-1].strip():
        out.pop()
    return out


def _first(line: str) -> str:
    s = line.strip()
    return s.split(None, 1)[0].lower() if s else ""


_PARAM_RE = re.compile(r"(\w+)\s*=\s*(\{[^}]*\}|\"[^\"]*\"|[^\s=]+)")
_MEAS_RE = re.compile(r"^\s*\.meas(?:ure)?\s+(?:(tran|ac|dc|noise|tf|op)\s+)?([A-Za-z_][\w.]*)", re.I)
_SIG_RE = re.compile(r"\b([VvIi][A-Za-z]?\([^()]*\))")


def meas_name(line: str) -> str | None:
    m = _MEAS_RE.match(line)
    return m.group(2) if m else None


def signals_in(text: str) -> list[str]:
    return _SIG_RE.findall(text)


def base_netlist_meas_names(lines: list[str]) -> list[str]:
    return [n for n in (meas_name(l) for l in lines) if n]


def build_run_netlist(base_text: str, spec: dict, point: dict[str, str]) -> tuple[str, list[str]]:
    """Apply job spec + one sweep point to the base netlist.

    Returns (netlist_text, meas_names).
    """
    lines = logical_lines(base_text)
    params = {**{k: str(v) for k, v in (spec.get("params") or {}).items()}, **point}
    values = {k.lower(): str(v) for k, v in (spec.get("values") or {}).items()}
    analysis = (spec.get("analysis") or "").strip()
    strip_step = spec.get("strip_step", bool(point) or bool(spec.get("sweep")))

    out: list[str] = []
    remaining_params = dict(params)
    lower_params = {k.lower(): k for k in params}
    seen_values = set()
    for line in lines:
        f = _first(line)
        if f == ".end":
            continue
        if analysis and f in ANALYSES:
            out.append("* [ltsim] replaced: " + line)
            continue
        if strip_step and f == ".step":
            out.append("* [ltsim] removed: " + line)
            continue
        if f in (".param", ".params") and params:
            def repl(m):
                key = lower_params.get(m.group(1).lower())
                if key is None:
                    return m.group(0)
                remaining_params.pop(key, None)
                return f"{m.group(1)}={params[key]}"
            out.append(_PARAM_RE.sub(repl, line))
            continue
        if f and f in values:
            toks = line.split()
            if toks[0][0].lower() not in "rclvi":
                raise ValueError(f"value override only supports R/C/L/V/I, not {toks[0]}")
            out.append(" ".join(toks[:3] + [values[f]]))
            seen_values.add(f)
            continue
        out.append(line)

    missing = set(values) - seen_values
    if missing:
        raise ValueError(f"components not found in netlist: {', '.join(sorted(missing))}")

    extra: list[str] = ["* ---- added by ltsim ----"]
    for k, v in remaining_params.items():
        extra.append(f".param {k}={v}")
    if analysis:
        extra.append(analysis)
    opts = spec.get("options") or {}
    if opts:
        parts = []
        for k, v in opts.items():
            if v is True:
                parts.append(str(k))
            elif v is False or v is None:
                continue
            else:
                parts.append(f"{k}={v}")
        if parts:
            extra.append(".options " + " ".join(parts))
    meas_lines = [m.strip() for m in (spec.get("meas") or []) if m.strip()]
    save = [s.strip() for s in (spec.get("save") or []) if s.strip()]
    if save:
        # .meas works on the saved data, so make sure measured signals are saved too
        want = {s.lower(): s for s in save}
        for ml in meas_lines + [l for l in out if _first(l).startswith(".meas")]:
            for sig in signals_in(ml):
                want.setdefault(sig.lower(), sig)
        extra.append(".save " + " ".join(want.values()))
    extra += meas_lines
    extra += [d for d in (spec.get("directives") or []) if d.strip()]
    extra.append(".end")

    names = base_netlist_meas_names(out) + [n for n in map(meas_name, meas_lines) if n]
    return "\n".join(out + extra) + "\n", names
