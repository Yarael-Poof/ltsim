"""Run:  python tests/test_ltsim.py   (no LTspice needed; uses fake_ltspice.py)"""
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "server"))

import numpy as np  # noqa: E402

from netlist import build_run_netlist, expand_sweep, expand_values  # noqa: E402
from spicefiles import RawFile, parse_log, parse_spice_number  # noqa: E402
from schematic import build_schematic, make_xform  # noqa: E402

FIX = HERE / "fixtures"


def u16(s):
    return s.encode("utf-16-le")


class TestNumbers(unittest.TestCase):
    def test_suffixes(self):
        for s, v in [("10k", 1e4), ("4.7u", 4.7e-6), ("1meg", 1e6), ("2.2nF", 2.2e-9),
                     ("1M", 1e-3), ("5", 5), ("1e3", 1e3), ("100Hz", 100), ("3mil", 76.2e-6)]:
            self.assertAlmostEqual(parse_spice_number(s), v, delta=abs(v) * 1e-12)


class TestSweep(unittest.TestCase):
    def test_forms(self):
        self.assertEqual(expand_values(["1k", "2k"]), ["1k", "2k"])
        self.assertEqual(expand_values({"start": "1k", "stop": "3k", "step": "1k"}), ["1000", "2000", "3000"])
        self.assertEqual(len(expand_values({"start": 1, "stop": 1000, "per_decade": 10})), 31)
        self.assertEqual(expand_values({"start": 0, "stop": 1, "n": 3}), ["0", "0.5", "1"])

    def test_grid_zip(self):
        g = expand_sweep({"vars": {"a": [1, 2], "b": [3, 4, 5]}})
        self.assertEqual(len(g), 6)
        z = expand_sweep({"mode": "zip", "vars": {"a": [1, 2], "b": [3, 4]}})
        self.assertEqual(z, [{"a": "1", "b": "3"}, {"a": "2", "b": "4"}])
        self.assertEqual(expand_sweep(None), [{}])


BASE = """* test
R1 out 0 {Rload}
C1 out 0 1n
V1 in 0 SINE(0 1 1k)
.param Rload=1k Cx = 2n
.tran 1m
.step param Rload list 1k 2k
.meas tran old MAX V(in)
+ FROM 0 TO 1m
.backanno
.end
"""


class TestNetlist(unittest.TestCase):
    def test_build(self):
        spec = {"analysis": ".tran 0 2m 0 1u", "options": {"reltol": "1e-4", "method": "gear", "noopiter": True},
                "save": ["V(out)"], "meas": [".meas tran vpk MAX V(out)", ".meas tran ir1 AVG I(R1)"],
                "params": {"Cx": "5n", "newp": "3"}, "values": {"C1": "10n"}}
        text, names = build_run_netlist(BASE, spec, {"Rload": "10k"})
        lines = text.splitlines()
        self.assertIn(".param Rload=10k Cx=5n", lines)
        self.assertIn(".param newp=3", lines)
        self.assertIn("C1 out 0 10n", lines)
        self.assertIn("* [ltsim] replaced: .tran 1m", lines)
        self.assertTrue(any(l.startswith("* [ltsim] removed: .step") for l in lines))
        self.assertIn(".options reltol=1e-4 method=gear noopiter", lines)
        save = next(l for l in lines if l.startswith(".save"))
        for s in ("V(out)", "I(R1)", "V(in)"):
            self.assertIn(s, save)
        self.assertEqual(lines[-1], ".end")
        self.assertEqual(text.count(".end\n"), 1)
        self.assertEqual(names, ["old", "vpk", "ir1"])

    def test_missing_component(self):
        with self.assertRaises(ValueError):
            build_run_netlist(BASE, {"values": {"R99": "1"}}, {})


class TestRaw(unittest.TestCase):
    def _write(self, data: bytes):
        f = tempfile.NamedTemporaryFile(suffix=".raw", delete=False)
        f.write(data)
        f.close()
        self.addCleanup(os.unlink, f.name)
        return f.name

    def _hdr(self, plot, flags, names, n, marker="Binary:"):
        return (f"Title: t\nPlotname: {plot}\nFlags: {flags}\nNo. Variables: {len(names)}\n"
                f"No. Points: {n}\nVariables:\n" +
                "".join(f"\t{i}\t{a}\t{b}\n" for i, (a, b) in enumerate(names)) + marker + "\n")

    def test_ac_complex_binary(self):
        f = np.array([10.0, 100.0, 1000.0])
        v = 1 / (1 + 1j * f / 100)
        names = [("frequency", "frequency"), ("V(out)", "voltage")]
        body = b"".join(struct.pack("<dddd", f[i], 0, v[i].real, v[i].imag) for i in range(3))
        rf = RawFile(self._write(u16(self._hdr("AC Analysis", "complex forward log", names, 3)) + body))
        self.assertTrue(rf.is_complex)
        np.testing.assert_allclose(rf.get("v(out)"), v)

    def test_double_fastaccess(self):
        names = [("time", "time"), ("V(a)", "voltage")]
        t, a = np.array([0, 1, 2.0]), np.array([5, 6, 7.0])
        body = t.astype("<f8").tobytes() + a.astype("<f8").tobytes()
        rf = RawFile(self._write(u16(self._hdr("Transient Analysis", "real forward double fastaccess", names, 3)) + body))
        np.testing.assert_allclose(rf.get("V(a)"), a)

    def test_ascii_stepped(self):
        names = [("time", "time"), ("V(a)", "voltage")]
        vals = "".join(f"{i}\t{t}\n\t{v}\n" for i, (t, v) in enumerate([(0, 1), (1, 2), (0, 3), (1, 4)]))
        rf = RawFile(self._write(self._hdr("Transient Analysis", "real forward stepped", names, 4, "Values:").encode() + vals.encode()))
        self.assertEqual(rf.steps, [0, 2])
        np.testing.assert_allclose(rf.get("V(a)"), [1, 2, 3, 4])


class TestLog(unittest.TestCase):
    def test_parse(self):
        log = """Circuit: * x
vpk: MAX(v(out))=4.98765 FROM 0 TO 0.01
t1=0.00123
gain: mag(v(out))=(20.0dB,-45°) at 1000
Measurement "bad" FAIL'ed
WARNING: Less than two connections to node N003.
Total elapsed time: 1.25 seconds.
"""
        r = parse_log(log, ["vpk", "t1", "gain", "bad", "missing"])
        self.assertAlmostEqual(r["meas"]["vpk"]["value"], 4.98765)
        self.assertAlmostEqual(r["meas"]["t1"]["value"], 0.00123)
        self.assertIsNone(r["meas"]["gain"]["value"])
        self.assertIn("20.0dB", r["meas"]["gain"]["text"])
        self.assertTrue(r["meas"]["bad"]["failed"])
        self.assertTrue(r["meas"]["missing"]["failed"])
        self.assertEqual(len(r["warnings"]), 1)
        self.assertEqual(r["errors"], [])
        self.assertEqual(r["elapsed"], 1.25)


class TestSchematic(unittest.TestCase):
    def test_xform(self):
        f, m = make_xform("R90", 0, 0)
        self.assertEqual(f(16, 96), (-96, 16))
        f, m = make_xform("M0", 10, 0)
        self.assertEqual(f(16, 0), (-6, 0))
        self.assertTrue(m)
        f, _ = make_xform("M90", 0, 0)
        self.assertEqual(f(1, 2), (-2, -1))

    def test_rc2(self):
        asc = FIX / "rc2" / "rc2.asc"
        sch = build_schematic(asc, (FIX / "rc2" / "rc2.fakenet").read_text(), [FIX / "sym"])
        self.assertEqual(sch["warnings"], [])
        nets = sch["nets"]
        def net_at(x, y):
            for w in sch["wires"]:
                x1, y1, x2, y2 = w["pts"]
                if min(x1, x2) <= x <= max(x1, x2) and min(y1, y2) <= y <= max(y1, y2):
                    return nets[w["net"]]
        self.assertEqual(net_at(0, 80)["signal"], "V(n001)")
        self.assertEqual(net_at(80, 80)["signal"], "V(n001)")  # T-junction at C1 joins both wires
        self.assertEqual(net_at(-130, 80)["signal"], "V(in)")
        self.assertEqual(net_at(300, 80)["signal"], "V(out)")
        syms = {s["inst"]: s for s in sch["symbols"]}
        self.assertEqual(set(syms), {"V1", "R1", "C1", "R2", "C2"})
        self.assertEqual(syms["R1"]["current"], "I(R1)")
        self.assertEqual({(p["x"], p["y"]) for p in syms["R1"]["pins"]}, {(-16, 80), (-96, 80)})
        for p in syms["C1"]["pins"]:  # bottom pin is on a ground flag
            if p["y"] == 144:
                self.assertTrue(nets[p["net"]]["ground"])
                self.assertIsNone(nets[p["net"]]["signal"])
        r1_name = next(t for t in syms["R1"]["texts"] if t.get("attr") == "InstName")
        self.assertEqual((r1_name["x"], r1_name["y"], r1_name["align"]), (-56, 64, "Bottom"))
        self.assertIn([64, 80], sch["junctions"])
        self.assertEqual(sum(t["directive"] for t in sch["texts"]), 2)
        self.assertEqual(sch["bbox"][0], -192)

    def test_bjt_currents_and_missing(self):
        tmp = Path(tempfile.mkdtemp())
        self.addCleanup(lambda: __import__("shutil").rmtree(tmp))
        (tmp / "q.asc").write_text("Version 4\nSYMBOL npn 0 0 M0\nSYMATTR InstName Q1\n"
                                   "SYMBOL mystery 200 0 R0\nSYMATTR InstName U9\n")
        sch = build_schematic(tmp / "q.asc", "Q1 c b e 0 2N3904\n", [FIX / "sym"])
        q = next(s for s in sch["symbols"] if s["inst"] == "Q1")
        self.assertEqual([p["current"] for p in sorted(q["pins"], key=lambda p: p["order"])],
                         ["Ic(Q1)", "Ib(Q1)", "Ie(Q1)"])
        self.assertEqual(len(q["arcs"]), 1)
        self.assertEqual(q["arcs"][0][4:], [-64, 80, -64, 16])  # mirrored: start/end swapped
        self.assertTrue(any("mystery" in w for w in sch["warnings"]))


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class TestEndToEnd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.port = free_port()
        cls.url = f"http://127.0.0.1:{cls.port}"
        cls.srv = subprocess.Popen(
            [sys.executable, str(ROOT / "server" / "ltsim_server.py"), "--port", str(cls.port),
             "--workers", "4", "--data", str(Path(cls.tmp.name) / "data"),
             "--cmd", f"{sys.executable} {HERE / 'fake_ltspice.py'}", "--symdir", str(FIX / "sym")],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        for _ in range(50):
            try:
                urllib.request.urlopen(cls.url + "/api/health", timeout=1)
                break
            except OSError:
                time.sleep(0.1)
        proj = Path(cls.tmp.name) / "proj"
        (proj / "models").mkdir(parents=True)
        (proj / "models" / "opamp.lib").write_text("* model\n")
        (proj / "amp.asc").write_text(
            "Version 4\r\nSHEET 1 880 680\r\nTEXT 0 0 Left 2 !.param Rload=1k\\n.include models/opamp.lib\r\n")
        cls.asc = proj / "amp.asc"

    @classmethod
    def tearDownClass(cls):
        cls.srv.kill()
        cls.srv.wait()
        cls.tmp.cleanup()

    def cli(self, *args):
        r = subprocess.run([sys.executable, str(ROOT / "client" / "ltsim_cli.py"), "--server", self.url, *args],
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout

    def get(self, path):
        return json.loads(urllib.request.urlopen(self.url + path).read())

    def test_sweep_job(self):
        t0 = time.time()
        out = self.cli("submit", str(self.asc), "--save", "V(out)", "--meas", ".meas tran vpk MAX V(out)",
                       "--meas", ".meas tran bad MAX V(out)", "--sweep", "Rload=1k,2k,666,4k,5k,6k,7k,8k",
                       "--option", "method=gear", "--wait")
        elapsed = time.time() - t0
        self.assertIn("bundling", out)  # models/opamp.lib outside root -> bundled
        jid = out.split("job ")[1].split()[0]
        d = self.get(f"/api/jobs/{jid}")
        self.assertEqual(d["state"], "partial")
        st = [r["status"] for r in d["runs"]]
        self.assertEqual(st.count("failed"), 1)
        self.assertEqual(d["runs"][2]["message"].split(";")[0], "Analysis: Time step too small")
        self.assertAlmostEqual(d["runs"][1]["meas"]["vpk"]["value"], 2.0, places=4)
        self.assertTrue(d["runs"][0]["meas"]["bad"]["failed"])
        self.assertLess(elapsed, 2.4 + 2.0, "8 runs x 0.3s on 4 workers should run in parallel")

        csv = self.cli("results", jid)
        self.assertIn("run,status,Rload,vpk,bad,message", csv)

        sig = self.get(f"/api/jobs/{jid}/runs/0/signals")
        self.assertEqual([s["name"] for s in sig["signals"]], ["V(out)", "V(in)", "I(R1)"])
        tr = self.get(f"/api/jobs/{jid}/runs/3/traces?names=V(out);I(R1)&max_points=30")
        self.assertLessEqual(len(tr["x"]), 30)
        self.assertTrue(all(x >= 0 for x in tr["x"]))  # sign-flag quirk handled
        self.assertAlmostEqual(max(tr["traces"]["V(out)"]), 4.0, delta=0.1)

        net = self.cli("netlist", jid, "4")
        self.assertIn(".param Rload=5k", net)
        self.assertIn("* [ltsim] removed: .step", net)
        self.assertIn(".options method=gear", net)

        out = self.cli("traces", jid, "0", "V(out)", "-o", str(Path(self.tmp.name) / "v.csv"))
        self.assertIn("101 points", out)

    def test_schematic_endpoints(self):
        import base64
        files = {p.name: base64.b64encode(p.read_bytes()).decode() for p in (FIX / "rc2").iterdir()}
        req = urllib.request.Request(self.url + "/api/schematic", method="POST",
                                     data=json.dumps({"main": "rc2.asc", "files": files}).encode(),
                                     headers={"Content-Type": "application/json"})
        sch = json.loads(urllib.request.urlopen(req).read())
        self.assertTrue(sch["has_netlist"])
        self.assertIn("V(n001)", [n["signal"] for n in sch["nets"]])
        self.assertEqual(list((Path(self.tmp.name) / "data" / "tmp").iterdir()), [])  # temp cleaned

        out = self.cli("submit", str(FIX / "rc2" / "rc2.asc"), "--include", str(FIX / "rc2" / "rc2.fakenet"),
                       "--sweep", "R=1k,2k", "--wait")
        jid = out.split("job ")[1].split()[0]
        js = self.get(f"/api/jobs/{jid}/schematic")
        self.assertEqual(js["nets"], sch["nets"])
        sig = [s["name"] for s in self.get(f"/api/jobs/{jid}/runs/0/signals")["signals"]]
        for n in js["nets"]:  # every probe-able net exists in the raw
            if n["signal"]:
                self.assertIn(n["signal"].lower(), [x.lower() for x in sig])

    def test_cancel(self):
        out = self.cli("submit", str(self.asc), "--sweep", "Rload=n:1k:9k:40", "--priority", "-1")
        jid = out.split("job ")[1].split()[0]
        time.sleep(0.5)
        self.cli("cancel", jid)
        time.sleep(1.0)
        d = self.get(f"/api/jobs/{jid}")
        self.assertEqual(d["state"], "cancelled")
        self.assertGreater(sum(r["status"] == "cancelled" for r in d["runs"]), 20)
        self.cli("cancel", jid, "--purge")
        self.assertNotIn(jid, [j["id"] for j in self.get("/api/jobs")["jobs"]])


if __name__ == "__main__":
    unittest.main(verbosity=2)
