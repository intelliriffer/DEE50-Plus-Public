#!/usr/bin/env python3
"""Generate vst/params.json for the D-50+ MPC shell (base + DB slots)."""

import json
from pathlib import Path

base = [
    {"key": "patch", "name": "Patch", "display": "string", "min": 0, "max": 0},
    {"key": "prev", "name": "Prev", "min": 0, "max": 1, "default": 0, "momentary": True},
    {"key": "next", "name": "Next", "min": 0, "max": 1, "default": 0, "momentary": True},
    {"key": "volume", "name": "Volume", "min": 0, "max": 100, "default": 80, "display": "int"},
    {"key": "reverb", "name": "Reverb", "min": 0, "max": 100, "default": 100, "display": "int"},
    {"key": "chorus", "name": "Chorus", "min": 0, "max": 100, "default": 100, "display": "int"},
    {"key": "tone_balance", "name": "Balance", "min": 0, "max": 100, "default": 50, "display": "int", "dynamic_display": True},
    {"key": "reverb_type", "name": "Reverb Type", "min": 0, "max": 31, "default": 0, "display": "int"},
    {"key": "chorus_type", "name": "Chorus Type", "min": 0, "max": 7, "default": 0, "display": "int"},
    {"key": "chorus_rate", "name": "Chorus Rate", "min": 0, "max": 100, "default": 35, "display": "int"},
    {"key": "chorus_depth", "name": "Chorus Depth", "min": 0, "max": 100, "default": 50, "display": "int"},
    {"key": "name", "name": "Sound", "display": "string", "min": 0, "max": 0},
    {"key": "number", "name": "Number", "display": "string", "min": 0, "max": 0},
    {"key": "sound", "name": "Sound Select", "min": 1, "max": 13611,
     "default": 1, "display": "int", "dynamic_display": True, "live": True,
     "nudge_pct": 10},
    {"key": "bank_sound", "name": "Bank Sound", "min": 0, "max": 63,
     "default": 0, "display": "int", "dynamic_display": True, "live": True,
     "nudge_pct": 10},
    {"key": "record_sound", "name": "Record Sound", "min": 0, "max": 13611,
     "default": 0, "display": "int", "dynamic_display": True, "live": True,
     "nudge_pct": 10},
]

params = list(base)

for key, name in (("cutoff", "Cutoff"), ("eg_int", "Filter EG"),
                  ("attack", "Attack"), ("decay", "Decay"),
                  ("sustain", "Sustain"), ("release", "Release"),
                  ("resonance", "Resonance")):
    params.append({"key": key, "name": name, "min": -50, "max": 50,
                   "default": 0, "display": "int", "dynamic_display": True})
params += [
    {"key": "fx", "name": "Effects", "default": "On",
     "options": ["Off", "On"]},
    {"key": "mod", "name": "Mod Wheel", "min": 0, "max": 127,
     "default": 0, "display": "int", "dynamic_display": True},
    {"key": "reset_load", "name": "Reset Load", "default": 0,
     "options": ["Off", "On"]},
    {"key": "reset", "name": "Reset Macros", "min": 0, "max": 1,
     "default": 0, "momentary": True, "report": True},
]

for i in range(1, 17):
    params.append({"key": f"db_cat_slot_{i}", "name": f"Category {i}",
                   "min": 0, "max": 1, "default": 0,
                   "display": "string", "automation": False})
for i in range(1, 49):
    params.append({"key": f"db_patch_slot_{i}", "name": f"Patch {i}",
                   "min": 0, "max": 1, "default": 0,
                   "display": "string", "automation": False})

params += [
    {"key": "db_cat_prev", "name": "Category Prev", "min": 0, "max": 1,
     "default": 0, "momentary": True, "mirror": "db_cat_page"},
    {"key": "db_cat_next", "name": "Category Next", "min": 0, "max": 1,
     "default": 0, "momentary": True, "mirror": "db_cat_page"},
    {"key": "db_patch_prev", "name": "Patch Prev", "min": 0, "max": 1,
     "default": 0, "momentary": True, "mirror": "db_patch_page"},
    {"key": "db_patch_next", "name": "Patch Next", "min": 0, "max": 1,
     "default": 0, "momentary": True, "mirror": "db_patch_page"},
    {"key": "db_cat_page", "name": "Category Page", "min": 1, "max": 16,
     "default": 1, "display": "int", "dynamic_display": True, "automation": False},
    {"key": "db_patch_page", "name": "Patch Page", "min": 1, "max": 400,
     "default": 1, "display": "int", "dynamic_display": True, "automation": False},
    {"key": "voice_steal", "name": "Voice Steal", "default": 0,
     "options": ["Off", "On"]},
    {"key": "db_name", "name": "Selected", "min": 0, "max": 1, "default": 0,
     "display": "string", "automation": False},
    {"key": "db_info", "name": "Showing", "min": 0, "max": 1, "default": 0,
     "display": "string", "automation": False},
    {"key": "db_addr", "name": "Address", "min": 0, "max": 1, "default": 0,
     "display": "string", "automation": False},
    {"key": "db_random", "name": "Random", "min": 0, "max": 1,
     "default": 0, "display": None, "momentary": True},
    {"key": "db_fav", "name": "Favourite", "default": 0,
     "options": ["OFF", "ON"], "report": True, "automation": False},
    {"key": "db_keyboard", "name": "Keyboard", "default": 0,
     "options": ["Closed", "Open"], "report": True, "automation": False},
    {"key": "db_query", "name": "Search Query", "min": 0, "max": 1,
     "default": 0, "display": "string", "automation": False},
    {"key": "db_kbd_bg", "name": "Keyboard Background", "min": 0, "max": 1,
     "default": 0},
    {"key": "db_browse_mode", "name": "Browse", "default": 0,
     "options": ["Categories", "Search"], "report": True,
     "mirror": "db_cat_page", "automation": False},
    {"key": "db_type_filter", "name": "Type", "default": 0,
     "options": ["A", "P", "C"], "report": True, "automation": False},
    {"key": "db_nav", "name": "DB Nav", "min": 0, "max": 99,
     "default": 50, "display": "int", "report": True, "automation": False},
]
for i in range(1, 46):
    params.append({"key": f"db_key_{i}", "name": f"DB Key {i}",
                   "min": 0, "max": 1, "default": 0,
                   "report": True, "momentary": True})

# Appended at the end so every existing parameter index stays put. Momentary
# trigger: exports the DB favorites as DEE50+FAV_n.syx / .bin next to Content.
params.append({"key": "export_favs", "name": "Export Favorites",
               "min": 0, "max": 1, "default": 0,
               "momentary": True, "report": True})

# Master EQ (post-FX), appended so existing indices stay put.
# Treble/Bass: 0..100, 50 = 0 dB (+/-12 dB). Output: 0..100 -> 0..+12 dB.
for key, name in (("eq_treble", "Treble"), ("eq_bass", "Bass"),
                  ("eq_output", "Gain")):
    params.append({"key": key, "name": name, "min": 0, "max": 100,
                   "default": 50, "display": "int",
                   "dynamic_display": True, "unit": "dB"})
params.append({"key": "eq_on", "name": "EQ", "default": 0,
               "options": ["Off", "On"]})
# Momentary clip light: the engine reports 1 for ~150 ms after an over.
params.append({"key": "clip", "name": "Clip", "default": 0,
               "options": ["Off", "On"], "dynamic_display": True,
               "report": True, "automation": False,
               "momentary": True, "hold_ms": 150})
# Final parameter: appended after everything, so every existing index stays.
params.append({"key": "limiter", "name": "Limiter", "default": 1,
               "options": ["Off", "On"]})
# Appended after the limiter so existing indices stay put.
params.append({"key": "aftertouch", "name": "Aftertouch", "min": 0, "max": 100,
               "default": 100, "display": "int", "dynamic_display": True})
params.append({"key": "build", "name": "Build", "min": 0, "max": 0,
               "default": 0, "display": "string", "automation": False})
# Appended page controls for the DB page arrows. The old Patch Prev/Next stay
# as patch steppers (the Play page stepper uses them).
params.append({"key": "prev_page", "name": "Page Prev", "min": 0, "max": 1,
               "default": 0, "momentary": True, "mirror": "db_patch_page"})
params.append({"key": "next_page", "name": "Page Next", "min": 0, "max": 1,
               "default": 0, "momentary": True, "mirror": "db_patch_page"})
# Shared external MIDI input (MockbaMod / Dee-50+). Appended at the end.
params.append({"key": "midi_ch", "name": "MIDI Ch", "default": "All",
               "options": ["All"] + [str(i) for i in range(1, 17)]})

out = Path(__file__).resolve().parent.parent / "vst" / "params.json"
out.write_text(json.dumps({"name": "D-50+", "params": params}, indent=2) + "\n")
print(f"wrote {out} ({len(params)} params)")
