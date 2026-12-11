"""LTspice schematic (.asc) + symbol (.asy) reader for the client's schematic view.

Produces absolute geometry (symbols already rotated/placed), the connectivity of
wires/pins/flags, and for each net the name LTspice uses in the .raw file. Net
names come from the netlist LTspice generated: each instance line lists its nodes
in the symbol's SpiceOrder, which ties drawn pins to names like N001.
"""
from __future__ import annotations

import os
import re
from pathlib import Path

from spicefiles import read_text

# --------------------------------------------------------------------------- symbols

def default_sym_dirs() -> list[Path]:
    home = Path(os.path.expanduser("~"))
    cands = [
        Path(os.environ.get("LOCALAPPDATA", home / "AppData/Local")) / "LTspice/lib/sym",
        home / "Documents/LTspice/lib/sym",
        home / "Documents/LTspiceXVII/lib/sym",
        Path(r"C:\Program Files\ADI\LTspice\lib\sym"),
        Path(r"C:\Program Files\LTC\LTspiceXVII\lib\sym"),
        home / "Library/Application Support/LTspice/lib/sym",
        home / ".wine/drive_c/users" / os.environ.get("USER", "") / "AppData/Local/LTspice/lib/sym",
    ]
    return [c for c in cands if c.is_dir()]


class Symbol:
    def __init__(self):
        self.lines, self.rects, self.circles, self.arcs = [], [], [], []
        self.texts = []      # (x, y, align, size, text)
        self.windows = {}    # attr id -> (x, y, align, size)
        self.attrs = {}      # Prefix, Value, SpiceModel, ...
        self.pins = []       # dict(x, y, name, order)
        self.missing = False


def parse_asy(text: str) -> Symbol:
    s = Symbol()
    cur_pin = None
    for raw in text.replace("\r", "").split("\n"):
        t = raw.split()
        if not t:
            continue
        k = t[0].upper()
        try:
            if k == "LINE":
                s.lines.append([int(v) for v in t[2:6]])
            elif k == "RECTANGLE":
                s.rects.append([int(v) for v in t[2:6]])
            elif k == "CIRCLE":
                s.circles.append([int(v) for v in t[2:6]])
            elif k == "ARC":
                s.arcs.append([int(v) for v in t[2:10]])
            elif k == "TEXT":
                s.texts.append((int(t[1]), int(t[2]), t[3], int(t[4]), raw.split(None, 5)[5] if len(t) > 5 else ""))
            elif k == "WINDOW":
                s.windows[int(t[1])] = (int(t[2]), int(t[3]), t[4] if len(t) > 4 else "Left", int(t[5]) if len(t) > 5 else 2)
            elif k == "SYMATTR":
                s.attrs[t[1]] = raw.split(None, 2)[2] if len(t) > 2 else ""
            elif k == "PIN":
                cur_pin = {"x": int(t[1]), "y": int(t[2]), "name": "", "order": len(s.pins) + 1}
                s.pins.append(cur_pin)
            elif k == "PINATTR" and cur_pin is not None:
                if t[1] == "PinName":
                    cur_pin["name"] = raw.split(None, 2)[2] if len(t) > 2 else ""
                elif t[1] == "SpiceOrder":
                    cur_pin["order"] = int(t[2])
        except (ValueError, IndexError):
            continue
    return s


class SymbolLib:
    def __init__(self, project_dir: Path, sym_dirs: list[Path]):
        self.project_dir = project_dir
        self.sym_dirs = sym_dirs
        self.cache: dict[str, Symbol] = {}

    def get(self, name: str) -> Symbol:
        key = name.lower()
        if key in self.cache:
            return self.cache[key]
        rel = name.replace("\\", "/")
        cands = [self.project_dir / (rel + ".asy"), self.project_dir / (Path(rel).name + ".asy")]
        for d in self.sym_dirs:
            cands.append(d / (rel + ".asy"))
        sym = None
        for c in cands:
            p = _ci_path(c)
            if p is not None:
                sym = parse_asy(read_text(p)[0])
                break
        if sym is None:
            sym = Symbol()
            sym.missing = True
        self.cache[key] = sym
        return sym


def _ci_path(p: Path) -> Path | None:
    """Case-insensitive file lookup (matters on Linux/wine; Windows is already insensitive)."""
    if p.is_file():
        return p
    parent = p.parent
    if not parent.is_dir():
        return None
    low = p.name.lower()
    for c in parent.iterdir():
        if c.name.lower() == low and c.is_file():
            return c
    return None


# --------------------------------------------------------------------------- transforms

def make_xform(rot: str, ox: int, oy: int):
    """LTspice orientation R0/R90/R180/R270/M0/M90/M180/M270 (screen y points down)."""
    mirror = rot.upper().startswith("M")
    ang = int(rot[1:]) % 360

    def f(x, y):
        if mirror:
            x = -x
        for _ in range(ang // 90):
            x, y = -y, x
        return x + ox, y + oy
    return f, mirror


def _box(f, x1, y1, x2, y2):
    a, b = f(x1, y1), f(x2, y2)
    return [min(a[0], b[0]), min(a[1], b[1]), max(a[0], b[0]), max(a[1], b[1])]


# Direction the text extends from its anchor, in the symbol's frame. V* = vertical text
# (reads bottom-to-top), which LTspice uses so text stays readable on rotated parts.
_DIR = {"Left": (1, 0), "Right": (-1, 0), "Top": (0, 1), "Bottom": (0, -1),
        "VTop": (1, 0), "VBottom": (-1, 0), "VLeft": (0, -1), "VRight": (0, 1)}
_NAME = {(1, 0): "Left", (-1, 0): "Right", (0, 1): "Top", (0, -1): "Bottom"}


def _align(align: str, rot: str) -> str:
    """Alignment for horizontal text after placing the symbol with orientation `rot`."""
    d = _DIR.get(align)
    if d is None:
        return "Center"
    x, y = d
    if rot.upper().startswith("M"):
        x = -x
    for _ in range((int(rot[1:]) % 360) // 90):
        x, y = -y, x
    return _NAME[(x, y)]


# --------------------------------------------------------------------------- .asc parse

def parse_asc(text: str):
    wires, flags, symbols, texts = [], [], [], []
    cur = None
    for raw in text.replace("\r", "").split("\n"):
        t = raw.split()
        if not t:
            continue
        k = t[0].upper()
        try:
            if k == "WIRE":
                wires.append([int(v) for v in t[1:5]])
            elif k == "FLAG":
                flags.append({"x": int(t[1]), "y": int(t[2]), "name": t[3] if len(t) > 3 else ""})
            elif k == "SYMBOL":
                cur = {"symbol": t[1], "x": int(t[2]), "y": int(t[3]), "rot": t[4] if len(t) > 4 else "R0",
                       "attrs": {}, "windows": {}}
                symbols.append(cur)
            elif k == "SYMATTR" and cur is not None:
                cur["attrs"][t[1]] = raw.split(None, 2)[2] if len(t) > 2 else ""
            elif k == "WINDOW" and cur is not None:
                if len(t) >= 4 and t[2].lower() != "invisible":
                    cur["windows"][int(t[1])] = (int(t[2]), int(t[3]), t[4] if len(t) > 4 else "Left",
                                                 int(t[5]) if len(t) > 5 else 2)
                else:
                    cur["windows"][int(t[1])] = None
            elif k == "TEXT":
                body = raw.split(None, 5)[5] if len(t) > 5 else ""
                texts.append({"x": int(t[1]), "y": int(t[2]), "align": _align(t[3], "R0"), "size": int(t[4]),
                              "directive": body.startswith("!"), "text": body[1:].replace("\\n", "\n")})
            elif k in ("SHEET", "VERSION"):
                pass
        except (ValueError, IndexError):
            continue
    return wires, flags, symbols, texts


# --------------------------------------------------------------------------- netlist map

def netlist_nodes(net_text: str) -> dict[str, tuple[str, list[str]]]:
    """instance name (lower) -> (name as written, tokens after the name; nodes come first)."""
    out = {}
    lines = []
    for raw in net_text.replace("\r", "").split("\n"):
        if raw.startswith("+") and lines:
            lines[-1] += " " + raw[1:]
        else:
            lines.append(raw)
    for line in lines:
        s = line.strip()
        if not s or s[0] in "*.;":
            continue
        t = s.split()
        out[t[0].lower()] = (t[0], t[1:])
    return out


def _netlist_name(inst: str, prefix: str) -> str:
    """LTspice prepends the prefix letter when the instance name doesn't start with it (U1 -> XU1)."""
    if prefix and inst and inst[0].lower() != prefix[0].lower():
        return prefix[0].upper() + inst
    return inst


_CURRENT_PIN = {  # first letter of netlist name -> per SpiceOrder current names
    "q": ["Ic", "Ib", "Ie", "Is"],
    "m": ["Id", "Ig", "Is", "Ib"],
    "j": ["Id", "Ig", "Is"],
    "z": ["Id", "Ig", "Is"],
}


class _UF:
    def __init__(self):
        self.p = {}

    def find(self, a):
        self.p.setdefault(a, a)
        while self.p[a] != a:
            self.p[a] = self.p[self.p[a]]
            a = self.p[a]
        return a

    def union(self, a, b):
        ra, rb = self.find(a), self.find(b)
        if ra != rb:
            self.p[ra] = rb


def _on_segment(px, py, w) -> bool:
    x1, y1, x2, y2 = w
    if x1 == x2 == px:
        return min(y1, y2) <= py <= max(y1, y2)
    if y1 == y2 == py:
        return min(x1, x2) <= px <= max(x1, x2)
    if (x2 - x1) * (py - y1) != (y2 - y1) * (px - x1):  # diagonal wire
        return False
    return min(x1, x2) <= px <= max(x1, x2) and min(y1, y2) <= py <= max(y1, y2)


def build_schematic(asc_path: Path, net_text: str | None, sym_dirs: list[Path]) -> dict:
    text, _ = read_text(asc_path)
    wires, flags, syms, texts = parse_asc(text)
    lib = SymbolLib(asc_path.parent, sym_dirs)
    nodes = netlist_nodes(net_text) if net_text else {}
    warnings = []

    out_syms = []
    pins = []  # (x, y, sym_index, pin)
    for si, s in enumerate(syms):
        sym = lib.get(s["symbol"])
        f, mirror = make_xform(s["rot"], s["x"], s["y"])
        inst = s["attrs"].get("InstName", "")
        value = s["attrs"].get("Value", sym.attrs.get("Value", ""))
        prefix = s["attrs"].get("Prefix", sym.attrs.get("Prefix", ""))
        o = {"inst": inst, "value": value, "symbol": s["symbol"], "missing": sym.missing,
             "lines": [], "rects": [], "circles": [], "arcs": [], "texts": [], "pins": [], "current": None}
        for x1, y1, x2, y2 in sym.lines:
            o["lines"].append([*f(x1, y1), *f(x2, y2)])
        for r in sym.rects:
            o["rects"].append(_box(f, *r))
        for c in sym.circles:
            o["circles"].append(_box(f, *c))
        for a in sym.arcs:
            bx = _box(f, *a[:4])
            p1, p2 = f(a[4], a[5]), f(a[6], a[7])
            if mirror:  # mirroring reverses the arc's direction
                p1, p2 = p2, p1
            o["arcs"].append(bx + [*p1, *p2])
        for (x, y, al, sz, tx) in sym.texts:
            o["texts"].append({"x": f(x, y)[0], "y": f(x, y)[1], "align": _align(al, s["rot"]), "size": sz, "text": tx})
        for wid, attr in ((0, "InstName"), (3, "Value")):
            w = s["windows"].get(wid, sym.windows.get(wid))
            label = inst if wid == 0 else value
            if not w or not label:
                continue
            x, y = f(w[0], w[1])  # WINDOW offsets are in the symbol's own frame
            al = _align(w[2], s["rot"])
            o["texts"].append({"x": x, "y": y, "align": al, "size": w[3], "text": label, "attr": attr})

        # netlist lookup for this instance
        nl_name = _netlist_name(inst, prefix)
        toks = None
        for cand in (nl_name, inst):
            if cand and cand.lower() in nodes:
                nl_name, toks = nodes[cand.lower()]
                break
        n_pins = len(sym.pins)
        first = nl_name[0].lower() if nl_name else ""
        for pin in sym.pins:
            px, py = f(pin["x"], pin["y"])
            net = toks[pin["order"] - 1] if toks and 0 < pin["order"] <= min(n_pins, len(toks)) else None
            cur = None
            if inst:
                if first in _CURRENT_PIN and pin["order"] <= len(_CURRENT_PIN[first]):
                    cur = f"{_CURRENT_PIN[first][pin['order'] - 1]}({nl_name})"
                elif first == "x" and pin["name"]:
                    cur = f"Ix({nl_name}:{pin['name']})"
                elif n_pins == 2:
                    cur = f"I({nl_name})"
            pd = {"x": px, "y": py, "name": pin["name"], "order": pin["order"], "nl_net": net, "current": cur}
            o["pins"].append(pd)
            pins.append((px, py, si, pd))
        if inst and n_pins == 2 and first not in _CURRENT_PIN and first != "x":
            o["current"] = f"I({nl_name})"
        if sym.missing:
            warnings.append(f"symbol not found: {s['symbol']} ({inst})")
        elif inst and nodes and toks is None:
            warnings.append(f"{inst} not found in netlist")
        out_syms.append(o)

    # ---- connectivity
    uf = _UF()
    pts = set()
    for i, w in enumerate(wires):
        a, b = (w[0], w[1]), (w[2], w[3])
        uf.union(("p",) + a, ("p",) + b)
        uf.union(("w", i), ("p",) + a)
        pts.update([a, b])
    for fl in flags:
        pts.add((fl["x"], fl["y"]))
    for (px, py, _, _) in pins:
        pts.add((px, py))
    # any point lying on a wire (T-junctions, pins on wire bodies) joins that wire
    for (px, py) in pts:
        for i, w in enumerate(wires):
            if _on_segment(px, py, w):
                uf.union(("p", px, py), ("w", i))
    # same-named flags are the same net; all grounds too
    by_name = {}
    for fl in flags:
        key = fl["name"].lower()
        node = ("p", fl["x"], fl["y"])
        if key in by_name:
            uf.union(node, by_name[key])
        else:
            by_name[key] = node

    # ---- name each group
    groups: dict = {}
    def grp(node):
        return groups.setdefault(uf.find(node), {"flag": None, "nl": {}, "count": 0})
    for fl in flags:
        grp(("p", fl["x"], fl["y"]))["flag"] = fl["name"]
    for (px, py, _, pd) in pins:
        g = grp(("p", px, py))
        if pd["nl_net"]:
            g["nl"][pd["nl_net"]] = g["nl"].get(pd["nl_net"], 0) + 1
    for i in range(len(wires)):
        grp(("w", i))
    net_ids, nets = {}, []
    for root, g in groups.items():
        if g["flag"] is not None:
            name = g["flag"]
        elif g["nl"]:
            name = max(g["nl"].items(), key=lambda kv: kv[1])[0]
            if len(g["nl"]) > 1:
                warnings.append(f"pins on one drawn net map to different netlist nodes: {sorted(g['nl'])}")
        else:
            name = None
        ground = name in ("0", "gnd", "GND") if name else False
        net_ids[root] = len(nets)
        nets.append({"name": name, "signal": None if (name is None or ground) else f"V({name.lower()})",
                     "ground": ground})

    def nid(node):
        return net_ids[uf.find(node)]

    pin_count: dict = {}
    for (px, py, si, pd) in pins:
        pd["net"] = nid(("p", px, py))
        pin_count[(px, py)] = pin_count.get((px, py), 0) + 1
        del pd["nl_net"]
    out_wires = [{"pts": w, "net": nid(("w", i))} for i, w in enumerate(wires)]
    out_flags = [{"x": fl["x"], "y": fl["y"], "name": fl["name"], "net": nid(("p", fl["x"], fl["y"])),
                  "ground": fl["name"] == "0"} for fl in flags]

    # junction dots: points where 3+ wire ends/pins meet, or a wire end lands mid-wire
    ends: dict = {}
    for w in wires:
        for p in ((w[0], w[1]), (w[2], w[3])):
            ends[p] = ends.get(p, 0) + 1
    junctions = []
    for p in set(ends) | set(pin_count):
        n = ends.get(p, 0) + pin_count.get(p, 0)
        n += sum(1 for w in wires if _on_segment(p[0], p[1], w) and p not in ((w[0], w[1]), (w[2], w[3]))) * 2
        if n >= 3 and ends.get(p, 0) > 0:
            junctions.append(list(p))

    out_texts = [{"x": t["x"], "y": t["y"], "align": t["align"], "size": t["size"], "text": t["text"],
                  "directive": t["directive"]} for t in texts]

    xs, ys = [], []
    for w in wires:
        xs += [w[0], w[2]]
        ys += [w[1], w[3]]
    for o in out_syms:
        for l in o["lines"] + o["rects"] + o["circles"]:
            xs += [l[0], l[2]]
            ys += [l[1], l[3]]
        for p in o["pins"]:
            xs.append(p["x"])
            ys.append(p["y"])
    for t in out_texts:
        xs.append(t["x"])
        ys.append(t["y"])
    bbox = [min(xs), min(ys), max(xs), max(ys)] if xs else [0, 0, 100, 100]

    return {"bbox": bbox, "wires": out_wires, "nets": nets, "flags": out_flags, "symbols": out_syms,
            "texts": out_texts, "junctions": junctions, "warnings": sorted(set(warnings)),
            "has_netlist": bool(nodes)}
