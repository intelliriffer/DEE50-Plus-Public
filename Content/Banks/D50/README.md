# D-50 patch banks

Place your own D-50 patch banks (`.syx` or `.bin`) in this folder, optionally
in category subfolders. No SysEx or bank files are included with DEE-50+.

After adding banks, build the database from the repository root:

```bash
python3 tools/build_db_d50.py Content/Banks/D50 Content/d50+.db
```

`Content/d50+.db` is generated locally and is not tracked in git.

Source code and updates:
https://github.com/intelliriffer/DEE50-Plus-Public

Brought to you by: MockbaMod Devs.
