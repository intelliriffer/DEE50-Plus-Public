// Skin Studio editor (tools/studio_web.py serves it). Edits the layout document; the server draws each widget with
// the browser renderer's own SVG, so the canvas is the baked skin. Coordinates are the layout's (Force Shadow
// 1280x800, plugin area from y=86), which is the canvas viewBox, so no conversion anywhere.
"use strict";

const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const SVGNS = "http://www.w3.org/2000/svg";
const PX = { x: 0, y: 86, w: 1280, h: 628 };   // the plugin area, in layout coordinates

// ---------------------------------------------------------------- widget kinds

const CONTROLS = ["knob", "slider_v", "slider_h", "toggle", "button", "enum_h", "enum_v", "readout",
                  "stepper", "list", "menu", "popup", "meter"];   // kinds that follow a parameter
const COMPONENT_KINDS_UI = CONTROLS.concat(["frame", "picture"]);  // what a component may be made from
const PALETTE = [
  ["knob", "Knob"], ["slider_v", "V slider"], ["slider_h", "H slider"], ["toggle", "Toggle"], ["button", "Button"],
  ["enum_v", "Selector ↕"], ["enum_h", "Segments ↔"], ["popup", "Popup"], ["readout", "Readout"], ["stepper", "Stepper"],
  ["list", "List"], ["menu", "Menu"], ["frame", "Frame"], ["picture", "Picture"], ["meter", "Meter"], ["text", "Text"],
  ["art", "Art"],
];
const TEMPLATE = {   // new widgets, centred on the plugin area (the fields of tools/skin_template.conf)
  knob: { r: 36 }, slider_v: { w: 40, h: 170 }, slider_h: { w: 200, h: 36 }, toggle: {}, button: {},
  enum_v: { look: "" }, enum_h: {}, readout: { w: 300, h: 40 }, popup: { w: 220, h: 40 }, stepper: { w: 300, h: 52 },
  menu: { w: 220, h: 40 }, list: { w: 600, h: 188, cols: 2, rows: 4, th: 44, gap: 4 }, frame: { w: 400, h: 300 },
  picture: { w: 200, h: 120 }, meter: { w: 24, h: 120 }, text: { label: "TEXT" }, art: { w: 200, h: 120 },
};
const BOXED = ["frame", "list", "picture", "art"];   // placed by their top-left corner (x=, y=); the rest by their centre
// inspector fields per kind: [field, label, type]; types: n (int), on (optional int), s (text), key, opts, when, sel:<a,b>, color, file
const GEOM = {
  frame: [["x", "x", "n"], ["y", "y", "n"], ["w", "width", "n"], ["h", "height", "n"]],
  list: [["x", "x", "n"], ["y", "y", "n"], ["w", "width", "n"], ["h", "height", "n"], ["cols", "columns", "n"], ["rows", "rows", "n"], ["th", "row height", "n"], ["gap", "gap", "n"]],
  knob: [["cx", "centre x", "n"], ["cy", "centre y", "n"], ["r", "radius", "n"]],
  toggle: [["cx", "centre x", "n"], ["cy", "centre y", "n"], ["w", "image width", "on"], ["h", "image height", "on"]],
  button: [["cx", "centre x", "n"], ["cy", "centre y", "n"], ["w", "image width", "on"], ["h", "image height", "on"]],
  picture: [["x", "x", "n"], ["y", "y", "n"], ["w", "width", "n"], ["h", "height", "n"]],
  enum_v: [["cx", "centre x", "n"], ["cy", "centre y", "n"]],
  text: [["cx", "centre x", "n"], ["cy", "centre y", "n"]],
  enum_h: [["cx", "centre x", "n"], ["cy", "centre y", "n"], ["sw", "segment width", "on"], ["rows", "rows", "on"]],
  popup: [["cx", "centre x", "n"], ["cy", "centre y", "n"], ["w", "width", "n"], ["h", "height", "n"], ["cols", "list columns", "on"]],
  art: [["x", "x", "on"], ["y", "y", "on"], ["w", "width", "on"], ["h", "height", "on"]],
};
for (const k of ["slider_v", "slider_h", "readout", "stepper", "menu", "meter"]) GEOM[k] = [["cx", "centre x", "n"], ["cy", "centre y", "n"], ["w", "width", "n"], ["h", "height", "n"]];
const TEXT = {
  frame: [["title", "title", "s"]],
  art: [["file", "image or SVG drawing", "file"], ["fit", "scale (1:1 keeps the file's own pixels)", "sel:,cover,stretch,none"]],
  picture: [["key", "parameter (one image per option)", "key"], ["fit", "fit in its box", "sel:,cover,stretch,none"]],
  button: [["label", "label", "s"], ["key", "parameter", "key"], ["color", "colour", "color"]],
  enum_h: [["label", "group label", "s"], ["key", "parameter", "key"], ["options", "options (comma separated; empty = the parameter's)", "opts"]],
  enum_v: [["label", "group label", "s"], ["key", "parameter", "key"], ["options", "options (comma separated; empty = the parameter's)", "opts"]],
  popup: [["label", "label", "s"], ["tsize", "text size (px)", "s"], ["tcolor", "text colour (8-digit hex, empty = theme accent)", "s"], ["key", "parameter", "key"], ["options", "options (empty = the parameter's)", "opts"]],
  readout: [["label", "label", "s"], ["key", "parameter", "key"], ["style", "style", "sel:,dotmatrix,none"],
            ["label_align", "label align", "sel:,center"]],
  stepper: [["label", "label", "s"], ["key", "parameter", "key"], ["style", "style", "sel:,dotmatrix"],
            ["label_align", "label align", "sel:,center"],
            ["prev", "prev parameter (default <key>_prev)", "key"], ["next", "next parameter (default <key>_next)", "key"],
            ["get", "text from parameter (optional)", "key"]],
  list: [["key", "row parameters (<key>_1 … <key>_N)", "s"]],
  text: [["label", "text", "s"], ["size", "size (1.5 = default)", "s"], ["color", "colour", "color"],
         ["font", "font family (only if the renderer has it; else use a font file)", "s"],
         ["fontfile", "font file", "font"],
         ["weight", "weight", "sel:,400,600,700"], ["align", "align about the centre x", "sel:,left,center,right"],
         ["spacing", "letter spacing (px)", "s"], ["case", "case", "radio:,upper"],
         ["opacity", "opacity (0-1)", "s"], ["italic", "italic", "sel:,1"]],
};
for (const k of ["knob", "slider_v", "slider_h", "toggle", "menu", "meter"]) TEXT[k] = [["label", "label", "s"], ["key", "parameter", "key"]];
const LOOK_ATTRS = ["look", "img", "img_on", "base", "strip", "frames", "peak", "rms"];

// ---------------------------------------------------------------- state

const S = {
  doc: null, tab: 0, sel: [], undo: [], redo: [], dirty: false, items: [], themeKey: "",
  cache: new Map(), mode: {}, qset: 0, pick: -1, panel: "inspect",
  view: { live: true, bounds: false, qlinks: true, slots: false, modes: false, guides: false },
  guides: { v: [], h: [] },   /* shared by every tab: {at, locked}; editor-only, not in the layout */
  hidden: new Set(),   /* editor-only: "<tab>:<line>" of widgets not drawn */
  css: { name: "", text: null, saved: null }, renderSeq: 0,
  typesEdit: null, typeSel: 0, cmpNew: false, cmpSeq: 0,
};

const tabObj = () => S.doc.tabs[S.tab];
const lines = () => tabObj().lines;
const W = i => lines()[i].w;
const widgetIdx = () => lines().map((it, i) => (it.t === "w" ? i : -1)).filter(i => i >= 0);
const params = () => S.doc.params || [];
const param = k => params().find(p => p.key === k);
const clone = o => JSON.parse(JSON.stringify(o));
const snapshot = () => JSON.stringify({ head: S.doc.head, tabs: S.doc.tabs, tab: S.tab });

function toast(msg, err) {
  const t = $("#toast");
  t.textContent = msg;
  t.className = "ui-toast" + (err ? " ui-error" : "");
  t.hidden = false;
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => (t.hidden = true), err ? 6000 : 2200);
}

async function api(path, body, raw) {
  const r = await fetch(path, body === undefined ? {} : { method: "POST", headers: { "X-Studio": "1" }, body: raw ? body : JSON.stringify(body) });
  const d = await r.json().catch(() => ({ error: r.statusText }));
  if (!r.ok) throw new Error(d.error || r.statusText);
  return d;
}

// ---------------------------------------------------------------- editing (every change goes through edit())

function edit(fn, opts = {}) {
  if (!opts.noUndo) {
    S.undo.push(opts.snap || snapshot());
    if (S.undo.length > 200) S.undo.shift();
    S.redo = [];
  }
  fn();
  setDirty(true);
  refresh(opts);
}

function restore(snap) {
  const d = JSON.parse(snap);
  S.doc.head = d.head;
  S.doc.tabs = d.tabs;
  S.tab = Math.min(d.tab, S.doc.tabs.length - 1);
  S.sel = S.sel.filter(i => lines()[i] && lines()[i].t === "w");
  setDirty(true);
  refresh();
}

function undo() { if (S.undo.length) { S.redo.push(snapshot()); restore(S.undo.pop()); } }
function redo() { if (S.redo.length) { S.undo.push(snapshot()); restore(S.redo.pop()); } }

function setDirty(d) {
  S.dirty = d;
  $("#dirty").hidden = !d;
  $("#undo").disabled = !S.undo.length;
  $("#redo").disabled = !S.redo.length;
}

// top-level lines (theme_*, style=, art_css=, qlinks_track)
function headGet(k) {
  const l = S.doc.head.find(l => l.trim().startsWith(k + "="));
  return l === undefined ? undefined : l.trim().slice(k.length + 1).trim();
}
function headSet(k, v) {
  const i = S.doc.head.findIndex(l => l.trim().startsWith(k + "="));
  if (v === undefined || v === "") { if (i >= 0) S.doc.head.splice(i, 1); }
  else if (i >= 0) S.doc.head[i] = k + "=" + v;
  else S.doc.head.push(k + "=" + v);
}
// qlinks_track's own spelling is "qlinks_track = a,b" (spaces around =)
function trackGet() {
  const l = S.doc.head.find(l => /^\s*qlinks_track\s*=/.test(l));
  return l === undefined ? undefined : l.split("=").slice(1).join("=").trim();
}
function trackSet(v) {
  const i = S.doc.head.findIndex(l => /^\s*qlinks_track\s*=/.test(l));
  if (!v) { if (i >= 0) S.doc.head.splice(i, 1); } else if (i >= 0) S.doc.head[i] = "qlinks_track = " + v; else S.doc.head.push("qlinks_track = " + v);
}

// ---------------------------------------------------------------- modes (when=<param>:<option>)

function modeParams() {
  const m = new Map();
  for (const i of widgetIdx()) {
    const w = W(i);
    if (w.kind === "picture" && w.key) {
      if (!m.has(w.key)) m.set(w.key, new Set());
      (w.files || "").split(",").forEach((_, n) => m.get(w.key).add(String(n)));
    }
    const wh = w.when;
    if (!wh) continue;
    const [k, o] = wh.split(":");
    if (!m.has(k)) m.set(k, new Set());
    m.get(k).add(o);
  }
  const out = [];
  for (const [k, seen] of m) {
    const p = param(k);
    out.push({ key: k, options: p && p.options.length ? p.options : [...seen] });
  }
  return out;
}

function shownInMode(w) {
  if (!w.when) return true;
  const [k, o] = w.when.split(":");
  const mp = modeParams().find(m => m.key === k);
  const opts = mp ? mp.options.map(x => String(x).toLowerCase()) : [];
  const cur = S.mode[k] || 0;
  const want = opts.indexOf(String(o).toLowerCase());
  return (want >= 0 ? want : /^\d+$/.test(o) ? +o : -1) === cur;
}

// ---------------------------------------------------------------- rendering

async function refresh(opts = {}) {
  if (!S.doc) return;
  renderTabs();
  renderModes();
  renderLayers();
  await renderCanvas();
  if (!opts.keepPanel || S.panel === "checks") renderPanel();   // after the canvas: it shows the render's errors
  renderChecksBadge();
  renderGuides();
}

async function renderCanvas() {
  const seq = ++S.renderSeq;
  const idx = widgetIdx();
  const themeKey = JSON.stringify(S.doc.head);
  const need = [];
  for (const i of idx) {
    const key = themeKey + JSON.stringify(W(i));
    if (!S.cache.has(key)) need.push([key, W(i)]);
  }
  if (need.length) {
    try {
      const r = await api("/api/render", { head: S.doc.head, widgets: need.map(n => n[1]) });
      need.forEach(([key], j) => S.cache.set(key, r.items[j]));
      applyTheme(r);
    } catch (e) { toast("Render: " + e.message, true); return; }
    if (S.cache.size > 4000) S.cache.clear();
  } else if (themeKey !== S.themeKey) {
    try { applyTheme(await api("/api/render", { head: S.doc.head, widgets: [] })); } catch (e) { toast(e.message, true); }
  }
  S.themeKey = themeKey;
  if (seq !== S.renderSeq) return;
  S.items = [];
  const gw = $("#l-widgets"), gl = $("#l-live");
  let wh = "", lh = "";
  // frames, art and text boxes are baked into the page background and MPC places the controls over it: draw
  // the non-controls first, each group in file order (so a frame's click area never covers a control)
  const order = [...idx.filter(i => !CONTROLS.includes(W(i).kind)), ...idx.filter(i => CONTROLS.includes(W(i).kind))];
  for (const i of order) {
    const it = S.cache.get(themeKey + JSON.stringify(W(i)));
    S.items[i] = it;
    const w = W(i);
    const hid = S.hidden.has(S.tab + ":" + i);
    const vis = hid ? " ui-hide" : (shownInMode(w) ? "" : (S.view.modes ? " ui-dim" : " ui-hide"));
    const art = !pickable(w) ? " ui-art" : "";
    const b = it.box;
    const hit = b && pickable(w) ? `<rect class="ui-hit" data-i="${i}" x="${b[0]}" y="${b[1]}" width="${b[2]}" height="${b[3]}"/>` : "";
    const svg = w.kind === "picture" ? (it.alts || [])[S.mode[w.key] || 0] || "" : it.svg;
    /* live text stays inside the widget's own group so later widgets (e.g. the
       DB keyboard overlay) can cover it; the Live text toggle hides it by class */
    wh += `<g class="ui-w${vis}${art}" data-i="${i}">${svg}${it.live}${hit}</g>`;
  }
  gw.innerHTML = wh;
  gl.innerHTML = "";
  gw.classList.toggle("ui-nolive", !S.view.live);
  renderOverlay();
}

function applyTheme(r) {
  const c = $("#canvas");
  c.setAttribute("style", r.vars);
  c.classList.toggle("td3", !!r.td3);
  // the layout's stylesheet(s), after default.css; while the Style panel edits one, its text replaces the file
  const want = r.css.map(n => (S.css.text !== null && n === S.css.name ? "live:" + n : n));
  const have = $$("[data-artcss]").map(el => el.dataset.artcss);
  if (want.join("|") !== have.join("|")) {
    $$("[data-artcss]").forEach(el => el.remove());
    for (const n of want) {
      let el;
      if (n.startsWith("live:")) { el = document.createElement("style"); el.textContent = rebase(S.css.text, n.slice(5)); }
      else { el = document.createElement("link"); el.rel = "stylesheet"; el.href = "/files/" + n + "?t=" + Date.now(); }
      el.dataset.artcss = n;
      document.head.appendChild(el);
    }
  }
}

// a stylesheet shown inline: its url(...)s are relative to its file
function rebase(css, name) {
  const dir = "/files/" + name.split("/").slice(0, -1).map(s => s + "/").join("");
  return css.replace(/url\(\s*(['"]?)(?!data:|https?:|\/)([^'")]+)\1\s*\)/g, (m, q, u) => `url("${dir}${u}")`);
}

function liveCss() {
  const el = $$("style[data-artcss]").find(e => e.dataset.artcss === "live:" + S.css.name);
  if (el) el.textContent = rebase(S.css.text, S.css.name);
}

function renderOverlay() {
  const o = $("#l-over");
  let h = "";
  if (S.view.slots) {   // studio.py auto's grid: 8 slots of 158 px from x=8, rows at y=92 and y=404 (304 tall)
    for (let r = 0; r < 2; r++) for (let s = 0; s < 8; s++) {
      const x = 8 + s * 158, y = 92 + r * 312;
      h += `<rect class="ui-slot" x="${x}" y="${y}" width="158" height="304"/><text class="ui-slot-n" x="${x + 6}" y="${y + 16}">Q${r * 8 + s + 1}</text>`;
    }
  }
  const bad = new Set(checks().filter(c => c.level === "error" && c.i !== undefined && c.tab === S.tab).map(c => c.i));
  for (const i of widgetIdx()) {
    const it = S.items[i], w = W(i);
    if (!it || !it.box || !pickable(w) || !shownInMode(w)) continue;
    const b = it.box;
    if (S.view.bounds) h += `<rect class="ui-bound" data-i="${i}" x="${b[0]}" y="${b[1]}" width="${b[2]}" height="${b[3]}"/>`;
    if (bad.has(i)) h += `<rect class="ui-bad" data-i="${i}" x="${b[0] - 3}" y="${b[1] - 3}" width="${b[2] + 6}" height="${b[3] + 6}"/>`;
    const lk = !!w.locked;
    const lx = Math.min(b[0] + b[2], 1272), ly = Math.max(b[1], 92);
    h += `<g class="ui-lock${lk ? " ui-locked" : ""}" data-i="${i}" transform="translate(${lx} ${ly})">`
       + `<circle r="7"/>`
       + `<path d="M-2.6 -0.5 v-2.2 a2.6 2.6 0 0 1 5.2 0 v2.2"/>`
       + `<rect x="-3.4" y="-0.5" width="6.8" height="5" rx="1"/></g>`;
  }
  if (S.view.qlinks) {
    const set = qlinkSets()[S.qset];
    if (set) set.keys.forEach((k, s) => {
      const i = widgetIdx().find(i => W(i).key === k && shownInMode(W(i)));
      if (i === undefined || !S.items[i] || !S.items[i].box) return;
      const b = S.items[i].box;
      h += `<g class="ui-q" data-i="${i}"><circle cx="${b[0] - 2}" cy="${b[1] - 2}" r="10"/><text x="${b[0] - 2}" y="${b[1] + 2}" text-anchor="middle">${s + 1}</text></g>`;
    });
  }
  for (const i of S.sel) {
    const it = S.items[i];
    if (!it) continue;
    if (W(i).kind === "popup" && S.sel.length === 1 && it.open) h += `<g>${it.open}</g>`;
    if (!it.box) continue;
    const b = it.box;
    h += `<rect class="ui-selbox" x="${b[0] - 3}" y="${b[1] - 3}" width="${b[2] + 6}" height="${b[3] + 6}"/>`;
    if (S.sel.length === 1 && resizable(W(i))) h += `<rect class="ui-handle" data-handle="${i}" x="${b[0] + b[2] - 3}" y="${b[1] + b[3] - 3}" width="10" height="10"/>`;
  }
  o.innerHTML = h;
  const s = S.sel.length === 1 && S.items[S.sel[0]] && S.items[S.sel[0]].box;
  $("#status").textContent = S.sel.length > 1 ? `${S.sel.length} selected` :
    s ? `${W(S.sel[0]).kind}  x ${s[0]}  y ${s[1]}  (plugin y ${s[1] - PX.y})  ${s[2]} × ${s[3]}` +
        (S.items[S.sel[0]].error ? "  —  " + S.items[S.sel[0]].error : "") :
    `${lines().filter(l => l.t === "w").length} widgets on this tab · drag to move, corner handle to resize, arrows nudge (Shift ×10)`;
}

// a full-page background is picked in the layer list only (it would cover every click); a placed image is a widget
const pickable = w => w.kind !== "art" || "w" in w;
const hasLook = w => LOOK_ATTRS.some(a => a in w) || S.doc.head.some(l => l.trim().startsWith((S.doc.groups[w.kind] || "-") + "_"));
const resizable = w => (["toggle", "button"].includes(w.kind) ? hasLook(w) || "w" in w : !["enum_v"].includes(w.kind) && pickable(w)) &&
  !(w.kind === "enum_h" && !w.sw && !w.options && !param(w.key));

// ---------------------------------------------------------------- tabs, modes, layers

function renderTabs() {
  const t = $("#tabs");
  t.innerHTML = "";
  S.doc.tabs.forEach((tab, i) => {
    const b = document.createElement("button");
    b.textContent = tab.name;
    b.className = i === S.tab ? "ui-on" : "";
    b.title = "Double-click to rename";
    b.onclick = () => { if (S.tab !== i) { S.tab = i; S.sel = []; S.qset = 0; S.pick = -1; refresh(); } };
    b.ondblclick = () => renameTab(i);
    t.appendChild(b);
  });
  const add = document.createElement("button");
  add.textContent = "+";
  add.title = "Add a tab";
  add.onclick = () => {
    const name = prompt("New tab name", "PAGE " + (S.doc.tabs.length + 1));
    if (name) edit(() => { S.doc.tabs.push({ name: name.trim(), raw: "", lines: [] }); S.tab = S.doc.tabs.length - 1; S.sel = []; });
  };
  t.appendChild(add);
}

function renameTab(i) {
  const name = prompt("Tab name", S.doc.tabs[i].name);
  if (name && name.trim() !== S.doc.tabs[i].name) edit(() => (S.doc.tabs[i].name = name.trim()));
}

function renderModes() {
  const el = $("#modes");
  const mps = modeParams();
  el.hidden = !mps.length;
  if (!mps.length) return;
  el.innerHTML = "<span>Mode:</span>";
  for (const mp of mps) {
    const span = document.createElement("span");
    span.textContent = mp.key;
    const seg = document.createElement("span");
    seg.className = "ui-seg";
    mp.options.forEach((o, oi) => {
      const b = document.createElement("button");
      b.textContent = o;
      b.className = (S.mode[mp.key] || 0) === oi ? "ui-on" : "";
      b.onclick = () => { S.mode[mp.key] = oi; refresh({ keepPanel: true }); };
      seg.appendChild(b);
    });
    span.appendChild(seg);
    el.appendChild(span);
  }
}

function describe(w) {
  return w.kind === "frame" ? w.title || "frame" : w.kind === "art" ? w.file : w.kind === "picture" ? w.key || "" : w.label || w.key || "";
}

// lock/unlock all is always about the tab being edited: nothing selected -> this tab's widgets
const lockTargets = () => S.sel.length ? S.sel.map(i => W(i)).filter(Boolean)
  : ((S.doc.tabs[S.tab] || {}).lines || []).filter(it => it.t === "w").map(it => it.w);

function updateLayersLock() {
  const b = $("#layers-lock");
  if (!b) return;
  const sel = S.sel.length > 0;
  const all = lockTargets().every(w => w.locked);   // mixed selection -> locks them all
  b.disabled = false;
  b.classList.toggle("ui-on", all);
  const tip = sel ? (all ? "Unlock the selection" : "Lock the selection")
                  : (all ? "Unlock every widget on this tab" : "Lock every widget on this tab");
  b.title = tip;
  b.setAttribute("aria-label", tip);
  b.replaceChildren(lockIcon(all));          // one icon, never a stack of them
}


function renderLayers() {
  updateLayersLock();
  const ol = $("#layers");
  ol.innerHTML = "";
  for (const i of widgetIdx()) {
    const w = W(i);
    const key = S.tab + ":" + i;
    const hid = S.hidden.has(key);
    const li = document.createElement("li");
    li.className = (S.sel.includes(i) ? "ui-on" : "") + (shownInMode(w) ? "" : " ui-off");
    const eye = el("button", { className: "ui-eye2" + (hid ? " ui-off" : ""), title: hid ? "Show in the editor" : "Hide in the editor",
      onclick: e => { e.stopPropagation(); if (hid) S.hidden.delete(key); else S.hidden.add(key); refresh({ keepPanel: true }); } }, eyeIcon());
    const lock = el("button", { className: "ui-lock2" + (w.locked ? " ui-on" : ""), title: w.locked ? "Unlock" : "Lock position",
      onclick: e => { e.stopPropagation(); edit(() => { const ww = W(i); if (ww.locked) delete ww.locked; else ww.locked = 1; }); } }, lockIcon(!!w.locked));
    li.append(eye, lock, el("span", { className: "ui-kind" }, w.kind), el("span", {}, describe(w)));
    if (w.when) li.append(el("span", { className: "ui-when" }, w.when));
    li.onclick = e => {
      if (e.shiftKey && S.anchor !== undefined) {
        const order = widgetIdx(), a = order.indexOf(S.anchor), b = order.indexOf(i);
        if (a >= 0 && b >= 0) {
          const lo = Math.min(a, b), hi = Math.max(a, b);
          S.sel = order.slice(lo, hi + 1);
          renderLayers(); renderOverlay();
          if (S.panel === "inspect") renderPanel();
          return;
        }
      }
      select(i, e.metaKey || e.ctrlKey);
      S.anchor = i;
    };
    ol.appendChild(li);
  }
}

const esc = s => String(s).replace(/[&<>"]/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);

function select(i, add) {
  if (S.pick >= 0 && i !== null) return assignPick(i);
  if (i !== null) S.anchor = i;
  if (i === null) S.sel = [];
  else if (add) S.sel = S.sel.includes(i) ? S.sel.filter(x => x !== i) : [...S.sel, i];
  else S.sel = [i];
  renderLayers();
  renderOverlay();
  if (S.panel === "inspect") renderPanel();
}

// ---------------------------------------------------------------- canvas interaction

function svgPoint(e) {
  const c = $("#canvas");
  const p = c.createSVGPoint();
  p.x = e.clientX; p.y = e.clientY;
  return p.matrixTransform(c.getScreenCTM().inverse());
}
const snapV = v => { const s = +$("#snap").value; return Math.round(v / s) * s; };

function moveWidget(w, dx, dy) {
  if ("cx" in w) { w.cx += dx; w.cy += dy; } else if ("x" in w) { w.x += dx; w.y += dy; }
}

function setupCanvas() {
  const c = $("#canvas");
  let drag = null;
  let lastHit = -1;        // the widget under the last press: the double-click falls back to it
  let lastPress = { i: -1, t: 0 };   // the canvas is re-rendered by the first click, so a native dblclick never comes
  c.addEventListener("pointerdown", e => {
    if (e.button !== 0) return;
    const p = svgPoint(e);
    const lockEl = e.target.closest && e.target.closest(".ui-lock");
    if (lockEl) {
      const i = +lockEl.dataset.i;
      lastHit = i;
      edit(() => { const ww = W(i); if (ww.locked) delete ww.locked; else ww.locked = 1; });
      return;
    }
    const h = e.target.dataset && e.target.dataset.handle;
    if (h !== undefined) {
      const i = +h;
      drag = { type: "resize", i, p0: p, w0: clone(W(i)), box: S.items[i] && S.items[i].box, snap: snapshot(), last: null };
    } else if (e.target.classList.contains("ui-hit") ||
               (e.target.closest && e.target.closest("#canvas [data-i]") && !e.target.closest(".ui-lock"))) {
      const host = e.target.classList.contains("ui-hit") ? e.target : e.target.closest("#canvas [data-i]");
      const i = +host.dataset.i;
      lastHit = i;
      if (S.pick >= 0) { assignPick(i); return; }
      const now = performance.now();
      if (!e.shiftKey && lastPress.i === i && now - lastPress.t < 700) {   // second press on the same widget
        lastPress = { i: -1, t: 0 };
        const ww = W(i);
        if (ww.type) { openComponents(ww.type); return; }   // edit the component this instance comes from
      }
      lastPress = { i, t: now };
      if (e.shiftKey) { select(i, true); return; }
      if (W(i).locked) {   /* locked: a click selects it, a drag marquees over it */
        drag = { type: "marquee", p0: p, add: false, all: e.ctrlKey || e.metaKey, click: i };
        c.setPointerCapture(e.pointerId);
        return;
      }
      if (!S.sel.includes(i)) select(i, false);
      drag = { type: "move", p0: p, snap: snapshot(), dx: 0, dy: 0 };
    } else {
      if (!e.shiftKey) select(null);
      drag = { type: "marquee", p0: p, add: e.shiftKey, all: e.ctrlKey || e.metaKey };
    }
    c.setPointerCapture(e.pointerId);
  });
  // double-click an instance that comes from a component -> edit that component
  c.addEventListener("dblclick", e => {
    if (S.pick >= 0) return;
    const hit = e.target.closest && e.target.closest(".ui-hit");
    const i = hit ? +hit.dataset.i : lastHit;
    if (!(i >= 0)) return;
    const w = W(i);
    if (!w || !w.type) return;
    e.preventDefault();
    openComponents(w.type);
  });
  c.addEventListener("pointermove", e => {
    if (!drag) return;
    const p = svgPoint(e);
    let dx = p.x - drag.p0.x, dy = p.y - drag.p0.y;
    if (drag.type === "move") {
      if (e.shiftKey) { if (Math.abs(dx) > Math.abs(dy)) dy = 0; else dx = 0; }   // Shift: one axis
      drag.dx = snapV(dx); drag.dy = snapV(dy);
      if (drag.dx || drag.dy) lastPress = { i: -1, t: 0 };   // a drag, not a double click
      for (const g of $$(".ui-w", c)) if (S.sel.includes(+g.dataset.i) && !W(+g.dataset.i).locked) g.setAttribute("transform", `translate(${drag.dx} ${drag.dy})`);
      /* only the overlay parts of the dragged controls follow the drag */
      for (const g of $$("#l-over [data-i]"))
        if (S.sel.includes(+g.dataset.i) && !W(+g.dataset.i).locked) g.setAttribute("transform", `translate(${drag.dx} ${drag.dy})`);
      const b = S.items[S.sel[0]] && S.items[S.sel[0]].box;
      if (b) { const yo = (S.doc.plugin && S.doc.plugin.y) || 86; $("#status").textContent = `x ${b[0] + drag.dx}  y ${b[1] + drag.dy - yo}  (Δ ${drag.dx}, ${drag.dy})`; }
    } else if (drag.type === "resize") {
      const w = resized(drag.w0, snapV(dx), snapV(dy), drag.box);
      if (JSON.stringify(w) !== drag.last) {
        drag.last = JSON.stringify(w);
        lines()[drag.i].w = w;
        if (!drag.busy) { drag.busy = true; renderCanvas().then(() => (drag && (drag.busy = false))); }
      }
    } else {
      const x = Math.min(p.x, drag.p0.x), y = Math.min(p.y, drag.p0.y);
      drag.rect = [x, y, Math.abs(dx), Math.abs(dy)];
      let m = $(".ui-marquee", c);
      if (!m) { m = document.createElementNS(SVGNS, "rect"); m.setAttribute("class", "ui-marquee"); $("#l-over").appendChild(m); }
      m.setAttribute("x", x); m.setAttribute("y", y); m.setAttribute("width", Math.abs(dx)); m.setAttribute("height", Math.abs(dy));
    }
  });
  const end = () => {
    if (!drag) return;
    const d = drag;
    drag = null;
    $$("#l-over [data-i]").forEach(g => g.removeAttribute("transform"));
    $$(".ui-w", c).forEach(g => g.removeAttribute("transform"));
    if (d.type === "move" && (d.dx || d.dy)) {
      edit(() => S.sel.forEach(i => { if (!W(i).locked) moveWidget(W(i), d.dx, d.dy); }), { snap: d.snap });
    } else if (d.type === "resize" && d.last) {
      edit(() => {}, { snap: d.snap });
    } else if (d.type === "marquee" && d.click !== undefined && (!d.rect || (d.rect[2] <= 3 && d.rect[3] <= 3))) {
      select(d.click, false);
    } else if (d.type === "marquee" && d.rect && d.rect[2] > 3) {
      const [x, y, w, h] = d.rect;
      const inside = i => {
        const b = S.items[i] && S.items[i].box;
        return b && pickable(W(i)) && (shownInMode(W(i)) || S.view.modes) && (!W(i).locked || d.all) &&
               b[0] >= x && b[1] >= y && b[0] + b[2] <= x + w && b[1] + b[3] <= y + h;
      };
      S.sel = [...new Set([...(d.add ? S.sel : []), ...widgetIdx().filter(inside)])];
      renderLayers(); renderOverlay();
      if (S.panel === "inspect") renderPanel();
    } else renderOverlay();
  };
  c.addEventListener("pointerup", end);
  c.addEventListener("pointercancel", end);
}

// a resize by (dx, dy) of the bottom-right corner; the top-left stays put
function resized(w0, dx, dy, box) {
  const w = clone(w0);
  const k = w.kind;
  if (k === "knob") w.r = Math.max(12, w0.r + Math.round((dx + dy) / 2));
  else if (["toggle", "button"].includes(k) && box) {   // an image look: w=/h= (from its drawn size when unset)
    const bw = w0.w ?? box[2], bh = w0.h ?? box[3];
    w.w = Math.max(8, bw + dx);
    w.h = Math.max(8, bh + dy);
    w.cx = w0.cx + Math.round((w.w - bw) / 2);
    w.cy = w0.cy + Math.round((w.h - bh) / 2);
  } else if (BOXED.includes(k) || k === "art") {
    w.w = Math.max(20, w0.w + dx);
    w.h = Math.max(20, w0.h + dy);
    if (k === "list") w.th = Math.max(10, Math.round((w.h - (w.rows - 1) * w.gap) / w.rows));
  } else if (k === "enum_h") {
    const n = (w.options || (param(w.key) || {}).options || [1, 2, 3]).length, per = Math.ceil(n / (w.rows || 1));
    w.sw = Math.max(20, (w0.sw || 117) + Math.round(dx / per));
  } else if ("w" in w) {
    w.w = Math.max(16, w0.w + dx);
    w.h = Math.max(16, w0.h + dy);
    w.cx = w0.cx + Math.round((w.w - w0.w) / 2);
    w.cy = w0.cy + Math.round((w.h - w0.h) / 2);
  }
  return w;
}

function setupKeys() {
  document.addEventListener("keydown", e => {
    if (!S.doc || !$("#start").hidden) return;
    const typing = /INPUT|TEXTAREA|SELECT/.test(document.activeElement.tagName);
    const mod = e.ctrlKey || e.metaKey;
    if (mod && e.key.toLowerCase() === "s") { e.preventDefault(); save(); return; }
    if (typing) return;
    if (mod && e.key.toLowerCase() === "z") { e.preventDefault(); e.shiftKey ? redo() : undo(); }
    else if (mod && e.key.toLowerCase() === "y") { e.preventDefault(); redo(); }
    else if (mod && e.key.toLowerCase() === "d") { e.preventDefault(); duplicate(); }
    else if (mod && e.key.toLowerCase() === "a") { e.preventDefault(); S.sel = widgetIdx().filter(i => pickable(W(i)) && shownInMode(W(i))); renderLayers(); renderOverlay(); renderPanel(); }
    else if (e.key === "Delete" || e.key === "Backspace") { e.preventDefault(); remove(); }
    else if (e.key === "Escape") { if (!$("#components").hidden) { closeComponents(); return; } S.pick = -1; select(null); if (S.panel === "qlinks") renderPanel(); }
    else if (e.key.startsWith("Arrow") && S.sel.length) {
      e.preventDefault();
      const n = e.shiftKey ? 10 : 1;
      const [dx, dy] = { ArrowLeft: [-n, 0], ArrowRight: [n, 0], ArrowUp: [0, -n], ArrowDown: [0, n] }[e.key];
      // consecutive nudges are one undo step
      const now = Date.now(), coalesce = now - (setupKeys.last || 0) < 800;
      setupKeys.last = now;
      edit(() => S.sel.forEach(i => moveWidget(W(i), dx, dy)), { noUndo: coalesce, keepPanel: false });
    }
  });
}

// ---------------------------------------------------------------- add / duplicate / delete / order

function shortLabel(name, n) {
  let t = String(name).split(">").pop().trim().toUpperCase().replace(/[^A-Z0-9 .\-/%+:#]/g, " ");
  return t.split(/\s+/).join(" ").slice(0, n);
}

function usedKeys() {
  const s = new Set();
  for (const tab of S.doc.tabs) for (const it of tab.lines) if (it.t === "w" && it.w.key) s.add(it.w.key);
  return s;
}

function addWidget(kind) {
  const t = TEMPLATE[kind];
  const w = { kind };
  const cx = 640, cy = 400;
  if (BOXED.includes(kind)) Object.assign(w, { x: cx - t.w / 2, y: cy - t.h / 2 }, t);
  else Object.assign(w, { cx, cy }, t);
  if (kind === "frame") w.title = "FRAME";
  else if (kind === "text") { /* free-standing, no parameter: label comes from TEMPLATE.text */ }
  else if (kind === "art") { /* no parameter: its picture comes from the inspector's image list */ }
  else {
    const used = usedKeys();
    const free = params().filter(p => !used.has(p.key) && !p.key.endsWith("__open"));
    const p = autoKey(kind, free);
    if (kind === "picture") w.files = "";
    if (!["list", "picture", "meter"].includes(kind)) w.label = p ? shortLabel(p.name, kind === "button" ? 7 : 12) : kind.toUpperCase().replace("_", " ");
    w.key = p ? p.key : "param_" + kind;
  }
  // the builder's field order: geometry first, then label, then key (conf_line writes it that way too)
  let at = lines().length;
  const lastW = widgetIdx().pop();
  if (lastW !== undefined) at = lastW + 1;
  edit(() => { lines().splice(at, 0, { t: "w", w, raw: "" }); S.sel = [at]; });
  if (S.panel !== "inspect") showPanel("inspect");
}

function duplicate() {
  if (!S.sel.length) return;
  edit(() => {
    const copies = S.sel.slice().sort((a, b) => a - b).map(i => { const w = clone(W(i)); moveWidget(w, 16, 16); return { t: "w", w, raw: "" }; });
    const at = Math.max(...S.sel) + 1;
    lines().splice(at, 0, ...copies);
    S.sel = copies.map((_, j) => at + j);
  });
}

function remove() {
  if (!S.sel.length) return;
  edit(() => {
    for (const i of S.sel.slice().sort((a, b) => b - a)) lines().splice(i, 1);
    S.sel = [];
  });
}

function reorder(dir) {
  if (S.sel.length !== 1) return;
  const idx = widgetIdx(), pos = idx.indexOf(S.sel[0]), to = idx[pos + dir];
  if (to === undefined) return;
  edit(() => {
    const L = lines(), a = S.sel[0];
    [L[a], L[to]] = [L[to], L[a]];
    S.sel = [to];
  });
}

// ---------------------------------------------------------------- right panels

function showPanel(p) {
  S.panel = p;
  $$("#paneltabs button").forEach(b => b.classList.toggle("ui-on", b.dataset.p === p));
  $$(".ui-panel").forEach(el => (el.hidden = el.id !== "p-" + p));
  if (p !== "qlinks") S.pick = -1;
  renderPanel();
}

function renderPanel() {
  if (!S.doc) return;
  ({ inspect: renderInspect, qlinks: renderQlinks, theme: renderTheme, css: renderCss, assets: renderAssets, checks: renderChecks })[S.panel]();
}

function field(label, input, cls = "") {
  const f = document.createElement("label");
  f.className = "ui-field " + cls;
  const s = document.createElement("span");
  s.textContent = label;
  f.append(s, input);
  return f;
}

function el(tag, props = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k === "style") e.setAttribute("style", v);
    else if (k.startsWith("on")) e[k] = v;
    else if (k in e) e[k] = v;
    else e.setAttribute(k, v);
  }
  e.append(...kids.filter(k => k !== null && k !== undefined));
  return e;
}

// one inspector edit = one undo step, however many keystrokes it takes
function bindEdit(input, apply, evt = "input") {
  let snap = null;
  input.addEventListener("focus", () => (snap = snapshot()));
  input.addEventListener(evt, () => {
    const s = snap;
    snap = null;
    edit(() => apply(input), { snap: s || undefined, noUndo: s === null && evt === "input", keepPanel: true });
    syncLine();
  });
  input.addEventListener("blur", () => (snap = null));
}

// the inspector's layout-line box follows edits made in the other fields
function syncLine() {
  const ta = $("#p-inspect textarea");
  if (ta && document.activeElement !== ta && S.sel.length === 1) ta.value = shownLine(lines()[S.sel[0]]);
}

// the parameter a control follows: a real dropdown (a filtered text box is unusable), each entry
// saying how many values it has. A picture only offers option parameters that are not write actions.
function keyPicker(w, k, kind) {
  const sel = el("select", {});
  sel.append(el("option", { value: "" }, "(none)"));
  const ps = params().filter(p => {
    if (p.key.endsWith("__open")) return false;                  // a popup's own open flag
    if (kind === "picture") return (p.options || []).length >= 2 && !isActionParam(p);
    return true;
  });
  for (const p of ps) {
    const n = (p.options || []).length;
    sel.append(el("option", { value: p.key }, (p.name || p.key) + (n ? " · " + n + " options" : "")));
  }
  const cur = w[k] || "";
  if (cur && !ps.some(p => p.key === cur)) sel.append(el("option", { value: cur }, cur + " (not offered)"));
  sel.value = cur;
  return sel;
}

// A trigger, not a value: off/go pairs and write-only hints. A picture must never bind one.
function isActionParam(p) {
  const o = (p.options || []).map(String);
  if (p.hint === "button") return true;
  return o.length === 2 && o[0].toLowerCase() === "off" && o[1].toLowerCase() === "go";
}

// the parameter a NEW control of this kind starts on: the most useful free one, never a write action
function autoKey(kind, free) {
  const hint = free.find(p => p.hint === kind);
  if (hint) return hint;
  if (kind === "picture") {
    const rank = ps => ps.filter(p => (p.options || []).length >= 2 && !isActionParam(p))
                         .sort((a, b) => (b.options || []).length - (a.options || []).length);
    return rank(free)[0] || rank(params())[0] || null;
  }
  if (kind.startsWith("enum")) return free.find(p => p.options.length) || free[0] || null;
  return free.find(p => !p.options.length) || free[0] || null;
}

function keyList(id) {
  if (!$("#" + id)) {
    const dl = el("datalist", { id });
    document.body.appendChild(dl);
  }
  const dl = $("#" + id);
  dl.innerHTML = params().map(p => `<option value="${esc(p.key)}">${esc(p.name)}${p.options.length ? " (" + p.options.length + " options)" : ""}</option>`).join("");
  return id;
}

function whenList() {
  const opts = [];
  for (const p of params()) if (p.options.length >= 2 && !p.key.endsWith("__open")) for (const o of p.options) opts.push(`${p.key}:${String(o).toLowerCase()}`);
  if (!$("#dl-when")) document.body.appendChild(el("datalist", { id: "dl-when" }));
  $("#dl-when").innerHTML = opts.map(o => `<option value="${esc(o)}">`).join("");
  return "dl-when";
}

function renderInspect() {
  const p = $("#p-inspect");
  p.innerHTML = "";
  if (!S.sel.length) return renderTabSettings(p);
  if (S.sel.length > 1) return renderMulti(p);
  const i = S.sel[0], w = W(i), it = S.items[i];
  const typed = !!w.type;
  p.append(el("div", { className: "ui-kindtag" }, w.kind));
  {
    const types = (S.doc.types || []).filter(t => t.kind === w.kind);
    const sel = el("select");
    sel.append(el("option", { value: "" }, "(no component)"));
    for (const t of types) sel.append(el("option", { value: t.name, title: compLabel(t) }, compLabel(t)));
    sel.value = w.type || "";
    // a control only offers this while it has no component: converting is a one-way step
    if (!typed) p.append(el("button", { className: "ui-mkcomp",
      title: "Convert this control into a reusable component",
      onclick: () => convertToComponent(S.sel[0]) }, "Convert to component"));
    sel.onchange = () => edit(() => {
      const ww = W(S.sel[0]);
      if (!sel.value) {
        // unlinking keeps the pictures it was showing: the component's list becomes the instance's
        const old = (S.doc.types || []).find(x => x.name === ww.type);
        if (old && old.kind === "picture" && old.attrs && old.attrs.files && !ww.files) ww.files = old.attrs.files;
        delete ww.type;
        return;
      }
      const t = (S.doc.types || []).find(x => x.name === sel.value);
      if (!t) return;
      if (t.kind !== ww.kind) { toast(`“${t.name}” is a ${t.kind}, not a ${ww.kind}`, true); sel.value = ww.type || ""; return; }
      for (const k of Object.keys(ww)) {
        if (!TYPE_INSTANCE_KEYS.has(k) && k !== "kind") delete ww[k];
      }
      Object.assign(ww, clone(t.attrs), { kind: ww.kind, type: t.name });
      sizeFromComponent(t, ww);        // a placed control keeps the file's own size, never a stretched box
    });
    p.append(field("component", sel));
    if (w.type) {
      p.append(el("button", { onclick: () => openComponents(w.type) }, "Edit component…"));
    }
  }
  if (it && it.error) p.append(el("p", { className: "ui-note ui-err" }, it.error));
  const geo = (GEOM[w.kind] || []).filter(([k]) => !typed || TYPE_INSTANCE_KEYS.has(k));
  if (geo.length) {
    const g = el("div", { className: "ui-grid" });
    const YOFF = (S.doc.plugin && S.doc.plugin.y) || 86;
    for (const [k, label, type] of geo) {
      const isY = k === "cy" || k === "y";   /* shown page-local: 0 = top of the plugin page */
      const cur = w[k] === undefined ? "" : (isY ? w[k] - YOFF : w[k]);
      const inp = el("input", { type: "number", value: cur, placeholder: type === "on" ? "auto" : "" });
      bindEdit(inp, x => {
        let v = x.value === "" ? undefined : Math.round(+x.value);
        if (v !== undefined && isY) v += YOFF;
        const ww = W(S.sel[0]);
        if (v === undefined && type === "on") delete ww[k]; else if (v !== undefined && !isNaN(v)) ww[k] = v;
      });
      g.append(field(label, inp));
    }
    p.append(g);
  }
  {
    const row = el("div", { className: "ui-checkrow" });
    const cb = el("input", { type: "checkbox", checked: !!w.locked });
    cb.onchange = () => edit(() => { const ww = W(S.sel[0]); if (cb.checked) ww.locked = 1; else delete ww.locked; });
    row.append(cb, el("span", {}, "lock position"));
    p.append(row);
  }
  if (typed) {
    const scope = el("div", { className: "ui-row", style: "display:none" },
      el("button", { className: "ui-primary", textContent: "This tab", onclick: () => { scope.style.display = "none"; bulkApply(W(S.sel[0]), false); } }),
      el("button", { textContent: "All tabs", onclick: () => { scope.style.display = "none"; bulkApply(W(S.sel[0]), true); } }),
      el("button", { textContent: "Cancel", onclick: () => { scope.style.display = "none"; } }));
    p.append(el("button", { textContent: `Use this component for every ${w.kind}`,
      onclick: () => { scope.style.display = "flex"; } }), scope);
    p.append(el("p", { className: "ui-note" }, "Appearance comes from the component; position, parameter, label and a text/colour override are set here."));
  }
  if (!typed) {
    const row = el("div", { className: "ui-checkrow" });
    const on = !["0", "no", "off", "false"].includes(String(w.focus ?? "1").toLowerCase());
    const cb = el("input", { type: "checkbox", checked: on });
    cb.onchange = () => edit(() => { const ww = W(S.sel[0]); if (cb.checked) delete ww.focus; else ww.focus = 0; });
    row.append(cb, el("span", {}, "allow focus"));
    p.append(row);
  }
  if (w.kind === "knob" && !typed) {
    const row = el("div", { className: "ui-checkrow" });
    const cb = el("input", { type: "checkbox", checked: !!w.bipolar });
    cb.onchange = () => edit(() => { const ww = W(S.sel[0]); if (cb.checked) ww.bipolar = 1; else delete ww.bipolar; });
    row.append(cb, el("span", {}, "bipolar (kept apart from unipolar knobs)"));
    p.append(row);
  }
  for (const [k, label, type] of TEXT[w.kind] || []) {
    if (typed && !TEXT_INSTANCE_KEYS.has(k)) continue;   // local text/data stays editable
    let inp;
    if (type.startsWith("sel:")) {
      inp = el("select");
      for (const o of type.slice(4).split(",")) inp.append(el("option", { value: o, textContent: o || "default", selected: (w[k] || "") === o }));
    } else if (type === "color") {
      const wrap = el("div", { className: "ui-checkrow" });
      const c = el("input", { type: "color", value: "#" + (w.color || "e8341c") });
      const clear = el("button", { textContent: w.color ? "Theme colour" : "(theme colour)", disabled: !w.color, onclick: () => edit(() => delete W(S.sel[0]).color) });
      bindEdit(c, x => (W(S.sel[0]).color = x.value.slice(1)));
      wrap.append(c, clear);
      p.append(field(label, wrap));
      continue;
    } else if (type === "font") {
      p.append(field(label, fontPicker(w.fontfile, v => edit(() => { const ww = W(S.sel[0]); if (v) ww.fontfile = v; else delete ww.fontfile; }))));
      continue;
    } else if (type === "file") {
      p.append(field(label, imagePicker(w.file, v => v && edit(() => (W(S.sel[0]).file = v)), { none: null })));
      continue;
    } else if (type === "key") {
      inp = keyPicker(w, k, w.kind);
    } else {
      inp = el("input", { type: "text", value: type === "opts" ? (w.options || []).join(",") : w[k] ?? "" });
    }
    bindEdit(inp, x => {
      const ww = W(S.sel[0]), v = x.value.trim();
      if (type === "opts") { if (v) ww.options = v.split(",").map(s => s.trim()); else delete ww.options; }
      else if (v === "" && k !== "label" && k !== "title") delete ww[k];
      else ww[k] = x.value;
      // a picture holds one image per option: follow the new parameter's count (a longer list would
      // emit when=<key>:i past the end, which the builder rejects)
      if (k === "key" && ww.kind === "picture" && ww.files) {
        const n = ((param(v) || {}).options || []).length;
        const fs = String(ww.files).split(",").map(f => f.trim()).filter(f => f !== "");
        if (n && fs.length > n) fs.length = n;
        ww.files = fs.join(",");
      }
    }, inp.tagName === "SELECT" ? "change" : "input");
    if (k === "key") inp.addEventListener("change", () => setTimeout(renderInspect, 0));   // rows follow the parameter
    p.append(field(label, inp));
    if (k === "key" && params().length && w.key && !param(w.key) && w.kind !== "list") p.append(el("p", { className: "ui-note ui-err" }, `“${w.key}” is not a parameter of this plugin.`));
  }
  if (w.kind === "picture") renderPictureFiles(p, w);   // one image per option of THIS widget's parameter
  if (!typed) renderLook(p, w, it);
  if (w.kind === "art" && !("w" in w)) p.append(el("p", { className: "ui-note" }, "Fills the plugin area behind everything. Give it x, y, width and height to place it as a picture instead."));
  const whenIn = el("input", { type: "text", value: w.when || "", placeholder: "always shown" });
  whenIn.setAttribute("list", whenList());
  bindEdit(whenIn, x => { const v = x.value.trim(); if (v) W(S.sel[0]).when = v; else delete W(S.sel[0]).when; });
  p.append(field("show only in mode (when=<param>:<option>)", whenIn));
  // the whole line, for anything the fields don't cover
  if (typed) p.append(el("p", { className: "ui-note" }, "Saved as: ", el("code", {}, `${w.kind} type=${w.type} … (position, key, label)`)));
  const raw = el("textarea", { rows: 3, value: shownLine(lines()[i]), spellcheck: false });
  const fitRaw = () => { raw.style.height = "auto"; raw.style.height = (raw.scrollHeight + 2) + "px"; };
  raw.addEventListener("input", fitRaw);
  raw.addEventListener("change", async () => {
    try {
      const r = await api("/api/parse", { line: raw.value });
      edit(() => (lines()[S.sel[0]].w = r.w));
    } catch (e) { toast("That line doesn't parse: " + e.message, true); }
  });
  if (!typed) {
    p.append(field("layout line (edit and leave the box to apply)", raw));
    setTimeout(fitRaw, 0);
  }
  p.append(el("div", { className: "ui-row" },
    el("button", { textContent: "Duplicate", title: "Duplicate this component", onclick: duplicate }), el("button", { textContent: "Delete", title: "Delete this component", onclick: remove })));
  if (w.kind === "popup") p.append(el("p", { className: "ui-note" }, "Selected, a popup shows its open option list. gen_vst.py adds the hidden ", el("code", {}, w.key + "__open"), " parameter it needs."));
  if (w.kind === "enum_v" || (["toggle", "button"].includes(w.kind) && !hasLook(w)))
    p.append(el("p", { className: "ui-note" }, "The renderer fixes this control's size; only its position is yours" + (w.kind === "enum_v" ? "." : " (an image look can be any size).")));
  if (w.kind === "meter") p.append(el("p", { className: "ui-note" }, "Experimental: a display-only filmstrip. The engine has to set the parameter, and whether MPC redraws it live is still to be checked on a device."));
}

// the file's own line while the widget is as loaded, else the line the server will write
function shownLine(it) { return it.raw && it.w0 === JSON.stringify(it.w) ? it.raw.trim() : lineOf(it.w); }
function markLoaded() { for (const t of S.doc.tabs) for (const it of t.lines) if (it.t === "w") it.w0 = JSON.stringify(it.w); }

function lineOf(w) {   // mirrors studio.conf_line
  const G = ["x", "y", "w", "h", "cx", "cy", "r", "sw"], N = ["rows", "cols", "th", "gap"];
  const parts = [w.kind];
  for (const k of [...G, ...N]) if (k in w) parts.push(`${k}=${w[k]}`);
  for (const [k, v0] of Object.entries(w)) {
    if (k === "kind" || G.includes(k) || N.includes(k)) continue;
    const v = k === "options" ? v0.join(",") : String(v0);
    parts.push(v.includes(" ") || ["label", "title", "options"].includes(k) ? `${k}="${v}"` : `${k}=${v}`);
  }
  return parts.join(" ");
}

function alignBtn(kind, title, onclick) {
  const NS = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(NS, "svg");
  svg.setAttribute("viewBox", "0 0 16 14");
  svg.setAttribute("class", "ui-aligicon");
  svg.setAttribute("aria-hidden", "true");
  const add = (tag, at) => { const e = document.createElementNS(NS, tag); for (const k in at) e.setAttribute(k, at[k]); svg.append(e); };
  const bar = (x, y, w, h) => add("rect", { x, y, width: w, height: h, rx: 0.6 });
  const T = 1.4;   /* the alignment bar */
  if (kind === "left")    { bar(1, 1, T, 12); bar(4, 2, 9, 4); bar(4, 8, 6, 4); }
  if (kind === "right")   { bar(13.6, 1, T, 12); bar(3, 2, 9, 4); bar(6, 8, 6, 4); }
  if (kind === "hcentre") { bar(7.3, 1, T, 12); bar(1, 2, 5.2, 4); bar(9.8, 2, 5.2, 4); bar(4, 8, 8, 4); }
  if (kind === "top")     { bar(1, 1, 14, T); bar(2, 4, 5, 9); bar(9, 4, 5, 6); }
  if (kind === "bottom")  { bar(1, 11.6, 14, T); bar(2, 1, 5, 9); bar(9, 4, 5, 6); }
  if (kind === "vmiddle") { bar(1, 6.3, 14, T); bar(2, 1, 5, 4); bar(9, 1, 5, 4); bar(4, 8.7, 8, 4); }
  if (kind === "spreadh") { bar(1, 1, T, 12); bar(7.3, 3, T, 8); bar(13.6, 1, T, 12); }
  if (kind === "spreadv") { bar(1, 1, 14, T); bar(3, 6.3, 10, T); bar(1, 11.6, 14, T); }
  const b = el("button", { title, onclick });
  b.append(svg);
  return b;
}

function renderMulti(p) {
  p.append(el("div", { className: "ui-kindtag" }, `${S.sel.length} widgets`));
  {
    const ws = S.sel.map(i => W(i));
    const all = ws.every(w => w.locked), any = ws.some(w => w.locked);
    const row = el("div", { className: "ui-checkrow" });
    const cb = el("input", { type: "checkbox", checked: all });
    cb.indeterminate = any && !all;
    cb.onchange = () => edit(() => {
      for (const i of S.sel) { const w = W(i); if (cb.checked) w.locked = 1; else delete w.locked; }
    });
    row.append(cb, el("span", {}, "lock position"));
    p.append(row);
  }
  {
    /* style picker: nothing selected by default, then Apply to the selection */
    const defined = S.doc.head.map(l => (/^\s*style_([A-Za-z0-9_-]+)\s*=/.exec(l) || [])[1]).filter(Boolean);
    const names = [...new Set(["default", "dotmatrix", "none", ...defined])];
    const sel = el("select", {}, el("option", { value: "", textContent: "(style...)" }),
      ...names.map(n => el("option", { value: n, textContent: n })));
    const apply = el("button", { textContent: "Apply", title: "Apply this look to the selected controls", disabled: true });
    sel.onchange = () => { apply.disabled = !sel.value; };
    apply.onclick = () => edit(() => {
      for (const i of S.sel) {
        const w = W(i);
        if (sel.value === "default") delete w.style; else w.style = sel.value;
      }
    });
    p.append(el("div", { className: "ui-row", style: "align-items:center" },
      el("span", { className: "ui-dim" }, "style"), sel, apply));
  }
  const boxes = () => S.sel.map(i => [i, S.items[i] && S.items[i].box]).filter(x => x[1]);
  const align = fn => edit(() => {
    const bs = boxes();
    if (!bs.length) return;
    /* the first selected control is the key object: the rest align to it */
    const k = bs[0][1];
    const all = { x0: k[0], y0: k[1], x1: k[0] + k[2], y1: k[1] + k[3] };
    for (const [i, b] of bs.slice(1)) { const [dx, dy] = fn(b, all); moveWidget(W(i), Math.round(dx), Math.round(dy)); }
  });
  const distribute = axis => edit(() => {
    const bs = boxes().sort((a, b) => (a[1][axis] + a[1][axis + 2] / 2) - (b[1][axis] + b[1][axis + 2] / 2));
    if (bs.length < 3) return;
    const c0 = bs[0][1][axis] + bs[0][1][axis + 2] / 2, c1 = bs.at(-1)[1][axis] + bs.at(-1)[1][axis + 2] / 2;
    bs.forEach(([i, b], j) => {
      const d = Math.round(c0 + (c1 - c0) * j / (bs.length - 1) - (b[axis] + b[axis + 2] / 2));
      moveWidget(W(i), axis ? 0 : d, axis ? d : 0);
    });
  });
  const g = el("div", { className: "ui-align" },
    alignBtn("left", "Align left", () => align((b, a) => [a.x0 - b[0], 0])),
    alignBtn("hcentre", "Centre horizontally", () => align((b, a) => [(a.x0 + a.x1) / 2 - (b[0] + b[2] / 2), 0])),
    alignBtn("right", "Align right", () => align((b, a) => [a.x1 - b[0] - b[2], 0])),
    alignBtn("spreadh", "Spread horizontally", () => distribute(0)),
    alignBtn("top", "Align top", () => align((b, a) => [0, a.y0 - b[1]])),
    alignBtn("vmiddle", "Centre vertically", () => align((b, a) => [0, (a.y0 + a.y1) / 2 - (b[1] + b[3] / 2)])),
    alignBtn("bottom", "Align bottom", () => align((b, a) => [0, a.y1 - b[1] - b[3]])),
    alignBtn("spreadv", "Spread vertically", () => distribute(1)));
  p.append(el("h3", {}, "Align"), g);
  // shared fields: knob radius, when=
  const knobs = S.sel.filter(i => W(i).kind === "knob");
  if (knobs.length > 1) {
    const r = el("input", { type: "number", value: W(knobs[0]).r });
    bindEdit(r, x => knobs.forEach(i => (W(i).r = Math.max(12, Math.round(+x.value)))));
    p.append(field("knob radius (all selected knobs)", r));
  }
  const wh = el("input", { type: "text", value: S.sel.every(i => W(i).when === W(S.sel[0]).when) ? W(S.sel[0]).when || "" : "", placeholder: "always shown" });
  wh.setAttribute("list", whenList());
  bindEdit(wh, x => S.sel.forEach(i => { if (x.value.trim()) W(i).when = x.value.trim(); else delete W(i).when; }));
  p.append(field("show only in mode (all selected)", wh));
  p.append(el("div", { className: "ui-row" }, el("button", { textContent: "Duplicate", title: "Duplicate the selected controls", onclick: duplicate }), el("button", { textContent: "Delete", title: "Delete the selected controls", onclick: remove })));
}

function renderTabSettings(p) {
  const t = tabObj();
  p.append(el("div", { className: "ui-kindtag" }, "tab"));
  const name = el("input", { type: "text", value: t.name });
  name.addEventListener("change", () => name.value.trim() && edit(() => (tabObj().name = name.value.trim())));
  p.append(field("tab name (MPC shows it on the tab's function key)", name));
  const move = d => edit(() => { const T = S.doc.tabs, j = S.tab + d; [T[S.tab], T[j]] = [T[j], T[S.tab]]; S.tab = j; });
  p.append(el("div", { className: "ui-row" },
    el("button", { textContent: "◀ Move", disabled: S.tab === 0, onclick: () => move(-1) }),
    el("button", { textContent: "Move ▶", disabled: S.tab === S.doc.tabs.length - 1, onclick: () => move(1) }),
    el("button", { textContent: "Duplicate tab", onclick: () => edit(() => { const c = clone(t); c.name += " COPY"; c.raw = ""; S.doc.tabs.splice(S.tab + 1, 0, c); S.tab++; }) }),
    el("button", { textContent: "Delete tab", disabled: S.doc.tabs.length < 2, onclick: () => confirm(`Delete tab “${t.name}” and its ${t.lines.filter(l => l.t === "w").length} widgets?`) && edit(() => { S.doc.tabs.splice(S.tab, 1); S.tab = Math.max(0, S.tab - 1); S.sel = []; }) })));
  p.append(el("p", { className: "ui-note" }, "Click a widget to edit it, drag an empty area to select several. The canvas is the plugin area (1280 × 628); coordinates are the layout's, where the plugin area starts at y = 86."));
  const n = t.lines.filter(l => l.t === "x" && l.raw.trim().startsWith("#")).length;
  if (n) p.append(el("p", { className: "ui-note" }, `${n} comment line${n > 1 ? "s" : ""} in this tab are kept as they are.`));
}

// ---------------------------------------------------------------- Q-Links

function qlinkSets() { return lines().filter(l => l.t === "q"); }

function tabControls() {
  const keys = [];
  for (const i of widgetIdx()) {
    const w = W(i);
    if (!CONTROLS.includes(w.kind) || w.kind === "meter") continue;
    if (w.kind === "list") { for (let n = 1; n <= w.cols * w.rows; n++) keys.push(`${w.key}_${n}`); continue; }
    keys.push(w.key);
  }
  return keys;
}

function renderQlinks() {
  const p = $("#p-qlinks");
  p.innerHTML = "";
  const sets = qlinkSets();
  if (S.qset >= sets.length) S.qset = 0;
  p.append(el("p", { className: "ui-note" }, "Each set is one MPC sub-page of this tab: the same screen with its own Q-Links. 1–8 are knob bank 1, 9–16 bank 2."));
  if (!sets.length) {
    const auto = tabControls().slice(0, 16);
    p.append(el("p", { className: "ui-note" }, `No qlinks line: the tab's first 16 controls in file order get the Q-Links (${auto.length} now).`),
      el("button", { className: "ui-wide", textContent: "Edit this tab's Q-Links", onclick: () => edit(() => lines().push({ t: "q", title: tabObj().name, keys: auto, raw: "" })) }));
  }
  sets.forEach((q, si) => {
    const box = el("div", { className: "ui-qset" + (si === S.qset ? " ui-on" : ""), onclick: () => { if (S.qset !== si) { S.qset = si; renderOverlay(); renderQlinks(); } } });
    const title = el("input", { type: "text", value: q.title });
    title.addEventListener("change", () => title.value.trim() && edit(() => (qlinkSets()[si].title = title.value.trim()), { keepPanel: true }));
    box.append(el("div", { className: "ui-qhead" }, title,
      el("button", { textContent: "Fill", title: "Fill with this tab's controls in layout order", onclick: () => edit(() => (qlinkSets()[si].keys = tabControls().slice(0, 16))) }),
      el("button", { textContent: "×", title: "Delete this set", onclick: () => edit(() => lines().splice(lines().indexOf(qlinkSets()[si]), 1)) })));
    for (const bank of [0, 1]) {
      box.append(el("div", { className: "ui-bank" }, `Bank ${bank + 1}: Q-Links ${bank * 8 + 1}–${bank * 8 + 8}`));
      const g = el("div", { className: "ui-slots" });
      for (let s = bank * 8; s < bank * 8 + 8; s++) {
        const k = q.keys[s];
        const pk = k && param(k);
        const slot = el("div", { className: "ui-qslot" + (k ? "" : " ui-empty") + (S.pick === s && si === S.qset ? " ui-pick" : ""),
          title: k ? `${k}${pk ? " — " + pk.name : ""}\nClick, then click a widget to reassign` : "Click, then click a widget on the canvas" });
        slot.append(el("b", {}, "Q" + (s + 1)), k || (s <= q.keys.length ? "click to assign" : "—"));
        if (k) slot.append(el("span", { className: "ui-x", textContent: "×", onclick: e => { e.stopPropagation(); edit(() => qlinkSets()[si].keys.splice(s, 1)); } }));
        slot.onclick = e => {
          e.stopPropagation();
          if (s > q.keys.length) return toast("Fill the Q-Links in order: a set has no gaps.");
          S.qset = si;
          S.pick = S.pick === s ? -1 : s;
          renderQlinks(); renderOverlay();
          if (S.pick >= 0) $("#status").textContent = `Click a widget to put it on Q-Link ${s + 1} (Esc cancels)`;
        };
        g.append(slot);
      }
      box.append(g);
    }
    p.append(box);
  });
  if (sets.length) p.append(el("button", { textContent: "+ Add a Q-Link set (sub-page)", onclick: () => edit(() => lines().push({ t: "q", title: tabObj().name + " " + (sets.length + 1), keys: [], raw: "" })) }));
  // track mode
  p.append(el("h3", {}, "Program / track mode"));
  const tr = el("input", { type: "text", value: trackGet() || "", placeholder: "page 1's set" });
  tr.addEventListener("change", () => edit(() => trackSet(tr.value.split(",").map(s => s.trim()).filter(Boolean).join(",")), { keepPanel: true }));
  p.append(field("qlinks_track: keys, in order, when Q-Links follow the track rather than the page", tr));
}

function assignPick(i) {
  const w = W(i);
  if (!CONTROLS.includes(w.kind)) return toast("Only controls go on Q-Links.");
  const key = w.kind === "list" ? w.key + "_1" : w.key;
  const s = S.pick, si = S.qset;
  S.pick = -1;
  edit(() => {
    const q = qlinkSets()[si];
    const had = q.keys.indexOf(key);
    if (had >= 0 && had !== s) q.keys.splice(had, 1);   // a key sits on one Q-Link of a set
    q.keys[Math.min(s, q.keys.length)] = key;
  }, { keepPanel: false });
}

// ---------------------------------------------------------------- theme

const THEME_HELP = {
  bg: "page background", panel: "panels", line: "frame lines", ink: "text", ink_dim: "dim text, values", ink_faint: "faint text",
  accent: "accent (values, buttons)", accent_hi: "titles, highlights", knob_face: "knob face", knob_ring: "knob track", knob_dot: "knob arc, pointer",
  lcd: "text boxes", seg_active: "selected option", seg_inactive: "other options", seg_active_tx: "selected option text", box: "td3 boxes",
  btn_bg: "button (td3)", btn_text: "button text (td3)", btn_text_plain: "button text", display_bg: "dot display", display_cell: "dot cells",
  display_ink: "dot display text", display_off: "unlit dots", display_bezel: "dot display bezel",
};

function renderTheme() {
  const p = $("#p-theme");
  p.innerHTML = "";
  const style = el("select", {}, el("option", { value: "", textContent: "Force Shadow (outlined frames)" }), el("option", { value: "td3", textContent: "td3 (filled boxes)" }));
  style.value = headGet("style") || "";
  style.onchange = () => edit(() => headSet("style", style.value), { keepPanel: true });
  p.append(field("frame style (style=)", style));
  p.append(el("h3", {}, "Colours"), el("p", { className: "ui-note" }, "theme_<name>= lines: the renderer's CSS variables, and the colours MPC's live text uses. Unset ones use the default shown."));
  for (const [k, def] of Object.entries(S.doc.theme)) {
    const v = headGet("theme_" + k);
    const c = el("input", { type: "color", value: "#" + (v || def) });
    c.addEventListener("focus", () => (c._snap = snapshot()));
    c.addEventListener("input", () => { const s = c._snap; c._snap = null; edit(() => headSet("theme_" + k, c.value.slice(1)), { snap: s || undefined, noUndo: !s, keepPanel: true }); });
    c.addEventListener("change", () => renderTheme());
    const lab = el("div", {}, el("code", { className: v ? "ui-set" : "ui-unset" }, k), el("div", { className: "ui-note", style: "margin:0" }, THEME_HELP[k] || ""));
    const reset = el("button", { textContent: "reset", title: "Reset to the theme default", disabled: !v, onclick: () => edit(() => headSet("theme_" + k, undefined)) });
    p.append(el("div", { className: "ui-color" }, c, lab, reset));
  }
  const lookRe = /^\s*(knob|slider|toggle|button|seg|frame|popup|meter)_(look|img|img_on|base|strip|frames)\s*=/;
  const lookLines = S.doc.head.filter(l => lookRe.test(l));
  p.append(el("h3", {}, "Default looks"), el("p", { className: "ui-note" }, lookLines.length ? "Every control of that kind without its own look:" :
    "None: controls are drawn by the renderer. Set a control's look, then “Use for every …” in its inspector."));
  for (const l of lookLines) {
    const k = l.split("=")[0].trim();
    p.append(el("div", { className: "ui-color", style: "grid-template-columns:1fr auto" }, el("code", { className: "ui-set" }, l.trim()),
      el("button", { textContent: "remove", title: "Remove this line", onclick: () => edit(() => headSet(k, undefined)) })));
  }
  {
    p.append(el("h3", {}, "Frame titles"));
    const row = el("div", { className: "ui-checkrow" });
    const inp = el("input", { type: "number", min: 6, max: 64, step: 1, value: headGet("title_size") ?? "",
                              placeholder: "20", title: "Frame title size in px, baked into the skin" });
    inp.onchange = () => edit(() => headSet("title_size", inp.value.trim() || undefined), { keepPanel: true });
    row.append(el("span", {}, "size (px)"), inp);
    p.append(row, el("p", { className: "ui-note" },
      "Baked into the frame titles. Empty: the Style panel's “Frame titles” value, then 20."));
  }
  {
    p.append(el("h3", {}, "Focus"));
    const hd = (k, v, fallback) => {
      const row = el("div", { className: "ui-checkrow" });
      const lab = el("span", {}, k);
      const inp = el("input", { type: v === "num" ? "number" : "text", step: v === "num" ? "0.5" : undefined,
                                value: headGet(k) ?? fallback });
      inp.onchange = () => edit(() => headSet(k, inp.value.trim() || undefined), { keepPanel: true });
      row.append(lab, inp);
      p.append(row);
    };
    hd("focus_colour", "text", "AA000000");
    hd("focus_width", "num", 2);
    p.append(el("p", { className: "ui-note" }, "Focus outline around every control; per-control “allow focus” is in the inspector."));
  }
  const other = S.doc.head.filter(l => l.trim() && !/^\s*(theme_|style=|art_css=|qlinks_track|focus_|title_size=)/.test(l) && !lookRe.test(l));
  if (other.length) p.append(el("h3", {}, "Other top-level lines"), el("p", { className: "ui-note" }, "Kept as they are: ", ...other.map(l => el("code", {}, l.trim())), ""));
}

// ---------------------------------------------------------------- style (art_css)

const LOOK = [   // default.css variables: [name, label, min, max, step, unit]
  ["--title-size", "Frame titles", 10, 40, 1, "px"], ["--label-size", "Labels", 8, 30, 1, "px"], ["--seg-size", "Options", 8, 30, 1, "px"],
  ["--button-size", "Buttons", 8, 30, 1, "px"], ["--radius", "Corner radius", 0, 20, 1, "px"], ["--sheen", "Sheen", 0, 0.5, 0.01, ""],
];
const LOOK_START = "/* skin studio: look */", LOOK_END = "/* end skin studio */";

function lookVars(css) {
  const m = css.indexOf(LOOK_START), n = css.indexOf(LOOK_END);
  const vars = {};
  if (m >= 0 && n > m) for (const [, k, v] of css.slice(m, n).matchAll(/(--[\w-]+)\s*:\s*([^;]+);/g)) vars[k] = v.trim();
  return vars;
}

function setLookVars(css, vars) {
  const body = Object.entries(vars).map(([k, v]) => `  ${k}: ${v};`).join("\n");
  const block = `${LOOK_START}\n:root {\n${body}\n}\n${LOOK_END}\n`;
  const m = css.indexOf(LOOK_START), n = css.indexOf(LOOK_END);
  return m >= 0 && n > m ? css.slice(0, m) + block + css.slice(n + LOOK_END.length).replace(/^\n/, "") : block + css;
}

async function loadCss(name) {
  S.css.name = name;
  try {
    const r = await fetch("/files/" + name, { cache: "no-store" });
    S.css.text = S.css.saved = r.ok ? await r.text() : "";
  } catch { S.css.text = S.css.saved = ""; }
  S.themeKey = "";   // re-apply: the page swaps the file's <link> for the live text
  $$("[data-artcss]").forEach(e => e.remove());
  await renderCanvas();
}

function renderCss() {
  const p = $("#p-css");
  p.innerHTML = "";
  const name = headGet("art_css");
  p.append(el("p", { className: "ui-note" }, "The layout's own stylesheet (art_css=), loaded after the renderer's default.css: fonts, knob looks, gradients, shadows. Sizes and positions stay the layout's; MPC places its live controls there."));
  if (!name) {
    p.append(el("button", { className: "ui-wide ui-primary", textContent: "Create skin.css", onclick: async () => {
      const n = "skin.css";   // an existing one is used as it is
      if (!S.doc.css.includes(n)) {
        try { await api("/api/file", { name: n, text: CSS_START }); S.doc.css.push(n); } catch (e) { return toast(e.message, true); }
      }
      edit(() => headSet("art_css", n));
    } }));
    if (S.doc.css.length) {
      const pick = el("select", {}, el("option", { value: "", textContent: "or use an existing stylesheet…" }), ...S.doc.css.map(c => el("option", { value: c, textContent: c })));
      pick.onchange = () => pick.value && edit(() => headSet("art_css", pick.value));
      p.append(pick);
    }
    return;
  }
  if (S.css.name !== name || S.css.text === null) { loadCss(name).then(() => S.panel === "css" && renderCss()); p.append(el("p", { className: "ui-note" }, "Loading " + name + "…")); return; }
  const dirty = S.css.text !== S.css.saved;
  p.append(el("div", { className: "ui-qhead" }, el("code", {}, name), el("button", { className: dirty ? "ui-primary" : "", textContent: dirty ? "Save CSS" : "Saved", disabled: !dirty, onclick: saveCss })));
  // look sliders: a managed :root block at the top of the file
  p.append(el("h3", {}, "Look"));
  const vars = lookVars(S.css.text);
  for (const [k, label, min, max, step, unit] of LOOK) {
    const cur = vars[k] !== undefined ? parseFloat(vars[k]) : undefined;
    const out = el("span", { className: "ui-note", style: "margin:0" }, cur !== undefined ? String(cur) : "default");
    const r = el("input", { type: "range", min, max, step, value: cur ?? (k === "--sheen" ? 0.1 : k === "--radius" ? 6 : k === "--title-size" ? 20 : 15) });
    r.oninput = () => { const v = lookVars(S.css.text); v[k] = r.value + unit; setCssText(setLookVars(S.css.text, v)); out.textContent = r.value; };
    p.append(el("div", { className: "ui-slider" }, el("span", {}, label), r, out));
  }
  // fonts
  p.append(el("h3", {}, "Fonts"));
  const fams = ["Titillium Web", ...[...S.css.text.matchAll(/font-family\s*:\s*["']([^"']+)["']\s*;[^}]*src/g)].map(m => m[1])];
  const uniq = [...new Set(fams)];
  for (const [k, label] of [["--font", "Labels and options"], ["--title-font", "Frame titles"]]) {
    const s = el("select", {}, el("option", { value: "", textContent: "default" }), ...uniq.map(f => el("option", { value: `"${f}"`, textContent: f })));
    s.value = vars[k] ? vars[k].split(",")[0].trim() : "";
    s.onchange = () => { const v = lookVars(S.css.text); if (s.value) v[k] = `${s.value}, "Titillium Web", sans-serif`; else delete v[k]; setCssText(setLookVars(S.css.text, v)); };
    p.append(field(label, s));
  }
  const up = el("input", { type: "file", accept: ".ttf,.otf,.woff,.woff2", hidden: true });
  up.onchange = async () => {
    const f = up.files[0];
    if (!f || !replaceOk(f.name, S.doc.fonts)) return;
    try {
      await api("/api/upload?name=" + encodeURIComponent(f.name), await f.arrayBuffer(), true);
      const fam = f.name.replace(/\.[^.]+$/, "").replace(/[-_](Regular|Bold|SemiBold|Medium|Light|Italic)$/i, "").replace(/[-_]/g, " ");
      const up_ = "../".repeat(name.split("/").length - 1);
      setCssText(S.css.text + `\n@font-face { font-family: "${fam}"; src: url("${up_}${f.name}"); }\n`);
      if (!S.doc.fonts.includes(f.name)) S.doc.fonts.push(f.name);
      toast(`Added font “${fam}”`);
      renderCss();
    } catch (e) { toast(e.message, true); }
  };
  p.append(el("button", { textContent: "Upload a font…", onclick: () => up.click() }), up);
  p.append(el("p", { className: "ui-note" }, "Baked text only (frame titles, group labels, options, buttons). MPC draws names and values itself, in Titillium Web or Roboto whatever the skin says."));
  // the file
  p.append(el("h3", {}, "Stylesheet"));
  const ta = el("textarea", { rows: 18, value: S.css.text, spellcheck: false });
  ta.oninput = () => { S.css.text = ta.value; liveCss(); markCss(); };
  p.append(ta, el("p", { className: "ui-note" }, "Classes and variables: tools/html_art/default.css (its header lists them). Changes show on the canvas as you type."));
}

const CSS_START = `/* Skin stylesheet (the layout's art_css=), loaded after tools/html_art/default.css. Override its variables or
 * classes: .knob-face, .knob-arc, .frame-border, .frame-title, .seg-bg, .button-bg, .box, .slider-thumb, ...
 * Colours come from the layout's theme_* lines as var(--accent), var(--ink), ... */
`;

function setCssText(t) {
  S.css.text = t;
  liveCss();
  const ta = $("#p-css textarea");
  if (ta && ta.value !== t) ta.value = t;
  markCss();
}

function markCss() {
  const b = $("#p-css .ui-qhead button");
  if (!b) return;
  const d = S.css.text !== S.css.saved;
  b.disabled = !d; b.textContent = d ? "Save CSS" : "Saved"; b.className = d ? "ui-primary" : "";
}

async function saveCss() {
  try {
    await api("/api/file", { name: S.css.name, text: S.css.text });
    S.css.saved = S.css.text;
    markCss();
    toast("Saved " + S.css.name);
  } catch (e) { toast(e.message, true); }
}

// ---------------------------------------------------------------- checks

function checks() {
  const out = [], ps = params(), has = ps.length > 0, keys = new Set(ps.map(p => p.key));
  const names = new Set();
  S.doc.tabs.forEach((tab, t) => {
    if (names.has(tab.name)) out.push({ level: "error", tab: t, msg: `Two tabs are called “${tab.name}”.` });
    names.add(tab.name);
    const ws = tab.lines.map((it, i) => [i, it]).filter(([, it]) => it.t === "w");
    for (const [i, it] of ws) {
      const w = it.w, where = `${w.kind} ${describe(w)}`;
      if (w.kind === "art") continue;
      const need = w.kind === "picture" && w.key ? [w.key] : [];
      if (CONTROLS.includes(w.kind)) {
        if (!w.key) { out.push({ level: "error", tab: t, i, msg: `${where}: no parameter (key=).` }); continue; }
        if (w.kind === "list") for (let n = 1; n <= (w.cols || 1) * (w.rows || 1); n++) need.push(`${w.key}_${n}`);
        else need.push(w.key);
        if (w.kind === "stepper") need.push(w.prev || w.key + "_prev", w.next || w.key + "_next", ...(w.get ? [w.get] : []));
      }
      if (has) for (const k of need) if (!keys.has(k)) out.push({ level: "error", tab: t, i, msg: `${where}: “${k}” is not a parameter.` });
      const p = has && param(w.key);
      if (p && ["enum_h", "enum_v", "popup"].includes(w.kind)) {
        if (w.options && w.options.length !== p.options.length) out.push({ level: "error", tab: t, i, msg: `${where}: ${w.options.length} options, the parameter has ${p.options.length}.` });
        if (!p.options.length) out.push({ level: "error", tab: t, i, msg: `${where}: “${w.key}” has no options.` });
      }
      if (!has && ["enum_h", "enum_v"].includes(w.kind) && !w.options) out.push({ level: "info", tab: t, i, msg: `${where}: options come from the parameter (open the studio with --params to see them).` });
      if (w.when) {
        const [k, o] = w.when.split(":");
        const wp = has && param(k);
        if (has && (!wp || wp.options.length < 2)) out.push({ level: "error", tab: t, i, msg: `${where}: when=${w.when}: “${k}” is not an option parameter.` });
        else if (wp && !wp.options.map(x => String(x).toLowerCase()).includes(String(o).toLowerCase()) && !(/^\d+$/.test(o) && +o < wp.options.length))
          out.push({ level: "error", tab: t, i, msg: `${where}: when=${w.when}: no option “${o}”.` });
      }
      if (w.kind === "picture") {
        const n = (w.files || "").split(",").filter(f => f.trim()).length, wp = has && param(w.key);
        if (!n) out.push({ level: "error", tab: t, i, msg: `${where}: no images yet (one per option).` });
        else if (wp && n !== wp.options.length) out.push({ level: "warn", tab: t, i, msg: `${where}: ${n} images for ${wp.options.length} options.` });
        if (has && (!wp || wp.options.length < 2)) out.push({ level: "error", tab: t, i, msg: `${where}: “${w.key}” is not an option parameter.` });
      }
      if (w.kind === "meter") {
        const native = w.look === "native" || (!LOOK_ATTRS.some(a => a in w) && headGet("meter_look") === "native");
        const hasImg = w.img || w.peak || w.rms || headGet("meter_img") || headGet("meter_peak") || headGet("meter_rms");
        if (native && !hasImg) out.push({ level: "error", tab: t, i, msg: `${where}: look=native needs img=, peak= or rms= (experimental).` });
        else if (!native && !w.strip && !headGet("meter_strip"))
          out.push({ level: "error", tab: t, i, msg: `${where}: needs its filmstrip (Look), or look=native (experimental).` });
      }
      if (t !== S.tab) continue;   // geometry checks need the rendered boxes: this tab only
      const b = S.items[i] && S.items[i].box;
      if (S.items[i] && S.items[i].error) out.push({ level: "error", tab: t, i, msg: `${where}: ${S.items[i].error}` });
      if (S.items[i] && S.items[i].warn) out.push({ level: "error", tab: t, i, msg: `${where}: ${S.items[i].warn}` });
      if (b && (b[0] < 0 || b[1] < PX.y || b[0] + b[2] > PX.w || b[1] + b[3] > PX.y + PX.h)) out.push({ level: "warn", tab: t, i, msg: `${where} goes past the plugin area's edge.` });
    }
    if (t === S.tab) {   // overlapping controls shown at the same time
      const cs = ws.filter(([i, it]) => CONTROLS.includes(it.w.kind) && S.items[i] && S.items[i].box);
      for (let a = 0; a < cs.length; a++) for (let c = a + 1; c < cs.length; c++) {
        const [i, A] = cs[a], [j, B] = cs[c];
        if (A.w.when && B.w.when && A.w.when !== B.w.when) continue;
        const p = S.items[i].box, q = S.items[j].box;
        if (p[0] < q[0] + q[2] - 1 && q[0] < p[0] + p[2] - 1 && p[1] < q[1] + q[3] - 1 && q[1] < p[1] + p[3] - 1)
          out.push({ level: "warn", tab: t, i: j, msg: `${B.w.kind} ${describe(B.w)} overlaps ${A.w.kind} ${describe(A.w)}.` });
      }
    }
    for (const it of tab.lines.filter(l => l.t === "q")) {
      if (it.keys.length > 16) out.push({ level: "error", tab: t, msg: `Q-Links “${it.title}”: ${it.keys.length} keys (16 at most).` });
      if (has) for (const k of it.keys) if (!keys.has(k)) out.push({ level: "error", tab: t, msg: `Q-Links “${it.title}”: “${k}” is not a parameter.` });
    }
  });
  const tr = trackGet();
  if (has && tr) for (const k of tr.split(",").map(s => s.trim()).filter(Boolean)) if (!keys.has(k)) out.push({ level: "error", msg: `qlinks_track: “${k}” is not a parameter.` });
  if (!has) out.push({ level: "info", msg: "No parameter file: keys aren't checked. Start the studio with --params <params.json>." });
  return out;
}

function renderChecksBadge() {
  const n = checks().filter(c => c.level !== "info").length;
  const b = $("#check-count");
  b.hidden = !n;
  b.textContent = n;
}

function renderChecks() {
  const p = $("#p-checks");
  p.innerHTML = "";
  const cs = checks();
  if (!cs.length) p.append(el("p", { className: "ui-note" }, "Nothing to report. The skin build runs the same checks on keys and options, and more."));
  for (const c of cs) {
    const tabName = c.tab !== undefined ? S.doc.tabs[c.tab].name : "layout";
    const d = el("div", { className: "ui-check-item" + (c.level === "error" ? " ui-error" : c.level === "info" ? " ui-info" : "") }, c.msg, el("small", {}, tabName));
    d.onclick = () => { if (c.tab !== undefined && c.tab !== S.tab) { S.tab = c.tab; S.sel = []; } if (c.i !== undefined) S.sel = [c.i]; refresh({ keepPanel: true }); };
    p.append(d);
  }
}

// ---------------------------------------------------------------- load / save

async function save() {            // -> true when layout.conf (and any edited stylesheet) reached the disk
  if (!S.doc) return false;
  try {
    const r = await api("/api/save", { head: S.doc.head, tabs: S.doc.tabs });
    const tab = S.tab;
    Object.assign(S.doc, r.doc);
    markLoaded();
    S.tab = Math.min(tab, S.doc.tabs.length - 1);
    setDirty(false);
    if (S.css.text !== null && S.css.text !== S.css.saved) await saveCss();
    toast("Saved " + S.doc.name);
    refresh({ keepPanel: true });
    return true;
  } catch (e) { toast("Save failed: " + e.message, true); return false; }
}

// an upload with the name of a file already next to the layout replaces it (the first time, it's kept as .bak)
const replaceOk = (name, have) => !have.includes(name) || confirm(`Replace ${name} next to the layout?`);

// ---------------------------------------------------------------- images (tools/skin_assets.py)

function pickFiles(accept, multiple) {
  return new Promise(res => {
    const inp = el("input", { type: "file", accept, multiple: !!multiple });
    inp.onchange = () => res([...inp.files]);
    inp.click();
  });
}

// uploads go into images/ next to the layout -> their layout-relative names
async function uploadImages(files) {
  const out = [];
  for (const f of files) {
    const name = f.name.replace(/[\\/]/g, "_");
    if (!replaceOk(name, S.doc.images.map(x => x.name))) continue;
    try {
      const r = await api("/api/upload?name=" + encodeURIComponent(name), await f.arrayBuffer(), true);
      S.doc.images = S.doc.images.filter(x => x.name !== name).concat([{ name, w: r.size[0], h: r.size[1] }]);
      out.push(name);
    } catch (e) { toast(e.message, true); }
  }
  if (out.length) S.cache.clear();
  return out;
}

const imgURL = n => "/files/" + n.split("/").map(encodeURIComponent).join("/");
const imageInfo = n => (S.doc.images || []).find(x => x.name === n) ||
                        (S.doc.images || []).find(x => String(x.name).split("/").pop() === String(n).split("/").pop());

// a filmstrip's frame count as the builder counts it (skin_assets.strip_layout); aspect = frame height / width
function stripFrames(n, frames, aspect = 1) {
  const x = imageInfo(n);
  if (frames) return +frames;
  if (!x || !x.w) return 0;
  return Math.max(1, x.h >= x.w ? Math.round(x.h / Math.max(1, x.w * aspect)) : Math.round(x.w * aspect / Math.max(1, x.h)));
}

function imagePicker(value, onpick, opts = {}) {
  const sel = el("select", {});
  if (opts.none !== null) sel.append(el("option", { value: "", textContent: opts.none || "(none)" }));
  for (const x of S.doc.images) sel.append(el("option", { value: x.name, textContent: `${x.name}  ${x.w}×${x.h}` }));
  if (value && !imageInfo(value)) sel.append(el("option", { value, textContent: value + " (missing)" }));
  sel.value = value || "";
  sel.onchange = () => onpick(sel.value);
  const up = el("button", { textContent: "Upload…", title: "Upload image files…", onclick: async () => {
    const [n] = await uploadImages(await pickFiles("image/*,.svg", false));
    if (n) onpick(n);
  } });
  let thumb = null;
  const info = value && imageInfo(value);
  if (info) {
    if (opts.frame) {
      /* a filmstrip is many frames: show the first one, not the whole strip */
      const down = info.h >= info.w;
      thumb = el("div", { className: "ui-thumb ui-strip", style: {
        backgroundImage: `url(${imgURL(value)})`,
        backgroundSize: down ? "100% auto" : "auto 100%",
        backgroundPosition: "0 0"
      } });
    } else {
      thumb = el("img", { className: "ui-thumb", src: imgURL(value), alt: "" });
    }
  }
  return el("div", { className: "ui-pick" }, thumb, sel, up);
}

// fonts go into fonts/ next to the layout (an embedded font, so any typeface works in the browser renderer)
async function uploadFonts(files) {
  const out = [];
  for (const f of files) {
    const name = "fonts/" + f.name.replace(/[\\/]/g, "_");
    if (!replaceOk(name, S.doc.fonts.map(x => x.replace(/\\/g, "/")))) continue;
    try {
      await api("/api/upload?name=" + encodeURIComponent(name), await f.arrayBuffer(), true);
      S.doc.fonts = S.doc.fonts.filter(x => x.replace(/\\/g, "/") !== name).concat([name]);
      out.push(name);
    } catch (e) { toast(e.message, true); }
  }
  if (out.length) S.cache.clear();
  return out;
}

function fontPicker(value, onpick) {
  const sel = el("select", {});
  sel.append(el("option", { value: "", textContent: "(none: use the font family)" }));
  for (const f of S.doc.fonts) {
    const n = f.replace(/\\/g, "/");
    if (!n.startsWith("html_art/")) sel.append(el("option", { value: n, textContent: n }));
  }
  if (value && ![...sel.options].some(o => o.value === value)) sel.append(el("option", { value, textContent: value + " (missing)" }));
  sel.value = value || "";
  sel.onchange = () => onpick(sel.value);
  const up = el("button", { textContent: "Upload…", title: "Upload font files…", onclick: async () => {
    const [n] = await uploadFonts(await pickFiles(".ttf,.otf,.woff,.woff2", false));
    if (n) onpick(n);
  } });
  return el("div", { className: "ui-pick" }, sel, up);
}

async function backgroundImage() {
  const [n] = await uploadImages(await pickFiles("image/*,.svg", false));
  if (!n) return;
  // a background goes first: drawn behind the frames and controls
  edit(() => { lines().splice(0, 0, { t: "w", w: { kind: "art", file: n, fit: "cover", x: PX.x, y: PX.y, w: PX.w, h: PX.h }, raw: "" }); S.sel = [0]; });
  toast("Added " + n + " as the page background (browser renderer: vst.json \"art\": \"html\")");
}

// an image placed on the page at its own shape (a logo, a panel photo), after the last line: over the frames
function placeImage(n) {
  const x = imageInfo(n) || { w: 200, h: 120 };
  const s = Math.min(1, 400 / Math.max(1, x.w), 300 / Math.max(1, x.h));
  const w = { kind: "art", file: n, x: 640 - Math.round(x.w * s / 2), y: 400 - Math.round(x.h * s / 2), w: Math.round(x.w * s), h: Math.round(x.h * s) };
  const lastW = widgetIdx().pop(), at = lastW === undefined ? lines().length : lastW + 1;
  edit(() => { lines().splice(at, 0, { t: "w", w, raw: "" }); S.sel = [at]; });
  if (S.panel !== "inspect") showPanel("inspect");
}

// ---------------------------------------------------------------- looks

const LOOK_HELP = {
  knob: { img: "turning image (drawn pointing up = the middle of the travel)", base: "still base under it (optional: a scale, a skirt)" },
  slider: { img: "thumb (as wide as a vertical slider, as tall as a horizontal one)", base: "track (optional; stretched to the slider)" },
  toggle: { img: "off image", img_on: "on image (optional: the off image brightened)" },
  button: { img: "off image (the label is drawn on top)", img_on: "on image (optional)" },
  seg: { img: "off image (each option; its name on top)", img_on: "selected image (optional)" },
  frame: { img: "panel picture (stretched to the frame; the title on top)" },
  popup: { img: "list panel picture (under the options)" },
};

function groupDefaults(g) {
  const d = {};
  for (const a of LOOK_ATTRS) { const v = headGet(g + "_" + a); if (v !== undefined) d[a] = v; }
  return d;
}

function lookMode(src) { return src.look || (src.strip ? "strip" : src.img ? "image" : ""); }

function describeLook(src) {
  const m = lookMode(src);
  return !m ? "drawn by the renderer" : m === "strip" ? "filmstrip " + src.strip : m === "image" ? "image " + src.img : m === "drawn" ? "drawn by the renderer" : "built-in " + m;
}

function setLook(ww, attrs) {
  for (const a of LOOK_ATTRS) delete ww[a];
  Object.assign(ww, attrs);
}

function renderLook(p, w, it) {
  const g = S.doc.groups[w.kind];
  if (!g) return;
  const own = LOOK_ATTRS.some(a => a in w), defs = groupDefaults(g);
  const mode = own ? lookMode(w) || "drawn" : "__default";
  p.append(el("h3", {}, "Look"));
  const strips = ["knob", "slider", "meter"].includes(g), images = g !== "meter";
  const sel = el("select", {},
    g !== "meter" || Object.keys(defs).length ? el("option", { value: "__default", textContent: "Layout default: " + describeLook(defs) }) : null,
    g !== "meter" ? el("option", { value: "drawn", textContent: "Drawn by the renderer" }) : null,
    ...(S.doc.looks[g] || []).map(n => el("option", { value: n, textContent: "Built-in: " + n })),
    images ? el("option", { value: "image", textContent: ["toggle", "button", "seg"].includes(g) ? "Images (off / on)" : ["frame", "popup"].includes(g) ? "Panel picture" : "Image" }) : null,
    strips ? el("option", { value: "strip", textContent: "Filmstrip" }) : null);
  sel.value = g === "meter" && mode !== "__default" ? "strip" : mode;
  sel.onchange = async () => {
    const v = sel.value;
    let file = "";
    if (v === "image" || v === "strip") {
      file = (v === "strip" ? S.doc.images.find(x => x.h >= 2 * x.w || x.w >= 2 * x.h) : S.doc.images[0] || null)?.name;
      if (!file) [file] = await uploadImages(await pickFiles("image/*,.svg", false));
      if (!file) return renderInspect();
    }
    edit(() => {
      const ww = W(S.sel[0]);
      if (v === "__default") setLook(ww, {});
      else if (v === "image") setLook(ww, { img: file });
      else if (v === "strip") setLook(ww, { strip: file });
      else setLook(ww, { look: v });
    });
  };
  p.append(field(g === "meter" ? "filmstrip (frames stacked down or across, lowest value first)" : "look", sel));
  if (it && it.warn) p.append(el("p", { className: "ui-note ui-err" }, it.warn));
  if (!own) {
    if (!Object.keys(defs).length) p.append(el("p", { className: "ui-note" }, `Set one here, then “Use for every ${g}” to make it the layout's default.`));
    return;
  }
  const help = LOOK_HELP[g] || {};
  const put = (a, v) => edit(() => { const ww = W(S.sel[0]); if (v) ww[a] = v; else delete ww[a]; });
  if (mode === "image") {
    p.append(field(help.img || "image", imagePicker(w.img, v => v && put("img", v), { none: null })));
    if (help.img_on) p.append(field(help.img_on, imagePicker(w.img_on, v => put("img_on", v))));
    if (help.base) p.append(field(help.base, imagePicker(w.base, v => put("base", v))));
  } else if (mode === "strip") {
    p.append(field("filmstrip", imagePicker(w.strip, v => v && put("strip", v), { none: null, frame: true })));
    const aspect = g === "knob" ? 1 : (w.h || 1) / (w.w || 1), auto = stripFrames(w.strip, null, aspect);
    const fr = el("input", { type: "number", value: w.frames ?? "", placeholder: auto ? `auto: ${auto}` : "auto" });
    bindEdit(fr, x => { const ww = W(S.sel[0]); if (x.value === "") delete ww.frames; else ww.frames = Math.max(1, Math.round(+x.value)); });
    p.append(field("frames (when the shape doesn't say)", fr));
  } else if (g === "knob" && mode !== "drawn") {
    p.append(field(help.base, imagePicker(w.base, v => put("base", v))));
  }
  const BULK_ATTRS = [...LOOK_ATTRS, "ns", "vs", "tsize", "tcolor", "tweight", "talign", "tfont",
                    "r", "w", "h", "sw", "rows", "th", "gap"];   /* size too, not position */
  const applyAll = allTabs => bulkApply(W(S.sel[0]), allTabs);
  const scopeMenu = el("div", { className: "ui-row", style: "display:none" },
    el("button", { className: "ui-primary", textContent: "This tab", onclick: () => { scopeMenu.style.display = "none"; applyAll(false); } }),
    el("button", { textContent: "All tabs", onclick: () => { scopeMenu.style.display = "none"; applyAll(true); } }),
    el("button", { textContent: "Cancel", onclick: () => { scopeMenu.style.display = "none"; } }));
  p.append(el("div", { className: "ui-row" },
    el("button", { textContent: `Use for every ${g}`, title: `Copy this look to every ${g} with the same bipolar flag, in this tab or all tabs`,
      onclick: () => { scopeMenu.style.display = "flex"; } }),
    el("button", { textContent: "Layout default", onclick: () => edit(() => setLook(W(S.sel[0]), {})) })), scopeMenu);
}

// copy one widget's appearance (or its component) to every same-kind, same-bipolar widget
function bulkApply(src, allTabs) {
  const kind = src.kind, bip = !!src.bipolar;
  const BULK_ATTRS = [...LOOK_ATTRS, "ns", "vs", "tsize", "tcolor", "tweight", "talign", "tfont",
                      "r", "w", "h", "sw", "rows", "th", "gap"];
  const t = src.type ? (S.doc.types || []).find(x => x.name === src.type) : null;
  let n = 0;
  edit(() => {
    const tabs = allTabs ? S.doc.tabs : [tabObj()];
    for (const tab of tabs) for (const it of tab.lines) {
      if (it.t !== "w" || it.w === src) continue;
      const w2 = it.w;
      if (w2.kind !== kind || !!w2.bipolar !== bip) continue;
      if (t && t.kind !== w2.kind) continue;
      if (t) {
        for (const k of Object.keys(w2)) if (!TYPE_INSTANCE_KEYS.has(k) && k !== "kind") delete w2[k];
        Object.assign(w2, clone(t.attrs), { kind: w2.kind, type: t.name });
      } else {
        for (const a of BULK_ATTRS) { if (a in src && src[a] !== "") w2[a] = src[a]; else delete w2[a]; }
      }
      n++;
    }
  });
  toast(`Applied to ${n} ${kind}${n === 1 ? "" : "s"} - ${allTabs ? "all tabs" : "this tab"}`);
}

// A picture component DECLARES its images: one row per entry, as many as the user adds. The
// parameter (and so how many rows are meaningful) lives on the instance, never here.
function renderComponentFiles(form, t) {
  const list = () => (t.attrs.files || "").split(",").map(f => f.trim()).filter(f => f !== "");
  const put = fs => { cmpAttr(t, "files", fs.join(",")); renderComponents(); };
  const files = list();
  form.append(el("h3", {}, "Images, one per option"));
  const decl = Math.min(128, parseInt(t.attrs.count, 10) || 0);
  const rows = Math.min(128, Math.max(decl, files.length, 1));
  const countInp = el("input", { type: "number", min: "1", max: "128", step: "1", value: String(rows) });
  bindEdit(countInp, x => {
    const n = Math.min(128, Math.max(1, parseInt(x.value, 10) || 1));
    cmpAttr(t, "count", String(n));
    setTimeout(renderComponents, 0);        // rows follow the declared count
  }, "change");
  form.append(field("how many images (manual count, max 128)", countInp));
  for (let n = 0; n < rows; n++) {
    const move = d => {
      const fs = list(), j = n + d;
      if (j < 0 || j >= fs.length) return;
      [fs[n], fs[j]] = [fs[j], fs[n]];
      put(fs);
    };
    S.cmpImg = S.cmpImg || {};
    const radio = el("input", { type: "radio", name: "cmp-img-" + t.name, checked: S.cmpImg[t.name] === n,
      title: files[n] ? "Preview this image above" : "No image in this slot yet",
      onchange: () => { S.cmpImg[t.name] = n; previewType(); } });
    const up = el("button", { textContent: "▲", disabled: n === 0 || !files[n],
      title: files[n] ? "Move up" : "Set an image first",
      onclick: () => move(-1) });
    const down = el("button", { textContent: "▼", disabled: n >= rows - 1 || !files[n] || !files[n + 1],
      title: files[n] ? "Move down" : "Set an image first",
      onclick: () => move(1) });
    const drop = el("button", { textContent: "✕", title: "Remove this image and decrease the count",
      onclick: () => {
        const fs = list();
        fs.splice(n, 1);
        cmpAttr(t, "count", String(Math.max(1, rows - 1)));
        put(fs);
      } });
    const pick = imagePicker(files[n], v => { const fs = list(); fs[n] = v; put(fs); });
    form.append(field("image " + (n + 1),
      el("div", { className: "ui-pick-block" }, pick, el("div", { className: "ui-pick-row" }, radio, up, down, drop))));
  }
  form.append(el("div", { className: "ui-row" },
    el("button", { textContent: "+ Add image", onclick: () => {
      const n = Math.min(128, list().length + 1);
      cmpAttr(t, "count", String(n)); put([...list(), ""].slice(0, 128));
    } })));
  form.append(el("p", { className: "ui-note" },
    "The instance's parameter says how many of these are used. Fewer images than options: the " +
    "extra options show nothing. More images than options: the extras are never shown."));
}

// A picture's images: declared on the COMPONENT when it has one (the count is the number of rows
// there), otherwise on the widget itself. The parameter always comes from the widget; a count that
// does not match its options is reported, never silently accepted.
function renderPictureFiles(p, w) {
  const comp = w.type ? (S.doc.types || []).find(t => t.name === w.type) : null;
  const owner = comp || w;
  const list = () => (owner.files || "").split(",").map(f => f.trim()).filter(f => f !== "");
  const put = fs => {
    if (comp) cmpAttr(comp, "files", fs.join(","));
    else edit(() => { const ww = W(S.sel[0]); ww.files = fs.join(","); });
    renderInspect();
  };
  const files = list();
  const pp = param(w.key), opts = pp && pp.options.length ? pp.options : [];
  p.append(el("h3", {}, comp ? `Images (declared on ${comp.name})` : "Images, one per option"));
  // always show what the parameter needs; a component that declares fewer is reported below
  const rows = Math.min(128, Math.max(files.length, opts.length, 1));
  for (let n = 0; n < rows; n++) {
    const label = opts[n] ? String(opts[n]) : "image " + (n + 1);
    if (comp) {
      const info = files[n] && imageInfo(files[n]);
      p.append(field(label, el("div", { className: "ui-pick" },
        info ? el("img", { className: "ui-thumb", src: imgURL(files[n]), alt: "" }) : null,
        el("span", { className: "ui-note" }, files[n] || "(not set)"))));
    } else {
      const move = d => {
        const fs = list(), j = n + d;
        if (j < 0 || j >= fs.length) return;
        [fs[n], fs[j]] = [fs[j], fs[n]];
        put(fs);
      };
      const up = el("button", { textContent: "▲", disabled: n === 0 || !files[n],
        title: files[n] ? "Move up" : "Set an image first", onclick: () => move(-1) });
      const down = el("button", { textContent: "▼", disabled: n >= rows - 1 || !files[n] || !files[n + 1],
        title: files[n] ? "Move down" : "Set an image first", onclick: () => move(1) });
      const drop = el("button", { textContent: "✕", title: "Remove this image (later ones move up)",
        onclick: () => { const fs = list(); fs.splice(n, 1); put(fs); } });
      const pick = imagePicker(files[n], v => { const fs = list(); while (fs.length <= n) fs.push(""); fs[n] = v; put(fs); });
      p.append(field(label, el("div", { className: "ui-pick-block" }, pick,
        el("div", { className: "ui-pick-row" }, up, down, drop))));
    }
  }
  if (!comp) p.append(el("div", { className: "ui-row" },
    el("button", { textContent: "+ Add image", onclick: () => put([...list(), ""]) })));
  else p.append(el("p", { className: "ui-note" },
    `The images are the component's: edit them in “Edit component…”. This widget supplies the parameter.`));
  const have = files.filter(Boolean).length;
  if (opts.length && have !== opts.length) p.append(el("p", { className: "ui-note ui-err" },
    `${have} images for ${opts.length} options: ` +
    (have < opts.length ? "the last " + (opts.length - have) + " option(s) show nothing."
                        : "the last " + (have - opts.length) + " image(s) are never shown.")));
}

// ---------------------------------------------------------------- assets

function previewImage(name) {
  const info = imageInfo(name) || {};
  let lb = $("#preview");
  if (!lb) {
    lb = el("div", { id: "preview", className: "ui-lightbox", onclick: () => lb.remove() });
    document.body.append(lb);
  }
  lb.innerHTML = "";
  lb.append(el("img", { src: imgURL(name), alt: "" }),
            el("div", { className: "ui-lbcap" }, `${name}  ${info.w || "?"}x${info.h || "?"}`));
}

function eyeIcon() {
  const NS = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(NS, "svg");
  svg.setAttribute("viewBox", "0 0 16 16"); svg.setAttribute("class", "ui-eyeicon"); svg.setAttribute("aria-hidden", "true");
  const add = (tag, at) => { const e = document.createElementNS(NS, tag); for (const k in at) e.setAttribute(k, at[k]); svg.append(e); };
  add("path", { d: "M1.5 8s2.5-4.5 6.5-4.5S14.5 8 14.5 8 12 12.5 8 12.5 1.5 8 1.5 8z", fill: "none", stroke: "currentColor", "stroke-width": "1.4" });
  add("circle", { cx: 8, cy: 8, r: 2.1, fill: "currentColor" });
  return svg;
}

function lockIcon(locked) {
  const NS = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(NS, "svg");
  svg.setAttribute("viewBox", "0 0 16 16"); svg.setAttribute("class", "ui-lockicon"); svg.setAttribute("aria-hidden", "true");
  const add = (tag, at) => { const e = document.createElementNS(NS, tag); for (const k in at) e.setAttribute(k, at[k]); svg.append(e); };
  add("path", { d: locked ? "M5.5 7V5.2a2.5 2.5 0 0 1 5 0V7" : "M5.5 7V5.2a2.5 2.5 0 0 1 5 0",
                fill: "none", stroke: "currentColor", "stroke-width": "1.3" });
  add("rect", { x: 4, y: 7, width: 8, height: 6, rx: 1.2, fill: "currentColor" });
  return svg;
}

function renderAssets() {
  const p = $("#p-assets");
  p.innerHTML = "";
  p.append(el("p", { className: "ui-note" }, "Images next to the layout. Uploads go into ", el("code", {}, "skin-assets/"), ". Pick one, then choose what it's for. The skin build copies what the layout uses into the skin."),
    el("div", { className: "ui-row" }, el("button", { className: "ui-primary", textContent: "Upload images…", onclick: async () => {
      const got = await uploadImages(await pickFiles("image/*,.svg", true));
      if (got.length) { S.asset = got[0]; toast(`Added ${got.length} image${got.length > 1 ? "s" : ""}`); renderAssets(); }
    } })));
  if (!S.doc.images.length) return p.append(el("p", { className: "ui-note" }, "No images yet."));
  const grid = el("div", { className: "ui-assets" });
  for (const x of S.doc.images) {
    const tall = x.h >= 2 * x.w, wide = x.w >= 2 * x.h;
    const card = el("div", { className: "ui-asset" + (S.asset === x.name ? " ui-on" : ""), title: x.name, onclick: () => { S.asset = x.name; renderAssets(); } },
      el("button", { className: "ui-eye", title: "Preview full size", onclick: e => { e.stopPropagation(); previewImage(x.name); } }, eyeIcon()),
      el("div", { className: "ui-asset-img" }, el("img", { src: imgURL(x.name), alt: "", loading: "lazy" })),
      el("div", { className: "ui-asset-name" }, x.name.split("/").pop()),
      el("small", {}, `${x.w}×${x.h}` + (tall || wide ? ` · strip ×${stripFrames(x.name)}?` : "")));
    grid.append(card);
  }
  p.append(grid);
  if (!S.asset || !imageInfo(S.asset)) return;
  const n = S.asset, box = el("div", { className: "ui-qset ui-on" }, el("div", { className: "ui-asset-name" }, n));
  const act = (label, fn) => box.append(el("button", { className: "ui-wide", style: "margin-top:4px", textContent: label, onclick: fn }));
  const one = S.sel.length === 1 ? W(S.sel[0]) : null, g = one && S.doc.groups[one.kind];
  const use = (attrs, keep = []) => edit(() => {
    const ww = W(S.sel[0]), kept = Object.fromEntries(keep.filter(a => a in ww).map(a => [a, ww[a]]));
    setLook(ww, Object.assign(kept, attrs));
  });
  if (g === "knob") {
    act("Knob: turning image", () => use({ img: n }, ["base"]));
    act("Knob: filmstrip", () => use({ strip: n }));
    act("Knob: still base", () => use({ base: n }, ["img", "look"]));
  } else if (g === "slider") {
    act("Slider: thumb", () => use({ img: n }, ["base"]));
    act("Slider: track", () => use({ base: n }, ["img", "look"]));
    act("Slider: filmstrip", () => use({ strip: n }));
  } else if (g === "meter") act("Meter: filmstrip", () => use({ strip: n }));
  else if (["toggle", "button", "seg"].includes(g)) {
    act("Off image", () => use({ img: n }, ["img_on"]));
    act("On image", () => use({ img_on: n }, ["img"]));
  } else if (g === "frame" || g === "popup") act(g === "frame" ? "Frame: panel picture" : "Popup: list panel picture", () => use({ img: n }));
  else if (one && one.kind === "picture") act("Picture: next option's image", () => edit(() => {
    const ww = W(S.sel[0]); ww.files = [...(ww.files || "").split(",").map(f => f.trim()).filter(Boolean), n].join(",");
  }));
  else if (one && one.kind === "art") act("Use for this image", () => edit(() => (W(S.sel[0]).file = n)));
  if (!one) box.append(el("p", { className: "ui-note" }, "Select a control to use it as that control's look."));
  act("Place on the page", () => placeImage(n));
  act("Page background", () => {
    edit(() => { lines().splice(0, 0, { t: "w", w: { kind: "art", file: n, fit: "cover", x: PX.x, y: PX.y, w: PX.w, h: PX.h }, raw: "" }); S.sel = [0]; });
  });
  p.append(box);
}

// ---------------------------------------------------------------- rulers and guides (shared across the layout)

const SVG_NS = "http://www.w3.org/2000/svg";
const svgEl = (tag, attrs) => {
  const n = document.createElementNS(SVG_NS, tag);
  for (const k in attrs) n.setAttribute(k, attrs[k]);
  return n;
};

function svgPoint(ev) {
  const c = $("#canvas"), p = c.createSVGPoint();
  p.x = ev.clientX; p.y = ev.clientY;
  return p.matrixTransform(c.getScreenCTM().inverse());
}

// guides are editor-only, so they live in the browser, keyed by the layout path: a reload keeps them
const guideFmt = a => Math.round(a.at) + (a.locked ? "!" : "");
let guideSent = null;

function guideLine() {
  const x = S.guides.v.map(guideFmt), y = S.guides.h.map(guideFmt);
  return "#guides" + (x.length ? " x:" + x.join(" ") : "") + (y.length ? " y:" + y.join(" ") : "");
}

function parseGuideLine(line) {
  const out = { v: [], h: [] };
  const grab = re => { const m = line.match(re); return m ? m[1].trim().split(/\s+/).filter(Boolean) : []; };
  for (const t of grab(/\bx:([^]*?)(?=\s+y:|$)/)) out.v.push({ at: Math.round(parseFloat(t)) || 0, locked: /!$/.test(t) });
  for (const t of grab(/\by:([^]*?)(?=\s+x:|$)/)) out.h.push({ at: Math.round(parseFloat(t)) || 0, locked: /!$/.test(t) });
  return out;
}

function guideStoreKey() { return "skinstudio:guides:" + ((S.doc && S.doc.path) || ""); }
function saveGuides() {
  try { localStorage.setItem(guideStoreKey(), JSON.stringify({ on: !!S.view.guides, v: S.guides.v, h: S.guides.h })); } catch (e) {}
  const line = guideLine(), head = (S.doc && S.doc.head) || [];
  const i = head.findIndex(l => l.trim().startsWith("#guides"));
  if (line === "#guides") { if (i >= 0) head.splice(i, 1); }
  else if (i >= 0) head[i] = line;
  else { let j = head.length; while (j > 0 && !head[j - 1].trim()) j--; head.splice(j, 0, line); }
  if (!S.doc || line === guideSent) return;
  guideSent = line;
  clearTimeout(saveGuides.t);
  saveGuides.t = setTimeout(() => {
    api("/api/guides", { x: S.guides.v.map(guideFmt), y: S.guides.h.map(guideFmt) }).catch(() => {});
  }, 300);
}
function loadGuides() {
  const head = (S.doc && S.doc.head) || [];
  const line = head.find(l => l.trim().startsWith("#guides"));
  if (line) {
    S.guides = parseGuideLine(line);
    S.view.guides = true;
    const cb = $("#v-guides");
    if (cb) cb.checked = true;
    guideSent = line.trim();
    return;
  }
  let g = null;
  try { g = JSON.parse(localStorage.getItem(guideStoreKey()) || "null"); } catch (e) {}
  if (!g) return;
  S.guides = { v: Array.isArray(g.v) ? g.v : [], h: Array.isArray(g.h) ? g.h : [] };
  S.view.guides = false;              // positions persist; showing the guides stays the user's choice
  const cb = $("#v-guides");
  if (cb) cb.checked = false;
}

function renderGuides() {
  const g = $("#l-guides");
  if (!g) return;
  document.body.classList.toggle("ui-guides", !!S.view.guides);
  saveGuides();   // rulers follow the guides switch
  g.replaceChildren();
  const badge = $("#g-badge");
  if (badge) badge.hidden = true;
  if (!S.view.guides) return;
  renderRulers();
  for (const axis of ["v", "h"]) {
    S.guides[axis].forEach((gd, i) => {
      const a = axis === "v" ? { x1: gd.at, y1: 86, x2: gd.at, y2: 714 }
                             : { x1: 0, y1: gd.at, x2: 1280, y2: gd.at };
      g.append(svgEl("line", Object.assign({ class: "ui-guide-hit", "data-axis": axis, "data-i": i }, a)),
               svgEl("line", Object.assign({ class: "ui-guide" + (gd.locked ? " ui-guide-locked" : "") }, a)));
    });
  }
}

function renderRulers() {
  const st = $("#stage"), cv = $("#canvas"), rh = $("#rule-h"), rv = $("#rule-v");
  if (!st || !cv || !rh || !rv || !S.view.guides) return;
  const c = cv.getBoundingClientRect(), s = st.getBoundingClientRect();
  // the stage scrolls: the rulers must ride the canvas, not the viewport
  const left = c.left - s.left + st.scrollLeft, top = c.top - s.top + st.scrollTop;
  const w = c.width, h = c.height, T = 15;
  Object.assign(rh.style, { left: left + "px", top: (top - T) + "px", width: w + "px", height: T + "px", right: "auto", bottom: "auto" });
  Object.assign(rv.style, { left: (left - T) + "px", top: top + "px", width: T + "px", height: h + "px", right: "auto", bottom: "auto" });
  let hx = "";
  for (let x = 0; x <= 1280; x += 10) {              // a tick every 10 px, a number every 100
    const px = (x / 1280 * w).toFixed(1), big = x % 100 === 0;
    hx += `<line x1="${px}" y1="${big ? 1 : 9}" x2="${px}" y2="${T}" stroke="#6b757b" stroke-width="1"/>`;
    if (big) hx += `<text x="${+px + 2}" y="8" fill="#9aa4aa" font-size="9">${x}</text>`;
  }
  rh.innerHTML = `<svg width="${w}" height="${T}">${hx}</svg>`;
  let vy = "";
  for (let y = 86; y <= 714; y += 10) {
    const py = ((y - 86) / 628 * h).toFixed(1), big = y % 100 === 0;
    vy += `<line x1="${big ? 1 : 9}" y1="${py}" x2="${T}" y2="${py}" stroke="#6b757b" stroke-width="1"/>`;
    if (big) vy += `<text x="8" y="${+py - 2}" fill="#9aa4aa" font-size="9" text-anchor="middle" ` +
                   `transform="rotate(-90 8 ${+py - 2})">${y}</text>`;
  }
  rv.innerHTML = `<svg width="${T}" height="${h}">${vy}</svg>`;
}

function guideBadge(ev, axis, at) {                 // Photoshop-style read-out beside the pointer
  const st = $("#stage");
  let b = $("#g-badge");
  if (!b) { b = el("div", { id: "g-badge", className: "ui-gbadge" }); st.append(b); }
  b.textContent = (axis === "v" ? "x = " : "y = ") + at;
  const s = st.getBoundingClientRect();
  b.style.left = (ev.clientX - s.left + 14) + "px";
  b.style.top = (ev.clientY - s.top + 14) + "px";
  b.hidden = false;
}

function guideMenu(ev, axis, i) {
  ev.preventDefault();
  const gd = S.guides[axis][i];
  if (!gd) return;
  let m = $("#guide-menu");
  if (!m) { m = el("div", { id: "guide-menu", className: "ui-gmenu" }); document.body.append(m); }
  m.replaceChildren(
    el("button", { onclick: () => { gd.locked = !gd.locked; m.hidden = true; renderGuides(); } },
       gd.locked ? "Unlock" : "Lock"),
    el("button", { onclick: () => { S.guides[axis].splice(i, 1); m.hidden = true; renderGuides(); } }, "Delete"));
  m.style.left = ev.clientX + 6 + "px";
  m.style.top = ev.clientY + 6 + "px";
  m.hidden = false;
}

function guidesMenuAll(ev) {                     // right-click on empty canvas: every guide at once
  ev.preventDefault();
  let m = $("#guide-menu");
  if (!m) { m = el("div", { id: "guide-menu", className: "ui-gmenu" }); document.body.append(m); }
  const all = [...S.guides.v, ...S.guides.h];
  const every = all.length > 0 && all.every(g => g.locked);
  const lock = el("button", {
    onclick: () => { for (const g of all) g.locked = !every; m.hidden = true; renderGuides(); },
    disabled: all.length === 0
  }, every ? "Unlock all guides" : "Lock all guides");
  const clear = el("button", {
    onclick: () => { S.guides = { v: [], h: [] }; m.hidden = true; renderGuides(); },
    disabled: all.length === 0
  }, "Clear all guides");
  m.replaceChildren(lock, clear);
  m.style.left = ev.clientX + 6 + "px";
  m.style.top = ev.clientY + 6 + "px";
  m.hidden = false;
}

let guideDrag = null;

function setupGuides() {
  $("#v-guides").onchange = e => {
    S.view.guides = e.target.checked;
    renderGuides();
  };
  $("#stage").addEventListener("scroll", renderRulers, { passive: true });
  const add = (axis, at) => {
    S.guides[axis].push({ at: Math.round(at), locked: false });
    renderGuides();
    return S.guides[axis].length - 1;
  };
  for (const [id, axis] of [["#rule-v", "v"], ["#rule-h", "h"]]) {
    $(id).addEventListener("pointerdown", ev => {
      if (!S.view.guides) return;
      const p = svgPoint(ev), at = axis === "v" ? p.x : p.y;
      guideDrag = { axis, i: add(axis, at), base: Math.round(at),
                    baseScreen: axis === "v" ? ev.clientX : ev.clientY, fine: !!ev.shiftKey };
      guideBadge(ev, axis, guideDrag.axis === "v" ? p.x : p.y);
      ev.preventDefault();
    });
  }
  $("#l-guides").addEventListener("pointerdown", ev => {
    const t = ev.target.closest(".ui-guide-hit");
    if (!t) return;
    const axis = t.dataset.axis, i = +t.dataset.i, gd = S.guides[axis][i];
    if (!gd || gd.locked) return;
    ev.preventDefault(); ev.stopPropagation();
    guideBadge(ev, axis, gd.at);        // its position on the press, before any movement
    guideDrag = { axis, i, base: gd.at, baseScreen: axis === "v" ? ev.clientX : ev.clientY, fine: !!ev.shiftKey };
  });
  $("#l-guides").addEventListener("pointermove", ev => {        // hovering a guide shows its position too
    if (guideDrag) return;
    const t = ev.target.closest(".ui-guide-hit");
    if (!t) return;
    const axis = t.dataset.axis, gd = S.guides[axis][+t.dataset.i];
    if (gd) guideBadge(ev, axis, gd.at);
  });
  $("#l-guides").addEventListener("pointerleave", () => {
    if (guideDrag) return;
    const b = $("#g-badge");
    if (b) b.hidden = true;
  });
  $("#l-guides").addEventListener("contextmenu", ev => {
    const t = ev.target.closest(".ui-guide-hit");
    if (t) guideMenu(ev, t.dataset.axis, +t.dataset.i);
  });
  $("#canvas").addEventListener("contextmenu", ev => {           // everything that is not a guide
    if (!S.view.guides || ev.target.closest(".ui-guide-hit")) return;
    guidesMenuAll(ev);
  });
  window.addEventListener("pointermove", ev => {
    if (!guideDrag) return;
    const gd = S.guides[guideDrag.axis][guideDrag.i];
    if (!gd) return;
    const v = guideDrag.axis === "v", cv = $("#canvas").getBoundingClientRect();
    const k = (v ? 1280 : 628) / (v ? cv.width : cv.height);   // layout px per screen px
    const screen = v ? ev.clientX : ev.clientY;
    if (!!ev.shiftKey !== guideDrag.fine) {                    // Shift pressed/released mid-drag: rebase, never jump
      guideDrag.fine = !!ev.shiftKey;
      guideDrag.base = gd.at;
      guideDrag.baseScreen = screen;
    }
    gd.at = Math.round(guideDrag.base + (screen - guideDrag.baseScreen) * k / (guideDrag.fine ? 5 : 1));
    renderGuides();
    guideBadge(ev, guideDrag.axis, gd.at);
  });
  window.addEventListener("pointerup", ev => {
    if (!guideDrag) return;
    const r = (guideDrag.axis === "v" ? $("#rule-v") : $("#rule-h")).getBoundingClientRect();
    const onRuler = guideDrag.axis === "v" ? ev.clientX <= r.right + 2 : ev.clientY <= r.bottom + 2;
    if (onRuler) S.guides[guideDrag.axis].splice(guideDrag.i, 1);   // dragged back onto its ruler
    guideDrag = null;
    renderGuides();
    const b = $("#g-badge");
    if (b) b.hidden = true;
  });
  window.addEventListener("pointerdown", ev => {
    const m = $("#guide-menu");
    if (m && !m.hidden && !m.contains(ev.target)) m.hidden = true;
  }, true);
}

function fit() {
  const z = $("#zoom").value, c = $("#canvas"), st = $("#stage");
  const w = z === "fit" ? Math.max(320, Math.min(st.clientWidth - 32, (st.clientHeight - 32) * 1280 / 628)) : 1280 * +z;
  c.setAttribute("width", Math.round(w));
  c.setAttribute("height", Math.round(w * 628 / 1280));
  renderRulers();
}

// ---------------------------------------------------------------- start screen: choose or create a layout

function startScreen(info) {
  S.start = { dir: info.dir, params: null, info };
  $("#start").hidden = false;
  browseTo(info.dir);
}

async function browseTo(dir) {
  let r;
  try { r = await api("/api/browse", { dir }); } catch (e) { return toast(e.message, true); }
  S.start.dir = r.dir;
  S.start.listing = r;
  drawStart();
}

function drawStart() {
  const st = S.start, info = st.info, r = st.listing, sep = info.sep || "/";
  const box = $("#start");
  box.innerHTML = "";
  const card = el("div", { className: "ui-start-card" });
  card.append(el("h1", {}, "Open a skin layout"),
    el("p", { className: "ui-note" }, "Pick a layout (.conf) or a port's vst.json, which opens its layout with its parameters. Or start a new layout in any folder."));
  if (info.recent && info.recent.length) {
    const rec = el("div", { className: "ui-recent" });
    for (const x of info.recent) {
      rec.append(el("button", { onclick: () => openLayout({ path: x.layout, params: x.params }) },
        x.layout.split(sep).slice(-2).join(sep), " ", el("small", {}, x.layout)));
    }
    card.append(el("h2", {}, "Recent"), rec);
  }
  card.append(el("h2", {}, "Browse"));
  const path = el("input", { type: "text", value: r.dir, spellcheck: false });
  path.addEventListener("keydown", e => { if (e.key === "Enter") browseTo(path.value); });
  card.append(el("div", { className: "ui-path" },
    el("button", { textContent: "↑ Up", disabled: !r.parent, onclick: () => browseTo(r.parent) }), path,
    el("button", { textContent: "Go", onclick: () => browseTo(path.value) }),
    el("button", { textContent: "Home", onclick: () => browseTo(info.home) }),
    el("button", { textContent: "Ports", title: "The folder this repo is in (ports usually sit next to it)", onclick: () => browseTo(info.repo.split(sep).slice(0, -1).join(sep) || sep) })));
  const ul = el("ul", { className: "ui-entries" });
  const join = n => r.dir.replace(/[\\/]$/, "") + sep + n;
  for (const d of r.dirs) ul.append(el("li", { className: "ui-entry", onclick: () => browseTo(join(d)) }, el("span", { className: "ui-ico" }, "▸"), el("span", { className: "ui-name" }, d)));
  for (const f of r.files) {
    const full = join(f.name);
    const tag = { port: ["port", "open port"], layout: ["layout", "open"], params: ["", "use as parameters"] }[f.kind];
    const li = el("li", { className: "ui-entry" + (st.params === full ? " ui-chosen" : "") },
      el("span", { className: "ui-ico" }, f.kind === "params" ? "{}" : "▤"), el("span", { className: "ui-name" }, f.name),
      el("span", { className: "ui-tag ui-" + tag[0] }, tag[1]));
    li.onclick = () => {
      if (f.kind === "params") { st.params = st.params === full ? null : full; drawStart(); }
      else openLayout({ path: full, params: f.kind === "layout" ? st.params : null });
    };
    ul.append(li);
  }
  if (!r.dirs.length && !r.files.length) ul.append(el("li", { className: "ui-entry" }, el("span", { className: "ui-note" }, "Nothing to open here.")));
  card.append(ul);
  card.append(el("p", { className: "ui-note" }, "Parameters: ", st.params ? el("code", {}, st.params) : "found for you (from the port's vst.json, or a params.json next to the layout). Click a .json file to choose one.",
    st.params ? el("button", { textContent: "clear", title: "Forget this parameters file", style: "margin-left:6px;padding:0 6px", onclick: () => { st.params = null; drawStart(); } }) : null));
  // new layout
  card.append(el("h2", {}, "New layout in this folder"));
  const name = el("input", { type: "text", value: r.files.some(f => f.name === "layout.conf") ? "layout2.conf" : "layout.conf" });
  const hasParams = st.params || r.files.some(f => f.kind === "params");
  card.append(el("div", { className: "ui-newrow" }, name,
    el("button", { textContent: "Create empty", onclick: () => openLayout({ path: join(name.value.trim()), params: st.params, create: "empty" }) }),
    el("button", { className: "ui-primary", textContent: "Create from parameters", disabled: !hasParams,
      title: "studio.py auto: sections become frames, 8 slots per row (a Q-Link bank)",
      onclick: () => openLayout({ path: join(name.value.trim()), params: st.params || join((r.files.find(f => f.name === "params.json") || r.files.find(f => f.kind === "params")).name), create: "auto" }) })));
  if (S.doc) card.append(el("div", { className: "ui-row", style: "margin-top:18px" }, el("button", { textContent: "Cancel", onclick: () => ($("#start").hidden = true) })));
  box.append(card);
}

async function openLayout(req) {
  let d;
  try { d = await api("/api/open", req); } catch (e) { toast(e.message, true); return; }
  load(d);
  $("#migrate-btn").hidden = d.version !== 1;      // a v1 layout must offer migration, however it was opened
  if (d.version === 1) openMigrate();
}

async function openScreen() {
  if (S.dirty && !confirm("Leave this layout without saving?")) return;
  try { startScreen(await api("/api/start", {})); } catch (e) { toast(e.message, true); }
}

async function quit() {
  if ((S.dirty || (S.css.text !== null && S.css.text !== S.css.saved)) && !confirm("Quit without saving?")) return;
  S.dirty = false;
  S.css.text = S.css.saved;
  try { await api("/api/quit", {}); } catch { /* already gone */ }
  document.body.innerHTML = '<div class="ui-bye"><h1>Skin Studio stopped</h1><p>You can close this tab. Double-click the launcher to start it again.</p></div>';
}

// ---------------------------------------------------------------- load / start

function load(d) {
  Object.assign(S, { doc: d, tab: 0, sel: [], undo: [], redo: [], items: [], themeKey: "", mode: {}, qset: 0, pick: -1, asset: null,
                     css: { name: "", text: null, saved: null } });
  S.cache.clear();
  $$("[data-artcss]").forEach(e => e.remove());
  markLoaded();
  $("#file").textContent = d.name;
  expandTypes(d);
  $("#file").title = d.path + (d.params_path ? "\nparameters: " + d.params_path : "\nno parameter file");
  document.title = "Skin Studio — " + d.name;
  $("#defs").innerHTML = d.defs;
  $("#start").hidden = true;
  setDirty(false);
  fit();
  loadGuides();
  fillCompPick();
  showPanel(S.panel);
  refresh();
  if (d.note) toast(d.note);
}

async function main() {
  setupGuides();
  const lockAll = $("#layers-lock");           // a stale page without it must not stop the editor
  if (lockAll) lockAll.onclick = () => edit(() => {
    const t = lockTargets(), all = t.every(w => w.locked);
    for (const w of t) { if (all) delete w.locked; else w.locked = 1; }
  });
  const pal = $("#palette");
  for (const [k, label] of PALETTE) pal.append(el("button", { textContent: label, title: "Add a " + k, onclick: () => addWidget(k) }));
  $("#import-art").onclick = backgroundImage;
  $("#place-img").onclick = async () => { const [n] = await uploadImages(await pickFiles("image/*,.svg", false)); if (n) placeImage(n); };
  $("#undo").onclick = undo;
  $("#redo").onclick = redo;
  $("#save").onclick = save;
  $("#open").onclick = openScreen;
  $("#components-btn").onclick = () => openComponents();
  $("#migrate-btn").onclick = () => openMigrate();
  $("#comp-add").onclick = () => addComponentInstance($("#comp-pick").value);
  $("#comp-edit").onclick = () => openComponents($("#comp-pick").value);
  $("#quit").onclick = quit;
  $("#dup").onclick = duplicate;
  $("#del").onclick = remove;
  $("#layer-up").onclick = () => reorder(-1);
  $("#layer-down").onclick = () => reorder(1);
  for (const k of Object.keys(S.view)) $("#v-" + k).onchange = e => { S.view[k] = e.target.checked; refresh({ keepPanel: true }); };
  $("#zoom").onchange = fit;
  $$("#paneltabs button").forEach(b => (b.onclick = () => showPanel(b.dataset.p)));
  window.addEventListener("resize", fit);
  window.addEventListener("beforeunload", e => { if (S.dirty || (S.css.text !== null && S.css.text !== S.css.saved)) { e.preventDefault(); e.returnValue = ""; } });
  setupCanvas();
  setupKeys();
  fit();
  setDirty(false);
  let d;
  try { d = await api("/api/doc"); } catch (e) { toast("Can't reach Skin Studio: " + e.message, true); return; }
  if (d.open) { startScreen(d); return; }
  load(d);
  $("#migrate-btn").hidden = d.version !== 1;
  if (d.version === 1) openMigrate();
}

main();

// ---------------------------------------------------------------- migration (old layout -> components)
// A layout without the #versionv2 marker predates components: offer to scan it, show what will be
// created and which instances will reference it, then write a backup + types.conf + the new layout.

async function openMigrate() {
  let plan = [];
  try { plan = (await api("/api/migrate", { apply: false })).plan; } catch (e) { return; }
  if (!plan.length) { toast("Nothing to migrate (no filmstrip knobs left)", true); return; }
  const total = plan.reduce((n, p) => n + p.count, 0);
  const byKind = new Map();
  for (const p of plan) {
    if (!byKind.has(p.kind)) byKind.set(p.kind, []);
    byKind.get(p.kind).push(p);
  }
  const body = el("tbody");
  for (const [kind, list] of byKind) {
    const n = list.reduce((a, p) => a + p.count, 0);
    body.append(el("tr", { className: "ui-migrate-kind" },
      el("td", { colSpan: 5 }, `${kind} — ${list.length} component${list.length === 1 ? "" : "s"}, ${n} instance${n === 1 ? "" : "s"}`)));
    for (const p of list) {
      const def = Object.entries(p.attrs).map(([k, v]) => `${k}=${v}`).join(" ");
      const uses = p.uses || [];
      // group by tab: "Dexed+ DB: db_key_1, db_key_2" instead of repeating the tab each time
      const tabGroups = [];
      for (const u of uses) {
        const i = u.indexOf(":");
        const t = i < 0 ? "" : u.slice(0, i), n = i < 0 ? u : u.slice(i + 1);
        const last = tabGroups[tabGroups.length - 1];
        if (last && last[0] === t) last[1].push(n); else tabGroups.push([t, [n]]);
      }
      const LIMIT = 8;
      const cell = el("td", { className: "ui-migrate-uses" });
      let open = false;
      const render = () => {
        cell.replaceChildren();
        let left = open ? Infinity : LIMIT;
        const parts = [];
        for (const [t, names] of tabGroups) {
          if (left <= 0) break;
          const take = names.slice(0, left);
          left -= take.length;
          parts.push(`[${t}] ${take.join(", ")}${take.length < names.length ? `, +${names.length - take.length} more` : ""}`);
        }
        cell.append(parts.join("   ·   "));
        if (uses.length > LIMIT) {
          const b = el("button", { className: "ui-migrate-more", onclick: () => { open = !open; render(); } },
                       open ? "show fewer" : `show all ${uses.length}`);
          cell.append(" ", b);
        }
      };
      render();
      body.append(el("tr", {},
        el("td", { className: "ui-migrate-name" }, p.name),
        el("td", { className: "ui-migrate-n" }, p.count + "×"),
        el("td", { className: "ui-migrate-def" }, def),
        el("td", { className: "ui-migrate-focus" }, (() => {
          const cb = el("input", { type: "checkbox", checked: p.focus !== false });
          cb.onchange = () => { p.focus = cb.checked; };
          return cb;
        })()),
        cell));
    }
  }
  S.migratePlan = plan;
  const box = el("div", { className: "ui-migrate" });
  const card = el("div", { className: "ui-migrate-card" },
    el("h2", {}, "Migrate this layout to components"),
    el("p", {}, `This layout predates components. ${plan.length} component${plan.length === 1 ? "" : "s"} ` +
                 `would be created for ${total} controls across ${byKind.size} kinds; instances keep their ` +
                 `position, parameter, label and range.`),
    el("table", { className: "ui-migrate-t" },
      el("thead", {}, el("tr", {}, el("th", {}, "component"), el("th", {}, "count"), el("th", {}, "definition"),
                            el("th", {}, "focus"), el("th", {}, "parameters using it"))), body),
    el("p", { className: "ui-note" }, "The current layout is backed up as layout-premigration-<timestamp>.json before anything is written."),
    el("div", { className: "ui-row" },
      el("button", { className: "ui-primary", onclick: async () => {
        try {
          const r = await api("/api/migrate", { apply: true, plan: S.migratePlan });
          box.remove();
          S.cache.clear();
          load(r.doc);
          toast("Migrated - backup: " + r.backup.split("/").pop());
        } catch (e) { toast(e.message, true); }
      } }, "Migrate"),
      el("button", { onclick: quit }, "Quit Skin Studio")));
  box.append(card);
  document.body.append(box);
}

// ---------------------------------------------------------------- components (reusable types)
// A component is a named control definition (kind + appearance) in types.conf; a page only writes
// "knob type=LargeUnipolar cx=.. key=..". The server resolves them for the device; the editor
// expands them here so the canvas shows the real thing.

const TEXT_INSTANCE_KEYS = new Set(["label", "key", "title", "options", "files", "prev", "next", "get",
                                    "active", "prefix", "group", "tsize", "tcolor"]);
const TYPE_INSTANCE_KEYS = new Set(["kind", "type", "cx", "cy", "x", "y", "key", "label", "when", "banks",
                                    "next", "prev", "get", "options", "groups", "locked", "raw",
                                    "on", "w", "h", "sw", "rows", "cols", "th", "gap", "title", "files",
                                    "prefix", "active", "min", "max", "pct"]);
const TYPE_FIELDS = {
  // every kind lists what the generator reads for it: art/images, colours, text style, focus extras.
  knob: [["strip", "filmstrip image", "file"], ["r", "radius (px)", "n"],
         ["bipolar", "bipolar", "on"],
         ["nolabel", "no name caption (the skin draws its own)", "on"],
         ["frames", "frames", "f"], ["ns", "name size", "f"], ["vs", "value size", "f"],
         ["ink", "value ink", "color"], ["ink_dim", "name ink", "color"],
         ["lay", "label", "radio:,top,side"], ["bw", "box width", "n"], ["bh", "box height", "n"],
         ["look", "renderer look", "look"]],
  button: [["img", "image", "file"], ["img_on", "pressed image", "file"], ["color", "colour", "color"]],
  toggle: [["img", "image", "file"], ["img_on", "pressed image", "file"], ["look", "renderer look", "look"],
           ["nolabel", "no name caption (the skin draws its own)", "on"],
           ["ns", "caption size (px)", "f"], ["ink", "caption colour", "color"]],
  readout: [["box", "background", "radio:1,0"], ["style", "text style", "radio:,dotmatrix"],
            ["tcolor", "text colour", "tcolor"], ["tsize", "text size (px)", "f"],
            ["tweight", "text weight", "sel:,400,600,700"], ["tfont", "font", "radio:Titillium Web,Roboto"],
            ["talign", "text align", "sel:,left,center,right"]],
  stepper: [["style", "text style", "radio:,dotmatrix"], ["tcolor", "text colour", "tcolor"],
            ["tsize", "text size (px)", "f"], ["tweight", "text weight", "sel:,400,600,700"]],
  list: [["img", "image", "file"], ["img_on", "pressed image", "file"], ["order", "order", "radio:rows,cols"],
         ["tcolor", "row text colour", "tcolor"], ["tsize", "row text size (px)", "f"],
         ["tweight", "row text weight", "sel:,400,600,700"], ["tfont", "row font", "radio:Titillium Web,Roboto"],
         ["talign", "row text align", "sel:,left,center,right"],
         ["tx", "text x", "n"], ["ty", "text y", "n"], ["ttw", "text width", "n"], ["tth", "text height", "n"],
         ["tpad", "text padding", "n"]],
  // a segment's only art is its selected/unselected picture, shared by every option
  // (the option's name is drawn on top). Per-value art belongs to a knob filmstrip,
  // whose frames are the parameter's values.
  enum_h: [["img", "segment picture (every option; the name goes on top)", "file"],
           ["img_on", "selected segment picture (optional)", "file"]],
  enum_v: [["img", "segment picture (every option; the name goes on top)", "file"],
           ["img_on", "selected segment picture (optional)", "file"]],
  menu: [["field", "field", "sel:,none,left,right"]],
  popup: [["img", "list panel picture", "file"], ["field", "field", "sel:,none,left,right"],
          ["tcolor", "text colour", "tcolor"], ["tsize", "text size (px)", "f"]],
  meter: [["strip", "filmstrip image", "file"], ["base", "base image", "file"],
          ["peak", "peak image", "file"], ["rms", "rms image", "file"],
          ["direction", "direction", "sel:,up,down,left,right"], ["invert", "invert", "on"]],
  slider_v: [["strip", "filmstrip image", "file"], ["img", "image", "file"], ["base", "base image", "file"],
             ["nolabel", "no name caption (the skin draws its own)", "on"],
             ["frames", "frames", "f"], ["invert", "invert", "on"]],
  slider_h: [["strip", "filmstrip image", "file"], ["img", "image", "file"], ["base", "base image", "file"],
             ["nolabel", "no name caption (the skin draws its own)", "on"],
             ["frames", "frames", "f"], ["invert", "invert", "on"]],
  frame: [["img", "image", "file"]],
  picture: [["files", "images (one per option)", "files"],
            ["w", "width", "n"], ["h", "height", "n"],
            ["fit", "scale (1:1 keeps the file's own pixels)", "radio:contain,cover,stretch,none"]],
  art: [["file", "image", "file"], ["w", "width", "n"], ["h", "height", "n"],
        ["fit", "scale (1:1 keeps the file's own pixels)", "radio:contain,cover,stretch,none"]],
  text: [["size", "size", "f"], ["color", "colour", "tcolor"], ["font", "font family", "s"],
         ["fontfile", "font file", "file"], ["weight", "weight", "sel:,400,600,700"],
         ["align", "align", "sel:,left,center,right"], ["spacing", "spacing", "f"],
         ["case", "case", "radio:,upper"], ["opacity", "opacity", "f"], ["italic", "italic", "on"]],
  env: [["img", "image", "file"], ["look", "renderer look", "look"]],
};

function expandTypes(d) {
  const by = {};
  for (const t of d.types || []) by[t.name] = t;
  for (const tab of d.tabs || []) {
    for (const it of tab.lines) {
      if (it.t === "w" && it.w.type && by[it.w.type]) it.w = Object.assign({}, clone(by[it.w.type].attrs), it.w);
    }
  }
  return d;
}

function usedBy(name) {
  const out = [];
  for (const tab of S.doc.tabs || []) for (const it of tab.lines || []) {
    if (it.t !== "w" || it.w.type !== name) continue;
    out.push({ tab: tab.name, key: it.w.key || it.w.label || it.w.kind, kind: it.w.kind });
  }
  return out;
}

function usedCount(name) {
  return typeKeys(name).length;
}

function typeKeys(name) {              // the parameter keys that use this component
  const out = [];
  for (const tab of S.doc.tabs) {
    for (const it of tab.lines) {
      if (it.t === "w" && it.w.type === name) out.push(it.w.key || it.w.label || it.w.kind || "?");
    }
  }
  return out;
}

function compLabel(t) {                 // what this component actually is, without opening it
  const keys = typeKeys(t.name);
  if (!keys.length) return `${t.name} · unused`;
  const shown = keys.slice(0, 3).join(", ");
  return `${t.name} · ${keys.length}× · ${shown}${keys.length > 3 ? ", …" : ""}`;
}

function fillCompPick() {
  const sel = $("#comp-pick");
  if (!sel) return;
  const types = (S.doc && S.doc.types) || [];
  const had = sel.value;
  sel.replaceChildren();
  const add3 = $("#comp-add"), edit3 = $("#comp-edit");
  if (!types.length) {
    sel.append(el("option", { value: "" }, "(no components yet)"));
    sel.disabled = true;
    if (add3) add3.disabled = true;
    if (edit3) edit3.disabled = true;
    return;
  }
  sel.disabled = false;
  if (add3) add3.disabled = false;
  if (edit3) edit3.disabled = false;
  const by = {};
  for (const t of types) (by[t.kind] || (by[t.kind] = [])).push(t);
  for (const kind of Object.keys(by)) {
    const og = el("optgroup", { label: kind });
    for (const t of by[kind]) og.append(el("option", { value: t.name, title: compLabel(t) }, compLabel(t)));
    sel.append(og);
  }
  if (had && types.some(t => t.name === had)) sel.value = had;
}

function previewKey(kind) {
  const ps = params();
  const p = ps.find(p => p.hint === kind) ||
    (kind.startsWith("enum") ? ps.find(p => p.options.length) : ps.find(p => !p.options.length)) || ps[0];
  return p ? p.key : "";
}

function typeWidget(t, instance) {
  const w = Object.assign({}, t.attrs, { kind: t.kind, type: t.name });
  for (const [k, v] of Object.entries(TEMPLATE[t.kind] || {})) {   // instance-level defaults for the preview
    if (TYPE_INSTANCE_KEYS.has(k) && w[k] === undefined) w[k] = v;
  }
  if (t.kind === "frame" && !w.title) w.title = "FRAME";
  for (const k of ["r", "w", "h", "frames", "ns", "vs", "sw", "rows", "cols", "th", "gap", "on", "bipolar", "box"]) {
    if (w[k] !== undefined) w[k] = parseInt(w[k], 10);
  }
  if (w.strip) {
    const si = stripInfo(w.strip);
    if (si && si.frame) { w.r = si.r; w.frames = si.frames; }
  }
  if (!["frame", "text", "art", "meter"].includes(t.kind)) {   // these have no parameter
    const k = previewKey(t.kind);
    if (k) w.key = k;
  }
  // no invented label: the caption is instance data (the renderer falls back to the parameter name)
  if (BOXED.includes(t.kind)) { w.x = PX.x + 40; w.y = PX.y + 40; }
  else { w.cx = PX.x + Math.round(PX.w / 2); w.cy = PX.y + Math.round(PX.h / 2); }
  sizeFromComponent(t, w);   // a new instance is never an empty box: the image's own pixels are the default size
  return w;
}

async function renderOne(w) {
  const r = await api("/api/render", { head: S.doc.head, widgets: [w] });
  return r.items[0];
}

function placementBox(w, t) {
  // the box the generator places (knob: max(130, 2r+10) wide; height = knob + name + value rows)
  if (t.kind !== "knob" || !w.r) return it_box_of(w);
  const r = parseInt(w.r, 10), s = 2 * r + 10, cw = Math.max(130, s);
  const nn = ("label" in w && !w.label) || w.ns === 0;
  const name_h = nn ? 0 : (w.ns !== undefined ? Math.round(parseFloat(w.ns) * 1.2) : 20);
  const name_y = s / 2 + r + 2, value_h = Math.max(26, w.vs ? parseFloat(w.vs) * 1.2 : 26);
  const ch = name_y + name_h + (name_h ? 2 : 0) + value_h + 6;
  return [w.cx - cw / 2, w.cy - s / 2, cw, ch];
}
function it_box_of(w) {
  return [w.cx - (w.r ? 2 * w.r + 10 : 60) / 2, w.cy - (w.r ? 2 * w.r + 10 : 60) / 2,
          w.r ? 2 * w.r + 10 : 120, w.r ? 2 * w.r + 10 : 120];
}

function previewSvg(it, t, onesize) {
  const b = it.box || [0, 86, 1280, 628];
  // a fixed window (not the widget box): device live text keeps its real size, so label/value
  // proportions are judged as they are on the device
  const vw = Math.max(240, b[2] + 160), vh = Math.max(180, b[3] + 120);
  const vx = b[0] + b[2] / 2 - vw / 2, vy = b[1] + b[3] / 2 - vh / 2;
  const svg = document.createElementNS(SVGNS, "svg");
  svg.setAttribute("viewBox", [vx, vy, vw, vh].join(" "));
  svg.setAttribute("preserveAspectRatio", "xMidYMid meet");
  if (onesize) { svg.setAttribute("width", vw); svg.setAttribute("height", vh); }
  svg.setAttribute("style", $("#canvas").getAttribute("style") || "");
  if ($("#canvas").classList.contains("td3")) svg.classList.add("td3");
  svg.innerHTML = (it.svg || "") + (it.alts || []).join("") + (it.live || "");
  if (t && !["0", "no", "off", "false"].includes(String(t.attrs.focus ?? "1"))) {
    const col = t.attrs.focus_colour || "AA000000";
    const css = col.length === 8 ? "#" + col.slice(2) + col.slice(0, 2) : "#" + col;
    const r = document.createElementNS(SVGNS, "rect");
    r.setAttribute("x", b[0]); r.setAttribute("y", b[1]);
    r.setAttribute("width", b[2]); r.setAttribute("height", b[3]);
    r.setAttribute("fill", "none");
    r.setAttribute("stroke", css);
    r.setAttribute("stroke-width", Math.max(1, parseFloat(t.attrs.focus_width || 2)));
    r.setAttribute("stroke-dasharray", "6 4");
    r.setAttribute("opacity", "0.9");
    svg.append(r);
  }
  return svg;
}

async function showCompPeek() {
  const box = $("#comp-peek");
  const t = ((S.typesEdit || []).find(x => x.name === $("#comp-pick").value)) ||
            ((S.doc.types || []).find(x => x.name === $("#comp-pick").value));
  if (!box || !t) { if (box) box.hidden = true; return; }
  const seq = ++S.cmpSeq;
  try {
    const it = await renderOne(typeWidget(t, true));
    if (seq !== S.cmpSeq) return;
    if (it.error) { box.textContent = it.error; box.hidden = false; return; }
    box.replaceChildren(previewSvg(it, t));
    box.hidden = false;
  } catch (e) { box.hidden = true; }
}

function addComponentInstance(name) {
  const t = (S.doc.types || []).find(x => x.name === name);
  if (!t) { toast("Pick a component first (define one in Components)", true); return; }
  const w = typeWidget(t, true);
  // an instance always carries its local data: seed the kind's defaults so nothing is empty
  for (const [k, v] of Object.entries(TEMPLATE[t.kind] || {})) {
    if (TYPE_INSTANCE_KEYS.has(k) && w[k] === undefined) w[k] = v;
  }
  if (t.kind === "frame" && !w.title) w.title = "FRAME";
  let p = null;
  if (["frame", "text", "art", "meter"].includes(t.kind)) {
    delete w.key;
  } else {
    const used = usedKeys();
    const free = params().filter(x => !used.has(x.key) && !x.key.endsWith("__open"));
    p = autoKey(t.kind, free);
    if (p) w.key = p.key;
  }
  if (!["list", "picture", "art", "frame", "meter"].includes(t.kind)) {
    delete w.label;
    if (p) w.label = shortLabel(p.name, t.kind === "button" ? 7 : 12);
  }
  let at = lines().length;
  const lastW = widgetIdx().pop();
  if (lastW !== undefined) at = lastW + 1;
  edit(() => { lines().splice(at, 0, { t: "w", w, raw: "" }); S.sel = [at]; });
  if (S.panel !== "inspect") showPanel("inspect");
}

// Group widgets by identical appearance: one component per group, every instance keeps position/key/label.
function migrateLayout() {
  const originals = new Map();
  const groups = new Map();
  const taken = new Set((S.typesEdit || []).map(t => t.name));
  const title = (kind, a) => {
    const stem = v => (v ? String(v).split("/").pop().replace(/\.[^.]+$/, "") : "");
    const bits = [kind];
    if (a.r !== undefined) bits.push(String(a.r));
    else if (a.w !== undefined) bits.push(a.w + "x" + (a.h ?? ""));
    if (a.bipolar) bits.push("bipolar");
    if (a.style) bits.push(String(a.style));
    const art = stem(a.strip || a.img || a.img_on);
    if (art) bits.push(art);
    return bits.join("-");
  };
  // plan first: never touch the layout until the whole plan is built
  for (const tab of S.doc.tabs) for (const it of tab.lines) {
    if (it.t !== "w") continue;
    const w = it.w;
    const attrs = {};
    for (const k of Object.keys(w)) if (!TYPE_INSTANCE_KEYS.has(k)) attrs[k] = w[k];
    const sig = w.kind + "|" + Object.keys(attrs).sort().map(k => k + "=" + String(attrs[k])).join("&");
    let g = groups.get(sig);
    if (!g) { g = { kind: w.kind, attrs, widgets: [] }; groups.set(sig, g); }
    g.widgets.push(w);
  }
  let dup = 0;
  for (const g of groups.values()) {
    const base = title(g.kind, g.attrs);
    let name = base, i = 2;
    while (taken.has(name)) name = base + "-" + i++;
    taken.add(name);
    g.name = name;
    dup += g.widgets.length - 1;
  }
  return { groups: [...groups.values()], dup };
}

function applyMigration(plan) {
  const before = S.doc.tabs.flatMap(t => t.lines.filter(it => it.t === "w").map(it => JSON.stringify(it.w)));
  S.typesEdit = S.typesEdit || clone(S.doc.types || []);
  for (const g of plan.groups) S.typesEdit.push({ name: g.name, kind: g.kind, attrs: clone(g.attrs) });
  edit(() => {
    for (const g of plan.groups) for (const w of g.widgets) {
      for (const k of Object.keys(w)) if (!TYPE_INSTANCE_KEYS.has(k)) delete w[k];
      w.type = g.name;
    }
  });
  // lossless check: expanding the migrated widgets must give back exactly the original attributes
  const byName = {};
  for (const g of plan.groups) byName[g.name] = g.attrs;
  const after = S.doc.tabs.flatMap(t => t.lines.filter(it => it.t === "w").map(it => {
    const w = it.w, merged = Object.assign({}, byName[w.type] || {}, w);
    delete merged.type;
    return JSON.stringify(merged);
  }));
  const ok = before.length === after.length && before.every((b, i) => b === after[i]);
  if (!ok) {
    undo();
    S.typesEdit = S.typesEdit.filter(t => !plan.groups.some(g => g.name === t.name));
    toast("Migration check failed - nothing written", true);
    return false;
  }
  toast(`${plan.groups.length} components for ${plan.groups.reduce((n, g) => n + g.widgets.length, 0)} widgets (${plan.dup} shared) - Save components, then Save layout`);
  return true;
}

function uniqueName(base) {
  const taken = new Set((S.typesEdit || []).map(t => t.name));
  if (!taken.has(base)) return base;
  let i = 2;
  while (taken.has(`${base}-${i}`)) i++;
  return `${base}-${i}`;
}

function openComponents(name) {
  if (!S.typesEdit) S.typesEdit = clone(S.doc.types || []);
  if (!S.typesOrig) S.typesOrig = clone(S.doc.types || []);
  if (!S.typeRenames) S.typeRenames = {};
  const i = name ? S.typesEdit.findIndex(t => t.name === name) : -1;
  if (i >= 0) S.typeSel = i;
  else if (S.typeSel >= S.typesEdit.length) S.typeSel = Math.max(0, S.typesEdit.length - 1);
  S.cmpNew = false;
  $("#components").hidden = false;
  renderComponents();
}

function closeComponents() {
  commitFields();
  $("#components").hidden = true;
  fillCompPick();
}

async function convertToComponent(i) {
  // turn one loose control into a reusable component: its own attributes become the definition
  const w = W(i);
  if (!w || w.type) return;
  const taken = new Set([...(S.typesEdit || []), ...(S.doc.types || [])].map(t => t.name));
  let n = 1, name;
  do { name = w.kind + "Type" + n++; } while (taken.has(name));
  const attrs = {};
  for (const [k] of TYPE_FIELDS[w.kind] || []) {
    if (w[k] !== undefined && w[k] !== "") attrs[k] = String(w[k]);
  }
  for (const k of ["focus", "focus_colour", "focus_width"]) {
    if (w[k] !== undefined) attrs[k] = String(w[k]);
  }
  if (!S.typesEdit) S.typesEdit = clone(S.doc.types || []);
  S.typesEdit.push({ name, kind: w.kind, attrs });
  await saveComponents();                    // components.conf is written in one validated step
  S.sel = [i];                               // saving reloads the document and clears the selection
  const ww = W(i);
  if (ww && !ww.type) edit(() => { ww.type = name; });   // the instance keeps its own geometry and key
  toast(`Created component ${name}`);
}

function commitFields() {
  // a click on Save/Close blurs the field first, but that change handler re-renders this panel and
  // can swallow the click: read the focused field out explicitly before acting on the panel state
  const a = document.activeElement;
  if (a && (a.tagName === "INPUT" || a.tagName === "SELECT" || a.tagName === "TEXTAREA") && $("#components")?.contains(a)) {
    a.dispatchEvent(new Event("change", { bubbles: true }));
  }
}

async function saveComponents() {
  commitFields();
  // a field equal to its default is not an edit: leave it out so the generator keeps using its own
  for (const t of S.typesEdit) {
    for (const k of Object.keys(t.attrs)) {
      const d = typeDefault(t, k);
      if (d !== "" && String(t.attrs[k]) === String(d)) delete t.attrs[k];
    }
  }
  const names = new Set();
  for (const t of S.typesEdit) {
    if (!t.name || /\s/.test(t.name)) return toast("Every component needs a name without spaces", true);
    if (names.has(t.name)) return toast(`Duplicate component name: ${t.name}`, true);
    names.add(t.name);
  }
  const renames = S.typeRenames || {};
  const n = Object.keys(renames).length;
  // A rename rewrites every instance in layout.conf, so the two files must be written together. With
  // unsaved canvas edits that means saving the layout first -- ask, never silently overwrite or drop them.
  if (n && S.dirty) {
    if (!confirm(`Renaming ${n === 1 ? "this component" : "these components"} rewrites every instance in layout.conf.\n\n`
                 + "Save the layout first? It will include your unsaved edits.")) return;
    if (!(await save())) return;
  }
  try {
    // no rename: the server writes components.conf only and echoes the editor's own document back, so
    // unsaved layout edits survive saving a component (they stay unsaved, and dirty)
    const body = { types: S.typesEdit, renames };
    if (!n) body.doc = { head: S.doc.head, tabs: S.doc.tabs };
    const tab = S.tab;
    const r = await api("/api/types", body);
    S.doc.types = r.types;
    S.doc.head = r.doc.head;
    S.doc.tabs = r.doc.tabs;
    S.doc = expandTypes(S.doc);
    S.tab = Math.min(tab, S.doc.tabs.length - 1);
    S.typesEdit = clone(r.types);
    S.typesOrig = clone(r.types);
    S.typeRenames = {};
    setDirty(false);                  // a rename saved the layout; a plain edit left it as it was
    toast(n ? `Components saved - ${n} rename${n === 1 ? "" : "s"} applied` : "Components saved");
    renderComponents();
    fillCompPick();
    refresh();
  } catch (e) { toast("Not saved: " + e.message, true); }   // nothing was written, the editor keeps its state
}

function stripInfo(name) {
  const base = n => String(n).split("/").pop();
  const im = (S.doc.images || []).find(x => x.name === name) ||
             (S.doc.images || []).find(x => base(x.name) === base(name));
  if (!im || !im.w || !im.h) return null;
  if (im.h >= im.w && im.h % im.w === 0) return { frame: im.w, frames: im.h / im.w, r: (im.w - 10) / 2, dir: "vertical" };
  if (im.w >= im.h && im.w % im.h === 0) return { frame: im.h, frames: im.w / im.h, r: (im.h - 10) / 2, dir: "horizontal" };
  return { frame: 0, frames: 0, r: 0, dir: "?" };
}

// the generator's own defaults per kind: shown in the form (grey) and written on save, so no
// component is left with an undefined appearance
const TYPE_DEFAULTS = {
  // the generator's own defaults (shadow_skin.live_text / NAME_FONT / the theme). A field is only
  // written when its value differs from these, so an untouched component renders exactly as before.
  knob: { ns: "17", vs: "22", bipolar: "0", nolabel: "", ink: "@ink", ink_dim: "@ink-dim", frames: "128", lay: "",
          look: "" },
  readout: { box: "1", style: "", tcolor: "@accent", tsize: "26", tweight: "600", tfont: "Titillium Web", talign: "center" },
  stepper: { style: "", tcolor: "@accent", tsize: "26", tweight: "600" },
  list: { order: "rows", tcolor: "@accent", tsize: "24", tweight: "600", tfont: "Titillium Web",
          talign: "left", tx: "12", ty: "0", ttw: "120", tth: "24", tpad: "12" },
  button: { color: "" },
  toggle: { look: "", nolabel: "", ns: "15", ink: "@ink" },
  enum_h: {},
  enum_v: {},
  menu: { field: "none" },
  popup: { field: "right", tsize: "26", tcolor: "@accent" },
  meter: { direction: "up", invert: "0" },
  slider_v: { invert: "0", nolabel: "", frames: "128" }, slider_h: { invert: "0", nolabel: "", frames: "128" },
  frame: {},
  picture: { fit: "contain", count: "1" },
  art: { fit: "cover" },
  text: { size: "3", weight: "400", case: "none", opacity: "1", font: "Titillium Web",
          align: "center", spacing: "0", italic: "0" },
  env: { look: "" },
};
function themeValue(name) {
  const key = String(name).replace(/^@/, "").replace(/-/g, "_");
  const t = (S.doc && S.doc.theme) || {};
  return (t[key] || "").replace(/^#/, "") || "";
}
function typeDefault(t, k) {
  const kind = t.kind;
  const fromGen = ((S.doc && S.doc.defaults) || {})[kind] || {};
  if (fromGen[k] !== undefined && fromGen[k] !== "") return String(fromGen[k]);
  if (kind === "knob" && (k === "bw" || k === "bh")) {   // the generator's own formula: s = 2r + 10
    const r = parseInt(t.attrs.r, 10) || 44;
    return String(k === "bw" ? 4 * (2 * r + 10) : 2 * r + 10);
  }
  const d = (TYPE_DEFAULTS[kind] || {})[k];
  if (d === undefined) return "";
  return d.startsWith("@") ? themeValue(d) : d;
}

function cmpAttr(t, k, v) {
  if (v === "" || v === undefined || v === null) delete t.attrs[k];
  else t.attrs[k] = String(v);
}

// the size every image-based control should have: its file's own pixels (a knob: its filmstrip frame)
function sizeFromComponent(t, ww) {
  const first = (...names) => {
    for (const n of names) if (t.attrs[n]) return String(t.attrs[n]).split(",")[0].trim();
    return "";
  };
  if (t.kind === "knob") {
    const strip = first("strip");
    if (strip) {
      const si = stripInfo(strip);
      if (si && si.frame && !ww.r) ww.r = Math.round((si.frame - 10) / 2);
      if (si && si.frames && !ww.frames) ww.frames = si.frames;
    }
    return;
  }
  if (["art", "picture", "button", "toggle", "frame", "meter", "list"].includes(t.kind)) {
    const name = first("files", "file", "img", "img_on", "strip", "base");
    const info = name ? imageInfo(name) : null;
    if (!info) return;
    if (!ww.w) ww.w = info.w;
    if (!ww.h) ww.h = info.h;
    // an art is placed by its top-left corner: give it one instead of leaving the inspector on "auto"
    if (t.kind === "art") {
      if (ww.x === undefined) ww.x = Math.round((PX.x + PX.w / 2) - ww.w / 2);
      if (ww.y === undefined) ww.y = Math.round((PX.y + PX.h / 2) - ww.h / 2);
    }
  }
}

function autoSizeFromImages(t) {
  // an art (a logo, a panel) is as big as its picture; a picture's box belongs to the placement
  // (its size is per instance), so never adopt an image's pixels there
  if (t.kind !== "art") return;
  const first = String(t.attrs.files || t.attrs.file || "").split(",")[0].trim();
  const info = first ? imageInfo(first) : null;
  if (!info) return;
  if (!t.attrs.w) t.attrs.w = String(info.w);        // only fills what is not set
  if (!t.attrs.h) t.attrs.h = String(info.h);
}

function cmpField(t, k, label, typ) {
  if (k === "w" && (t.kind === "picture" || t.kind === "art")) {   // the size comes from the image
    const wi = el("input", { type: "number", value: t.attrs.w || "" });
    wi.onchange = () => { cmpAttr(t, "w", wi.value.trim()); previewType(); };
    const btn = el("button", { title: "Set width and height to the image's own pixels", onclick: () => {
      const first = String(t.attrs.files || t.attrs.file || "").split(",")[0].trim();
      const info = first ? imageInfo(first) : null;
      if (!info) return toast("Assign an image first");
      t.attrs.w = String(info.w);
      t.attrs.h = String(info.h);
      renderComponents();
      previewType();
    } }, "actual size");
    return field(label, el("div", { className: "ui-checkrow" }, wi, btn));
  }
  let inp;
  const has = t.attrs[k] !== undefined && t.attrs[k] !== "";
  const val = has ? String(t.attrs[k]) : "";
  const dflt = typeDefault(t, k);
  const shown = has ? val : dflt;         // the effective value, editable in place
  if (typ === "on") {
    inp = el("input", { type: "checkbox", checked: val === "1" || val === "true" });
    inp.onchange = () => { if (inp.checked) cmpAttr(t, k, "1"); else cmpAttr(t, k, ""); renderComponents(); previewType(); };
    return el("label", { className: "ui-checkrow" }, inp, " " + label);   // checkbox beside the label
  } else if (typ === "color" || typ === "tcolor") {
    const hex = (val || "").replace(/[^0-9a-fA-F]/g, "");
    const rgb = (has ? (hex.length === 8 ? hex.slice(2) : hex) : (typeDefault(t, k) || "").replace("#", ""));
    const alpha = has && hex.length === 8 ? parseInt(hex.slice(0, 2), 16) : 255;
    const wrap = el("div", { className: "ui-checkrow" });
    const themeRGB = (val ? "" : themeValue(k === "ink" ? "@ink" : k === "ink_dim" ? "@ink-dim" : "@accent"));
    const pick = el("input", { type: "color", value: "#" + (rgb || themeRGB || "e8341c") });
    const write = (r, a) => cmpAttr(t, k, a >= 255 ? r : (a.toString(16).padStart(2, "0") + r));
    pick.onchange = () => { write(pick.value.slice(1), alpha); renderComponents(); previewType(); };
    wrap.append(pick);
    if (typ === "tcolor") {
      const op = el("input", { type: "number", min: 0, max: 100, step: 5, value: Math.round(alpha / 2.55),
                               title: "text opacity %", style: "width:64px" });
      op.onchange = () => { write(rgb || "e8341c", Math.max(0, Math.min(255, Math.round(Number(op.value) * 2.55))));
                            renderComponents(); previewType(); };
      wrap.append(op, el("span", { className: "ui-hint" }, "%"));
    }
    const clear = el("button", { textContent: val ? "theme colour" : "(theme colour)", disabled: !val,
                                 onclick: () => { cmpAttr(t, k, ""); renderComponents(); previewType(); } });
    wrap.append(clear);
    return field(label, wrap);
  } else if (typ === "file") {
    inp = el("select");
    inp.append(el("option", { value: "" }, "(none)"));
    const seen = new Set([""]);
    for (const im of S.doc.images || []) {
      seen.add(im.name);
      inp.append(el("option", { value: im.name }, im.name));
    }
    if (val && !seen.has(val)) inp.append(el("option", { value: val }, val));
    inp.value = val;
    inp.onchange = () => {
      cmpAttr(t, k, inp.value);
      autoSizeFromImages(t);
      if (k === "strip" && inp.value) {
        const si = stripInfo(inp.value);
        if (si && si.frame) {
          t.attrs.r = String(si.r);
          t.attrs.frames = String(si.frames);
        }
      }
      renderComponents();
      previewType();
    };
    const up = el("button", {
      title: "Upload a file into skin-assets/",
      onclick: async () => {
        const [f] = await pickFiles(k === "fontfile" ? ".ttf,.otf,.woff,.woff2" : "image/*", false);
        if (!f) return;
        const [name] = await uploadImages([f]);
        if (!name) return;
        t.attrs[k] = name;
        renderComponents();
        previewType();
      },
    }, "Upload…");
    const wrap = el("div", { className: "ui-cmp-file" }, inp, up);
    const fld = field(label, wrap);
    if (val && /[.](png|jpe?g|webp|gif)$/i.test(val)) {
      const img = el("img", { className: "ui-cmp-thumb", src: imgURL(val), alt: "" });
      const info = imageInfo(val) || {};
      fld.append(img);
      if (info.w) fld.append(el("div", { className: "ui-hint" }, `image ${info.w}×${info.h} px`));
      if (k === "strip") {
        const si = stripInfo(val);
        if (si && si.frame) {
          // the whole strip is 128 frames long: crop the picture to its first frame
          img.style.width = si.frame + "px";
          img.style.height = si.frame + "px";
          img.style.objectFit = "none";
          img.style.objectPosition = "0 0";
          img.style.maxHeight = "none";
        }
        fld.append(el("div", { className: "ui-hint" },
          si && si.frame ? `${si.dir} strip · frame ${si.frame}×${si.frame} · ${si.frames} frames` : "not a whole-frame strip"));
      }
    }
    return fld;
  } else if (typ === "look") {
    const group = ((S.doc.groups || {})[t.kind]) || t.kind;
    const opts = ((S.doc.looks || {})[group]) || [];
    inp = el("select");
    inp.append(el("option", { value: "" }, opts.length ? "(none - use an image)" : "(none)"));
    for (const o of opts) inp.append(el("option", { value: o }, o));
    if (shown && !opts.includes(shown)) inp.prepend(el("option", { value: shown }, shown));
    inp.value = shown;
    inp.onchange = () => { cmpAttr(t, k, inp.value); renderComponents(); previewType(); };
    return field(label, inp);
  } else if (typ.startsWith("radio:")) {
    // two choices: radios, never a dropdown (and never empty - the first value is the default)
    const opts = typ.slice(6).split(",");
    const NAMES = { "": "bottom", "1": "panel", "0": "none", "dotmatrix": "dot matrix", "top": "top", "side": "side" };
    const cur = opts.includes(shown) ? shown : opts[0];
    const row = el("div", { className: "ui-checkrow" });
    for (const o of opts) {
      const rb = el("input", { type: "radio", name: `cmp-${t.name}-${k}`, checked: o === cur });
      rb.onchange = () => { cmpAttr(t, k, o); renderComponents(); previewType(); };
      row.append(el("label", { className: "ui-check" }, rb, " " + (NAMES[o] || o || "(default)")));
    }
    return field(label, row);
  } else if (typ.startsWith("sel:")) {
    const NAMES = { "": "(default)", "1": "panel", "0": "none", "dotmatrix": "dot matrix", "none": "no box",
                    "rows": "rows first", "cols": "columns first" };
    inp = el("select");
    for (const o of typ.slice(4).split(",")) inp.append(el("option", { value: o }, NAMES[o] || o));
    if (![...inp.options].some(o => o.value === val)) {   // a value the list doesn't know: keep it visible
      inp.prepend(el("option", { value: val }, NAMES[val] || (val ? val : "(default)")));
    }
    inp.value = shown;
    inp.onchange = () => { cmpAttr(t, k, inp.value); previewType(); };
  } else {
    const num = typ === "n" || typ === "f";
    inp = el("input", { type: num ? "number" : "text", value: val, placeholder: dflt || "",
                        step: typ === "n" ? 1 : (typ === "f" ? 0.5 : undefined),
                        min: typ === "f" ? 0 : undefined });
    inp.onchange = () => { cmpAttr(t, k, inp.value.trim()); previewType(); };
    if (t.kind === "text" && k === "size") {          // the renderer's rule: px = size x 10
      const px = el("span", { className: "ui-hint ui-px" });
      const upd = () => {
        const n = parseFloat(inp.value || inp.placeholder || "");
        px.textContent = n > 0 ? ` = ${Math.round(n * 10)} px` : "";
      };
      inp.addEventListener("input", upd);
      upd();
      return field(label, el("div", { className: "ui-checkrow" }, inp, px));
    }
  }
  return field(label, inp);
}

let cmpPreviewTimer = null;
function previewType() {
  clearTimeout(cmpPreviewTimer);
  cmpPreviewTimer = setTimeout(async () => {
    const t = S.typesEdit[S.typeSel];
    const box = $("#cmp-prev");
    if (!t || !box) return;
    const seq = ++S.cmpSeq;
    try {
      const pw = typeWidget(t, false);
      if (t.kind === "picture") {          // preview the image picked with the row radio
        const fs = String(t.attrs.files || "").split(",").map(f => f.trim()).filter(Boolean);
        const n = Math.min((S.cmpImg || {})[t.name] || 0, Math.max(0, fs.length - 1));
        if (fs.length) pw.files = fs[n];
      }
      const it = await renderOne(pw);
      if (seq !== S.cmpSeq || !$("#cmp-prev")) return;
      if (it.error) { box.textContent = it.error; return; }
      box.replaceChildren(previewSvg(it, t, $("#cmp-1to1") && $("#cmp-1to1").checked));
      const info = $("#cmp-info");
      if (info) info.textContent = `${t.kind} · ${t.name}` + (it.box ? ` · ${it.box[2]}×${it.box[3]}` : "");
    } catch (e) { if (box) box.textContent = e.message; }
  }, 120);
}

function renderComponents() {
  const root = $("#components");
  if (!S.typesEdit) S.typesEdit = clone(S.doc.types || []);
  const types = S.typesEdit;
  const t = types[S.typeSel] || null;

  const top = el("header", { className: "ui-cmp-top" },
    el("b", {}, "Components"),
    el("span", { className: "ui-hint" }, "appearance defined once · pages place them by position, parameter and label"),
    el("span", { className: "ui-grow" }),
    el("button", { title: "Turn each distinct control appearance into a reusable component (one-way, before components exist)",
      onclick: () => {
      const plan = migrateLayout();
      const many = plan.groups.filter(g => g.widgets.length > 1);
      if (!confirm(`Migrate the layout?\n\n${plan.groups.length} components for ${plan.groups.reduce((n, g) => n + g.widgets.length, 0)} widgets.\n` +
                   `${many.length} are shared (${plan.dup} instances join an existing appearance).\n\n` +
                   `Instances keep position, parameter and label.`)) return;
      applyMigration(plan);
      renderComponents();
    } }, "Migrate layout…"),
    el("button", { className: "ui-primary", title: "Save components.conf so every control using these components updates",
                   onclick: saveComponents }, "Save components"),
    el("button", { title: "Close the component editor and go back to the layout",
                   onclick: closeComponents }, "Close"));

  const list = el("aside", { className: "ui-cmp-list" });
  {   // the create row is always here: no mode to enter, no stale component to look at
    const nm = el("input", { type: "text", placeholder: "New component name",
                             title: "Name for the new component (no spaces)" });
    const kd = el("select");
    for (const k of COMPONENT_KINDS_UI) kd.append(el("option", { value: k }, k));
    const create = () => {
      const name = (nm.value || "").trim().replace(/\s+/g, "");
      if (!name) return toast("Name the component", true);
      if ((S.typesEdit || []).some(t => t.name === name)) return toast(`“${name}” already exists`, true);
      const attrs = { focus_colour: "AA000000", focus_width: "2" };   // nothing empty
      for (const [k, v] of Object.entries(TEMPLATE[kd.value] || {})) {
        if (!TYPE_INSTANCE_KEYS.has(k)) attrs[k] = String(v);   // size/position live on the instance
      }
      if (kd.value === "readout") { attrs.tcolor = attrs.tcolor || "d8dee2"; attrs.tsize = attrs.tsize || "26"; }
      types.push({ name, kind: kd.value, attrs });
      S.typeSel = types.length - 1;
      S.cmpNew = false;
      renderComponents();
      previewType();
    };
    nm.onkeydown = e => { if (e.key === "Enter") create(); };
    list.append(el("div", { className: "ui-cmp-new" },
      nm, kd, el("button", { onclick: create, title: "Create this component now (written when you save components)" }, "Create")));
  }
  const by = {};
  types.forEach((x, i) => (by[x.kind] || (by[x.kind] = [])).push([i, x]));
  for (const kind of Object.keys(by)) {
    list.append(el("h3", {}, kind));
    for (const [i, x] of by[kind]) {
      const n = usedCount(x.name);
      list.append(el("button", {
        className: "ui-cmp-item" + (i === S.typeSel ? " ui-on" : ""),
        onclick: () => { S.typeSel = i; renderComponents(); previewType(); },
      }, el("span", { className: "ui-cmp-name" }, x.name),
         el("span", { className: "ui-hint" }, n ? `${n}×` : "unused")));
    }
  }
  if (!types.length) list.append(el("p", { className: "ui-note" }, "No components yet. “New…” defines the first one."));

  const one = el("input", { type: "checkbox", id: "cmp-1to1" });
  one.onchange = () => {
    $("#cmp-prev").classList.toggle("ui-1to1", one.checked);
    previewType();
  };
  const canvas = el("section", { className: "ui-cmp-preview" },
    el("div", { className: "ui-row" }, el("label", { className: "ui-check" }, one, " actual size (1:1)")),
    el("div", { className: "ui-cmp-canvas", id: "cmp-prev" }),
    el("div", { className: "ui-cmp-info", id: "cmp-info", textContent: t ? `${t.kind} · ${t.name}` : "" }));

  const form = el("aside", { className: "ui-cmp-form" });
  if (t) {
    const name = el("input", { type: "text", value: t.name });
    name.onchange = () => {
      const v = name.value.trim().replace(/\s+/g, "");
      if (!v) { name.value = t.name; return; }
      const old = t.name;
      if (v !== old && (S.typesEdit || []).some(x => x !== t && x.name === v)) {
        name.value = old;
        return toast(`“${v}” already exists`, true);
      }
      t.name = v;
      if (old !== v) {                       // remembered so every instance follows the rename
        S.typeRenames = S.typeRenames || {};
        for (const [k, val] of Object.entries(S.typeRenames)) if (val === old) S.typeRenames[k] = v;
        S.typeRenames[old] = v;
      }
      setTimeout(renderComponents, 0);       // after this click: never swap the button out from under it
    };
    const kd = el("input", { type: "text", value: t.kind, readOnly: true,
                             title: "the kind is fixed: instances are placed as this kind" });
    form.append(el("div", { className: "ui-cmp-actions" },
      el("button", { title: "Duplicate under a new name, then assign it wherever you like", onclick: () => {
        const c = clone(t);
        c.name = uniqueName(t.name + "Copy");
        types.splice(S.typeSel + 1, 0, c);
        S.typeSel++;
        renderComponents();
        toast(`“${t.name}” duplicated as “${c.name}” - Save components, then assign it`);
      } }, "Duplicate"),
      el("button", { className: "ui-danger", onclick: () => {
        const n = usedCount(t.name);
        if (n && !confirm(`“${t.name}” is used by ${n} instance${n === 1 ? "" : "s"}. Deleting it leaves them without a component. Delete anyway?`)) return;
        if (!n && !confirm(`Delete component “${t.name}”?`)) return;
        types.splice(S.typeSel, 1);
        S.typeSel = Math.max(0, S.typeSel - 1);
        renderComponents();
      } }, "Delete component")));
    form.append(field("name", name), field("kind", kd));

    autoSizeFromImages(t);          // an image component is as big as its image until you say otherwise
    const fields = (TYPE_FIELDS[t.kind] || []).filter(([k]) => {
      if ((k === "bw" || k === "bh") && t.attrs.lay !== "side") return false;   // only for side-layout knobs
      if (k === "look") {                    // buttons, segments, frames and popups have no built-in looks:
        const g = (S.doc.groups || {})[t.kind] || t.kind;                       // an empty dropdown is worse than none
        const opts = (S.doc.looks || {})[g] || [];
        if (!opts.length && !t.attrs.look) return false;
      }
      return true;
    });
    const curated = new Set(fields.map(f => f[0]));
    for (const [k, label, typ] of fields) {
      if (typ === "files") { renderComponentFiles(form, t); continue; }   // a list, one row per image
      form.append(cmpField(t, k, label, typ));
    }
    if (t.kind === "knob") {
      // every knob component carries a non-empty radius: default it when absent
      // (persists on Save; an existing value is never overwritten).
      if (t.attrs.r == null || t.attrs.r === "") t.attrs.r = "44";
      // what lands in TUI.json: the filmstrip frame is the Knob child's bounds, the component frame is
      // the placed box (graphic + name row + value row) and equals the focus rect. radius is internal.
      const si = t.attrs.strip ? stripInfo(t.attrs.strip) : null;
      const frame = si && si.frame ? si.frame : 0;
      const r = frame ? (frame - 10) / 2 : (parseInt(t.attrs.r, 10) || 0);
      const s = 2 * r + 10, cw = Math.max(130, s);
      const nn = String(t.attrs.ns ?? "") === "0";
      const name_h = nn ? 0 : Math.round((parseFloat(t.attrs.ns) || 17) * 1.2);
      const value_h = Math.round((parseFloat(t.attrs.vs) || 22) * 1.2);
      const ch = s / 2 + r + 2 + name_h + (name_h ? 2 : 0) + value_h + 6;
      const top = t.attrs.lay === "top";
      const side = t.attrs.lay === "side";
      const bw = side ? (parseInt(t.attrs.bw, 10) || 4 * s) : cw;
      const bh = side ? (parseInt(t.attrs.bh, 10) || s) : Math.round(ch + (top ? name_h + (name_h ? 2 : 0) : 0));
      form.append(el("h3", {}, "TUI definition"),
        el("div", { className: "ui-cmp-tui" },
          el("div", {}, el("b", {}, "Graphic frame"), frame ? ` ${frame}×${frame} (from the filmstrip)` : " (pick a filmstrip)"),
          el("div", {}, el("b", {}, "Component frame"), ` ${Math.round(bw)}×${Math.round(bh)} · placed, = focus rect`),
          el("div", {}, el("b", {}, "Children"),
             side ? ` Knob (FilmStrip, ${si ? si.frames : "?"} frames) left, Value right, Focus`
                  : top ? ` Name, Knob (FilmStrip, ${si ? si.frames : "?"} frames), Value, Focus`
                        : ` Knob (FilmStrip, ${si ? si.frames : "?"} frames), Name, Value, Focus`)));
    }

    form.append(el("h3", {}, "Focus"));
    const allow = el("input", { type: "checkbox", checked: !["0", "no", "off", "false"].includes(String(t.attrs.focus ?? "1")) });
    allow.onchange = () => { if (allow.checked) cmpAttr(t, "focus", ""); else cmpAttr(t, "focus", "0"); previewType(); };
    form.append(el("label", { className: "ui-check" }, allow, " allow focus"));
    const fc = cmpField(t, "focus_colour", "outline colour", "color");
    const fw = cmpField(t, "focus_width", "outline width", "n");
    const fwIn = fw.querySelector("input");
    if (fwIn) fwIn.placeholder = "2";
    form.append(fc, fw);
    curated.add("focus").add("focus_colour").add("focus_width");

    const extra = Object.keys(t.attrs).filter(k => !curated.has(k) && !TYPE_INSTANCE_KEYS.has(k));
    if (extra.length) {
      form.append(el("h3", {}, "Other attributes"));
      for (const k of extra) {
        const v = el("input", { type: "text", value: String(t.attrs[k]) });
        v.onchange = () => { cmpAttr(t, k, v.value.trim()); previewType(); };
        form.append(el("div", { className: "ui-cmp-attr" }, el("code", {}, k), v,
          el("button", { className: "ui-icon", title: "Remove", onclick: () => { delete t.attrs[k]; renderComponents(); } }, "✕")));
      }
    }
    const ak = el("input", { type: "text", placeholder: "attribute" });
    const av = el("input", { type: "text", placeholder: "value" });
    const add = () => {
      const k = ak.value.trim();
      if (!k) return;
      cmpAttr(t, k, av.value.trim());
      renderComponents();
      previewType();
    };
    form.append(el("div", { className: "ui-cmp-attr" }, ak, av, el("button", { onclick: add }, "Add attribute")));

    const uses = usedBy(t.name);
    form.append(el("h3", {}, `Used by ${uses.length}`));
    if (!uses.length) {
      form.append(el("p", { className: "ui-note" }, "No instance uses this component yet."));
    } else {
      const byTab = new Map();                       // tab heading, its instances nested underneath
      for (const u of uses) {
        if (!byTab.has(u.tab)) byTab.set(u.tab, []);
        byTab.get(u.tab).push(u);
      }
      const ul = el("ul", { className: "ui-uses" });
      for (const [tab, list] of byTab) {              // one <details> per tab, closed until asked for
        ul.append(el("li", { className: "ui-uses-tab" }, el("details", {},
          el("summary", {}, el("b", {}, tab), el("span", { className: "ui-hint" }, ` ${list.length}`)),
          el("ul", {}, ...list.map(u => el("li", {}, u.key,
                       el("span", { className: "ui-hint" }, ` (${u.kind})`)))))));
      }
      form.append(ul);
    }
  }

  root.replaceChildren(top, el("div", { className: "ui-cmp-body" }, list, canvas, form));
  if (t) previewType();
}
