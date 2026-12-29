# Fixture `dll`: an exe and its DLL in one library

`two.exe` imports from `guest.dll`, as `witcher3.exe` does from `PhysX3Common_x64.dll`. `build.sh` builds both on the Mac, without Windows
and without a CRT. Each line of the output is one check; the head of [two.c](two.c) lists them.

`tests/test_runtime.py` translates both with `recomp/generate.py --module`, runs them under `w3run` and compares the output with
[expected.txt](expected.txt). Then it changes the `TimeDateStamp` of the DLL: `w3run` must refuse to start.

`expected.txt` was written from the rules of Windows and has not been compared with a run there. Windows may count more
`DLL_THREAD_ATTACH`, as its loader has threads of its own.
