// dxc.exe <in.hlsl> <out> <entry> <profile> [argument]...: HLSL to DXIL with a dxcompiler.dll beside the program.
// gfx/shaders/compile.py builds and runs it.
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <stdio.h>

// what is used of dxcapi.h (github.com/microsoft/DirectXShaderCompiler): the slots before are only counted
typedef struct { const void *ptr; SIZE_T size; UINT32 codepage; } Buffer;
typedef struct Blob Blob;
struct Blob { struct { void *qi, *addref, *release; const void *(WINAPI *ptr)(Blob *); SIZE_T (WINAPI *size)(Blob *); } *v; };
typedef struct Result Result;
struct Result {
  struct {
    void *qi, *addref, *release;
    HRESULT (WINAPI *status)(Result *, HRESULT *);
    HRESULT (WINAPI *result)(Result *, Blob **);
    HRESULT (WINAPI *errors)(Result *, Blob **);
  } *v;
};
typedef struct Compiler Compiler;
struct Compiler {
  struct {
    void *qi, *addref, *release;
    HRESULT (WINAPI *compile)(Compiler *, const Buffer *, const WCHAR **, UINT32, void *include, REFIID, void **);
  } *v;
};
DEFINE_GUID(CLSID_Compiler, 0x73e22d93, 0xe6ce, 0x47f3, 0xb5, 0xbf, 0xf0, 0x66, 0x4f, 0x39, 0xc1, 0xb0);
DEFINE_GUID(IID_Compiler3, 0x228b4687, 0x5a6a, 0x4730, 0x90, 0x0c, 0x97, 0x02, 0xb2, 0x20, 0x3f, 0x54);
DEFINE_GUID(IID_Result, 0x58346cda, 0xdde7, 0x4497, 0x94, 0x61, 0x6f, 0x87, 0xaf, 0x5e, 0x06, 0x59);

static int fail(const char *what, HRESULT r) {
  fprintf(stderr, "[RED] dxc: %s: %#lx\n", what, (unsigned long)r);
  return 1;
}

int wmain(int argc, WCHAR **argv) {
  if (argc < 5) return fail("usage: dxc.exe <in.hlsl> <out> <entry> <profile> [argument]...", 0);
  FILE *f = _wfopen(argv[1], L"rb");
  static char text[1 << 20];
  if (!f) return fail("cannot open the source", GetLastError());
  const Buffer source = {text, fread(text, 1, sizeof text, f), CP_UTF8};
  fclose(f);
  if (source.size == sizeof text) return fail("the source is too long", 0);
  HMODULE dll = LoadLibraryW(L"dxcompiler.dll");
  if (!dll) return fail("no dxcompiler.dll", GetLastError());
  HRESULT (WINAPI *create)(REFCLSID, REFIID, void **) = (void *)GetProcAddress(dll, "DxcCreateInstance");
  Compiler *compiler;
  HRESULT r = create ? create(&CLSID_Compiler, &IID_Compiler3, (void **)&compiler) : E_FAIL;
  if (r < 0) return fail("DxcCreateInstance", r);
  const WCHAR *args[64] = {argv[1], L"-E", argv[3], L"-T", argv[4]};
  UINT32 n = 5;
  for (int i = 5; i < argc && n < 64; i++) args[n++] = argv[i];
  Result *result;
  Blob *blob;
  HRESULT status;
  if ((r = compiler->v->compile(compiler, &source, args, n, NULL, &IID_Result, (void **)&result)) < 0) return fail("Compile", r);
  if (result->v->errors(result, &blob) >= 0 && blob && blob->v->size(blob) > 1) fprintf(stderr, "%s\n", (const char *)blob->v->ptr(blob));
  if ((r = result->v->status(result, &status)) < 0 || status < 0) return fail("the shader does not compile", r < 0 ? r : status);
  if ((r = result->v->result(result, &blob)) < 0 || !blob) return fail("no object", r);
  if (!(f = _wfopen(argv[2], L"wb")) || fwrite(blob->v->ptr(blob), 1, blob->v->size(blob), f) != blob->v->size(blob) || fclose(f))
    return fail("cannot write the object", GetLastError());
  return 0;
}
