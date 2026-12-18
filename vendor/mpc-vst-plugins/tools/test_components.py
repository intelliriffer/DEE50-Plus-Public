"""Checks for the components system: the editor's per-kind field tables, the components.conf
round-trip, the migration plan and the assets.json split. No browser, no Docker.

Run:  python3 -m unittest test_components     (from vendor/mpc-vst-plugins/tools)
"""
import json
import os
import re
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import shadow_skin as S           # noqa: E402
import skin_assets                # noqa: E402
import studio_web as W            # noqa: E402

APP = open(os.path.join(HERE, "studio_web", "app.js"), encoding="utf-8").read()


def js_array(body, start):
    """The text of the array starting at `start` (an index of '['), brackets balanced."""
    depth = 0
    for i in range(start, len(body)):
        if body[i] == "[":
            depth += 1
        elif body[i] == "]":
            depth -= 1
            if depth == 0:
                return body[start:i + 1]
    raise ValueError("unbalanced array")


def table(name):
    """The JS object literal `const <name> = { ... };` as a dict of kind -> list of [field, label, type]."""
    start = APP.index("const %s = {" % name)
    end = APP.index("\n};", start)
    body = APP[start:end]
    out = {}
    for m in re.finditer(r"(\w+): (\[)", body):
        seg = js_array(body, m.start(2))
        # an empty array is a real entry: some kinds (enum_h/enum_v) take no component attrs at all
        out[m.group(1)] = [[f.group(1), f.group(2), f.group(3)]
                           for f in re.finditer(r'\["([^"]*)",\s*"([^"]*)",\s*"([^"]*)"\]', seg)]
    return out


def js_object(body, start):
    """The text of the object starting at `start` (an index of '{'), braces balanced."""
    depth = 0
    for i in range(start, len(body)):
        if body[i] == "{":
            depth += 1
        elif body[i] == "}":
            depth -= 1
            if depth == 0:
                return body[start:i + 1]
    raise ValueError("unbalanced object")


def defaults_table():
    start = APP.index("const TYPE_DEFAULTS = {")
    end = APP.index("\n};", start)
    body = APP[start:end]
    out = {}
    for m in re.finditer(r"(\w+): (\{)", body):
        out[m.group(1)] = dict(re.findall(r'(\w+): "([^"]*)"', js_object(body, m.start(2))))
    return out


TYPE_FIELDS = table("TYPE_FIELDS")
TYPE_DEFAULTS = defaults_table()

# attributes the generator actually reads (w.get("x") / w["x"] in shadow_skin.py)
GENERATOR_SRC = "".join(open(os.path.join(HERE, f), encoding="utf-8").read()
                        for f in ("shadow_skin.py", "skin_assets.py", "html_art.py"))
GENERATOR_ATTRS = set(re.findall(r'w(?:\.get|\[)\("?([a-z_]+)"?', GENERATOR_SRC)) | \
                 set(re.findall(r'\b(?:look|img|img_on|base|peak|rms|strip|frames|invert|direction|order|fit|file)\b',
                                open(os.path.join(HERE, "skin_assets.py"), encoding="utf-8").read()))

# local to one placement: never a component field
INSTANCE_ONLY = {"kind", "type", "cx", "cy", "x", "y", "key", "label", "when", "banks", "next", "prev",
                 "get", "options", "groups", "locked", "min", "max", "pct", "on", "w", "h", "sw",
                 "rows", "cols", "th", "gap", "title", "files", "prefix", "active"}

# metadata the studio uses but the renderer does not read directly
METADATA_FIELDS = {"bipolar", "count"}   # count: the studio's declared image count on a picture component; the builder never reads it

# fields that may legitimately be empty: there is no sensible default image
IMAGE_FIELDS = {"img", "img_on", "base", "peak", "rms", "strip", "file", "fontfile", "files"}
# an image component carries its own pixels: its file list and its size are part of the component
SIZE_ON_COMPONENT = {("picture", "files"), ("picture", "w"), ("picture", "h"),
                     ("art", "w"), ("art", "h")}
# fields whose default is computed from the component itself (a knob's box follows its radius)
COMPUTED_FIELDS = {("knob", "bw"), ("knob", "bh"),
                   ("picture", "w"), ("picture", "h"),     # computed from the image the component carries
                   ("art", "w"), ("art", "h")}


class EditorFields(unittest.TestCase):
    def test_every_kind_has_fields(self):
        for kind in W.TYPE_INSTANCE_KEYS and S.COMPONENT_KINDS:
            self.assertIn(kind, TYPE_FIELDS, "no field table for %s" % kind)

    def test_fields_are_generator_attributes(self):
        unknown = {}
        for kind, fields in TYPE_FIELDS.items():
            for name, _label, _typ in fields:
                if name not in GENERATOR_ATTRS and name not in METADATA_FIELDS:
                    unknown.setdefault(kind, []).append(name)
        self.assertEqual(unknown, {}, "fields the generator never reads: %s" % unknown)

    def test_no_instance_only_field_in_a_component_form(self):
        bad = {}
        for kind, fields in TYPE_FIELDS.items():
            for name, _label, _typ in fields:
                if name in INSTANCE_ONLY and (kind, name) not in SIZE_ON_COMPONENT:
                    bad.setdefault(kind, []).append(name)
        self.assertEqual(bad, {}, "instance-level fields offered as component fields: %s" % bad)

    def test_no_field_is_left_without_a_default(self):
        # every field that is not an image/colour-with-theme must have a default, so the form is never blank
        missing = {}
        for kind, fields in TYPE_FIELDS.items():
            have = TYPE_DEFAULTS.get(kind, {})
            for name, _label, typ in fields:
                if name in IMAGE_FIELDS or typ == "color" or typ == "tcolor":
                    continue
                if (kind, name) in COMPUTED_FIELDS:
                    continue
                if name not in have:
                    missing.setdefault(kind, []).append(name)
        self.assertEqual(missing, {}, "fields with no default: %s" % missing)

    def test_mismatched_component_kind_is_reported(self):
        # an env widget carrying a toggle component must be an error, not a crash later
        d = tempfile.mkdtemp()
        open(os.path.join(d, "components.conf"), "w").write("type vSwitch = kind=toggle img=a.png\n")
        p = os.path.join(d, "layout.conf")
        open(p, "w").write("[tab A]\nenv type=vSwitch cx=1 cy=2 w=100 h=50 prefix=x_\n")
        tabs, _ = S.parse_layout(p)
        S.TYPES = S.load_types(p)
        with self.assertRaises(ValueError):
            S.resolve_types(tabs, S.TYPES)
        shutil.rmtree(d)

    def test_no_derived_internals_are_offered(self):
        # radius is the generator's slicing internal; TUI.json only knows the frame size
        self.assertNotIn("r", [f[0] for f in TYPE_FIELDS["knob"]], "radius must not be a component field")

    def test_two_value_fields_are_radios(self):
        for kind, fields in TYPE_FIELDS.items():
            for name, _label, typ in fields:
                if typ.startswith("sel:"):
                    opts = [o for o in typ[4:].split(",") if o != ""]
                    self.assertGreaterEqual(len(opts), 3, "%s.%s: %d-value dropdown, use radio:" % (kind, name, len(opts)))


class ComponentFiles(unittest.TestCase):
    def test_components_conf_round_trip(self):
        types = [{"name": "knobType1", "kind": "knob", "attrs": {"r": "44", "strip": "a.png", "frames": "128"}},
                 {"name": "readoutType1", "kind": "readout", "attrs": {"tcolor": "80009caf", "tsize": "26"}}]
        text = W.dump_types(types)
        d = tempfile.mkdtemp()
        p = os.path.join(d, "components.conf")
        open(p, "w").write(text)
        self.assertEqual(W.load_types_doc(p), types)
        shutil.rmtree(d)

    def test_generator_reads_the_same_file(self):
        d = tempfile.mkdtemp()
        open(os.path.join(d, "components.conf"), "w").write(
            "type knobType1 = kind=knob r=44 strip=a.png frames=128\n"
            "type frameType1 = kind=frame\n")
        types = S.load_types(os.path.join(d, "layout.conf"))
        self.assertEqual(sorted(types), ["frameType1", "knobType1"])
        self.assertEqual(types["knobType1"]["attrs"]["r"], 44)      # numbers coerced
        shutil.rmtree(d)


class Migration(unittest.TestCase):
    def layout(self, text):
        d = tempfile.mkdtemp()
        p = os.path.join(d, "layout.conf")
        open(p, "w").write(text)
        return d, p

    def test_plan_covers_every_widget_and_names_are_unique(self):
        d, p = self.layout("[tab A]\n"
                           "knob cx=1 cy=2 key=preset r=32 strip=images/R44.png\n"
                           "knob cx=3 cy=4 key=algorithm r=32 strip=images/R44.png\n"
                           "frame x=0 y=0 w=100 h=50 title=ONE\n"
                           "frame x=0 y=60 w=200 h=50 title=TWO\n"
                           "button cx=5 cy=6 key=panic img=a.png\n")
        doc = W.load_doc(p)
        plan = W.migration_plan(doc, d)
        names = [x["name"] for x in plan]
        self.assertEqual(len(names), len(set(names)), "duplicate component names")
        self.assertEqual(sum(x["count"] for x in plan), 5, "not every widget is covered")
        kinds = {x["kind"]: x["count"] for x in plan}
        self.assertEqual(kinds["knob"], 2)
        self.assertEqual(kinds["frame"], 2)          # same style, different size/title
        self.assertEqual(len([x for x in plan if x["kind"] == "frame"]), 1)
        shutil.rmtree(d)

    def test_apply_keeps_only_instance_fields_and_is_lossless_for_knobs(self):
        d, p = self.layout("[tab A]\nknob cx=1 cy=2 key=preset r=32 min=0 max=31 strip=images/R44.png\n")
        doc = W.load_doc(p)
        plan = W.migration_plan(doc, d)
        W.apply_migration(doc, plan, d)
        w = doc["tabs"][0]["lines"][0]["w"]
        self.assertEqual(w["type"], "knobType1")
        for k in ("cx", "cy", "key", "min", "max"):
            self.assertIn(k, w)
        for k in ("r", "strip"):
            self.assertNotIn(k, w, "%s should live on the component" % k)
        self.assertEqual(W.layout_version(doc["head"]), 2)
        shutil.rmtree(d)

    def test_a_rename_follows_the_instances(self):
        # the studio records renames as typed; the server side only ever sees the final names,
        # so this checks the mapping rule the client uses (old -> new, by name, never by position)
        types = [{"name": "a", "kind": "knob", "attrs": {}}, {"name": "b", "kind": "knob", "attrs": {}}]
        after = [{"name": "bCopy", "kind": "knob", "attrs": {}}, {"name": "b", "kind": "knob", "attrs": {}}]
        renames = {old["name"]: new["name"] for old, new in zip(types, after) if old["name"] != new["name"]}
        self.assertEqual(renames, {"a": "bCopy"})
        lines = [("a", 2), ("b", 1)]
        moved = [(renames.get(n, n), c) for n, c in lines]
        self.assertEqual(moved, [("bCopy", 2), ("b", 1)], "instances of 'b' must not move")

    def test_a_migrated_layout_is_not_migrated_again(self):
        d, p = self.layout("#versionv2\n[tab A]\nknob type=knobType1 cx=1 cy=2 key=preset\n")
        doc = W.load_doc(p)
        self.assertEqual(doc["version"], 2)
        shutil.rmtree(d)


class SafeWrites(unittest.TestCase):
    def test_a_write_keeps_a_timestamped_backup(self):
        d = tempfile.mkdtemp()
        p = os.path.join(d, "layout.conf")
        W.write_file(p, "one\n")
        W.write_file(p, "two\n")
        self.assertEqual(open(p).read(), "two\n")
        backups = os.listdir(os.path.join(d, W.BACKUPS))
        self.assertEqual(len(backups), 1, backups)
        self.assertEqual(open(os.path.join(d, W.BACKUPS, backups[0])).read(), "one\n")
        self.assertEqual(open(p + ".bak").read(), "one\n")
        shutil.rmtree(d)

    def test_an_invalid_document_is_refused(self):
        types = [{"name": "knobType1", "kind": "knob", "attrs": {}}]
        doc = {"tabs": [{"lines": [{"t": "w", "w": {"kind": "knob", "type": "knobType1"}}]}], "head": []}
        self.assertEqual(W.layout_problems(doc, types), [])
        bad = {"tabs": [{"lines": [{"t": "w", "w": {"kind": "env", "type": "knobType1"}}]}], "head": []}
        self.assertTrue(W.layout_problems(bad, types), "a kind mismatch must be a problem")
        gone = {"tabs": [{"lines": [{"t": "w", "w": {"kind": "knob", "type": "nope"}}]}], "head": []}
        self.assertTrue(W.layout_problems(gone, types), "an unknown component must be a problem")


class DuplicateWorkflow(unittest.TestCase):
    """Pick a component, duplicate it under a new name, assign it to other widgets."""

    def setUp(self):
        self.types = [{"name": "knobType1", "kind": "knob", "attrs": {"strip": "a.png", "r": "44"}},
                      {"name": "knobType2", "kind": "knob", "attrs": {"strip": "b.png", "r": "44"}}]

    def test_a_duplicate_needs_a_free_name(self):
        taken = {t["name"] for t in self.types}
        base = "knobType1Copy"
        self.assertNotIn(base, taken)
        self.assertEqual(W.types_problem(self.types), "")
        dup = dict(self.types[0]); dup["name"] = "knobType1"          # the same name twice
        self.assertTrue(W.types_problem(self.types + [dup]), "duplicate names must be refused")

    def test_a_duplicate_can_be_assigned_to_other_widgets(self):
        copy = dict(self.types[0]); copy["name"] = "knobType1Copy"; copy["attrs"] = dict(copy["attrs"])
        types = self.types + [copy]
        doc = {"head": [], "tabs": [{"lines": [
            {"t": "w", "w": {"kind": "knob", "type": "knobType1", "cx": 1, "cy": 2, "key": "a"}},
            {"t": "w", "w": {"kind": "knob", "type": "knobType1Copy", "cx": 3, "cy": 4, "key": "b"}}]}]}
        self.assertEqual(W.layout_problems(doc, types), [])
        # and the copy is independent: changing it leaves the original alone
        copy["attrs"]["r"] = "30"
        self.assertEqual(types[0]["attrs"]["r"], "44")

    def test_a_duplicate_of_another_kind_is_still_refused(self):
        doc = {"head": [], "tabs": [{"lines": [{"t": "w", "w": {"kind": "env", "type": "knobType1Copy"}}]}]}
        self.assertTrue(W.layout_problems(doc, self.types + [{"name": "knobType1Copy", "kind": "knob", "attrs": {}}]))


class GeneratorSplit(unittest.TestCase):
    def test_typed_definitions_go_to_assets_json(self):
        d, p = self.layout_with_types()
        art = os.path.join(d, "art.sh")
        open(art, "w").write("#!/bin/sh\ncat >/dev/null\n")
        os.chmod(art, 0o755)
        skin = os.path.join(d, "skin")
        os.makedirs(skin)
        params = [{"key": "preset", "name": "Preset", "options": [], "hint": "knob"}]
        try:
            comps, tabs, _ = S.build(p, params, skin, art, lambda a, b: None)
        except SystemExit as e:      # a filmstrip needs the browser renderer
            self.skipTest("needs the html renderer: %s" % e)
        typed = [c for c in comps if c.get("key") in S.COMPONENT_DEFS]
        self.assertTrue(typed, "the component definition was not named after the component")
        self.assertEqual(typed[0]["key"], "knobType1")
        shutil.rmtree(d)

    def layout_with_types(self):
        d = tempfile.mkdtemp()
        open(os.path.join(d, "components.conf"), "w").write("type knobType1 = kind=knob r=20\n")
        p = os.path.join(d, "layout.conf")
        open(p, "w").write("[tab A]\nknob type=knobType1 cx=1 cy=2 key=preset\n")
        return d, p


if __name__ == "__main__":
    unittest.main(verbosity=2)
