@echo off
rem eh.exe with MSVC and its static CRT. Run from a Developer Command Prompt (x64), in an empty folder:
rem   <repo>\tests\fixtures\eh\build.cmd <repo>\tests\fixtures\eh\eh.cpp
rem eh_c.c (next to eh.cpp) is compiled as C, eh_fh3.cpp with /d2FH4- (FH3 tables). eh_asm.obj must be in the folder: it is assembled on the Mac
rem from eh_asm.s (README).  /Brepro makes the build repeatable; /MAP gives the RVAs of the CRT's handlers for recomp/overrides.
cl /nologo /O2 /EHsc /MT /GS /Brepro /d2FH4- /c "%~dp1eh_fh3.cpp" || exit /b 1
cl /nologo /O2 /EHsc /MT /GS /Brepro "%~1" "%~dp1eh_c.c" eh_fh3.obj eh_asm.obj /Fe:eh.exe /link /MAP:eh.map /Brepro /INCREMENTAL:NO || exit /b 1
for %%m in (dispatch unwind regs unhandled) do (
  .\eh.exe %%m > expected-%%m.txt
  call echo %%m exit %%ERRORLEVEL%%
)
