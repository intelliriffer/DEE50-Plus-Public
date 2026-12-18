"""Read Roland D-50 VST KoaBankFile (.bin) banks and single programs.

The VST writes banks as: 22-byte header ``KoaBankFile00003PG-D50`` followed
by 64 records of 20 ASCII name bytes + 448 program bytes. The 448 bytes are
stored in the VST's order (UP1, UP2, LP1, LP2, UC, LC, Patch) and the name
fields of UC/LC/Patch are ASCII, not D-50 codes. This module reverses both
so the normal database builder can consume the records unchanged.
"""

from __future__ import annotations

PATCH_SIZE = 448
BLOCK = 64
KOA_SLOTS = 64
KOA_NAME = 20
KOA_RECORD = KOA_NAME + PATCH_SIZE
KOA_HEADER = b"KoaBankFile00003PG-D50"

CHARS = (" ABCDEFGHIJKLMNOPQRSTUVWXYZ"
         "abcdefghijklmnopqrstuvwxyz1234567890-")


def _code_from_ascii(value: int) -> int:
    char = chr(value) if 32 <= value < 127 else ""
    if char in CHARS:
        return CHARS.index(char) & 0x3F
    return value & 0x3F


def _name_field(field: bytes, count: int) -> bytearray:
    """The VST stores these name bytes as ASCII; restore D-50 codes.

    A field that has no byte above 0x3F is already in code form (some
    third-party tools write that way), so leave it alone.
    """
    out = bytearray(field)
    if any(b > 0x3F for b in out[:count]):
        for k in range(min(count, len(out))):
            out[k] = _code_from_ascii(out[k])
    return out


def decode_record(record: bytes) -> bytes:
    """Reverse one 468-byte VST record into a 448-byte D-50 program."""
    if len(record) != KOA_RECORD:
        raise ValueError(f"expected {KOA_RECORD}-byte record, got {len(record)}")
    koa = record[KOA_NAME:KOA_NAME + PATCH_SIZE]
    prog = bytearray(PATCH_SIZE)
    prog[0:64] = koa[0:64]        # UP1
    prog[64:128] = koa[64:128]    # UP2
    prog[192:256] = koa[128:192]  # LP1
    prog[256:320] = koa[192:256]  # LP2
    uc = _name_field(koa[256:320], 10)
    lc = _name_field(koa[320:384], 10)
    pb = _name_field(koa[384:448], 18)
    prog[128:192] = uc
    prog[320:384] = lc
    prog[384:448] = pb
    return bytes(prog)


def record_name(record: bytes) -> str:
    return record[:KOA_NAME].rstrip(b" \x00").decode("latin1", "replace").strip()


def is_koa_bank(raw: bytes) -> bool:
    return raw.startswith(KOA_HEADER) and len(raw) >= 22 + KOA_RECORD


def parse_koa_bank(raw: bytes):
    """Return [(slot, record_name, 448-byte program)] for non-empty slots."""
    if not raw.startswith(KOA_HEADER):
        raise ValueError("not a KoaBankFile")
    body = raw[len(KOA_HEADER):]
    if len(body) % KOA_RECORD:
        raise ValueError(f"KoaBankFile body is not a multiple of {KOA_RECORD}")
    slots = len(body) // KOA_RECORD
    if slots > KOA_SLOTS:
        raise ValueError(f"KoaBankFile has {slots} slots (max {KOA_SLOTS})")
    out = []
    for slot in range(slots):
        rec = body[slot * KOA_RECORD:(slot + 1) * KOA_RECORD]
        prog = decode_record(rec)
        if not any(prog):
            continue
        out.append((slot, record_name(rec), prog))
    return out


def parse_bin(raw: bytes):
    """Parse a Koa bank, a raw 64-program bank, or one 448-byte program."""
    if is_koa_bank(raw):
        return parse_koa_bank(raw)
    if len(raw) == PATCH_SIZE:
        return [(0, "", raw)] if any(raw) else []
    if len(raw) == KOA_SLOTS * PATCH_SIZE:
        out = []
        for slot in range(KOA_SLOTS):
            prog = raw[slot * PATCH_SIZE:(slot + 1) * PATCH_SIZE]
            if any(prog):
                out.append((slot, "", prog))
        return out
    raise ValueError(
        "unrecognized .bin: expected a KoaBankFile bank, "
        f"a {KOA_SLOTS * PATCH_SIZE}-byte raw bank, or one {PATCH_SIZE}-byte program"
    )
