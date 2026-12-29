# Survey

What `recomp/generate.py` has to know about the two files, found by analysis with Ghidra and `tools/`. Numbers only, no code and no names.
All addresses are relative to the start of the image.

| File | Of | What it has |
|---|---|---|
| `*.entries.tsv` | `witcher3.exe`, `PhysX3Common_x64.dll` | starts of functions and how each was found |
| `*.bodies.tsv` | | ranges of code that belong to each function |
| `*.jump-tables.tsv` | | jumps through a table and where they go |

Of version 5.02 only; the README of the repository has the SHA-256 of both files.
