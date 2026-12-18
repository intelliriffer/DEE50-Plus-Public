DEE-50+ ROM FOLDER
==================

Put your own official Roland D-50 ROM .bin files in this folder
(Content/ROMs/).

Recommended file names (the plugin identifies them by content, so the
names do not have to match exactly):

  Roland D-50 V2.22.bin                 program EPROM, 64 KiB
  Roland-D50-PCM-ROM-A-IC30.bin         PCM ROM A, 256 KiB
  Roland-D50-PCM-ROM-B-IC29.bin         PCM ROM B, 256 KiB

Or the combined PCM image:

  Roland-D50-PCM-ROM-IC30.bin           PCM ROM A+B, 512 KiB

Doubled 512 KiB dumps of A or B are accepted and folded automatically.

No ROM files are included with DEE-50+.

DEE-50+ reads the PCM data from these ROM files and builds its internal
working sample data at startup.

Source code and updates:
https://github.com/intelliriffer/DEE50-Plus-Public

Brought to you by: MockbaMod Devs.
