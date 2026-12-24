import importlib.util
import json
import math
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("analyze_frames", ROOT / "tools" / "analyze_frames.py")
analyzer = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = analyzer
SPEC.loader.exec_module(analyzer)


class FrameAnalysisTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)

    def tearDown(self):
        self.temporary.cleanup()

    def write(self, name, text):
        path = self.root / name
        path.write_text(text, encoding="utf-8")
        return path

    def test_presentmon_metrics(self):
        path = self.write(
            "presentmon.csv",
            "Application,ProcessID,TimeInSeconds,MsBetweenPresents,Dropped\n"
            "game,1,0.000,10,0\n"
            "game,1,0.010,10,0\n"
            "game,1,0.020,10,0\n"
            "game,1,0.030,10,0\n"
            "game,1,0.040,10,0\n"
            "game,1,0.050,10,0\n"
            "game,1,0.060,50,0\n",
        )
        series = analyzer.read_series(path, "A")
        result = analyzer.metrics(series)
        self.assertEqual(result.frames, 7)
        self.assertAlmostEqual(result.mean_ms, 110.0 / 7.0)
        self.assertAlmostEqual(result.avg_fps, 7000.0 / 110.0)
        self.assertAlmostEqual(result.one_percent_low_ms, 50.0)
        self.assertAlmostEqual(result.one_percent_low_fps, 20.0)
        self.assertAlmostEqual(result.p99_ms, 50.0)
        self.assertAlmostEqual(result.p99_fps, 20.0)
        self.assertAlmostEqual(result.median_ms, 10.0)
        self.assertAlmostEqual(result.max_ms, 50.0)

    def test_capframex_semicolon_and_switch(self):
        path = self.write(
            "capframex.csv",
            "\ufeffTime;FrameTime;CPUFrameTime\n"
            "0.000;8;7\n"
            "0.008;12;8\n"
            "0.020;100;9\n"
            "0.028;16;8\n",
        )
        series = analyzer.read_series(path, "B")
        measured = analyzer.metrics(series)
        spikes = analyzer.switch_spikes(series, measured, [0.020], 5.0)
        self.assertEqual(len(spikes), 1)
        self.assertEqual(spikes[0].frames, 1)
        self.assertAlmostEqual(spikes[0].max_ms, 100.0)
        self.assertAlmostEqual(spikes[0].peak_fps, 10.0)
        self.assertEqual(spikes[0].long_frames, 1)
        self.assertAlmostEqual(spikes[0].excess_ms, 86.0)

    def test_relative_loss_and_report(self):
        baseline = self.write("a.csv", "TimeInSeconds,MsBetweenPresents\n0,10\n0.01,10\n")
        modded = self.write("c.csv", "TimeInSeconds,MsBetweenPresents\n0,20\n0.02,20\n")
        report = analyzer.analyze([baseline, modded], ["A", "C"])
        self.assertEqual(report["baseline"], "A")
        self.assertIsNone(report["series"][0]["fps_loss_percent"])
        self.assertAlmostEqual(report["series"][0]["avg_fps"], 100.0)
        self.assertAlmostEqual(report["series"][1]["avg_fps"], 50.0)
        self.assertAlmostEqual(report["series"][1]["fps_loss_percent"], 50.0)
        rendered = analyzer.render_text(report)
        self.assertIn("—", rendered)
        self.assertIn("50.00%", rendered)

    def test_missing_time_column_uses_cumulative_time(self):
        path = self.write("notime.csv", "MsBetweenPresents\n10\n20\n30\n")
        series = analyzer.read_series(path, "A")
        self.assertEqual(series.times, [0.0, 0.01, 0.03])

    def test_rejects_bad_data(self):
        missing = self.write("missing.csv", "TimeInSeconds,Value\n0,10\n")
        with self.assertRaises(analyzer.AnalysisError):
            analyzer.read_series(missing, "A")
        zero = self.write("zero.csv", "MsBetweenPresents\n0\n")
        with self.assertRaises(analyzer.AnalysisError):
            analyzer.read_series(zero, "A")
        backwards = self.write("backwards.csv", "TimeInSeconds,MsBetweenPresents\n1,10\n0,10\n")
        with self.assertRaises(analyzer.AnalysisError):
            analyzer.read_series(backwards, "A")
        malformed = self.write("malformed.csv", "MsBetweenPresents\nnan\n")
        with self.assertRaises(analyzer.AnalysisError):
            analyzer.read_series(malformed, "A")

    def test_cli_writes_json(self):
        capture = self.write("a.csv", "MsBetweenPresents\n10\n10\n")
        output = self.root / "report.json"
        completed = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "analyze_frames.py"), str(capture), "--json", str(output)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=False,
        )
        self.assertEqual(completed.returncode, 0, completed.stderr)
        self.assertIn("Avg FPS", completed.stdout)
        report = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(report["series"][0]["frames"], 2)
        self.assertTrue(math.isfinite(report["series"][0]["avg_fps"]))


if __name__ == "__main__":
    unittest.main()
