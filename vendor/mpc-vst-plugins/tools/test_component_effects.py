"""Every editor field of every component kind must have an effect: change it and the render changes.

Uses the studio's own renderer (no Docker, no browser), so it runs in a second.

Run:  python3 -m unittest test_component_effects -v
"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import shadow_skin as S            # noqa: E402
import studio_web as W             # noqa: E402
import test_components as T        # noqa: E402  (the field tables, parsed from the editor)

APP = T.APP
# a value that is clearly different from any default, per field type
DEFAULT_OF = {"radio:Titillium Web,Roboto": "Titillium Web", "sel:,left,center,right": "left",
             "sel:,400,600,700": "600", "radio:,dotmatrix": "", "radio:cover,stretch": "contain",
             "radio:rows,cols": "rows", "radio:,top,side": "", "radio:,upper": ""}
ALT = {"file": None, "color": "ff00ff", "tcolor": "ff00ff", "on": "1", "f": "7", "n": "7", "s": "zzz",
       "radio:1,0": "0", "radio:,dotmatrix": "dotmatrix", "radio:cover,stretch": "stretch",
       "radio:rows,cols": "cols", "radio:,top,side": "top", "radio:,upper": "upper",
       "radio:Titillium Web,Roboto": "Roboto"}


# fields with no visual effect by design (metadata, or only meaningful in another layout)
NO_EFFECT = {("knob", "bipolar"), ("knob", "lay")}
# only visible in another state or with data the harness does not have
STATE_DEPENDENT = {("button", "img_on"), ("toggle", "img_on"), ("list", "img_on"),
                   ("picture", "fit"), ("art", "fit"),
                   # studio-only: how many image rows the component declares, and the list itself
                   ("picture", "count"), ("picture", "files"),
                   # the row text needs numbered parameters (<key>_1..N); the harness has none
                   ("list", "talign"), ("list", "tsize"), ("list", "tcolor"), ("list", "tweight"),
                   ("list", "tfont"), ("list", "tx"), ("list", "ty"), ("list", "ttw"),
                   ("list", "tth"), ("list", "tpad"), ("list", "order"),
                   # the text kind is drawn by the device's own text renderer
                   ("text", "font")}


def alt_value(typ, cur, default):
    if typ.startswith("sel:") or typ.startswith("radio:"):
        opts = typ.split(":", 1)[1].split(",")          # "" is a real option (the default)
        other = [o for o in opts if o != cur and o != default]
        return other[0] if other else None
    if typ == "look":
        return None          # the valid looks are per kind; covered by the editor dropdown itself
    if typ in ("f", "n"):
        return str((int(float(cur)) if cur else 0) + 7)
    if typ in ("color", "tcolor"):
        return "ff00ff"
    if typ == "on":
        return "1" if cur != "1" else "0"
    return "zzz"


class EveryFieldHasAnEffect(unittest.TestCase):
    def setUp(self):
        self.dir = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))   # the project folder
        self.head = W.load_doc(os.path.join(self.dir, "layout.conf"))["head"]
        self.types = W.load_types_doc(os.path.join(self.dir, "components.conf"))
        self.by_kind = {}
        for t in self.types:
            self.by_kind.setdefault(t["kind"], t)
        self.params = self.params_of()
        # another real image to swap in (the harness must not test with a path that does not exist)
        imgs = [t["attrs"].get("img") or t["attrs"].get("strip") for t in self.types]
        OTHER_IMAGE = {}
        for t in self.types:
            for k in ("img", "img_on", "strip", "file"):
                cur = t["attrs"].get(k)
                if not cur:
                    continue
                alt = next((i for i in imgs if i and i != cur), None)
                if alt:
                    OTHER_IMAGE.setdefault(t["kind"], alt)
        self.other_image = OTHER_IMAGE

    def params_of(self):
        """The parameter list the renderer needs, straight from the plugin's params.h-free doc."""
        import json
        try:
            doc = json.load(open(os.path.join(self.dir, "build", "params.json")))
            return doc
        except Exception:
            return [{"key": "preset", "name": "Preset", "options": [], "hint": "knob"},
                    {"key": "algorithm", "name": "Algorithm", "options": [], "hint": "knob"},
                    {"key": "panic", "name": "Panic", "options": [], "hint": "button"}]

    def render(self, w):
        r = W.render(self.head, [w], {p["key"]: p for p in self.params}, self.dir)
        it = r["items"][0]
        return it.get("error") or (it.get("svg", "") + it.get("live", "") + str(it.get("box")))

    def widget(self, t, overrides=None):
        attrs = dict(t["attrs"])
        attrs.update(overrides or {})
        w = dict(attrs)
        w["kind"] = t["kind"]
        w["type"] = t["name"]
        for k, v in S.TEMPLATE_SIZES.get(t["kind"], {}).items() if hasattr(S, "TEMPLATE_SIZES") else []:
            w.setdefault(k, v)
        # instance data the renderer needs
        w.setdefault("key", self.params[0]["key"])
        if t["kind"] in ("frame", "list", "picture", "art"):
            w.setdefault("x", 40); w.setdefault("y", 40); w.setdefault("w", 200); w.setdefault("h", 100)
        else:
            w.setdefault("cx", 400); w.setdefault("cy", 300)
        for k, v in (("w", 120), ("h", 40), ("rows", 4), ("cols", 2), ("th", 30), ("gap", 4), ("sw", 60)):
            if t["kind"] in ("readout", "stepper", "menu", "popup", "list", "meter", "slider_v", "slider_h", "enum_h"):
                w.setdefault(k, v)
        if t["kind"] == "knob":
            w.setdefault("r", 44)
        if t["kind"] == "frame":
            w.setdefault("title", "T")
        return S._coerce_widget(w)      # the server coerces component attributes the same way

    def test_every_field_changes_the_render(self):
        missing = []
        checked = 0
        for kind, t in sorted(self.by_kind.items()):
            base = self.render(self.widget(t))
            for name, _label, typ in T.TYPE_FIELDS.get(kind, []):
                if (kind, name) in NO_EFFECT or (kind, name) in STATE_DEPENDENT:
                    continue                      # metadata, another layout, or another state
                if kind == "readout" and name == "style" and str(t["attrs"].get("box", "1")) == "0":
                    continue                      # no background: the dot-matrix panel is not drawn
                if kind == "knob" and name in ("bw", "bh") and t["attrs"].get("lay") != "side":
                    continue                      # the side cell's box: only used by lay=side
                if typ in ("file", "images"):
                    if not (t["attrs"].get(name) or ""):
                        continue                  # nothing to change: an empty image field
                    val = self.other_image.get(kind)   # a real, different image of the same kind
                    if not val:
                        continue
                    got = self.render(self.widget(t, {name: val}))
                    checked += 1
                    if got == base:
                        missing.append("%s.%s (%s: %r -> %r)"
                                       % (kind, name, typ, t["attrs"].get(name, ""), val))
                    continue
                cur = t["attrs"].get(name, "")
                if typ in ("color", "tcolor") and not cur:
                    continue                      # theme-coloured: changing it is the point, but no default to swap
                dflt = (S.component_defaults(kind).get(name) or "")
                val = alt_value(typ, cur, dflt)
                if val is None:
                    continue
                got = self.render(self.widget(t, {name: val}))
                checked += 1
                if got == base:
                    missing.append("%s.%s (%s: %r -> %r)" % (kind, name, typ, cur, val))
        self.assertEqual(missing, [], "fields with no effect on the render:\n  " + "\n  ".join(missing))
        self.assertGreater(checked, 20, "the test should be checking every field")


if __name__ == "__main__":
    unittest.main(verbosity=2)
