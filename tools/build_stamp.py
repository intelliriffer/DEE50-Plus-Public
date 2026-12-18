#!/usr/bin/env python3
"""Build ID: 6-digit hex HHMMSS + normal date string (no time)."""
from datetime import datetime
from pathlib import Path

root = Path(__file__).resolve().parent.parent
now = datetime.now()
months = ("Jan", "Feb", "Mar", "Apr", "May", "Jun",
          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec")
time_hex = f"{now.hour:02X}{now.minute:02X}{now.second:02X}"
date_part = f"{now.day:02d}-{months[now.month - 1]}-{now.year % 100:02d}"
build = f"{time_hex} {date_part}"

header = root / "build" / "build_stamp.h"
header.parent.mkdir(parents=True, exist_ok=True)
header.write_text(
    "#pragma once\n"
    f'#define D50_BUILD_ID "{build}"\n'
)
(root / "build.txt").write_text(f"Build: {build}\n")
print(f"build {build}")
