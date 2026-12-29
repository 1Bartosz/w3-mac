// Stand-in for vcruntime140.dll: exports the EH entry points so that the test image
// imports them the way an MSVC-built game does (a jmp [IAT] thunk per handler).
__declspec(dllexport) int __CxxFrameHandler3(void *a, void *b, void *c, void *d) { return 1; }
__declspec(dllexport) int __C_specific_handler(void *a, void *b, void *c, void *d) { return 1; }
__declspec(dllexport) void _CxxThrowException(void *a, void *b) {}
__declspec(dllexport) void _purecall(void) {}
