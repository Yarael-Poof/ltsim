#!/usr/bin/env python3
"""Stand-in for LTspice used by the tests. Mimics `-netlist X.asc` and `-b X.net`.

The circuit is pretended to be V(out) = Rload/1k * sin(2*pi*1k*t). Writes a binary
.raw with a UTF-16LE header (time as float64, others float32, sign-flagged time like
LTspice) and a UTF-16LE .log with .meas results. Rload=666 simulates a failure.
"""
import re
import struct
import sys
import time
from pathlib import Path

import numpy as np


def u16(s):
    return s.encode("utf-16-le")


def main():
    mode, target = sys.argv[1], Path(sys.argv[2])
    if mode == "-netlist":
        # test fixtures ship the netlist LTspice would write (next to the .asc, or in tests/fixtures/*/)
        cands = [target.with_suffix(".fakenet")] + list(Path(__file__).parent.glob(f"fixtures/*/{target.stem}.fakenet"))
        canned = next((c for c in cands if c.exists()), None)
        if canned:
            target.with_suffix(".net").write_text(canned.read_text())
            return
        text = target.read_text()
        rload = re.search(r"Rload=(\S+)", text)
        target.with_suffix(".net").write_text(
            f"* {target}\nR1 out 0 {{Rload}}\nV1 in 0 SINE(0 1 1k)\n"
            f".param Rload={rload.group(1) if rload else '1k'}\n.tran 1m\n.step param Rload list 1k 2k\n"
            ".backanno\n.end\n")
        return
    assert mode == "-b"
    text = target.read_text()
    params = dict(re.findall(r"(?im)^\.param\s+(\w+)=(\S+)", text))
    rl = params.get("Rload", params.get("R", "1k"))
    k = {"k": 1e3, "meg": 1e6}
    m = re.match(r"([\d.e+-]+)(meg|k)?", rl.lower())
    r = float(m.group(1)) * k.get(m.group(2) or "", 1)
    time.sleep(0.3)
    log = [f"Circuit: * {target}", ""]
    if r == 666:
        log.append("Analysis: Time step too small; time step = 1e-19")
        target.with_suffix(".log").write_bytes(u16("\n".join(log) + "\n"))
        return
    t = np.linspace(0, 1e-3, 101)
    w = 2 * np.pi * 1e3 * t
    vout = (r / 1000) * np.sin(w)
    # one voltage per netlist node (in order of appearance) and one current per resistor
    nodes, res = [], []
    for line in text.splitlines():
        tok = line.split()
        if len(tok) >= 3 and tok[0][0].upper() in "RCLVI":
            for n in tok[1:3]:
                if n != "0" and n.lower() not in [x.lower() for x in nodes]:
                    nodes.append(n)
            if tok[0][0].upper() == "R":
                res.append(tok[0])
    cols, names = [], [("time", "time")]
    for k, n in enumerate(nodes):
        if n.lower() == "out":
            y = vout
        elif n.lower() == "in":
            y = np.sin(w)
        else:
            y = np.sin(w - 0.6 * (k + 1)) * (0.4 + r / 4000) / (1 + 0.3 * k)
        cols.append(y)
        names.append((f"V({n.lower()})", "voltage"))
    for rn in res:
        cols.append(cols[0] / r if cols else 0 * t)
        names.append((f"I({rn})", "device_current"))
    hdr = (f"Title: * {target}\nDate: now\nPlotname: Transient Analysis\nFlags: real forward\n"
           f"No. Variables: {len(names)}\nNo. Points: {len(t)}\nOffset: 0\nCommand: fake\nVariables:\n"
           + "".join(f"\t{i}\t{n}\t{ty}\n" for i, (n, ty) in enumerate(names)) + "Binary:\n")
    body = bytearray()
    for i in range(len(t)):
        tt = -t[i] if i % 7 == 3 else t[i]  # LTspice sign-flag quirk
        body += struct.pack("<d", tt) + struct.pack(f"<{len(cols)}f", *[c[i] for c in cols])
    target.with_suffix(".raw").write_bytes(u16(hdr) + bytes(body))
    for mname in re.findall(r"(?im)^\.meas(?:ure)?\s+(?:tran\s+)?(\w+)", text):
        if mname == "bad":
            log.append(f'Measurement "{mname}" FAIL\'ed')
        else:
            log.append(f"{mname}: MAX(v(out))={vout.max():.6g} FROM 0 TO 0.001")
    log += ["", "Total elapsed time: 0.3 seconds.", ""]
    target.with_suffix(".log").write_bytes(u16("\n".join(log)))


if __name__ == "__main__":
    main()
