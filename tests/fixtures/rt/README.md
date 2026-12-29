# Fixture `rt`: small PE files for the runtime

`rt.exe` with `w3test.dll` tests the runtime, `win.exe` the functions of `host/w3win`. `build.sh` builds them on the Mac without
Windows and without a CRT (clang-cl and lld-link of Homebrew); with `/Brepro` the result is always the same. Each line of the
output is one check. No address, time or other value that depends on the machine is printed.

```bash
tests/fixtures/rt/build.sh ~/w3-work/bin/rt-fixture
```

## `rt.exe`

| Step in `rt.c` | What it checks |
|---|---|
| 1 | `__declspec(thread)` and a TLS callback before the entry point |
| 2 | `TlsAlloc`, `FlsAlloc` with a destructor |
| 3 | a suspended thread, waiting for it, its own TLS, `DLL_THREAD_ATTACH/DETACH`, destructors of FLS |
| 4 | an import with 6 arguments of int, float and double, and a `double` as the result |
| 5 | a DLL that calls back into the program with 5 arguments |
| 6 | `GetModuleHandleW(NULL)` and `GetProcAddress`, also for a name that is not there |
| 7 | a call through a pointer outside every image; `--no-unknown` leaves it out |

[expected.txt](expected.txt) is the output of `rt.exe --no-unknown`, byte for byte the same on Windows 11 and here. Without
`--no-unknown` the runtime must print a `[RED] ` line about the unknown address and end the process before `rt: end`.

## `win.exe`

One property of a Windows function per line: time, processes, text, memory, locks, objects, threads, files, windows, standard handles.
[expected-win.txt](expected-win.txt) is its output on Windows 11, and `w3win` must give the same. It is started with `--check`,
stdout to a file and stdin from `NUL` (`/dev/null`). `tests/runtime/host_unit.c` checks what cannot be compared with Windows.

On Windows, through `cmd`, as PowerShell 5 would write the output as UTF-16. No space before `<`: the program checks how its command line ends.

```powershell
cmd /v:on /c ".\rt.exe --no-unknown > out.txt & echo exit=!errorlevel!"
cmd /v:on /c ".\win.exe --check<NUL>out-win.txt& echo exit=!errorlevel!"
fc.exe /b out-win.txt <repository>\tests\fixtures\rt\expected-win.txt
```

## `qpcsleep.exe`

Not a test but a measurement by hand: does `QueryPerformanceCounter` go on while Windows sleeps? Start it in a `cmd` window, let
the machine sleep for 2 minutes and wake it. On Windows 11 with Modern Standby it does.

## Without Ghidra

`generate.py` reads `<survey>/<name>.{entries,bodies,jump-tables}.tsv`. For a small PE [small_pe_survey.py](../../../tools/small_pe_survey.py) makes them from the file alone:

```bash
uv run tools/small_pe_survey.py ~/w3-work/bin/rt-fixture/rt.exe --survey ~/w3-work/survey/rt-fixture --name rt
uv run recomp/generate.py ~/w3-work/bin/rt-fixture/rt.exe --survey ~/w3-work/survey/rt-fixture --name rt
```
