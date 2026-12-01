"""Renders the real index.html in a headless browser and looks at what the village chart has drawn.

The page gets the answers of the real API (temporary database) through a stubbed fetch, so no server
or network is needed. Needs fastapi + httpx and Edge or Chrome (skipped otherwise); set SVITLO_BROWSER
to use another Chromium-based browser.
"""
import importlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

from _paths import ROOT

try:
    from fastapi.testclient import TestClient
except ImportError:  # pragma: no cover
    TestClient = None

RANGES = (24, 168, 720)  # the Day / Week / Month buttons, in hours
SERIES = {"temp": "t", "hum": "h", "outt": "out"}  # SVG class of a line -> what it shows


def find_browser():
    found = [os.environ.get("SVITLO_BROWSER")]
    found += [shutil.which(n) for n in ("msedge", "microsoft-edge", "google-chrome", "chromium", "chrome")]
    for base in (os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles")):
        if base:
            found += [os.path.join(base, r"Microsoft\Edge\Application\msedge.exe"),
                      os.path.join(base, r"Google\Chrome\Application\chrome.exe")]
    return next((p for p in found if p and os.path.isfile(p)), None)


# Runs after the page's own script: presses every range button and notes the lines it finds.
PROBE = """
<script>
(async () => {
  const out = {};
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  await sleep(500);
  for (const h of %s) {
    document.querySelector(`#env-range button[data-h="${h}"]`).click();
    await sleep(500);
    out[h] = {};
    for (const cls of %s)
      out[h][cls] = [...document.querySelectorAll("#env polyline." + cls)].map(p => p.points.length);
  }
  document.body.insertAdjacentHTML("beforeend", `<pre id="probe">${JSON.stringify(out)}</pre>`);
})();
</script>
"""

STUB = """
<script>
const FIXTURES = %s;
window.fetch = async url => ({ok: url in FIXTURES, status: url in FIXTURES ? 200 : 404,
                              json: async () => FIXTURES[url]});
</script>
"""


@unittest.skipIf(TestClient is None, "fastapi not installed")
@unittest.skipIf(find_browser() is None, "no Edge/Chrome for a headless render")
class VillageChartTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)  # the browser may still hold files
        cls.addClassCleanup(cls.tmp.cleanup)
        tmp = Path(cls.tmp.name)
        os.environ.update(DB_PATH=str(tmp / "t.db"), VILLAGE_SOURCE="healthchecks")
        from app import config, db, main
        importlib.reload(config)
        main = importlib.reload(main)
        client = TestClient(main.app)

        # a month of readings the way the poller stores them: the room about every 5 min, outdoors hourly
        now = int(time.time())
        con = db.connect()
        for i, ts in enumerate(range(now - 31 * 86400, now, 310)):
            if not now - 16 * 3600 < ts < now - 10 * 3600:  # 6 h without the board: the one real break
                db.add_sample(con, ts, {"t": 4 + i % 40 / 10, "h": 65 + i % 15, "p": 1010})
        con.executemany("INSERT INTO outdoor_samples(ts,t) VALUES(?,?)",
                        [(ts, -2 + ts // 3600 % 24 / 4) for ts in range(now // 3600 * 3600 - 31 * 86400, now, 3600)])
        con.commit()
        con.close()

        def api(url):
            r = client.get("/" + url)
            r.raise_for_status()
            return r.json()

        meta = api("api/events/month")
        urls = ["api/status", "api/daily?source=home&week=0", "api/daily?source=village&week=0",
                "api/battery?hours=24"] + [f"api/sensors?hours={h}" for h in RANGES]
        fixtures = {u: api(u) for u in urls}
        fixtures["api/events/month"] = meta
        fixtures["api/esp/firmware"] = {"commands": False}  # the real one asks GitHub

        page = (ROOT / "server" / "app" / "static" / "index.html").read_text(encoding="utf-8")
        stub = STUB % json.dumps(fixtures).replace("</", "<\\/")
        page = page.replace("<script>", stub + "<script>", 1)
        page = page.replace("</body>", PROBE % (json.dumps(RANGES), json.dumps(list(SERIES))) + "</body>")
        (tmp / "page.html").write_text(page, encoding="utf-8")

        run = subprocess.run(
            [find_browser(), "--headless=new", "--disable-gpu", "--no-first-run", "--window-size=1300,900",
             f"--user-data-dir={tmp / 'profile'}", "--virtual-time-budget=10000", "--dump-dom",
             (tmp / "page.html").as_uri()],
            capture_output=True, encoding="utf-8", errors="replace", timeout=90)
        m = re.search(r'<pre id="probe">(\{.*?\})</pre>', run.stdout)  # "{": not the probe's own source
        if not m:
            raise AssertionError("the page did not finish rendering:\n" + (run.stdout[-1500:] or run.stderr[-1500:]))
        cls.drawn = json.loads(m.group(1))
        cls.rows = {h: len(fixtures[f"api/sensors?hours={h}"]["rows"]) for h in RANGES}

    def check(self, hours):
        for cls, name in SERIES.items():
            with self.subTest(line=name):
                lines = self.drawn[str(hours)][cls]
                if name == "out":  # hourly and never thinned here: one unbroken line
                    self.assertEqual(len(lines), 1, f"outdoor line pieces: {lines}")
                    self.assertGreaterEqual(lines[0], hours - 1)
                else:  # room: two pieces around the 6 h hole, with every returned row on them
                    self.assertEqual(len(lines), 2, f"{name}: line pieces {lines}")
                    self.assertEqual(sum(lines), self.rows[hours])

    def test_day(self):
        self.check(24)

    def test_week(self):
        self.check(168)

    def test_month(self):
        self.check(720)


if __name__ == "__main__":
    unittest.main()
