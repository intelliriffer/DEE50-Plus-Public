# DEE-50+ User Manual

DEE-50+ is a D-50 patch player for Akai MPC and Force (MPC 3.x, external
VST2 plugins). It plays the D-50 patch library through the LA synthesis
engine, with a searchable patch database, a Play page, macros, master EQ and a
favorite-bank exporter.

It is a **player, not a full editor**: the deep D-50 parameters are not edited
on the device. You browse and play patches, and use the performance controls
and macros provided on the Play page.

Source code and updates: https://github.com/intelliriffer/DEE50-Plus-Public

*Brought to you by: MockbaMod Devs.*

---

## 1. The Content folder

Everything the plugin needs at runtime lives next to the plugin in `Content/`:

```text
Content/d50+.db              patch database (14,487 unique patches)
Content/ROMs/                your own D-50 ROM .bin files
```

`keywords.conf` is not in `Content/`: it sits next to `d50+.so` in the plugin
folder. It is read at startup and supplies the **Search** mode categories and
their search terms. **Categories** mode remains the folder/source categories.

The database is shared between plugin instances, so several instances do not
duplicate it in memory.

DEE-50+ reads the PCM data from the D-50 ROM files you supply and builds its
internal working sample data at startup. You do not create or manage any
generated files yourself.

---

## 2. Loading the plugin

1. Copy the plugin folder (the one containing `d50+.so` and `Content/`) to a
   `VST2 Plugins` folder on your MPC/Force drive.
2. Restart the MPC so external plugins are rescanned.
3. Add it as an instrument and open its screen.

---

## 3. Browsing the database

The DB page is the library of every patch in the build:

- **All Patches** - the full recordset, paged.
- **Categories** - the folder categories from the source banks.
- **Search** - type on the on-screen keyboard and filter by name/query.
- **Favourites** - your marked patches.
- **Random** - load a random patch from the current recordset.
- Arrows / paging move through the recordset; the selected patch loads
  immediately.

Loading a patch uses the exact stored 448-byte D-50 program, so the sound does
not depend on database indexes. A project saves the exact patch snapshot and
name, so it restores correctly even if the DB is rebuilt later.

---

## 4. The Play page

DEE-50+ is a player: this page exposes the performance controls and macros,
not a full parameter editor.

### Patch selection

Prev / Next step through the current recordset. The patch number and name are
shown. Program Change and CC0/CC32/CC100 from the host also select patches.

### Macros

Seven macro knobs, each an **additive panel offset, -50..+50**:

- **Attack**, **Decay**, **Sustain**, **Release** - shape the amplitude (TVA)
  envelope of all four partials.
- **Cutoff**, **Filter EG**, **Resonance** - shape the TVF of the synth
  partials.

The macros act on a working copy of the patch. The stored database record and
the saved project snapshot are not destructively edited. Reset Macros returns
all seven to zero.

**Important:** PCM partials intentionally bypass the TVF in this engine.
Cutoff, resonance and filter-EG therefore only affect synth partials. PCM-only
patches (for example "D-50 Voices") do not respond to those three macros. This
matches the engine design, not a fault.

### Aftertouch

**Aftertouch** (0..100, default 100) is the global amount, like the D-50 panel
slider. It scales channel pressure and per-note poly pressure before the
patch's assigned aftertouch destinations react. The value is global, not
stored in the D-50 patch.

- Channel pressure affects all voices.
- Poly pressure affects only that note's voices.
- Aftertouch does not bend pitch; the patch's P-Mod, PW, TVF and TVA
  aftertouch destinations still respond.

The knob does not generate pressure: the controller must send channel
pressure (`0xD0`) or poly pressure (`0xA0`). Roli in MPE/poly mode usually
sends poly pressure; Force pads may not send channel pressure. If channel
pressure has no effect, enable it on the controller and confirm the host is
sending `0xD0`.

### MIDI CC mapping

The CC map lives in `d50+.conf` at the plugin root. Edit it as plain text,
one assignment per line, then restart the plugin. Built-in GM defaults are
already active; any line you add overrides the default for that control.

```text
Cutoff=CC#74
Resonance=CC#71
Attack=CC#73
Release=CC#72
Decay=CC#75
Volume=CC#8
Balance=CC#10
Reverb=CC#91
Chorus=CC#93
HoldPedal=CC#64
Sostenuto=CC#66
# Bass=CC#...
# Treble=CC#...
# Gain=CC#...
# FilterEG=CC#...
# Aftertouch=CC#4
```

To change a mapping, replace the number:

```text
Cutoff=CC#11
```

To disable a mapping:

```text
Cutoff=None
```

### Patch-change de-click fade

`fade_samples` in `d50+.conf` controls the very short master fade used around
a patch or Program Change:

```text
fade_samples = 12
```

The default is **12 samples** (about 0.27 ms at 44.1 kHz). The accepted range
is **4 to 128 samples**. The fade is normally inaudible. If you notice a click
or pop when changing patches or receiving a Program Change, increase it, for
example:

```text
fade_samples = 32
```

Held notes are not cut by a normal patch change: voices already sounding keep
their own latched patch parameters, and notes arriving during the swap start
on the new patch. The fade only hides the global FX/resampler discontinuity.

Notes:

- `CC#` is optional; `Cutoff=74` also works.
- Macros and ADSR map 0–127 to −50…+50, with 64 at zero.
- Volume, Balance, Reverb and Chorus map 0–127 to 0–100.
- `Bass`, `Treble` and `Gain` affect the master EQ; EQ must be On to hear them.
- `HoldPedal` is CC#64 and `Sostenuto` is CC#66; use those for the pedals.
- `Aftertouch=CC#4` controls the **global Aftertouch amount** (the D-50
  slider), not the pressure itself. Moving it updates the Aftertouch knob.
  Actual aftertouch is still channel pressure `0xD0` or poly pressure
  `0xA0`.
- Volume is deliberately **CC#8**, not CC#7, so the MPC mixer does not reset
  it. Map CC#7 yourself only if you want the mixer to control it.
- Unknown controls are ignored; duplicate assignments are resolved by the
  last line in the file.

### Volume

Master output level (0..100).

### Balance (Upper / Lower)

The balance between the two tones of a Dual/Split patch:

- **0** in the middle.
- Negative favours the Lower tone.
- Positive favours the Upper tone.

In **Whole** mode only the Upper tone is keyed, so Balance has no audible
effect there. The partial balance inside one tone is a patch parameter and is
not this knob.

### FX

The patch carries its own reverb and chorus settings. On load the FX knobs
follow the patch; turning them edits the current sound only (the stored patch
is untouched):

- **Reverb**: balance and type (the D-50 room/hall/plate/delay families).
- **Chorus**: balance, type, rate and depth.
- **FX On/Off**: bypasses the effect balances.

MIDI CC64 (hold pedal) and CC66 (sostenuto) are supported. CC64 defers key-up
until the pedal lifts; CC66 sustains only the keys held when it was pressed.

### Master EQ (after FX)

A clean Baxandall-style tone control, placed after the patch's own FX and
before the master volume/saturator:

- **Treble** - +/-12 dB, **0 dB at the centre**.
- **Bass** - +/-12 dB, **0 dB at the centre**.
- **Gain** - +/-18 dB clean output trim, **0 dB at the centre**. This is the
  extra make-up gain if a patch is quiet; it is separate from Volume.
- **EQ** - On/Off. Off is a true bypass.

The knobs are smoothed (no zipper noise), and On/Off has a short fade so it
does not click. The readouts show real dB values.

### Output stage

The last stage is a soft saturator/limiter. It is clean below **-1 dBFS**;
above that it bends smoothly, adds gentle harmonics and keeps the final output
below 0 dBFS. It is not a hard clip.

**Limiter** - On/Off (default **On**). On: both the patch saturator and the
master soft limiter work at **-1 dBFS**; the red **Clip/Limit** light comes on
for about 150 ms when either stage is active. Off: both saturators are bypassed
and the output is hard-clamped only at the converter; the red light then means
a real **0 dBFS** output over. Use Volume or Gain to bring the level down if
you want the output to stay clean.

### Voice Steal (same-note retrigger)

Controls what happens when the **same note** is played again while its earlier
release tail is still sounding:

- **Off** (default) - original D-50 behaviour: the old release tail keeps
  ringing and overlaps, up to the voice pool (8 upper + 8 lower on Dual/Split,
  16 on Whole).
- **On** - the previous released tail is faded out over about 4 ms while the
  new note starts on another voice (a short crossfade). This stops long tails
  from stacking and reduces CPU on fast repeated notes, with no cut click.

Held notes and pedal-sustained notes are never stolen in either mode. Voice
Steal is saved with the project.

---

## 5. Export Favorites

**Export Favorites** (a momentary button/trigger) writes your favourite patches
as banks into `Content/`:

```text
Content/DEE50+FAV_1.syx     standard Roland D-50 SysEx bank
Content/DEE50+FAV_1.bin     Roland D-50 plugin bank (KoaBankFile)
Content/DEE50+FAV_2.*       next 64 favorites, etc.
```

Each file holds up to 64 patches. Empty slots are filled with a valid silent
INIT patch, so the bank is complete.

- Use the `.syx` with hardware or any D-50-compatible host.
- The `.bin` is the native form of the Roland D-50 VST3. On macOS, copy the
  `.bin` into:

```text
/Library/Application Support/Roland Cloud/D-50/
```

  then restart the Roland plugin; the bank is listed with the file's name. If
  the Roland plugin rejects a file it renames it to `.bak`; delete such files.

The favorite order is the database order.

---

## 6. Project and preset state

The project/preset chunk saves:

- the exact 448-byte patch snapshot and its name,
- the seven macros and Volume,
- Balance, FX balance/type/rate/depth,
- EQ Treble/Bass/Gain/On,
- Voice Steal,
- MIDI Ch (external `Dee-50+` input channel).

On project load the chunk restores these values. The host sometimes writes its
own defaults immediately after a chunk restore; those writes are ignored for a
short moment so the saved values win.

---

## 7. MIDI

Supported:

- Note On/Off (velocity 0 = off)
- CC1 mod wheel
- CC7 volume
- CC64 hold pedal
- CC66 sostenuto
- CC0 / CC32 bank select, Program Change
- CC100 program-change failsafe
- CC120 / CC123 all sound off (panic)
- CC121 reset controllers

### External MIDI input port (`MockbaMod : Dee-50+`)

DEE-50+ also exposes its own shared MIDI input port for MIDI that should
bypass the Force's normal plugin-MIDI routing. The ALSA client/vendor is
**`MockbaMod`** and the virtual input port is named **`Dee-50+`**.

- One port is created by the first D-50+ instance; other instances join the
  same port. It remains open until the last instance is closed.
- The port accepts all normal channel messages: notes, CC, Program Change,
  pitch bend, channel aftertouch and poly aftertouch. SysEx, MIDI timing/clock
  and active sensing are ignored.
- The **MIDI CH** knob (FX page) selects which channel the external port
  listens to: **All**, **1**..**16**. The default is **All**.
- `MIDI CH` is saved with the project, not inside a patch; changing patches
  does not change it.
- Channel filtering applies **only to this external port**. Normal host/VST
  MIDI—including notes and CC on any channel—is never filtered by MIDI CH.

### Changing patches from Force MIDI clips

The external port is intended for a Force MIDI track that sends bank/program
messages to D-50+ instances:

1. Create a MIDI track with MIDI clips and set **Loop off** for one-shot patch
   change clips.
2. In the clip's **List View**, add the messages in this order:
   - **CC 0** — Bank Select MSB (value `0`)
   - **CC 32** — Bank Select LSB (the bank address shown by D-50+)
   - **Program Change** — the patch number (PC)
3. Route that MIDI track to the **`MockbaMod : Dee-50+`** input port.
4. Set the MIDI messages' channel to match the target D-50+ instance's
   **MIDI CH** (`1`..`16`), or leave the instance on `All` to accept every
   channel. Use different channels for different instances/tracks so each
   message changes only its intended instance.
5. If the external port is used, avoid also routing the same track through the
   normal host MIDI path to the same instance, or notes/CC/PC will arrive
   twice.

### Known Force program-change issue

The Force's internal MIDI-to-plugin routing has a known problem with some
external Program Change/bank traffic. On bank LSB addresses **9, 18, 36 and
72**, the plugin has been observed receiving the previous LSB (`8`, `17`, `35`,
`71`) or missing the change. This is a Force-side conversion/filtering issue
being looked into; the dedicated **`MockbaMod : Dee-50+`** input port exists to
bypass that normal host conversion/filtering. Host playback notes remain
unfiltered on every channel while external bank/Program Change messages use
the selected `MIDI CH`.

---

## 8. Troubleshooting

- **No sound after loading a patch**: check Volume, FX balance, EQ Gain and the
  clip light. Some patches are intentionally quiet or have long attacks.
- **Cutoff/Resonance does nothing**: the patch uses PCM partials only; those
  bypass the TVF (see Macros).
- **Balance does nothing**: the patch is in Whole mode (only the Upper tone
  plays).
- **Repeated notes pile up / high CPU**: this is the authentic overlapping
  release behaviour in Voice Steal Off; switch Voice Steal On for one voice
  per note.
- **A note-off "click" on some patches**: several factory/third-party patches
  have very fast releases. The Roland D-50 VST3 does the same for those
  patches; it is the patch, not a fault.
- **Roland plugin renames the exported bank to .bak**: the bank was rejected
  (usually an old export with empty all-zero slots). Re-export with the current
  build; empty slots are now a valid INIT patch.

---
