"""The /api/types contract: a component rename must rewrite definitions AND instances, all or nothing.

Every case here is a way the editor could corrupt a project; each one must either do the whole job
or leave both files byte for byte as they were.
"""
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import shadow_skin as S
import studio_web as W

PROJECT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class RenameIsAllOrNothing(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="types-api-")
        self.layout = os.path.join(self.dir, "layout.conf")
        shutil.copy(os.path.join(PROJECT, "layout.conf"), self.layout)
        shutil.copy(os.path.join(PROJECT, "components.conf"), os.path.join(self.dir, "components.conf"))
        self.types_path = os.path.join(self.dir, "components.conf")
        self.types = [{"name": n, "kind": t["kind"], "attrs": t["attrs"]}
                      for n, t in S.parse_types(self.types_path).items()]
        self.before_types = read(self.types_path)
        self.before_layout = read(self.layout)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def renamed(self, old, new):
        return [dict(t, name=new) if t["name"] == old else t for t in self.types]

    def instances(self, name):
        tabs, _ = S.parse_layout(self.layout)
        return [w for t in tabs for w in t["widgets"] if w.get("type") == name]

    def assertUntouched(self):
        self.assertEqual(read(self.types_path), self.before_types)
        self.assertEqual(read(self.layout), self.before_layout)

    def test_rename_rewrites_definition_and_every_instance(self):
        self.assertTrue(self.instances("dbPager"), "fixture needs instances of dbPager")
        W.save_types(self.dir, self.layout, self.renamed("dbPager", "dbPagerX"), {"dbPager": "dbPagerX"})
        self.assertNotIn("dbPager", list(S.parse_types(self.types_path)))
        self.assertEqual(len(self.instances("dbPagerX")), 2)
        self.assertFalse(self.instances("dbPager"))
        doc = W.load_doc(self.layout)
        self.assertEqual(W.layout_problems(doc, W.load_types_doc(self.types_path)), [])

    def test_rename_without_instances_is_refused_and_rolled_back(self):
        with self.assertRaises(ValueError) as e:
            W.save_types(self.dir, self.layout, self.renamed("dbPager", "dbPagerX"), {})
        self.assertIn("dbPager", str(e.exception))
        self.assertUntouched()

    def test_rename_to_a_name_that_does_not_exist_is_refused(self):
        with self.assertRaises(ValueError) as e:
            W.save_types(self.dir, self.layout, self.types, {"dbPager": "nope"})
        self.assertIn("not a component", str(e.exception))
        self.assertUntouched()

    def test_kind_change_that_breaks_instances_is_refused_and_rolled_back(self):
        types = [dict(t, kind="knob") if t["name"] == "dbPager" else t for t in self.types]
        with self.assertRaises(ValueError) as e:
            W.save_types(self.dir, self.layout, types, {})
        self.assertIn("dbPager", str(e.exception))
        self.assertUntouched()

    def test_duplicate_names_are_refused(self):
        types = self.types + [dict(self.types[0])]
        with self.assertRaises(ValueError) as e:
            W.save_types(self.dir, self.layout, types, {})
        self.assertIn("duplicate", str(e.exception))
        self.assertUntouched()

    def test_failed_first_save_does_not_leave_an_empty_components_conf(self):
        os.remove(self.types_path)
        with self.assertRaises(ValueError):
            W.save_types(self.dir, self.layout, [dict(self.types[0], kind="nonsense")], {})
        self.assertFalse(os.path.exists(self.types_path), "a refused write must not create the file")
        self.assertEqual(read(self.layout), self.before_layout)

    def test_plain_edit_writes_the_file_and_leaves_the_layout_alone(self):
        types = [dict(t, attrs=dict(t["attrs"], extra_note="1")) if t["name"] == "dbPager" else t
                 for t in self.types]
        W.save_types(self.dir, self.layout, types, {})
        self.assertEqual(S.parse_types(self.types_path)["dbPager"]["attrs"].get("extra_note"), "1")
        self.assertEqual(read(self.layout), self.before_layout)


if __name__ == "__main__":
    unittest.main()


class UnsavedLayoutEditsSurvive(unittest.TestCase):
    """Saving a component must never reload layout.conf over the editor's unsaved work."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="types-unsaved-")
        self.layout = os.path.join(self.dir, "layout.conf")
        shutil.copy(os.path.join(PROJECT, "layout.conf"), self.layout)
        shutil.copy(os.path.join(PROJECT, "components.conf"), os.path.join(self.dir, "components.conf"))
        self.types_path = os.path.join(self.dir, "components.conf")
        self.types = [{"name": n, "kind": t["kind"], "attrs": t["attrs"]}
                      for n, t in S.parse_types(self.types_path).items()]
        self.before_layout = read(self.layout)
        self.doc = W.load_doc(self.layout)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def first_knob(self, doc):
        for tab in doc["tabs"]:
            for it in tab["lines"]:
                if it.get("t") == "w" and it["w"].get("kind") == "knob":
                    return it["w"]
        return None

    def test_layout_file_is_untouched_and_edits_are_kept(self):
        self.doc["head"] = list(self.doc["head"]) + ["# unsaved: moved something"]
        w = self.first_knob(self.doc)
        w["cx"] = 999                      # an unsaved canvas edit
        path, back = W.save_types(self.dir, self.layout, self.types, {}, self.doc)
        self.assertEqual(read(self.layout), self.before_layout, "layout.conf was rewritten")
        self.assertEqual(self.first_knob(back)["cx"], 999, "the unsaved edit was dropped")
        self.assertEqual(read(path), W.dump_types(self.types))

    def test_rename_lands_in_the_returned_document_not_the_file(self):
        old = self.types[0]["name"]
        new = "RenamedByTest"
        types = [dict(t, name=new) if t["name"] == old else t for t in self.types]
        _, back = W.save_types(self.dir, self.layout, types, {old: new}, self.doc)
        self.assertEqual(read(self.layout), self.before_layout, "a rename wrote layout.conf behind the editor")
        used = [it["w"]["type"] for tab in back["tabs"] for it in tab["lines"]
                if it.get("t") == "w" and it["w"].get("type") == new]
        self.assertTrue(used, "the rename never reached the instances")
        self.assertIn(new, [t["name"] for t in back["types"]])
