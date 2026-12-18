#!/usr/bin/env python3
"""Build the D-50 SQLite patch database from a folder tree of .syx and .bin banks.

    python3 tools/build_db_d50.py [input_dir] [db_path]

Each .syx bank is a stream of Roland DT1 messages at address 02-00-00
(0x8000), 64 slots of 448 bytes, seven 64-byte blocks per slot. Each .bin is
either a Roland D-50 VST KoaBankFile, a raw 64 x 448 bank, or one 448-byte
program (see d50_koa.py). The raw 448-byte record is stored in VALUE;
d5_patch_map.h remains the only byte mapping authority.
"""

import hashlib
import re
import sqlite3
import sys
from collections import Counter
from pathlib import Path

import d50_koa

ROOT = Path(__file__).resolve().parent.parent
KEYWORDS = ROOT / "keywords.conf"
DEFAULT_INPUT = ROOT / "Content" / "Banks" / "D50"
DEFAULT_DB = ROOT / "Content" / "d50+.db"

PATCH_BASE = 0x8000
PATCH_SIZE = 448
PATCH_COUNT = 64
BLOCK = 64
NAME_OFFSET = 6 * BLOCK

CHARS = (" ABCDEFGHIJKLMNOPQRSTUVWXYZ"
         "abcdefghijklmnopqrstuvwxyz1234567890-")

_CATEGORY_ORDER_RE = re.compile(r"^(\d+)")

UNCAT = "- Uncategorized -"


def load_keywords():
    cats = []
    if not KEYWORDS.exists():
        return cats
    for line in KEYWORDS.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        name, kws = line.split("=", 1)
        words = [w.strip().lower() for w in kws.split("|") if w.strip()]
        if words:
            cats.append((name.strip(), words))
    return cats


def keyword_category(name, cats):
    low = name.lower()
    for cname, words in cats:
        if any(w in low for w in words):
            return cname
    return UNCAT

SCHEMA = """
DROP TABLE IF EXISTS PATCH;
CREATE TABLE PATCH(
  IDX INTEGER PRIMARY KEY,
  KIND TEXT,
  NAME TEXT,
  AUTHOR TEXT,
  BANK TEXT,
  SERIES TEXT,
  CATEGORY TEXT,
  CATEGORY_ORDER INTEGER,
  KWCAT TEXT,
  SOURCE_PATH TEXT,
  BANK_SHA256 TEXT,
  BANK_IDX INTEGER,
  IDX_IN_BANK INTEGER,
  MSB INTEGER,
  LSB INTEGER,
  PC INTEGER,
  ISFAVORITE INTEGER DEFAULT 0,
  DEAD INTEGER DEFAULT 0,
  FINGERPRINT TEXT,
  VALUE BLOB
);
CREATE INDEX ix_patch_cat ON PATCH(CATEGORY, IDX);
CREATE INDEX ix_patch_name ON PATCH(UPPER(TRIM(NAME)));
CREATE INDEX ix_patch_fp ON PATCH(FINGERPRINT);
CREATE INDEX ix_patch_pc ON PATCH(MSB, LSB, PC);
CREATE INDEX ix_patch_kwcat ON PATCH(KWCAT, IDX);
CREATE INDEX ix_patch_fav ON PATCH(ISFAVORITE) WHERE ISFAVORITE = 1;
"""


def is_bank_block(addr, length):
    if length != BLOCK:
        return False
    off = addr - PATCH_BASE
    if off < 0 or off >= PATCH_COUNT * PATCH_SIZE:
        return False
    return off % BLOCK == 0


def parse_sysex(raw):
    """Reassemble a D-50 DT1 dump, tolerating non-bank checksum faults."""
    mem = {}
    checksum_errors = 0
    bank_checksum_errors = 0
    messages = 0
    i = 0
    while True:
        a = raw.find(b"\xf0", i)
        if a < 0:
            break
        b = raw.find(b"\xf7", a + 1)
        if b < 0:
            break
        m = raw[a:b + 1]
        i = b + 1
        if len(m) < 10 or m[1] != 0x41 or m[3] != 0x14 or m[4] != 0x12:
            continue
        messages += 1
        addr = m[5] * 16384 + m[6] * 128 + m[7]
        data = m[8:-2]
        checksum = m[-2]
        total = m[5] + m[6] + m[7] + sum(data)
        if (128 - total % 128) % 128 != checksum:
            checksum_errors += 1
            if is_bank_block(addr, len(data)):
                bank_checksum_errors += 1
            continue
        for k, v in enumerate(data):
            mem[addr + k] = v

    patches = []
    slots = []
    for slot in range(PATCH_COUNT):
        base = PATCH_BASE + slot * PATCH_SIZE
        if all(base + off in mem for off in range(PATCH_SIZE)):
            patches.append(bytes(mem[base + off] for off in range(PATCH_SIZE)))
            slots.append(slot)
    if not patches and all(off in mem for off in range(PATCH_SIZE)):
        patches.append(bytes(mem[off] for off in range(PATCH_SIZE)))
        slots.append(0)
    return {
        "patches": patches,
        "slots": slots,
        "checksum_errors": checksum_errors,
        "bank_checksum_errors": bank_checksum_errors,
        "messages": messages,
    }


def name_of(record):
    return "".join(CHARS[b & 0x3F] for b in record[NAME_OFFSET:NAME_OFFSET + 18]).rstrip()


def category_name(folder_name):
    name = folder_name.lstrip("0123456789_")
    return name.replace("_", " ")


def category_order(folder_name):
    match = _CATEGORY_ORDER_RE.match(folder_name)
    return int(match.group(1)) if match else 10**9


def _bank_files(input_dir):
    found = []
    for path in input_dir.rglob("*"):
        if not path.is_file() or path.suffix.lower() not in (".syx", ".bin"):
            continue
        rel = path.relative_to(input_dir)
        if any(part == "__MACOSX" for part in rel.parts):
            continue
        if path.name.startswith("._"):
            continue
        folder = rel.parts[0] if len(rel.parts) > 1 else ""
        found.append(((category_order(folder), folder, rel.as_posix()), path, rel))
    found.sort(key=lambda item: item[0])
    return [(path, rel) for _key, path, rel in found]


def _load_favorites(db_path):
    if not db_path.exists():
        return {}
    try:
        con = sqlite3.connect(str(db_path))
        try:
            return {fp: int(fav) for fp, fav in con.execute(
                "SELECT FINGERPRINT, ISFAVORITE FROM PATCH")}
        finally:
            con.close()
    except sqlite3.Error:
        return {}


def sound_fingerprint(patch):
    """Hash only the bytes d5_patch_map.h reads, minus Volume (pb[32]).

    Unused padding and the display name are deliberately excluded, so a
    same-name copy that differs only there is not stored twice.
    """
    h = hashlib.sha256()
    for base, offsets in (
        (0, range(54)),          # Upper P1
        (64, range(54)),         # Upper P2
        (128, range(10, 48)),    # Upper common
        (192, range(54)),        # Lower P1
        (256, range(54)),        # Lower P2
        (320, range(10, 48)),    # Lower common
        (384, (*range(18, 32), 33, 41)),  # Patch common; 32 is Volume
    ):
        for off in offsets:
            h.update(bytes((patch[base + off],)))
    return h.digest()


def build_db(input_dir, db_path):
    input_dir = Path(input_dir)
    db_path = Path(db_path)
    files = _bank_files(input_dir)
    if not files:
        sys.exit(f"no .syx or .bin files under {input_dir}")

    favorites = _load_favorites(db_path)
    keywords = load_keywords()
    seen_banks = set()
    seen_patches = set()
    seen_name_sounds = {}
    rows = []
    cat_counts = Counter()
    duplicate_banks = 0
    duplicate_patches = 0
    checksum_errors = 0
    bank_checksum_errors = 0
    bank_count = 0
    idx = 0

    for path, rel in files:
        raw = path.read_bytes()
        bank_sha = hashlib.sha256(raw).hexdigest()
        if bank_sha in seen_banks:
            duplicate_banks += 1
            continue
        seen_banks.add(bank_sha)

        record_names = []
        if path.suffix.lower() == ".bin":
            try:
                records = d50_koa.parse_bin(raw)
            except ValueError as exc:
                sys.exit(f"{rel}: {exc}")
            if not records:
                continue
            parsed = {
                "patches": [prog for _, _name, prog in records],
                "slots": [slot for slot, _name, _prog in records],
                "checksum_errors": 0,
                "bank_checksum_errors": 0,
            }
            record_names = [name for _slot, name, _prog in records]
        else:
            parsed = parse_sysex(raw)
            checksum_errors += parsed["checksum_errors"]
            bank_checksum_errors += parsed["bank_checksum_errors"]
            if not parsed["patches"]:
                sys.exit(f"{rel}: no D-50 bank or program data")

        parts = rel.parts
        if path.suffix.lower() == ".bin":
            # A .bin bank's folder path is its category (the file name is
            # the bank). Files directly in a category folder stay in that
            # category; a subfolder appends to the category name.
            folders = parts[:-1]
            category = "/".join(category_name(p) for p in folders) if folders else ""
            order = category_order(folders[0]) if folders else 10**9
            bank = path.stem
        else:
            folder = parts[0] if len(parts) > 1 else ""
            category = category_name(folder)
            order = category_order(folder)
            bank_path = Path(*parts[1:]).with_suffix("") if len(parts) > 1 else Path(path.stem)
            bank = bank_path.as_posix()
            if bank in ("", "."):
                bank = path.stem

        current_bank = bank_count
        bank_count += 1

        for pos, (slot, patch) in enumerate(zip(parsed["slots"], parsed["patches"])):
            name = name_of(patch) or (record_names[pos] if pos < len(record_names) else "")
            fingerprint = hashlib.sha256(patch).hexdigest()
            if fingerprint in seen_patches:
                duplicate_patches += 1
                continue
            seen_patches.add(fingerprint)

            # Same-name copies can differ only in bytes the engine ignores, or
            # by a small Volume trim (within 20 points). Dedupe those by the bytes that actually
            # shape the sound; keep different names and audible edits.
            sound_key = (name.strip().lower(), sound_fingerprint(patch))
            volume = patch[NAME_OFFSET + 32]
            volumes = seen_name_sounds.setdefault(sound_key, [])
            if any(abs(volume - v) <= 20 for v in volumes):
                duplicate_patches += 1
                continue
            volumes.append(volume)

            idx += 1
            cat_counts[category] += 1
            rows.append((
                idx, "P", name, category, bank, category, category, order,
                keyword_category(name, keywords), rel.as_posix(), bank_sha, current_bank, slot,
                current_bank // 128, current_bank % 128, slot,
                1 if favorites.get(fingerprint, 0) else 0, 0, fingerprint, patch,
            ))

    db = sqlite3.connect(str(db_path))
    try:
        db.executescript(SCHEMA)
        db.executemany(
            "INSERT INTO PATCH(IDX, KIND, NAME, AUTHOR, BANK, SERIES, CATEGORY,"
            " CATEGORY_ORDER, KWCAT, SOURCE_PATH, BANK_SHA256, BANK_IDX,"
            " IDX_IN_BANK, MSB, LSB, PC, ISFAVORITE, DEAD, FINGERPRINT, VALUE)"
            " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            rows,
        )
        db.commit()
    finally:
        db.close()

    print(f"input files: {len(files)}")
    print(f"unique banks: {bank_count}")
    print(f"rows: {idx}")
    print(f"duplicate banks: {duplicate_banks}")
    print(f"duplicate patches: {duplicate_patches}")
    print(f"checksum errors: {checksum_errors} (bank: {bank_checksum_errors})")
    print("categories:")
    cat_order = {name: category_order(name.split("/")[0]) for name in cat_counts}
    for name, count in sorted(cat_counts.items(), key=lambda kv: (cat_order[kv[0]], kv[0])):
        print(f"  {name:<28} {count:6d}")

    return {
        "banks": bank_count,
        "rows": idx,
        "duplicate_banks": duplicate_banks,
        "duplicate_patches": duplicate_patches,
        "categories": dict(cat_counts),
        "checksum_errors": checksum_errors,
        "bank_checksum_errors": bank_checksum_errors,
    }


def main():
    input_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_INPUT
    db_path = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_DB
    stats = build_db(input_dir, db_path)
    print(f"DB: {db_path} ({stats['rows']} rows)")


if __name__ == "__main__":
    main()
