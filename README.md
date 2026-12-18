# DEE-50+ — D-50+ VST2 for Akai MPC / Force

GPLv3 source distribution for the **DEE-50+** D-50 patch-player VST2 plugin.
It builds ARMv7 and AArch64 plugin packages for MPC OS 3.x / Akai Force.

## Not included

No Roland ROMs, no SysEx/`bin` patch banks, no D-50 database, and no PCM blob
are distributed in this repository. You supply your own legally obtained ROMs
and patch banks in the two folders below.

## 1. Put your D-50 ROMs in `Content/ROMs/`

Place your own official Roland D-50 ROM `.bin` files in `Content/ROMs/`.
The plugin identifies them by content, so exact filenames are not required.
Recommended names:

```text
Roland D-50 V2.22.bin                 program EPROM, 64 KiB
Roland-D50-PCM-ROM-A-IC30.bin         PCM ROM A, 256 KiB
Roland-D50-PCM-ROM-B-IC29.bin         PCM ROM B, 256 KiB
```

Or the combined PCM image:

```text
Roland-D50-PCM-ROM-IC30.bin           PCM ROM A+B, 512 KiB
```

See `Content/ROMs/README.md` for details.

## 2. Put your patch banks in `Content/Banks/D50/`

Place your `.syx` or `.bin` D-50 patch banks under `Content/Banks/D50/`.
Folder names become D-50+ categories; bank/patch names come from the files.
No bank files are included in this repository.

Build the database locally after adding banks:

```bash
python3 tools/build_db_d50.py Content/Banks/D50 Content/d50+.db
```

`Content/d50+.db` is generated locally and is not tracked.

## 3. Build and package

Requirements on the build host:

- Python 3;
- Zig Python package (`python3 -m ziglang`, e.g. `pip install ziglang`);
- Docker with the MM-303 audio images used for ALSA headers/libs:
  - `mm303:armhf-glibc231-audio`
  - `mm303:aarch64-audio`

  Override with `D50_ALSA_IMAGE_ARMHF` / `D50_ALSA_IMAGE_AARCH64` if needed.

From the repository root:

```bash
./tools/package.sh all 1.0.0
```

The package script builds the database automatically from
`Content/Banks/D50/` if `Content/d50+.db` is missing. It uses the published
skin in `skins/MockbaMod - VST - D-50+/`; no Skin Studio project is required to build.

The resulting installable folders/ZIPs are under `dist/`. The package contains
the compiled plugin, skin, database built from your banks, configuration files,
manual, and a `Content/ROMs/README` placeholder — never your ROM files.

## Source layout

- `src/` — adapter, D-50 engine, database, ROM decoder, external MIDI input
- `engine/d5/include/` — D-5/D-50 engine headers
- `build/d5gen/` — small generated headers needed at compile time
- `vst/` — VST2 parameter/layout metadata
- `skins/MockbaMod - VST - D-50+/` — published plugin skin
- `vendor/mpc-vst-plugins/` — shared MPC VST2 wrapper/release tools
- `vendor/rtmidi/` — RtMidi source for the shared `MockbaMod : Dee-50+` port
- `tools/` — database builder, Zig/Docker build, packaging, parameter generator
- `docs/user-manual.pdf` — user manual (also `docs/user-manual.md`)
- `Content/ROMs/README.md`, `Content/Banks/D50/README.md` — user data placeholders

## External MIDI port

Builds expose a shared external input port **`MockbaMod : Dee-50+`** for
program/bank changes and channel voice messages. Per-instance `MIDI CH`
(`All`, `1`..`16`) filters only the external port; host/VST MIDI is unfiltered.
See `docs/user-manual.pdf` for the Force MIDI-clip workflow and the known
Force bank-LSB issue.

## License

DEE-50+ is licensed under **GNU GPL version 3**. See `LICENSE`.
Third-party components retain their own licenses; see
`THIRD-PARTY-NOTICES.md` and the license files in `vendor/`.
