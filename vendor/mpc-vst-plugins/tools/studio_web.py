#!/usr/bin/env python3
"""Skin studio in the browser: a local editor for layout.conf (`studio.py serve`).

    studio.py serve [layout.conf | vst.json] [--params params.json] [--open] [--port 8765] [--host 127.0.0.1]

Without a layout the page opens on a start screen (recent layouts, a folder browser, new layouts); a port's
vst.json opens its layout with its parameters. The launchers at the repo root (SkinStudio.command / .bat / .sh)
run `serve --open`, so a double-click opens the editor in the default browser.

Serves tools/studio_web/ and a small JSON API. The page edits the layout; this side reads and writes it and
draws every widget with the browser renderer's own SVG (html_art.Art, styled by tools/html_art/default.css and
the layout's art_css=), so the canvas shows what `"art": "html"` bakes. The shadow_art renderer (the default)
draws the same geometry with its bitmap font; `studio.py preview` on a built skin shows that exactly.

Only the layout's own folder is served (/files/...) and written (save, CSS, uploads); writes need an X-Studio
header, which a page from another site can't send without a CORS preflight this server never answers.
Standard library only.

API (JSON):
  GET  /api/doc                      the layout as a document (below), the parameters, renderer defaults;
                                     {open: true, recent, ...} when no layout is open yet
  POST /api/browse {dir}             a folder's subfolders and layout / vst.json / parameter files
  POST /api/open {path, params, create}  edit a .conf or a port's vst.json (create: "empty" | "auto")
  POST /api/quit                     stop the server
  POST /api/render {head, widgets}   -> {vars, td3, css, items: [{svg, live, box, open, alts, warn}]} per widget
  POST /api/parse  {line}            -> {w} (a widget line typed by hand)
  POST /api/save   {head, tabs}      writes the layout (x.new, then renamed over it; the first save keeps x.bak)
  POST /api/file   {name, text}      writes a text file next to the layout (the art_css stylesheet)
  POST /api/upload?name=F            raw body -> a file next to the layout, or in one folder (images/x.png):
                                     images (tools/skin_assets.py), fonts, stylesheets

Document: {head: [raw lines before the first tab], tabs: [{name, lines: [item]}]}, where an item is
{t: "w", w: {...}, raw} (a widget), {t: "q", title, keys, raw} (a qlinks line) or {t: "x", raw} (comments,
blank lines). An item whose fields still match its raw line is written back as that line, so loading and
saving without edits reproduces the file exactly.
"""
import base64
import copy
import json
import os
import re
import shlex
import time
import sys
import threading
import webbrowser
from html import escape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, unquote, urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import html_art  # noqa: E402
import shadow_skin  # noqa: E402
import skin_assets  # noqa: E402
import studio  # noqa: E402

WEB = os.path.join(HERE, "studio_web")
Y_OFF, W, H = shadow_skin.Y_OFF, shadow_skin.W, shadow_skin.H
THEME_GLOBALS = ("TD3", "FONT_LABEL_PATH") + tuple(shadow_skin.THEME_KEYS.values())
DEFAULTS = {k: getattr(shadow_skin, k) for k in THEME_GLOBALS}
TYPES = {".html": "text/html", ".js": "text/javascript", ".css": "text/css", ".svg": "image/svg+xml",
         ".ttf": "font/ttf", ".otf": "font/otf", ".woff": "font/woff", ".woff2": "font/woff2", ".png": "image/png",
         ".json": "application/json", ".conf": "text/plain", ".txt": "text/plain", ".jpg": "image/jpeg",
         ".jpeg": "image/jpeg", ".webp": "image/webp", ".gif": "image/gif"}


# ---------------------------------------------------------------- the layout as a document

LAYOUT_VERSION_MARK = "#versionv2"


def layout_version(head):
    for line in head:
        if line.strip() == LAYOUT_VERSION_MARK:
            return 2
        if line.strip() and not line.strip().startswith("#"):
            break
    return 1


def load_doc(path):
    head, tabs = [], []
    for raw in open(path, encoding="utf-8").read().split("\n"):
        line = raw.strip()
        m = re.match(r"\[tab (.+)\]$", line)
        if m:
            tabs.append({"name": m.group(1).strip(), "raw": raw, "lines": []})
        elif not tabs:
            head.append(raw)
        elif not line or line.startswith("#") or line.startswith("qlinks_track"):
            tabs[-1]["lines"].append({"t": "x", "raw": raw})
        elif line.startswith("qlinks"):
            m = re.match(r'qlinks\s+"([^"]+)"\s*=\s*(.+)$', line)
            tabs[-1]["lines"].append({"t": "q", "title": m.group(1), "raw": raw,
                                      "keys": [k.strip() for k in m.group(2).split(",") if k.strip()]})
        else:
            tabs[-1]["lines"].append({"t": "w", "w": shadow_skin.parse_widget(line), "raw": raw})
    if tabs and tabs[-1]["lines"] and tabs[-1]["lines"][-1] == {"t": "x", "raw": ""}:
        tabs[-1]["lines"].pop()   # the file's final newline
    elif not tabs and head and head[-1] == "":
        head.pop()
    return {"head": head, "tabs": tabs, "version": layout_version(head)}


# local to one placement: position, size, caption and the parameter's own data.
# everything else (images, filmstrip, colours, fonts, style flags, focus) is the component's.
COMPONENT_KINDS = shadow_skin.COMPONENT_KINDS

TYPE_INSTANCE_KEYS = {"kind", "type", "cx", "cy", "x", "y", "key", "label", "when", "banks",
                      "next", "prev", "get", "options", "locked", "groups", "min", "max", "pct",
                      "on", "w", "h", "sw", "rows", "cols", "th", "gap", "title", "files", "prefix", "active"}


def load_types_doc(path):
    """components.conf -> [{"name", "kind", "attrs"}] (attrs stay strings; order kept)."""
    if not os.path.exists(path):
        return []
    out, cur, body = [], None, ""
    for raw in open(path, encoding="utf-8"):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        m = re.match(r"type\s+(\S+)\s*=\s*(.*)$", line)
        if m:
            cur = {"name": m.group(1), "kind": "", "attrs": {}}
            out.append(cur)
            body = m.group(2)
            parts = shlex.split(body)
        elif cur and raw[:1].isspace():
            parts = shlex.split(line)
        else:
            continue
        for t in parts:
            k, _, v = t.partition("=")
            if not k:
                continue
            if k == "kind":
                cur["kind"] = v
            else:
                cur["attrs"][k] = v
    return out


def types_problem(types):
    """Why this component list must not be written (empty/duplicate names, bad kinds)."""
    names = [t.get("name", "") for t in types]
    if any(not n or " " in n for n in names):
        return "every component needs a name without spaces"
    if len(names) != len(set(names)):
        dup = [n for n in set(names) if names.count(n) > 1]
        return "duplicate component names: %s" % ", ".join(sorted(dup))
    for t in types:
        if t.get("kind") not in COMPONENT_KINDS:
            return "%s: unknown kind %r" % (t.get("name"), t.get("kind"))
    return ""


def layout_problems(doc, types):
    """Every reason this document must not be written: unknown components, kind mismatches, bad kinds."""
    by_name = {t["name"]: t for t in types}
    problems = []
    for tab in doc.get("tabs", []):
        for it in tab.get("lines", []):
            if it.get("t") != "w":
                continue
            w = it["w"]
            name = w.get("type")
            where = "%s %s" % (w.get("kind"), w.get("key") or w.get("label") or "")
            if w.get("kind") not in COMPONENT_KINDS:
                problems.append("%s: unknown kind" % where)
            if not name:
                continue
            t = by_name.get(name)
            if t is None:
                problems.append("%s: component %r does not exist" % (where, name))
            elif t["kind"] != w["kind"]:
                problems.append("%s: component %r is a %s" % (where, name, t["kind"]))
    return problems


def dump_types(types):
    """[{"name", "kind", "attrs"}] -> the text of components.conf."""
    lines = ["# Reusable components: type <Name> = kind=<kind> <attributes>", ""]
    for t in types:
        parts = ["kind=%s" % t["kind"]]
        for k, v in t.get("attrs", {}).items():
            if k == "options":
                v = ",".join(shadow_skin._options_list(v))
            parts.append("%s=%s" % (k, shlex.quote(str(v)) if any(c.isspace() for c in str(v)) else v))
        lines.append("type %s = %s" % (t["name"], " ".join(parts)))
    return "\n".join(lines) + "\n"


TYPE_INSTANCE_LINE_KEYS = ("cx", "cy", "x", "y", "key", "label", "when", "banks",
                           "next", "prev", "get", "options", "groups", "locked",
                           "min", "max", "pct",
                           "on", "w", "h", "sw", "rows", "cols", "th", "gap", "title", "files",
                           "prefix", "active",
                           "tsize", "tcolor")


def type_line(w):
    """A widget that references a component: only kind, type= and its instance fields."""
    parts = [w["kind"], "type=%s" % w["type"]]
    for k in TYPE_INSTANCE_LINE_KEYS:
        if k in w and w[k] is not None and (w[k] != "" or k in ("label", "title")):
            # a list must never reach str(): str(["A", "B"]) is "['A', 'B']", which nests on every save
            v = ",".join(shadow_skin._options_list(w[k])) if k == "options" else str(w[k])
            quote = (k == "options" or v == "" or any(c.isspace() for c in v))   # label="" is explicit
            parts.append("%s=%s" % (k, '"%s"' % v.replace('"', '\\"') if quote else v))
    return " ".join(parts)


def knob_frame(base_dir, strip):
    """(radius, frames) from a knob filmstrip: frame = the image's short side."""
    path = skin_assets.asset_path(base_dir, strip)
    w, h = skin_assets.image_size(path)
    if not w or not h:
        return None
    frame, count = (w, h // w) if h >= w and h % w == 0 else (h, w // h)
    return (frame - 10) // 2, count


def widget_signature(w, base_dir):
    """(signature, component attributes) for one widget. Knobs with a filmstrip are grouped by that
    filmstrip (and bipolar flag) with the radius taken from the frame; every other control is grouped
    by its whole appearance."""
    if w["kind"] == "knob" and w.get("strip"):
        fr = knob_frame(base_dir, w["strip"])
        if fr:
            r, frames = fr
            bip = bool(w.get("bipolar"))
            attrs = {"r": r, "strip": w["strip"], "frames": frames}
            if bip:
                attrs["bipolar"] = 1
            return ("knob-strip", w["strip"], bip), attrs
    attrs = {k: v for k, v in w.items() if k not in TYPE_INSTANCE_KEYS}
    sig = (w["kind"], tuple(sorted((k, str(v)) for k, v in attrs.items())))
    return sig, attrs


def migration_plan(doc, base_dir):
    """One component per distinct appearance across every control kind."""
    groups, order = {}, []
    for tab in doc["tabs"]:
        for it in tab["lines"]:
            if it["t"] != "w":
                continue
            w = it["w"]
            sig, attrs = widget_signature(w, base_dir)
            if sig not in groups:
                groups[sig] = {"kind": w["kind"], "attrs": attrs, "count": 0, "uses": [], "_sig": sig}
                order.append(sig)
            groups[sig]["count"] += 1
            groups[sig]["uses"].append("%s:%s" % (tab["name"], w.get("label") or w.get("key") or w["kind"]))
    per = {}
    plan = []
    for sig in order:
        g = groups[sig]
        per[g["kind"]] = per.get(g["kind"], 0) + 1
        plan.append({"name": "%sType%d" % (g["kind"], per[g["kind"]]), "kind": g["kind"],
                     "attrs": g["attrs"], "count": g["count"], "uses": g["uses"], "_sig": g["_sig"],
                     "focus": str(g["attrs"].get("focus", "1")).lower() not in ("0", "no", "off", "false")})
    return plan


def apply_migration(doc, plan, base_dir):
    """Assign every widget its component; only the instance fields stay on the widget."""
    by_sig = {}
    for p in plan:
        sig = p.get("_sig")
        if sig is None:   # a plan without signatures (older client): rebuild the key the old way
            sig = (("knob-strip", p["attrs"]["strip"], bool(p["attrs"].get("bipolar")))
                   if p["kind"] == "knob" and p["attrs"].get("strip")
                   else (p["kind"], tuple(sorted((k, str(v)) for k, v in p["attrs"].items()))))
        by_sig[sig] = p["name"]
    for tab in doc["tabs"]:
        for it in tab["lines"]:
            if it["t"] != "w":
                continue
            w = it["w"]
            sig, _ = widget_signature(w, base_dir)
            name = by_sig.get(sig)
            if not name:
                continue
            for k in list(w):
                if k not in TYPE_INSTANCE_KEYS:
                    del w[k]
            w["type"] = name
    if LAYOUT_VERSION_MARK not in [l.strip() for l in doc["head"]]:
        doc["head"].insert(0, LAYOUT_VERSION_MARK)


def item_line(it):
    if it["t"] == "x":
        return it["raw"]
    if it["t"] == "q":
        line = 'qlinks "%s" = %s' % (it["title"], ",".join(it["keys"]))
        old = re.match(r'\s*qlinks\s+"([^"]+)"\s*=\s*(.+)$', it.get("raw") or "")
        if old and old.group(1) == it["title"] and [k.strip() for k in old.group(2).split(",") if k.strip()] == it["keys"]:
            return it["raw"]
        return line
    w = it["w"]
    if w.get("type"):
        return type_line(w)
    if it["w"].get("options"):        # options are always rewritten: a stale line may be nested
        return studio.conf_line(it["w"])
    if it.get("raw"):
        try:
            if shadow_skin.parse_widget(it["raw"].strip()) == w:
                return it["raw"]
        except ValueError:
            pass
    return studio.conf_line(w)


def save_types(dir_, layout_path, types, renames=None, doc=None):
    """Write components.conf and, for renames, every instance that uses the old name -- all or nothing.

    A rename must never touch one side only: the definition is written first, the instances are
    rewritten with it, and the whole layout is validated. Any problem puts both files back exactly
    as they were and raises ValueError. Returns (components path, the reloaded document).

    doc=: the editor's own (possibly unsaved) document. Its renames are applied in memory and
    layout.conf is NOT rewritten, so saving components never throws away unsaved layout edits."""
    path = os.path.join(dir_, "components.conf")
    bad = types_problem(types)
    if bad:
        raise ValueError(bad)
    names = {t["name"] for t in types}
    renames = {k: v for k, v in (renames or {}).items() if k != v}
    missing = sorted({v for v in renames.values() if v not in names})
    if missing:
        raise ValueError("rename: %s is not a component" % ", ".join(missing))
    had_types = os.path.exists(path)
    before_types = open(path, encoding="utf-8").read() if had_types else None
    before_layout = open(layout_path, encoding="utf-8").read()
    editing = doc is not None
    try:
        write_file(path, dump_types(types), validate=lambda tmp: validate_types_file(tmp, types))
        if editing:                          # the editor's unsaved document: never touch layout.conf
            doc = dict(doc)
            doc["tabs"] = [dict(tab, lines=[dict(it) for it in tab.get("lines", [])]) for tab in doc.get("tabs", [])]
        else:
            doc = load_doc(layout_path)      # always checked: a rename must never orphan an instance
        if renames:
            for tab in doc["tabs"]:
                for it in tab["lines"]:
                    if it.get("t") == "w" and it["w"].get("type") in renames:
                        it["w"]["type"] = renames[it["w"]["type"]]
        problems = layout_problems(doc, types)
        if problems:
            raise ValueError("; ".join(problems[:3]))
        if renames and not editing:
            write_file(layout_path, dump_doc(doc))
            snapshot_layout(layout_path)        # the save, mirrored next to it
        doc["types"] = types
        return path, doc
    except Exception:
        if before_types is None:             # there was no components.conf: do not leave an empty one
            if os.path.exists(path):
                os.remove(path)
        else:
            write_file(path, before_types)
        if not editing:
            write_file(layout_path, before_layout)
        raise


LAYOUT_SNAPSHOT = "layout-v2-last.conf"   # last saved v2 layout, next to the layout (a safety net)


def snapshot_layout(path):
    """After a successful save, copy the layout to <dir>/layout-v2-last.conf so the copy is byte-for-byte the
    last good save. Only a v2 layout is kept: an old v1 file (a stray copy, a bad migration) can never overwrite
    the snapshot. Returns the snapshot path, or None when nothing was written."""
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except OSError:
        return None
    if "#versionv2" not in text:
        return None
    out = os.path.join(os.path.dirname(os.path.abspath(path)), LAYOUT_SNAPSHOT)
    try:                       # a plain atomic write: the mirror is a copy, not a save -- it must not
        tmp = out + ".tmp"     # add its own .bak / backups/ churn (write_file's backup logic is for the
        with open(tmp, "w", encoding="utf-8") as f:   # real layout.conf and stays exactly as it was)
            f.write(text)
        os.replace(tmp, out)
    except OSError:
        return None
    return out


def dump_doc(doc):
    out = list(doc["head"])
    for tab in doc["tabs"]:
        m = re.match(r"\s*\[tab (.+)\]\s*$", tab.get("raw") or "")
        out.append(tab["raw"] if m and m.group(1).strip() == tab["name"] else "[tab %s]" % tab["name"])
        out += [item_line(it) for it in tab["lines"]]
    return "\n".join(out) + "\n"


BACKUPS = "backups"          # every write keeps the previous version here, timestamped
KEEP_BACKUPS = 50


def validate_layout_file(p, expect_widgets=None):
    """A layout about to replace the real one must parse, keep its widget count and carry clean options."""
    tabs, _ = shadow_skin.parse_layout(p)
    n = sum(len(t["widgets"]) for t in tabs)
    if expect_widgets is not None and n != expect_widgets:
        raise ValueError("layout: %d widgets on disk, %d in the editor" % (n, expect_widgets))
    for t in tabs:
        for w in t["widgets"]:
            for o in w.get("options") or []:
                if "\\" in str(o) or str(o).startswith("[") or str(o).endswith("]"):
                    raise ValueError("%s %s: option %r looks corrupted"
                                     % (w.get("kind"), w.get("key") or w.get("label") or "", o))
            if S_parse_roundtrip(w) is False:
                raise ValueError("%s %s: this line does not read back"
                                 % (w.get("kind"), w.get("key") or w.get("label") or ""))
    return tabs


def S_parse_roundtrip(w):
    """True when the line written for this widget reads back as the same widget."""
    import studio
    try:
        return shadow_skin.parse_widget(studio.conf_line(w)) == w
    except Exception:
        return False


def validate_types_file(p, types):
    """The components file about to be written must read back as exactly these components."""
    got = shadow_skin.parse_types(p)
    want = {}
    for t in types:
        attrs = shadow_skin._coerce_widget(dict(t.get("attrs") or {}))
        want[t["name"]] = {"kind": t["kind"], "attrs": attrs}
    if got != want:
        raise ValueError("components.conf would not read back as the editor's components")
    for t in got.values():
        for o in t["attrs"].get("options") or []:
            if "\\" in str(o):
                raise ValueError("component options look corrupted: %r" % o)
    return got


def write_file(path, data, validate=None):
    """x.new, then renamed over x. The version being replaced is kept as x.bak and, timestamped,
    in backups/ next to it -- hours of work must never be lost to a bad write."""
    mode = "wb" if isinstance(data, bytes) else "w"
    if os.path.exists(path):
        with open(path, "rb") as src:
            old = src.read()
        if not os.path.exists(path + ".bak"):
            with open(path + ".bak", "wb") as bak:
                bak.write(old)
        folder = os.path.join(os.path.dirname(path) or ".", BACKUPS)
        try:
            os.makedirs(folder, exist_ok=True)
            stamp = time.strftime("%Y%m%d-%H%M%S")
            base = os.path.basename(path)
            dest = os.path.join(folder, "%s.%s" % (base, stamp))
            n = 1
            while os.path.exists(dest):
                dest = os.path.join(folder, "%s.%s-%d" % (base, stamp, n))
                n += 1
            with open(dest, "wb") as f:
                f.write(old)
            old_ones = sorted(f for f in os.listdir(folder) if f.startswith(base + "."))
            for f in old_ones[:-KEEP_BACKUPS]:
                os.remove(os.path.join(folder, f))
        except OSError:
            pass                      # a backup we could not take must not stop the save
    with open(path + ".new", mode, **({} if mode == "wb" else {"encoding": "utf-8"})) as f:
        f.write(data)
    if validate is not None:                 # never let a bad file replace a good one
        try:
            validate(path + ".new")
        except Exception:
            try:
                os.remove(path + ".new")
            except OSError:
                pass
            raise
    os.replace(path + ".new", path)


# ---------------------------------------------------------------- drawing widgets

def set_theme(head, base_dir="."):
    """shadow_skin's palette and look defaults for these top-level lines (from its defaults, so removed lines
    take effect), and an Art that links images through /files/ (or inlines ones outside the layout's folder)."""
    for k, v in DEFAULTS.items():
        setattr(shadow_skin, k, v)
    lines = [l.strip() for l in head if l.strip() and not l.strip().startswith("#") and "=" in l]
    root = os.path.realpath(base_dir)

    def href(path):
        real = os.path.realpath(path)
        if real.startswith(root + os.sep):
            return "/files/%s?v=%d" % (quote(os.path.relpath(real, root).replace(os.sep, "/")), int(os.path.getmtime(real)))
        with open(real, "rb") as f:
            return "data:%s;base64,%s" % (skin_assets.MIME.get(os.path.splitext(real)[1].lower(), "image/png"),
                                           base64.b64encode(f.read()).decode())
    art = html_art.Art(href=href)
    art.theme_lines([l for l in lines if not l.startswith("font_label=")])
    shadow_skin.TITLE_SIZE = shadow_skin.title_size(lines, base_dir)   # frame titles, as the build sizes them
    return art, lines


TEXT_WEIGHTS = {"300": "Light", "light": "Light", "400": "Regular", "regular": "Regular",
                "600": "SemiBold", "semibold": "SemiBold", "700": "Bold", "bold": "Bold"}


def live_text(x, y, w, h, text, size, colour, anchor="middle", font="Titillium Web", weight="SemiBold"):
    """MPC's own text (drawn on the device over the skin): shown in the editor only."""
    tx = {"start": x, "middle": x + w / 2, "end": x + w}[anchor]
    weight = TEXT_WEIGHTS.get(str(weight).lower(), weight)
    return ('<text class="live" x="%g" y="%g" text-anchor="%s" dominant-baseline="central" '
            'style="font-size:%gpx;fill:#%s;font-family:%s;font-weight:%s">%s</text>') % (
        tx, y + h / 2, anchor, size, colour, font, weight, escape(text))


TEXT_ANCHOR = {"": "middle", "left": "start", "center": "middle", "right": "end", "start": "start"}


def text_of(w, default_size, default_colour, default_anchor="middle"):
    """(size, colour, anchor) for a readout / list row / stepper, exactly as shadow_skin.live_text reads
    them: tsize=, tcolor= (6 or 8 hex), talign= (defaults differ per control)."""
    size = float(w.get("tsize", default_size))
    colour = str(w.get("tcolor") or default_colour).lstrip("#")
    if len(colour) == 8:            # AARRGGBB: the editor's opacity, shown as-is
        colour = colour[2:]
    anchor = TEXT_ANCHOR.get(str(w.get("talign", "")), default_anchor)
    font = w.get("tfont") or "Titillium Web"
    weight = w.get("tweight") or "SemiBold"
    return size, colour, anchor, font, weight


def resolve(w, params):
    """A copy of w with the options the builder would use (the parameter's, when the line gives none) and
    its numbers as numbers -- a widget detached from its component keeps that component's string attrs
    ("r": "44"), which would otherwise reach the drawing code as text."""
    w = shadow_skin._coerce_widget(copy.deepcopy(w))
    p = params.get(w.get("key"), {})
    if w["kind"] in ("enum_h", "enum_v", "popup") and not w.get("options"):
        opts = [str(o) for o in p.get("options") or []] or ["ONE", "TWO", "THREE"]
        w["options"] = [o.upper() for o in opts] if w["kind"] != "popup" else opts
    return w


def box_of(w, base_dir):
    k = w["kind"]
    if k == "art" and "w" not in w:
        return [0, Y_OFF, W, H]
    if k in ("frame", "list", "picture", "art"):
        return [w["x"], w["y"], w["w"], w["h"]]
    _, a = studio.shape_for(w, base_dir)
    return [a.get("x", a.get("cx", 0) - a.get("r", 0)), a.get("y", a.get("cy", 0) - a.get("r", 0)) + Y_OFF,
            a.get("width", 2 * a.get("r", 0)), a.get("height", 2 * a.get("r", 0))]


def widget_svg(w, art, params, base_dir):
    """-> {svg, live, box, open, alts, warn} for one widget, in shadow coords: the baked drawing, MPC's live text,
    the selection box, a popup's open list, a picture's image per option, a look that can't be built."""
    ss = shadow_skin
    w = resolve(w, params)
    k, p = w["kind"], params.get(w.get("key"), {})
    art.ops = []
    live, opened, alts, warn = [], "", [], ""
    name = w.get("label") or p.get("name") or w.get("key", "")
    if ("label" in w and not w["label"]) or w.get("ns") == 0:
        name = ""   # label="" (or ns=0): no caption in the preview
    first = (w.get("options") or [""])[0]
    lk = ss.look_of(w, base_dir)
    if lk:
        warn = skin_assets.check(w, lk) or ""
        if warn:
            lk = None
    if k == "art":
        for c in ss.baked_cmds(w, None, base_dir) if os.path.isfile(skin_assets.asset_path(base_dir, w.get("file", ""))) else []:
            art.run(c)
    elif k == "picture":
        drew = False
        for f in [x.strip() for x in w.get("files", "").split(",") if x.strip()]:
            path = skin_assets.asset_path(base_dir, f)   # skin-assets/ first: the picker lists bare names
            if os.path.isfile(path):
                alts.append(art.image(path, w["x"], w["y"], w["w"], w["h"], w.get("fit") or "contain"))   # html_art default: contain
                drew = True
        if not drew:      # no image yet: show the box so it can be seen, selected and sized
            art.ops.append('<rect x="%d" y="%d" width="%d" height="%d" fill="none" stroke="#7c868c" '
                           'stroke-width="1" stroke-dasharray="4 3"/>' % (w["x"], w["y"], w["w"], w["h"]))
            live.append(live_text(w["x"], w["y"], w["w"], w["h"], w.get("key") or "picture", 15, "7c868c"))
    elif k in ("frame", "readout", "stepper", "menu", "popup", "list", "text"):
        for c in ss.baked_cmds(w, None, base_dir):
            art.run(c)
    if k == "knob" and w.get("lay") == "side":
        # the knob picture at the left of a bw x bh cell, the value centred in the rest, no name
        r = w["r"]
        s_ = 2 * r + 10
        bw_, bh_ = w.get("bw") or 4 * s_, max(s_, w.get("bh") or s_)
        bx, by = w["cx"] - bw_ // 2, w["cy"] - bh_ // 2
        art.ops.append(art.knob_frame(bx + s_ // 2, w["cy"], r, 40, lk))
        vs_ = float(w.get("vs") or 30)
        live.append(live_text(bx + s_ + 4, by, bw_ - s_ - 8, bh_, "40", vs_, w.get("ink") or ss.INK))
    elif k == "knob":
        r = w["r"]
        s, cw = 2 * r + 10, max(130, 2 * r + 10)
        nn = ss.no_caption(w)                  # nolabel=1 / ns=0 / label="": no caption, exactly as the build
        name_h = 0 if nn else round(float(w.get("ns") or 17) * 1.2)
        value_h = round(float(w.get("vs") or 22) * 1.2)
        knob_y = name_h + (2 if name_h else 0) if w.get("lay") == "top" else 0
        x0, y0 = w["cx"] - cw // 2, w["cy"] - s // 2 - knob_y
        art.ops.append(art.knob_frame(w["cx"], y0 + knob_y + s // 2, r, 40, lk))
        nfont = float(w.get("ns") or 17)          # ns=/vs=: name/value px, exactly as the generator reads them
        vfont = float(w.get("vs") or 22)
        if w.get("lay") == "top":
            live += [live_text(x0, y0, cw, name_h or 20, name, nfont, w.get("ink") or ss.INK),
                     live_text(x0, y0 + knob_y + s // 2 + r + 2, cw, value_h, "40", vfont, w.get("ink_dim") or ss.INK_DIM)]
        else:
            live += [live_text(x0, y0 + s // 2 + r + 2, cw, name_h or 20, name, nfont, w.get("ink") or ss.INK),
                     live_text(x0, y0 + s // 2 + r + 24, cw, value_h, "40", vfont, w.get("ink_dim") or ss.INK_DIM)]
    elif k == "meter" and lk and lk.get("look") == "native":
        # EXPERIMENTAL (docs/ROADMAP.md): static preview only -- the background image, then the peak image at a
        # fixed proportion (like studio.py preview, not a simulation of MPC's own unverified reveal logic)
        mw, mh = w["w"], w["h"]
        x0, y0 = w["cx"] - mw // 2, w["cy"] - mh // 2
        if lk.get("img"):
            art.ops.append(art.image(lk["img"], x0, y0, mw, mh, "stretch"))
        if lk.get("peak"):
            direction = w.get("direction", "up").lower()
            if direction == "right":
                bx, by, bw, bh = x0, y0, round(mw * 0.4), mh
            elif direction == "down":
                bx, by, bw, bh = x0, y0, mw, round(mh * 0.4)
            else:
                bx, by, bw, bh = x0, y0 + round(mh * 0.6), mw, mh - round(mh * 0.6)
            art.ops.append('<svg x="%d" y="%d" width="%d" height="%d" overflow="hidden">%s</svg>' % (
                bx, by, bw, bh, art.image(lk["peak"], x0 - bx, y0 - by, mw, mh, "stretch")))
    elif k in ("slider_v", "slider_h", "meter"):
        sw_, sh_ = w["w"], w["h"]
        sq, cw = max(sw_, sh_), max(130, max(sw_, sh_))
        x0, y0 = w["cx"] - cw // 2, w["cy"] - sq // 2
        art.ops.append(art.slider_frame(w["cx"] - sw_ // 2, w["cy"] - sh_ // 2, sw_, sh_, k != "slider_h", 0.4, lk)
                       if lk or k != "meter" else
                       '<rect x="%d" y="%d" width="%d" height="%d" style="fill:none;stroke:#%s;stroke-dasharray:4 3"/>' % (
                           w["cx"] - sw_ // 2, w["cy"] - sh_ // 2, sw_, sh_, ss.INK_DIM))
        if k != "meter":
            name_y = y0 + (sq - sh_) // 2 + sh_ + 2
            live += [live_text(x0, name_y, cw, 20, name, 17, ss.INK), live_text(x0, name_y + 22, cw, 26, "40", 22, ss.INK_DIM)]
    elif k == "toggle" and lk:
        x, y, tw, th = ss.toggle_rect(w, base_dir)
        art.ops.append(art.toggle_frame(x + tw / 2, y + th / 2, 0, tw, th, lk))
        if not ss.no_caption(w):
            live.append(live_text(w["cx"] - 60, y + th + 4, 120, 20, name,
                                  float(w.get("ns") or 15), str(w.get("ink") or ss.INK).lstrip("#")))
    elif k == "toggle":
        art.run("pill|%d|%d|0" % (w["cx"], w["cy"]))
        if not ss.no_caption(w):
            live.append(live_text(w["cx"] - 60, w["cy"] - 18 + 34, 120, 20, name,
                                  float(w.get("ns") or 15), str(w.get("ink") or ss.INK).lstrip("#")))
    elif k == "button" and lk:
        x, y, bw, bh = ss.button_rect(w, base_dir)
        art.ops.append(art.button_frame(x, y, bw, bh, 0, w.get("label", ""), lk))
    elif k == "button":
        art.run("button|%d|%d|%s|%s" % (w["cx"], w["cy"], w.get("color") or ss.BTN_BG or ss.ACCENT, w.get("label", "")))
    elif k in ("enum_h", "enum_v"):
        for c in ss.label_cmds(w):
            art.run(c)
        for o, (x, y, sw, sh) in enumerate(ss.seg_rects(w)):
            on = o == 0
            if lk:
                art.ops.append(art.seg_frame(x, y, sw, sh, on, ss.SEG_ON_TX if on else ss.INK, w["options"][o], lk))
            else:
                art.run("seg|%d|%d|%d|%d|%s|%s|%s" % (x, y, sw, sh, ss.SEG_ON if on else ss.SEG_OFF,
                                                      ss.SEG_ON_TX if on else ss.INK_DIM, w["options"][o]))
    elif k in ("readout", "menu", "popup"):
        x, y, rw, rh = w["cx"] - w["w"] // 2, w["cy"] - w["h"] // 2, w["w"], w["h"]
        _tsize, _tcol, _tanch, _tfont, _tweight = text_of(
            w, 26.0, ss.DISPLAY_INK if w.get("style") == "dotmatrix" else ss.ACCENT)
        if k == "readout" and (str(w.get("box", "1")) == "0" or w.get("style") == "none"):
            art.ops.append('<rect class="ui-nobox" x="%d" y="%d" width="%d" height="%d"/>' % (x, y, rw, rh))
        dot = k == "readout" and w.get("style") == "dotmatrix"
        live.append(live_text(x + 8, y, rw - (44 if k == "popup" else 16), rh, first if k != "readout" else name,
                              _tsize, _tcol, _tanch, _tfont, _tweight))
        if k == "popup" and w.get("field") != "none":
            cx, cy = w["cx"] + w["w"] // 2 - 22, w["cy"]
            art.ops.append('<path d="M%d %d L%d %d L%d %d Z" style="fill:#%s"/>' % (
                cx - 8, cy - 4, cx + 8, cy - 4, cx, cy + 5, w.get("accent") or ss.ACCENT))
            (px, py, pw, ph), orects = ss.popup_panel(w)
            ops, art.ops = art.ops, []
            if lk:
                art.ops.append(art.image(lk["img"], px, py, pw, ph, "stretch"))
            else:
                art.run("tile|%d|%d|%d|%d|%s|%s|2" % (px, py, pw, ph, ss.LCD, ss.ACCENT))
            for cmd in ss.popup_heading_cmds(w):
                art.run(cmd)
            fills, inks = ss.popup_option_fills(w), ss.popup_option_inks(w)
            for o, (ox, oy, ow, oh) in enumerate(orects):
                on = o == 0
                art.run("seg|%d|%d|%d|%d|%s|%s|%s" % (ox, oy, ow, oh, ss.SEG_ON if on else fills[o],
                                                      ss.SEG_ON_TX if on else inks[o], w["options"][o]))
            opened, art.ops = "".join(art.ops), ops
    elif k == "stepper":
        h = w["h"]
        x0, y0 = w["cx"] - w["w"] // 2, w["cy"] - h // 2
        dot = w.get("style") == "dotmatrix"
        _ts, _tc, _ta, _tf, _tw = text_of(w, 26.0, ss.DISPLAY_INK if dot else ss.ACCENT)
        live.append(live_text(x0 + h + 11, y0, w["w"] - 2 * h - 22, h, name, _ts, _tc, _ta, _tf, _tw))
    elif k == "list":
        _ts, _tc, _ta, _tf, _tw = text_of(w, 24.0, ss.ACCENT, "start")   # list rows default to left-aligned
        # tx=/ty=/ttw=/tth=/tpad= place the row's text inside its card (the generator's defaults)
        _lx = int(w.get("tx", w.get("tpad", 12)))
        _ly = int(w.get("ty", 0))
        for (x, y, tw, th), sk in zip(ss.list_tiles(w), ss.list_keys(w)):
            _lw = int(w.get("ttw", tw - _lx - 12))
            _lh = int(w.get("tth", th - _ly))
            live.append(live_text(x + _lx, y + _ly, _lw, _lh, sk.replace("_", " "), _ts, _tc, _ta, _tf, _tw))
    if not art.ops and not live and not alts:   # nothing to draw yet (a fresh meter, list, picture...):
        # show the control's box so it can be seen, selected and sized instead of silently missing
        _x = w.get("x", w.get("cx", 0) - w.get("w", 0) // 2)
        _y = w.get("y", w.get("cy", 0) - w.get("h", 0) // 2)
        art.ops.append('<rect x="%d" y="%d" width="%d" height="%d" fill="none" stroke="#7c868c" '
                       'stroke-width="1" stroke-dasharray="4 3"/>' % (_x, _y, w.get("w", 40), w.get("h", 20)))
        live.append(live_text(_x, _y, w.get("w", 40), w.get("h", 20), w.get("key") or k, 15, "7c868c"))
    try:
        box = box_of(w, base_dir)
    except (KeyError, ValueError):
        box = None
    return {"svg": "".join(art.ops), "live": "".join(live), "box": box, "open": opened, "alts": alts, "warn": warn}


def render(head, widgets, params, base_dir, types=None):
    art, lines = set_theme(head, base_dir)
    shadow_skin.TYPES = types or {}      # no_caption() asks the component for its own label=/nolabel=
    items = []
    for w0 in widgets:
        w = w0
        t = (types or {}).get(w0.get("type")) if w0.get("type") else None
        if t:   # a component: its attributes first, the instance's own fields win
            merged = dict(t["attrs"])
            merged.update({k: v for k, v in w0.items() if k != "type"})
            merged["kind"] = w0["kind"]
            w = shadow_skin._coerce_widget(merged)
        try:
            items.append(widget_svg(w, art, params, base_dir))
        except Exception as e:   # a half-typed line: show the error on that widget, keep the rest
            if isinstance(e, KeyError):
                msg = "needs %s=" % e.args[0]
            else:                # say where it broke: the message alone is useless for a TypeError
                import traceback
                fr = traceback.extract_tb(e.__traceback__)[-1]
                msg = "%s: %s  (%s:%d in %s)" % (type(e).__name__, e, os.path.basename(fr.filename), fr.lineno, fr.name)
            items.append({"svg": "", "live": "", "box": None, "open": "", "alts": [], "error": msg})
    vars_ = ";".join("--%s:%s" % (k.replace("_", "-"), html_art.hexc(v)) for k, v in art.theme.items())
    vars_ += ";--title-size:%gpx" % shadow_skin.TITLE_SIZE    # the same px the build bakes, over any :root duplicate
    css = [l.partition("=")[2].strip() for l in lines if l.startswith("art_css=")]
    return {"vars": vars_, "td3": art.td3, "css": css, "items": items}


# ---------------------------------------------------------------- server

ASSETS_DIR = "skin-assets"   # one standard asset folder per project, next to the layout
RECENT = os.path.join(os.path.expanduser("~"), ".mpc-skin-studio.json")
REPO = os.path.dirname(HERE)


def load_recent():
    try:
        with open(RECENT, encoding="utf-8") as f:
            return [r for r in json.load(f).get("recent", []) if os.path.isfile(r.get("layout", ""))]
    except (OSError, ValueError, AttributeError):
        return []


def remember(layout, params_path):
    rs = [r for r in load_recent() if r["layout"] != layout]
    rs.insert(0, {"layout": layout, "params": params_path or ""})
    try:
        with open(RECENT, "w", encoding="utf-8") as f:
            json.dump({"recent": rs[:12]}, f, indent=1)
    except OSError:
        pass


def port_config(path):
    """A port's vst.json -> (layout path or None, params path or None), both absolute."""
    here = os.path.dirname(os.path.abspath(path))
    with open(path, encoding="utf-8") as f:
        cfg = json.load(f)
    src = cfg.get("params") or cfg.get("module")
    return (os.path.join(here, cfg["layout"]) if cfg.get("layout") else None,
            os.path.join(here, src) if src else None)


def find_params(layout):
    """The parameter file that goes with a layout: the vst.json that names it (in its folder, the two above,
    or a folder directly inside one of those), else <stem>.params.json or params.json next to it."""
    layout = os.path.abspath(layout)
    d = os.path.dirname(layout)
    ups = [d, os.path.dirname(d), os.path.dirname(os.path.dirname(d))]
    near = []
    for up in ups:
        near.append(up)
        try:
            near += [os.path.join(up, n) for n in sorted(os.listdir(up)) if not n.startswith(".")]
        except OSError:
            pass
    for folder in dict.fromkeys(near):
        cfg = os.path.join(folder, "vst.json")
        if not os.path.isfile(cfg):
            continue
        try:
            lay, par = port_config(cfg)
        except (OSError, ValueError, KeyError):
            continue
        if lay and os.path.realpath(lay) == os.path.realpath(layout) and par and os.path.isfile(par):
            return par
    for name in (os.path.splitext(os.path.basename(layout))[0] + ".params.json", "params.json"):
        if os.path.isfile(os.path.join(d, name)):
            return os.path.join(d, name)
    return None


class Studio:
    def __init__(self):
        self.layout = self.dir = None
        self.params_path, self.params, self.sections, self.by_key = None, [], [], {}

    def open(self, layout, params_path=None):
        """Edit this layout (created when missing) with these parameters (found when not given)."""
        self.layout = os.path.abspath(layout)
        self.dir = os.path.dirname(self.layout)
        self.params_path = os.path.abspath(params_path) if params_path else find_params(self.layout)
        self.params, self.sections = [], []
        if self.params_path:
            ps, secs = studio.load_params(self.params_path)
            self.params = [{"key": p["key"], "name": p.get("name", p["key"]), "options": [str(o) for o in p.get("options") or []],
                            "hint": studio.kind_for(p)} for p in ps]
            self.sections = secs or []
        self.by_key = {p["key"]: p for p in self.params}
        remember(self.layout, self.params_path)

    def local(self, name):
        """A path inside the layout's folder, or None."""
        if not self.dir:
            return None
        path = os.path.realpath(os.path.join(self.dir, unquote(name)))
        return path if path == self.dir or path.startswith(self.dir + os.sep) else None

    def assets_dir(self):
        """The project's asset folder: skin-assets/ when present, else the
        historical images/ (so existing projects keep their picker and uploads)."""
        new = os.path.join(self.dir, ASSETS_DIR)
        if os.path.isdir(new):
            return new
        old = os.path.join(self.dir, "images")
        return old if os.path.isdir(old) else new

    def files(self, exts):
        """Assets for the page's pickers: the project's asset folder plus any
        file the layout already references and that exists next to it (legacy
        paths keep working). No project-wide walk."""
        out = []
        assets = self.assets_dir()
        if os.path.isdir(assets):
            for root, dirs, names in os.walk(assets):
                dirs[:] = [d for d in dirs if not d.startswith(".")]
                out += [os.path.join(root, n) for n in sorted(names)
                        if os.path.splitext(n)[1].lower() in exts]
        seen = {os.path.realpath(p) for p in out}
        for p in self.referenced():
            if os.path.splitext(p)[1].lower() in exts and os.path.realpath(p) not in seen:
                out.append(p)
                seen.add(os.path.realpath(p))
        return out

    def rel(self, p):
        """A file's name as the layout writes it: bare inside skin-assets/ (the single source of
        truth), else its path relative to the layout (legacy folders like images/)."""
        assets = os.path.realpath(self.assets_dir())
        real = os.path.realpath(p)
        base = assets if real.startswith(assets + os.sep) else self.dir
        return os.path.relpath(real, base).replace(os.sep, "/")

    def referenced(self):
        """Files named in the layout that exist next to it (img=, strip=, art
        file=, fontfile=, art_css=, ...). Keeps old paths valid without a scan."""
        out = []
        try:
            with open(self.layout, encoding="utf-8") as f:
                text = f.read()
        except OSError:
            return out
        # quoted or bare: files= (a comma list), file=, img=, img_on=, base=, strip=, fontfile=, art_css=
        # "files" must come first: an alternation of "file" would stop before the "s" and never match the "="
        pat = r"""(?:files|file|img|img_on|base|strip|fontfile|art_css)\s*=\s*(?:"([^"]+)"|'([^']+)'|([^\s]+))"""
        for m in re.finditer(pat, text):
            for tok in (m.group(1) or m.group(2) or m.group(3) or "").split(","):
                tok = tok.strip()
                if not tok or "." not in tok:
                    continue
                p = os.path.realpath(os.path.join(self.dir, tok))
                if p.startswith(self.dir + os.sep) and os.path.isfile(p) and p not in out:
                    out.append(p)
        return out

    def start(self):
        """What the start screen needs: recent layouts and where to browse from."""
        rs = load_recent()
        return {"open": True, "recent": rs, "home": os.path.expanduser("~"), "repo": REPO,
                "template": os.path.join(HERE, "skin_template.conf"), "sep": os.sep,
                "dir": os.path.dirname(rs[0]["layout"]) if rs else os.path.dirname(REPO)}

    def doc(self):
        if not self.layout:
            return self.start()
        if not os.path.exists(self.layout):
            d = {"head": [], "tabs": [{"name": "PAGE 1", "raw": "", "lines": []}]}
        else:
            d = load_doc(self.layout)
        try:
            set_theme(d["head"], self.dir)          # so the defaults below carry the real theme colours
        except Exception:
            pass
        d.update(path=self.layout, name=os.path.basename(self.layout), params=self.params, sections=self.sections,
                 types=load_types_doc(os.path.join(self.dir, "components.conf")),
                 params_path=self.params_path, theme=html_art.THEME, defs=html_art.DEFS,
                 css=[self.rel(p) for p in self.files((".css",))],
                 art=[self.rel(p) for p in self.files((".svg",))],
                 images=[dict(zip(("name", "w", "h"), (self.rel(p),) + tuple(skin_assets.image_size(p))))
                         for p in self.files(skin_assets.IMAGE_EXTS)],
                 looks=skin_assets.LOOKS, groups=skin_assets.GROUP,
                 fonts=[self.rel(p) for p in self.files((".ttf", ".otf", ".woff", ".woff2"))],
                 defaults=shadow_skin.component_defaults_all(),
                 plugin={"w": W, "h": H, "y": Y_OFF})
        return d


def browse(path):
    """A folder's subfolders and the files the start screen can open."""
    path = os.path.abspath(os.path.expanduser(path or "~"))
    if not os.path.isdir(path):
        path = os.path.dirname(path)
    dirs, files = [], []
    for n in sorted(os.listdir(path), key=str.lower):
        if n.startswith(".") or n in ("node_modules", "__pycache__"):
            continue
        full = os.path.join(path, n)
        ext = os.path.splitext(n)[1].lower()
        if os.path.isdir(full):
            dirs.append(n)
        elif n == "vst.json":
            files.append({"name": n, "kind": "port"})
        elif ext == ".conf":
            files.append({"name": n, "kind": "layout"})
        elif ext == ".json":
            files.append({"name": n, "kind": "params"})
    parent = os.path.dirname(path)
    return {"dir": path, "parent": parent if parent != path else None, "dirs": dirs, "files": files}


def open_request(st, req):
    """POST /api/open: {path (a .conf or a port's vst.json), params?, create?: "" | "empty" | "auto"}."""
    path = os.path.abspath(os.path.expanduser(req["path"]))
    params_path = req.get("params") or None
    note = ""
    if os.path.basename(path) == "vst.json":
        lay, par = port_config(path)
        params_path = params_path or par
        if not lay:
            lay = os.path.join(os.path.dirname(path), "layout.conf")
            note = 'vst.json has no "layout": add "layout": "layout.conf" to it so the build uses this file.'
        path = lay
        if not os.path.exists(path):
            req["create"] = req.get("create") or ("auto" if params_path else "empty")
    if req.get("create"):
        if os.path.exists(path):
            raise ValueError("%s already exists: open it instead" % path)
        if not path.endswith(".conf"):
            raise ValueError("a layout file name ends in .conf")
        text = "[tab PAGE 1]\n"
        if req["create"] == "auto":
            params_path = params_path or find_params(path)
            if not params_path:
                raise ValueError("a layout from parameters needs a parameter file")
            text = studio.auto_layout(*studio.load_params(params_path))
        write_file(path, text)
    elif not os.path.isfile(path):
        raise ValueError("no such file: %s" % path)
    st.open(path, params_path)
    d = st.doc()
    d["note"] = note
    return d


LOCAL_HOSTS = ("localhost", "127.0.0.1", "::1")
UPLOADS = skin_assets.IMAGE_EXTS + (".ttf", ".otf", ".woff", ".woff2", ".css")


def handler(st, host, stop):
    class H(BaseHTTPRequestHandler):
        def log_message(self, fmt, *a):
            if "/api/" in (a[0] if a else ""):
                return
            sys.stderr.write("studio: " + fmt % a + "\n")

        def send(self, code, body, ctype="application/json"):
            if not isinstance(body, bytes):
                body = (json.dumps(body) if ctype == "application/json" else body).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", ctype + ("; charset=utf-8" if ctype.startswith("text") or "json" in ctype else ""))
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def host_ok(self):
            """Only requests addressed to this machine by name or loopback address (no DNS rebinding)."""
            h = self.headers.get("Host") or ""
            h = h[1:h.find("]")] if h.startswith("[") else h.split(":")[0]
            return h in LOCAL_HOSTS or h == host

        def static(self, root, rel):
            if not root:
                return self.send(404, {"error": "no layout open"})
            path = os.path.realpath(os.path.join(root, unquote(rel)))
            if not (path.startswith(os.path.realpath(root) + os.sep) and os.path.isfile(path)):
                return self.send(404, {"error": "not found"})
            with open(path, "rb") as f:
                self.send(200, f.read(), TYPES.get(os.path.splitext(path)[1].lower(), "application/octet-stream"))

        def do_GET(self):
            if not self.host_ok():
                return self.send(403, {"error": "bad Host"})
            u = urlparse(self.path)
            if u.path == "/api/doc":
                return self.send(200, st.doc())
            if u.path == "/":
                return self.static(WEB, "index.html")
            for prefix, root in (("/web/", WEB), ("/html_art/", os.path.join(HERE, "html_art")), ("/files/", st.dir)):
                if u.path.startswith(prefix):
                    rel = u.path[len(prefix):]
                    if prefix == "/files/" and st.dir:
                        # the project's assets live in skin-assets/ (the picker's single source of truth);
                        # a path next to the layout still wins, exactly as skin_assets.asset_path does for
                        # the build. Without this a bare "algo_05.svg" 404s in the editor.
                        real = os.path.realpath(skin_assets.asset_path(st.dir, unquote(rel)))
                        if os.path.isfile(real) and real.startswith(os.path.realpath(st.dir) + os.sep):
                            return self.static(os.path.dirname(real), os.path.basename(real))
                    return self.static(root, rel)
            self.send(404, {"error": "not found"})

        def do_POST(self):
            u = urlparse(self.path)
            # a custom header: another site's page can't send it without a CORS preflight, which this never answers
            if self.headers.get("X-Studio") != "1" or not self.host_ok():
                return self.send(403, {"error": "missing X-Studio header"})
            body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            try:
                req = json.loads(body or b"{}") if u.path != "/api/upload" else {}
                if u.path == "/api/browse":
                    return self.send(200, browse(req.get("dir")))
                if u.path == "/api/open":
                    return self.send(200, open_request(st, req))
                if u.path == "/api/start":
                    return self.send(200, st.start())
                if u.path == "/api/quit":
                    self.send(200, {"bye": True})
                    return stop()
                if not st.layout:
                    return self.send(409, {"error": "no layout open"})
                if u.path == "/api/upload":
                    # the source can be anywhere; the project stores it in skin-assets/
                    name = os.path.basename(parse_qs(u.query).get("name", [""])[0].replace("\\", "/"))
                    ok = bool(name) and not name.startswith(".") and "/" not in name
                    path = os.path.join(st.dir, os.path.basename(st.assets_dir()), name) if ok else None
                    if not path or os.path.splitext(name)[1].lower() not in UPLOADS:
                        return self.send(400, {"error": "images (%s), fonts (.ttf .otf .woff .woff2) and .css only"
                                                        % " ".join(skin_assets.IMAGE_EXTS)})
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    write_file(path, body)
                    is_img = os.path.splitext(name)[1].lower() in skin_assets.IMAGE_EXTS
                    return self.send(200, {"name": name, "size": skin_assets.image_size(path) if is_img else None})
                if u.path == "/api/render":
                    return self.send(200, render(req.get("head", []), req.get("widgets", []), st.by_key, st.dir,
                                                 shadow_skin.load_types(st.layout)))
                if u.path == "/api/parse":
                    return self.send(200, {"w": shadow_skin.parse_widget(req["line"].strip())})
                if u.path == "/api/save":
                    problems = layout_problems(req, load_types_doc(os.path.join(st.dir, "components.conf")))
                    if problems:
                        return self.send(400, {"error": "not saved - " + "; ".join(problems[:3]) +
                                                        ("" if len(problems) <= 3 else " (+%d more)" % (len(problems) - 3))})
                    want = sum(1 for tab in req.get("tabs", []) for it in tab.get("lines", []) if it.get("t") == "w")
                    write_file(st.layout, dump_doc(req),
                               validate=lambda tmp: validate_layout_file(tmp, want))
                    snapshot_layout(st.layout)          # the save, mirrored next to it
                    return self.send(200, {"saved": st.layout, "doc": st.doc()})
                if u.path == "/api/migrate":
                    doc = load_doc(st.layout)
                    if doc.get("version", 1) != 1:
                        return self.send(400, {"error": "this layout is already migrated (components)"})
                    # always recompute the plan here: the layout and components.conf must come from
                    # the same grouping. The client only sends back the focus flags it edited.
                    plan = migration_plan(doc, st.dir)
                    if req.get("plan"):
                        want = {p["name"]: p["focus"] for p in req["plan"] if "focus" in p}
                        for p in plan:
                            if p["name"] in want:
                                p["focus"] = want[p["name"]]
                    if not req.get("apply"):
                        return self.send(200, {"plan": plan, "version": doc.get("version", 1)})
                    stem = os.path.splitext(os.path.basename(st.layout))[0]
                    backup = os.path.join(st.dir, "%s-premigration-%s.json" % (stem, time.strftime("%Y%m%d-%H%M%S")))
                    write_file(backup, open(st.layout, encoding="utf-8").read())
                    for p in plan:   # every value the editor shows is written, none left implicit
                        for k, v in shadow_skin.component_defaults(p["kind"]).items():
                            p["attrs"].setdefault(k, v)
                    for p in plan:   # focus is a component attribute, never left empty
                        if p.get("focus") is False:
                            p["attrs"]["focus"] = 0
                        else:
                            p["attrs"].pop("focus", None)
                        p["attrs"].setdefault("focus_colour", "AA000000")
                        p["attrs"].setdefault("focus_width", "2")
                        if p["kind"] in ("readout", "stepper"):
                            p["attrs"].setdefault("tsize", "26")          # the renderer's own size
                        if p["kind"] == "readout":
                            if str(p["attrs"].get("style", "")) == "none":  # legacy spelling of "no background"
                                p["attrs"]["box"] = "0"
                                p["attrs"].pop("style", None)
                            p["attrs"].setdefault("box", "1")
                    apply_migration(doc, plan, st.dir)
                    write_file(os.path.join(st.dir, "components.conf"),
                               dump_types([{"name": p["name"], "kind": p["kind"], "attrs": p["attrs"]} for p in plan]))
                    write_file(st.layout, dump_doc(doc))
                    return self.send(200, {"saved": st.layout, "backup": backup, "plan": plan, "doc": st.doc()})
                if u.path == "/api/guides":
                    # guides are editor-only, but a #guides line in the layout keeps them with the
                    # project (and out of every build: the generator ignores comments)
                    xs = [str(x) for x in (req.get("x") or [])]
                    ys = [str(y) for y in (req.get("y") or [])]
                    line = "#guides" + ((" x:" + " ".join(xs)) if xs else "") + ((" y:" + " ".join(ys)) if ys else "")
                    text = open(st.layout, encoding="utf-8").read().split("\n")
                    text = [l for l in text if not l.strip().startswith("#guides")]
                    idx = next((i for i, l in enumerate(text) if re.match(r"\s*\[tab ", l)), len(text))
                    if xs or ys:
                        text.insert(idx, line)
                    write_file(st.layout, "\n".join(text),
                               validate=lambda tmp: validate_layout_file(tmp))
                    snapshot_layout(st.layout)
                    return self.send(200, {"saved": st.layout, "line": line})
                if u.path == "/api/types":
                    try:
                        path, _doc = save_types(st.dir, st.layout, req.get("types", []), req.get("renames") or {},
                                                req.get("doc"))
                    except ValueError as e:
                        return self.send(400, {"error": "not saved - %s" % e})
                    # _doc is the editor's own document (its unsaved edits + renames), never the file's
                    return self.send(200, {"saved": path, "types": load_types_doc(path), "doc": _doc})
                if u.path == "/api/file":
                    path = st.local(req.get("name", ""))
                    if not path or os.path.splitext(path)[1].lower() not in (".css", ".svg"):
                        return self.send(400, {"error": "only .css and .svg files next to the layout"})
                    write_file(path, req.get("text", ""))
                    return self.send(200, {"name": req["name"]})
            except (OSError, ValueError, KeyError, IndexError) as e:
                return self.send(400, {"error": str(e) if isinstance(e, (OSError, ValueError)) else "%s: %s" % (type(e).__name__, e)})
            except SystemExit as e:   # params.load() and friends report bad files this way
                return self.send(400, {"error": str(e)})
            self.send(404, {"error": "not found"})
    return H


def serve(layout=None, params_path=None, host="127.0.0.1", port=8765, open_browser=False):
    """Serve the editor; without a layout (or given a port's vst.json) the page starts on its open screen.
    A busy port moves on to the next free one."""
    st = Studio()
    if layout and os.path.basename(layout) == "vst.json":
        open_request(st, {"path": layout, "params": params_path})
    elif layout:
        st.open(layout, params_path)
    srv = None
    for p in list(range(port, port + 20)) + [0]:
        try:
            srv = ThreadingHTTPServer((host, p), None)
            break
        except OSError:
            continue
    if srv is None:
        raise SystemExit("studio: no free port")
    srv.RequestHandlerClass = handler(st, host, lambda: threading.Thread(target=srv.shutdown, daemon=True).start())
    url = "http://%s:%d/" % ("localhost" if host in ("127.0.0.1", "::1") else host, srv.server_address[1])
    print("Skin Studio: %s" % url)
    print("  %s" % ("editing " + st.layout if st.layout else "open a layout in the browser"))
    print("  Keep this window open while you edit. To stop: Quit in the page, Ctrl+C, or close the window.")
    sys.stdout.flush()
    if open_browser:
        threading.Timer(0.3, webbrowser.open, (url,)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    srv.server_close()
    print("Skin Studio stopped.")


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("layout", nargs="?", help="a layout.conf or a port's vst.json (default: choose in the browser)")
    ap.add_argument("--params")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--open", action="store_true", help="open the editor in the default browser")
    a = ap.parse_args()
    serve(a.layout, a.params, a.host, a.port, a.open)
