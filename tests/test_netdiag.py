"""The firmware's network check, run on the PC: the real netdiag.cpp / netdiag_core.h against an
imagined network (netdiag_host/), and every heartbeat body goes through the server's own parser.

Needs g++ (on Windows the one inside WSL is used); skipped otherwise.
"""
import json
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from _paths import ROOT
from app.healthchecks import parse_body
from app.village import ONLINE, Ping, State, on_ping

HOST = ROOT / "tests" / "netdiag_host"
SRC = ROOT / "firmware" / "src"


def wsl_path(p):
    p = Path(p).resolve()
    return f"/mnt/{p.drive[0].lower()}{p.as_posix()[2:]}"


def toolchain():
    """(prefix to run a command, how to write a path for it), or None."""
    if shutil.which("g++"):
        return [], str
    if shutil.which("wsl"):
        try:
            if subprocess.run(["wsl", "-e", "g++", "--version"], capture_output=True, timeout=60).returncode == 0:
                return ["wsl", "-e"], wsl_path
        except (OSError, subprocess.TimeoutExpired):
            pass
    return None


TOOLS = toolchain()


@unittest.skipIf(TOOLS is None, "no g++ (nor WSL with g++)")
class NetdiagTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.run_prefix, cls.path = TOOLS
        cls.exe = cls.path(Path(cls.tmp.name) / "netdiag_host")
        build = subprocess.run(
            cls.run_prefix + ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                              "-I", cls.path(HOST), "-I", cls.path(SRC), cls.path(HOST / "main.cpp"),
                              cls.path(SRC / "netdiag.cpp"), "-o", cls.exe],
            capture_output=True, text=True, timeout=180)
        if build.returncode:
            raise AssertionError("host build failed:\n" + build.stderr)

    def run_host(self, arg):
        r = subprocess.run(self.run_prefix + [self.exe, arg], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        return dict(line.split(" ", 1) if " " in line else (line, "") for line in r.stdout.splitlines())

    def scenario(self, name):
        out = self.run_host(name)
        bodies = {k: json.loads(v) for k, v in out.items() if k != "STATS"}  # every body must be valid JSON
        stats = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", out["STATS"])}
        self.assertEqual(stats["open_sockets"], 0)
        self.assertEqual(stats["rounds_healthy"], 1, "one baseline round per start, none while all is fine")
        self.assertLessEqual(stats["longest_ms"], 13000)  # far below the 3 min "loop is stuck" restart
        return bodies, stats

    HEALTHY = {"web": 1, "rdns": 1, "pdns": 1, "tcp1": 1, "tcp2": 1, "name": 1}

    def test_baseline_after_first_good_heartbeat(self):
        b, _ = self.scenario("one_lost")
        self.assertNotIn("base", b["START"])
        self.assertEqual(b["HEALTHY"]["base"], self.HEALTHY)
        self.assertNotIn("out", b["HEALTHY"])

    def test_one_lost_ping_is_not_reported(self):
        b, stats = self.scenario("one_lost")
        self.assertEqual(stats["rounds_failing"], 0)
        self.assertNotIn("out", b["RECOVERY"])

    def test_faults_look_different(self):
        want = {
            "wan_down": {"web": 1, "rdns": 2, "pdns": 0, "tcp1": 0, "tcp2": 0, "name": 0},
            "router_hung": {"web": 0, "rdns": 0, "pdns": 0, "tcp1": 0, "tcp2": 0, "name": 0},
            "router_dns": {"web": 1, "rdns": 0, "pdns": 1, "tcp1": 1, "tcp2": 1, "name": 0},
            "only_server": self.HEALTHY,
        }
        for name, probe in want.items():
            with self.subTest(name):
                b, stats = self.scenario(name)
                out = b["RECOVERY"]["out"]
                self.assertEqual(out["first"], probe)
                self.assertEqual(out["last"], probe)
                self.assertEqual(out["n"], 40)
                self.assertEqual(out["ago"], 0)
                self.assertGreaterEqual(out["s"], 600)
                self.assertTrue(2 <= stats["rounds_failing"] <= 3, stats)  # at the start, then every 5 min
                self.assertEqual(out["probes"], stats["rounds_failing"])
                # the finished report stays for later heartbeats, also after a single lost one
                for later in ("LATER", "AFTER_NOISE"):
                    self.assertEqual(b[later]["out"]["n"], 40)
                self.assertGreaterEqual(b["LATER"]["out"]["ago"], 60)

    def test_no_checks_without_wifi(self):
        b, stats = self.scenario("wifi_lost")
        self.assertEqual(stats["rounds_failing"], 0)
        self.assertEqual(b["RECOVERY"]["out"]["probes"], 0)
        self.assertNotIn("first", b["RECOVERY"]["out"])

    def test_server_still_reads_uptime_and_sees_a_lost_link(self):
        """If the new fields ever broke the body, uptime_s would be lost and the yellow gap would turn
        into a false power cut."""
        raw = self.run_host("router_dns")["RECOVERY"]
        body = parse_body(raw)
        self.assertEqual(body["out"]["err"], "DNS 'failed' / " + "?" * 7)
        _, events = on_ping(State(ONLINE, 0, 1000.0, 1), Ping(1700.0, 2, float(body["uptime_s"]) + 5000, True, body),
                            180)
        self.assertEqual([e["type"] for e in events], ["link_restored"])

    def test_largest_report_fits_and_a_cut_one_is_never_sent(self):
        out = self.run_host("limits")
        worst = out["WORST"]
        json.loads(worst)
        self.assertLess(len(worst), 512)
        self.assertEqual(out["TINY"], "fits=0 len=0")
        self.assertEqual(json.loads(out["WRAP"])["out"]["s"], 30)

    def test_dns_question_bytes(self):
        hexa = next(iter(self.run_host("query")))
        self.assertEqual(bytes.fromhex(hexa),
                         b"\xbe\xef\x01\x00\x00\x01\x00\x00\x00\x00\x00\x00\x07hc-ping\x03com\x00\x00\x01\x00\x01")


if __name__ == "__main__":
    unittest.main()
