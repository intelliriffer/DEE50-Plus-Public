"""The options= field must survive any number of editor saves.

A value that an older editor had nested ('['[\'A\'...']']') used to gain another level on every
save, because the writer escaped the backslashes that were already there. These tests pin the
behaviour down: whatever the editor sends, the file gets a flat list and the next save is identical.
"""
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(HERE))))

import shadow_skin as S  # noqa: E402
import studio              # noqa: E402
import studio_web as W     # noqa: E402

CORRUPT = [
    "['RATIO', 'FIXED']",
    '["[\'RATIO\'", " \'FIXED\']"]',
]


class OptionsNeverGrow(unittest.TestCase):
    def widget(self, options):
        w = {"kind": "enum_h", "cx": 1160, "cy": 170, "key": "op1_osc_mode", "sw": 76}
        if options is not None:
            w["options"] = options
        return w

    def test_corrupted_values_are_healed_on_write(self):
        for bad in CORRUPT:
            line = studio.conf_line(self.widget(bad))
            self.assertIn('options="RATIO,FIXED"', line, "not healed: %r -> %s" % (bad, line))

    def test_three_saves_are_byte_identical(self):
        w = self.widget(CORRUPT[1])
        lines = []
        for _ in range(3):
            line = studio.conf_line(w)
            lines.append(line)
            w = S.parse_widget(line)          # what the next load hands the editor
        self.assertEqual(lines[0], lines[1])
        self.assertEqual(lines[1], lines[2])
        self.assertNotIn("\\", lines[0])

    def test_a_plain_list_is_written_flat(self):
        self.assertEqual(studio.conf_line(self.widget(["RATIO", "FIXED"])),
                         studio.conf_line(self.widget("RATIO,FIXED")))

    def test_component_types_are_healed_too(self):
        text = W.dump_types([{"name": "enumX", "kind": "enum_h", "attrs": {"options": CORRUPT[1]}}])
        self.assertIn("options=RATIO,FIXED", text)


class SavePathHealsIt(unittest.TestCase):
    """The real /api/save: a stale tab that still holds a nested value cannot poison the file."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="opt-round-")
        for f in ("layout.conf", "components.conf", "module.json"):
            src = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(HERE))), f)
            if os.path.exists(src):
                shutil.copy(src, os.path.join(self.dir, f))
        self.layout = os.path.join(self.dir, "layout.conf")

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_saving_a_corrupted_document_writes_a_clean_file(self):
        doc = W.load_doc(self.layout)
        hit = 0
        for tab in doc["tabs"]:
            for it in tab["lines"]:
                if it.get("t") == "w" and it["w"].get("kind", "").startswith("enum"):
                    it["w"]["options"] = CORRUPT[1]
                    hit += 1
        self.assertGreater(hit, 0, "the fixture has no enum widgets")
        W.write_file(self.layout, W.dump_doc(doc))          # what /api/save does
        text = open(self.layout, encoding="utf-8").read()
        self.assertNotIn("\\", text)
        saved = S.parse_layout(self.layout)[0]
        for tab in saved:
            for w in tab["widgets"]:
                if w.get("options"):
                    self.assertEqual(w["options"], ["RATIO", "FIXED"])
        # and a second save of the reloaded document changes nothing
        again = W.dump_doc(W.load_doc(self.layout))
        self.assertEqual(again, text)


if __name__ == "__main__":
    unittest.main()
