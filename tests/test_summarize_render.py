import csv
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import summarize_render as render


class RenderSummaryTests(unittest.TestCase):
    def test_recorded_steps_ignore_intermediate_views_and_missing_axes(self):
        views = [dict(view=i, x=x, y=y, complete=i * 10)
                 for i, (x, y) in enumerate([(0, 0), (1, 0), (10, 0), (10, 20)])]
        self.assertEqual(render.directions(views, [0, 2, 3]),
                         {"right": (20, 10), "down": (30, 20)})
        self.assertEqual(render.directions(views, [2, 2, 3]), {"down": (30, 20)})
        self.assertEqual(render.directions(views, [0, 0, 0]), {})

    def test_legacy_trace_ignores_diagonal_and_reverse_motion(self):
        views = [dict(x=x, y=y, complete=7) for x, y in [(0, 0), (2, 2), (1, 2), (1, 3)]]
        self.assertEqual(render.directions(views), {"down": (7, 1)})

    def test_bom_partial_and_nonfinite_samples(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "trace.csv"
            path.write_text("1,2", encoding="utf-8-sig")
            self.assertEqual(render.values(path), [1, 2])
            for row in ("1", "1,nan", "1,inf", "1,2,3"):
                path.write_text("a,b\n" + row, encoding="utf-8")
                with self.assertRaises(ValueError):
                    render.trace(path)

    def test_group_only_numeric_suffixes_and_skip_unrelated_directories(self):
        def sample(path):
            return dict(id=path.name, complete=1, lastComplete=2, busy=0.0)

        with tempfile.TemporaryDirectory() as folder, patch.object(render, "summarize", sample):
            root = Path(folder)
            (root / "images").mkdir()
            for name in ("a-book", "a-route", "a-route-2"):
                (root / name).mkdir()
                (root / name / "views.csv").touch()
            render.main(root)
            with (root / "summary.csv").open() as file:
                groups = [(r["case"], r["runs"], r["unfinished"]) for r in csv.DictReader(file)]
            self.assertEqual(groups, [("a-book", "1", "0"), ("a-route", "2", "0")])


if __name__ == "__main__":
    unittest.main()
