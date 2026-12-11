"""Readers for LTspice files: text decoding, SPICE numbers, .raw waveforms, .log results.

No third-party deps except numpy.
"""
from __future__ import annotations

import re
import numpy as np

# ---------------------------------------------------------------------------
# Text encoding (LTspice uses UTF-16LE for some files, UTF-8/ANSI for others)
# ---------------------------------------------------------------------------

def detect_encoding(data: bytes) -> str:
    if data.startswith(b"\xff\xfe"):
        return "utf-16-le-bom"
    if data.startswith(b"\xef\xbb\xbf"):
        return "utf-8-sig"
    if len(data) >= 2 and data[0] != 0 and data[1] == 0:
        return "utf-16-le"
    try:
        data.decode("utf-8")
        return "utf-8"
    except UnicodeDecodeError:
        return "latin-1"


def decode_text(data: bytes) -> tuple[str, str]:
    enc = detect_encoding(data)
    if enc == "utf-16-le-bom":
        return data[2:].decode("utf-16-le", errors="replace"), enc
    return data.decode(enc, errors="replace"), enc


def encode_text(text: str, enc: str) -> bytes:
    if enc == "utf-16-le-bom":
        return b"\xff\xfe" + text.encode("utf-16-le")
    return text.encode(enc, errors="replace")


def read_text(path) -> tuple[str, str]:
    with open(path, "rb") as f:
        return decode_text(f.read())


# ---------------------------------------------------------------------------
# SPICE numbers: 10k, 4.7u, 1meg, 2.2nF ...
# ---------------------------------------------------------------------------

_SUFFIX = [("meg", 1e6), ("mil", 25.4e-6), ("t", 1e12), ("g", 1e9), ("k", 1e3),
           ("m", 1e-3), ("u", 1e-6), ("µ", 1e-6), ("n", 1e-9), ("p", 1e-12), ("f", 1e-15)]
_NUM_RE = re.compile(r"^\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)\s*([a-zA-Zµ]*)\s*$")


def parse_spice_number(s) -> float:
    if isinstance(s, (int, float)):
        return float(s)
    m = _NUM_RE.match(str(s))
    if not m:
        raise ValueError(f"not a SPICE number: {s!r}")
    val, suf = float(m.group(1)), m.group(2).lower()
    for k, mult in _SUFFIX:
        if suf.startswith(k):
            return val * mult
    return val  # trailing letters are just units (V, Hz, ...)


def fmt_number(v: float) -> str:
    return f"{v:.12g}"


# ---------------------------------------------------------------------------
# .raw reader
# ---------------------------------------------------------------------------

class RawFile:
    """Parsed LTspice .raw file.

    Attributes: title, plotname, flags (set), variables [(name, type)],
    n_points, axis_name, data (np.ndarray shape (n_vars, n_points); complex for AC),
    steps (list of start indices, [0] if not stepped).
    """

    def __init__(self, path):
        with open(path, "rb") as f:
            raw = f.read()
        self._parse(raw)

    # -- public helpers -----------------------------------------------------
    @property
    def names(self) -> list[str]:
        return [n for n, _ in self.variables]

    @property
    def is_complex(self) -> bool:
        return "complex" in self.flags

    def index_of(self, name: str) -> int:
        lname = name.strip().lower()
        for i, (n, _) in enumerate(self.variables):
            if n.lower() == lname:
                return i
        raise KeyError(name)

    def get(self, name: str) -> np.ndarray:
        return self.data[self.index_of(name)]

    @property
    def axis(self) -> np.ndarray:
        return self.data[0]

    # -- parsing ------------------------------------------------------------
    def _parse(self, raw: bytes):
        enc = "utf-16-le" if len(raw) > 1 and raw[1] == 0 else "latin-1"
        nl = "\n".encode(enc)
        mode, idx = None, -1
        for marker in ("Binary:", "Values:"):
            i = raw.find(marker.encode(enc))
            if i >= 0:
                mode, idx = marker, i
                break
        if mode is None:
            raise ValueError("not an LTspice raw file (no Binary:/Values: marker)")
        data_start = raw.find(nl, idx) + len(nl)
        header = raw[:idx].decode(enc, errors="replace").replace("\r", "")

        self.title = self.plotname = ""
        self.flags: set[str] = set()
        self.variables: list[tuple[str, str]] = []
        n_vars = n_pts = 0
        in_vars = False
        for line in header.split("\n"):
            if in_vars:
                parts = line.split()
                if len(parts) >= 3 and parts[0].isdigit():
                    self.variables.append((parts[1], parts[2]))
                continue
            if ":" not in line:
                continue
            key, _, val = line.partition(":")
            key, val = key.strip().lower(), val.strip()
            if key == "title":
                self.title = val
            elif key == "plotname":
                self.plotname = val
            elif key == "flags":
                self.flags = set(val.lower().split())
            elif key == "no. variables":
                n_vars = int(val)
            elif key == "no. points":
                n_pts = int(val)
            elif key == "variables":
                in_vars = True
        if len(self.variables) != n_vars:
            raise ValueError(f"header says {n_vars} variables, found {len(self.variables)}")
        self.n_points = n_pts
        self.axis_name = self.variables[0][0] if self.variables else ""

        body = raw[data_start:]
        if mode == "Binary:":
            self.data = self._parse_binary(body, n_vars, n_pts)
        else:
            self.data = self._parse_ascii(body.decode(enc, errors="replace"), n_vars, n_pts)

        if "transient" in self.plotname.lower() and not self.is_complex:
            # LTspice uses the sign bit of time as a flag in compressed transients
            self.data[0] = np.abs(self.data[0])
        self.steps = [0]
        if "stepped" in self.flags and n_pts > 1:
            ax = self.data[0].real
            self.steps += list(np.where(np.diff(ax) < 0)[0] + 1)

    def _parse_binary(self, body: bytes, n_vars: int, n_pts: int) -> np.ndarray:
        fast = "fastaccess" in self.flags
        if self.is_complex:
            types = ["<c16"] * n_vars
        else:
            layouts = [
                ["<f8"] + ["<f4"] * (n_vars - 1),  # usual: axis double, rest float
                ["<f8"] * n_vars,                   # 'double' flag
                ["<f4"] * n_vars,                   # some .op plots
            ]
            if "double" in self.flags:
                layouts = [layouts[1]] + layouts
            def size_of(lay):
                return sum(np.dtype(t).itemsize for t in lay) * n_pts
            types = next((lay for lay in layouts if size_of(lay) == len(body)), None)
            if types is None:  # trailing bytes: pick first layout that fits
                for lay in layouts:
                    if size_of(lay) <= len(body):
                        types = lay
                        break
            if types is None:
                raise ValueError("raw data shorter than header claims (truncated run?)")

        out_dtype = np.complex128 if self.is_complex else np.float64
        out = np.empty((n_vars, n_pts), dtype=out_dtype)
        if fast:
            off = 0
            for i, t in enumerate(types):
                cnt = np.dtype(t).itemsize * n_pts
                out[i] = np.frombuffer(body, dtype=t, count=n_pts, offset=off)
                off += cnt
        else:
            rec = np.dtype([(f"v{i}", t) for i, t in enumerate(types)])
            arr = np.frombuffer(body, dtype=rec, count=n_pts)
            for i in range(n_vars):
                out[i] = arr[f"v{i}"]
        return out

    def _parse_ascii(self, text: str, n_vars: int, n_pts: int) -> np.ndarray:
        tok = text.split()
        per = n_vars + 1
        out = np.empty((n_vars, n_pts), dtype=np.complex128 if self.is_complex else np.float64)
        for p in range(n_pts):
            base = p * per + 1
            for v in range(n_vars):
                t = tok[base + v]
                if self.is_complex:
                    re_, _, im = t.partition(",")
                    out[v, p] = complex(float(re_), float(im or 0))
                else:
                    out[v, p] = float(t)
        return out


# ---------------------------------------------------------------------------
# .log parsing
# ---------------------------------------------------------------------------

_ERR_RE = re.compile(r"(?i)(\berror\b|singular matrix|time ?step too small|"
                     r"convergence failed|analysis failed|can't find|cannot find|unknown (subcircuit|parameter|device)|"
                     r"questionable use|fatal)")
_WARN_RE = re.compile(r"(?i)\bwarning\b")
_FAIL_RE = re.compile(r"""(?i)measurement\s+["']?([\w.]+)["']?\s+fail""")
_ELAPSED_RE = re.compile(r"(?i)total elapsed time:\s*([\d.eE+-]+)")
_MEAS_LINE_RE = re.compile(r"^\s*([A-Za-z_][\w.]*)\s*([:=])\s*(.*)$")
_FLOAT_RE = re.compile(r"^[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?")


def _top_level_eq(s: str) -> int:
    depth = 0
    for i, c in enumerate(s):
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
        elif c == "=" and depth == 0:
            return i
    return -1


def parse_log(text: str, meas_names: list[str] | None = None) -> dict:
    wanted = {n.lower(): n for n in (meas_names or [])}
    meas: dict[str, dict] = {}
    errors, warnings = [], []
    elapsed = None
    for line in text.replace("\r", "").split("\n"):
        s = line.strip()
        if not s:
            continue
        m = _FAIL_RE.search(s)
        if m:
            name = wanted.get(m.group(1).lower(), m.group(1))
            meas[name] = {"value": None, "text": s, "failed": True}
            continue
        m = _ELAPSED_RE.search(s)
        if m:
            elapsed = float(m.group(1))
            continue
        m = _MEAS_LINE_RE.match(s)
        if m and (not wanted or m.group(1).lower() in wanted):
            name, sep, rest = m.group(1), m.group(2), m.group(3)
            if sep == ":":
                eq = _top_level_eq(rest)
                valtxt = rest[eq + 1:].strip() if eq >= 0 else rest
            else:
                valtxt = rest.strip()
            fm = _FLOAT_RE.match(valtxt)
            value = float(fm.group(0)) if fm else None
            meas[wanted.get(name.lower(), name)] = {"value": value, "text": valtxt, "failed": False}
            if wanted:
                continue
        if _ERR_RE.search(s):
            errors.append(s)
        elif _WARN_RE.search(s):
            warnings.append(s)
    for lname, name in wanted.items():
        meas.setdefault(name, {"value": None, "text": "", "failed": True})
    return {"meas": meas, "errors": errors, "warnings": warnings, "elapsed": elapsed}
