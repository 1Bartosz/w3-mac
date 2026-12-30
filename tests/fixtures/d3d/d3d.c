// d3d.exe: a D3D12 sample as a Windows program, for the COM bridge (host/w3dx). It is
// recompiled like the game, so every call goes through the tables of x86 addresses the bridge makes. After
// the sample's frames it checks what the sample does not use: the object of the game in the library's hands,
// structures by value and returned ones, float and stack arguments, strings, arrays, pipeline streams and
// shared event handles. Each check prints a line ending in OK or WRONG. No CRT (build.sh), so it has its own printf.
#include "triangle.c"
#include <stdarg.h>

// ---- the little of a CRT the sample needs
int _fltused;
void *memcpy(void *to, const void *from, size_t n) { __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(n) :: "memory"); return to - n; }
void *memset(void *to, int v, size_t n) { __asm__ volatile("rep stosb" : "+D"(to), "+c"(n) : "a"(v) : "memory"); return to - n; }
int memcmp(const void *a, const void *b, size_t n) {
  for (const unsigned char *x = a, *y = b; n; n--, x++, y++) if (*x != *y) return *x - *y;
  return 0;
}
static char text[4096];
static int put(int at, const char *s, int n) { while (n-- > 0 && at < (int)sizeof text) text[at++] = *s++; return at; }
static int number(char *out, unsigned long long v, int base) {  // digits into out, returns how many
  char t[24]; int n = 0, i = 0;
  do t[n++] = "0123456789abcdef"[v % base]; while (v /= base);
  while (n) out[i++] = t[--n];
  return i;
}
static void print(const char *f, va_list a) {
  int at = 0;
  for (; *f; f++) {
    if (*f != '%') { at = put(at, f, 1); continue; }
    int left = 0, width = 0, precision = 6, n = 0, wide = 0, hash = 0;
    char b[64]; const char *s = b;
    for (f++; *f == '-' || *f == '#'; f++) *f == '-' ? (left = 1) : (hash = 1);
    for (; *f >= '0' && *f <= '9'; f++) width = width * 10 + *f - '0';
    if (*f == '.') for (precision = 0, f++; *f >= '0' && *f <= '9'; f++) precision = precision * 10 + *f - '0';
    for (; *f == 'l'; f++) wide++;
    switch (*f) {
    case 's': s = va_arg(a, const char *); while (s[n]) n++; break;
    case 'd': { int v = va_arg(a, int); if (v < 0) b[n++] = '-'; n += number(b + n, v < 0 ? -(long long)v : v, 10); break; }
    case 'u': n = number(b, wide ? va_arg(a, unsigned long long) : va_arg(a, unsigned), 10); break;
    case 'x': if (hash) b[n++] = '0', b[n++] = 'x'; n += number(b + n, va_arg(a, unsigned), 16); break;
    case 'f': {
      double v = va_arg(a, double), half = 0.5;
      if (v < 0) b[n++] = '-', v = -v;
      for (int i = 0; i < precision; i++) half /= 10;
      v += half;
      n += number(b + n, (unsigned long long)v, 10);
      if (precision) b[n++] = '.';
      for (v -= (unsigned long long)v; precision--; v -= (int)v) b[n++] = '0' + (int)(v *= 10);
      break;
    }
    default: b[n++] = '%';
    }
    for (int i = n; !left && i < width; i++) at = put(at, " ", 1);
    at = put(at, s, n);
    for (int i = n; left && i < width; i++) at = put(at, " ", 1);
  }
  DWORD done;
  WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, at, &done, NULL);
}
int __cdecl printf(const char *f, ...) { va_list a; va_start(a, f); print(f, a); va_end(a); return 0; }
int __cdecl fprintf(FILE *to, const char *f, ...) { (void)to; va_list a; va_start(a, f); print(f, a); va_end(a); return 0; }
#undef stderr
FILE *__cdecl __acrt_iob_func(unsigned i) { (void)i; return NULL; }

// ---- the checks
static int bad;
static void check(int ok, const char *what) { printf("%-34s %s\n", what, ok ? "OK" : "[RED] WRONG"); bad += !ok; }
#define TRY(call) do { HRESULT hr_ = (call); if (FAILED(hr_)) { printf("[RED] %s: %#x\n", #call, (unsigned)hr_); bad++; return; } } while (0)

typedef struct { const IUnknownVtbl *lpVtbl; LONG refs, deleted; } Own;  // an object of the program
static HRESULT WINAPI own_query(IUnknown *u, REFIID iid, void **out) { (void)u; (void)iid; *out = NULL; return E_NOINTERFACE; }
static ULONG WINAPI own_addref(IUnknown *u) { return InterlockedIncrement(&((Own *)u)->refs); }
static ULONG WINAPI own_release(IUnknown *u) { LONG n = InterlockedDecrement(&((Own *)u)->refs); if (!n) ((Own *)u)->deleted = 1; return n; }
static const IUnknownVtbl own_table = {own_query, own_addref, own_release};
static const GUID key = {0x3f1c62a4, 0x9d0e, 0x4b57, {0x8a, 0x11, 0x5e, 0x27, 0x60, 0x9b, 0xc4, 0xd3}};

static void objects(void) {
  IUnknown *a, *b, *none = (IUnknown *)1;
  TRY(ID3D12Device_QueryInterface(device, &IID_IUnknown, (void **)&a));
  ID3D12Device2 *device2;
  TRY(ID3D12Device_QueryInterface(device, &IID_ID3D12Device2, (void **)&device2));
  TRY(ID3D12Device2_QueryInterface(device2, &IID_IUnknown, (void **)&b));
  check(a == b, "same object, same address");
  IUnknown_Release(a), IUnknown_Release(b), ID3D12Device2_Release(device2);
  check(ID3D12Device_QueryInterface(device, &key, (void **)&none) == E_NOINTERFACE && !none, "unknown interface");

  ID3D12Fence *fence;
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  check(ID3D12Fence_SetName(fence, L"p\x142ot \x1F600") == S_OK, "name of an object");
  Own own = {&own_table, 1, 0};
  TRY(ID3D12Fence_SetPrivateDataInterface(fence, &key, (IUnknown *)&own));
  check(own.refs == 2, "game's object: the library has a ref");
  void *back = NULL;
  UINT size = sizeof back;
  TRY(ID3D12Fence_GetPrivateData(fence, &key, &size, &back));
  check(back == &own && own.refs == 3, "game's object: the same comes back");
  own_release((IUnknown *)&own);
  ID3D12Fence_Release(fence);
  check(own.refs == 1 && !own.deleted, "game's object: let go with its owner");
}

static void dxgi(void) {
  IDXGIFactory *old;
  IDXGIAdapter1 *adapter;
  IDXGIFactory4 *factory;
  TRY(CreateDXGIFactory2(0, &IID_IDXGIFactory, (void **)&old));
  // the game does this: a newer method through the pointer of the older interface
  TRY(IDXGIFactory1_EnumAdapters1((IDXGIFactory1 *)old, 0, &adapter));
  TRY(IDXGIFactory_QueryInterface(old, &IID_IDXGIFactory4, (void **)&factory));
  check((void *)factory == (void *)old, "factory: one table");
  DXGI_ADAPTER_DESC1 d = {0}, e = {0};
  TRY(IDXGIAdapter1_GetDesc1(adapter, &d));
  int plain = d.Description[0] != 0;
  for (int i = 0; i < 128 && d.Description[i]; i++) plain &= d.Description[i] < 0x250;
  check(plain && d.Description[1] && d.DedicatedVideoMemory >> 30, "adapter description");
  IDXGIAdapter1 *again;
  TRY(IDXGIFactory4_EnumAdapterByLuid(factory, d.AdapterLuid, &IID_IDXGIAdapter1, (void **)&again));
  TRY(IDXGIAdapter1_GetDesc1(again, &e));
  check(!memcmp(&d, &e, sizeof d), "struct by value (LUID)");
  IDXGIAdapter1 *last = (IDXGIAdapter1 *)1;
  check(IDXGIFactory4_EnumAdapters1(factory, 99, &last) == DXGI_ERROR_NOT_FOUND, "no adapter 99");
  IDXGIAdapter1_Release(adapter), IDXGIAdapter1_Release(again), IDXGIFactory4_Release(factory), IDXGIFactory_Release(old);
}

#define SUB(T, name) struct { __declspec(align(8)) D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type; T v; } name
static void pipeline(ID3D12RootSignature **root) {
  D3D12_ROOT_PARAMETER parameter = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV};
  D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {.Version = D3D_ROOT_SIGNATURE_VERSION_1_0,
      .Desc_1_0 = {1, &parameter, 0, NULL, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT}};
  ID3DBlob *blob, *error = NULL;
  TRY(D3D12SerializeVersionedRootSignature(&desc, &blob, &error));
  TRY(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                       &IID_ID3D12RootSignature, (void **)root));
  ID3D10Blob_Release(blob);
  desc.Version = 77;
  blob = NULL;
  check(FAILED(D3D12SerializeVersionedRootSignature(&desc, &blob, &error)) && !blob, "wrong description refused");

  const D3D12_INPUT_ELEMENT_DESC layout[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, 0, 0},
                                             {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, 0, 0}};
  struct {  // the root signature after members of other sizes: the bridge has to find it
    SUB(UINT, mask); SUB(D3D12_PRIMITIVE_TOPOLOGY_TYPE, topology); SUB(D3D12_INPUT_LAYOUT_DESC, layout);
    SUB(struct D3D12_RT_FORMAT_ARRAY, formats); SUB(D3D12_SHADER_BYTECODE, vs); SUB(ID3D12RootSignature *, root);
    SUB(D3D12_SHADER_BYTECODE, ps);
  } s = {{D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK, ~0u},
         {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE},
         {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT, {layout, 2}},
         {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, {{DXGI_FORMAT_R8G8B8A8_UNORM}, 1}},
         {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS, {vs_code, sizeof vs_code}},
         {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, *root},
         {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, {ps_code, sizeof ps_code}}};
  ID3D12Device2 *device2;
  ID3D12PipelineState *state;
  TRY(ID3D12Device_QueryInterface(device, &IID_ID3D12Device2, (void **)&device2));
  D3D12_PIPELINE_STATE_STREAM_DESC stream = {sizeof s, &s};
  HRESULT made = ID3D12Device2_CreatePipelineState(device2, &stream, &IID_ID3D12PipelineState, (void **)&state);
  check(made == S_OK && s.root.v == *root, "pipeline from a stream");
  if (made == S_OK) ID3D12PipelineState_Release(state);
  ID3D12Device2_Release(device2);
}

// A compute shader copies a texture, its pipeline made in the three ways there are. host/w3dx/shaders.cpp can put
// another one in: tests/test_com.py makes it do so with this one, which then has to show in each of the three.
static const DWORD copy_code[] = {
#include "copy.inc"
};
static void compute(void) {
  enum { SIDE = 8, PITCH = 256, WAYS = 3 };
  static const char *const names[WAYS] = {"shader: plain pipeline", "shader: pipeline from a stream", "shader: pipeline from a library"};
  const D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 6, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 4, 0, 0, 6}};
  D3D12_ROOT_PARAMETER parameter = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {2, ranges}};
  const D3D12_ROOT_SIGNATURE_DESC root_desc = {1, &parameter, 0, NULL, D3D12_ROOT_SIGNATURE_FLAG_NONE};
  ID3DBlob *blob, *error = NULL;
  ID3D12RootSignature *root;
  TRY(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error));
  TRY(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature, (void **)&root));
  ID3D10Blob_Release(blob);

  const D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {.pRootSignature = root, .CS = {copy_code, sizeof copy_code}};
  struct { SUB(D3D12_SHADER_BYTECODE, cs); SUB(ID3D12RootSignature *, root); } s = {
      {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS, {copy_code, sizeof copy_code}}, {D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, root}};
  const D3D12_PIPELINE_STATE_STREAM_DESC stream = {sizeof s, &s};
  ID3D12Device2 *device2;
  ID3D12PipelineLibrary *library;
  ID3D12PipelineState *state[WAYS];
  TRY(ID3D12Device_QueryInterface(device, &IID_ID3D12Device2, (void **)&device2));
  TRY(ID3D12Device_CreateComputePipelineState(device, &desc, &IID_ID3D12PipelineState, (void **)&state[0]));
  TRY(ID3D12Device2_CreatePipelineState(device2, &stream, &IID_ID3D12PipelineState, (void **)&state[1]));
  TRY(ID3D12Device2_CreatePipelineLibrary(device2, NULL, 0, &IID_ID3D12PipelineLibrary, (void **)&library));
  TRY(ID3D12PipelineLibrary_StorePipeline(library, L"kopia", state[0]));
  TRY(ID3D12PipelineLibrary_LoadComputePipeline(library, L"kopia", &desc, &IID_ID3D12PipelineState, (void **)&state[2]));
  check(desc.CS.pShaderBytecode == copy_code && s.cs.v.pShaderBytecode == copy_code, "shader: game's description unchanged");

  ID3D12CommandQueue *queue;
  ID3D12CommandAllocator *allocator;
  ID3D12GraphicsCommandList *work;
  ID3D12Fence *fence;
  ID3D12DescriptorHeap *heap;
  ID3D12Resource *from, *to, *upload, *readback[WAYS];
  const D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 10, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
  TRY(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  TRY(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator));
  TRY(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&work));
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  TRY(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&heap));
  const D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, up = {.Type = D3D12_HEAP_TYPE_UPLOAD}, down = {.Type = D3D12_HEAP_TYPE_READBACK};
  const D3D12_RESOURCE_DESC buffer = buffer_desc(PITCH * SIDE);
  const D3D12_RESOURCE_DESC texture = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                                       .MipLevels = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .SampleDesc = {1, 0},
                                       .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
  TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &texture, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&from));
  TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &texture, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, NULL, &IID_ID3D12Resource, (void **)&to));
  TRY(ID3D12Device_CreateCommittedResource(device, &up, 0, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&upload));
  float *p;
  TRY(ID3D12Resource_Map(upload, 0, NULL, (void **)&p));
  for (int i = 0; i < SIDE * PITCH / 4; i++) p[i] = (float)(i % 4 + 1);  // 1 2 3 4 in every pixel

  D3D12_CPU_DESCRIPTOR_HANDLE cpu;
  D3D12_GPU_DESCRIPTOR_HANDLE table;
  heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &cpu);
  heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(heap, &table);
  const UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  const D3D12_SHADER_RESOURCE_VIEW_DESC read = {.Format = texture.Format, .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D,
                                                .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, .Texture2D = {.MipLevels = 1}};
  const D3D12_UNORDERED_ACCESS_VIEW_DESC write = {.Format = texture.Format, .ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D};
  for (int i = 0; i < 6; i++) ID3D12Device_CreateShaderResourceView(device, i ? NULL : from, &read, (D3D12_CPU_DESCRIPTOR_HANDLE){cpu.ptr + i * step});
  for (int i = 0; i < 4; i++) ID3D12Device_CreateUnorderedAccessView(device, i ? NULL : to, NULL, &write, (D3D12_CPU_DESCRIPTOR_HANDLE){cpu.ptr + (6 + i) * step});

  const D3D12_PLACED_SUBRESOURCE_FOOTPRINT rows = {0, {texture.Format, SIDE, SIDE, 1, PITCH}};
  const D3D12_TEXTURE_COPY_LOCATION into = {from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}},
      source = {upload, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = rows}},
      result = {to, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}};
#define MOVE(what, a, b) (D3D12_RESOURCE_BARRIER){.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, \
    .Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_##a, D3D12_RESOURCE_STATE_##b}}
  D3D12_RESOURCE_BARRIER b = MOVE(from, COPY_DEST, NON_PIXEL_SHADER_RESOURCE);
  ID3D12GraphicsCommandList_CopyTextureRegion(work, &into, 0, 0, 0, &source, NULL);
  ID3D12GraphicsCommandList_ResourceBarrier(work, 1, &b);
  ID3D12GraphicsCommandList_SetDescriptorHeaps(work, 1, &heap);
  ID3D12GraphicsCommandList_SetComputeRootSignature(work, root);
  ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(work, 0, table);
  for (int i = 0; i < WAYS; i++) {
    TRY(ID3D12Device_CreateCommittedResource(device, &down, 0, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&readback[i]));
    const D3D12_TEXTURE_COPY_LOCATION back = {readback[i], D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = rows}};
    ID3D12GraphicsCommandList_SetPipelineState(work, state[i]);
    ID3D12GraphicsCommandList_Dispatch(work, 1, 1, 1);
    b = MOVE(to, UNORDERED_ACCESS, COPY_SOURCE);
    ID3D12GraphicsCommandList_ResourceBarrier(work, 1, &b);
    ID3D12GraphicsCommandList_CopyTextureRegion(work, &back, 0, 0, 0, &result, NULL);
    b = MOVE(to, COPY_SOURCE, UNORDERED_ACCESS);
    ID3D12GraphicsCommandList_ResourceBarrier(work, 1, &b);
  }
  TRY(ID3D12GraphicsCommandList_Close(work));
  ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&work);
  HANDLE done = CreateEventW(NULL, TRUE, FALSE, NULL);
  TRY(ID3D12Fence_SetEventOnCompletion(fence, 1, done));
  TRY(ID3D12CommandQueue_Signal(queue, fence, 1));
  const int in_time = WaitForSingleObject(done, 5000) == WAIT_OBJECT_0;
  for (int i = 0; i < WAYS; i++) {
    TRY(ID3D12Resource_Map(readback[i], 0, NULL, (void **)&p));
    int same = in_time;
    for (int k = 0; k < SIDE * 4; k++) same &= p[(SIDE - 1) * PITCH / 4 + k] == (float)(k % 4 + 1);
    check(same, names[i]);
    ID3D12Resource_Release(readback[i]), ID3D12PipelineState_Release(state[i]);
  }
  CloseHandle(done);
  ID3D12PipelineLibrary_Release(library), ID3D12Device2_Release(device2), ID3D12RootSignature_Release(root), ID3D12DescriptorHeap_Release(heap);
  ID3D12Resource_Release(from), ID3D12Resource_Release(to), ID3D12Resource_Release(upload), ID3D12Fence_Release(fence);
  ID3D12GraphicsCommandList_Release(work), ID3D12CommandAllocator_Release(allocator), ID3D12CommandQueue_Release(queue);
}

// 20 depth textures: barriers in one array, a clear with a float and stack arguments, one read back
static void depth(void) {
  enum { N = 20, SIDE = 64, PITCH = 256 };
  ID3D12Resource *t[N], *readback;
  ID3D12DescriptorHeap *heap;
  D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, cpu = {.Type = D3D12_HEAP_TYPE_READBACK};
  D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIDE, .Height = SIDE, .DepthOrArraySize = 1,
                              .MipLevels = 1, .Format = DXGI_FORMAT_D32_FLOAT, .SampleDesc = {1, 0},
                              .Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL}, got;
  D3D12_RESOURCE_ALLOCATION_INFO info = {0};
  device->lpVtbl->GetResourceAllocationInfo(device, &info, 0, 1, &desc);
  check(info.SizeInBytes >= SIDE * SIDE * 4 && info.Alignment >= 4096, "returned struct: size");
  D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, N, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
  TRY(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&heap));
  D3D12_CPU_DESCRIPTOR_HANDLE first;
  heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &first);
  const UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
  D3D12_RESOURCE_BARRIER b[N];
  for (int i = 0; i < N; i++) {
    TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL, &IID_ID3D12Resource, (void **)&t[i]));
    ID3D12Device_CreateDepthStencilView(device, t[i], NULL, (D3D12_CPU_DESCRIPTOR_HANDLE){first.ptr + i * step});
    b[i] = (D3D12_RESOURCE_BARRIER){.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                                    .Transition = {t[i], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                                   D3D12_RESOURCE_STATE_COPY_SOURCE}};
  }
  t[0]->lpVtbl->GetDesc(t[0], &got);
  check(got.Width == SIDE && got.Format == DXGI_FORMAT_D32_FLOAT && got.Flags == desc.Flags, "returned struct: description");
  D3D12_RESOURCE_DESC buffer = buffer_desc(PITCH * SIDE);
  TRY(ID3D12Device_CreateCommittedResource(device, &cpu, 0, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&readback));

  ID3D12CommandQueue *queue;
  ID3D12CommandAllocator *allocator;
  ID3D12GraphicsCommandList *work;
  ID3D12Fence *fence;
  D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  TRY(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  TRY(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator));
  TRY(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&work));
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  const D3D12_RECT half = {0, 0, SIDE / 2, SIDE};
  for (int i = 0; i < N; i++) {
    const D3D12_CPU_DESCRIPTOR_HANDLE view = {first.ptr + i * step};
    ID3D12GraphicsCommandList_ClearDepthStencilView(work, view, D3D12_CLEAR_FLAG_DEPTH, 0.75f, 0, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(work, view, D3D12_CLEAR_FLAG_DEPTH, (float)i / N, 0, 1, &half);
  }
  ID3D12GraphicsCommandList_ResourceBarrier(work, N, b);
  const D3D12_TEXTURE_COPY_LOCATION from = {t[N - 1], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}},
      to = {readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = {0, {DXGI_FORMAT_R32_FLOAT, SIDE, SIDE, 1, PITCH}}}};
  ID3D12GraphicsCommandList_CopyTextureRegion(work, &to, 0, 0, 0, &from, NULL);
  TRY(ID3D12GraphicsCommandList_Close(work));
  ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&work);
  HANDLE done = CreateEventW(NULL, TRUE, FALSE, NULL);
  TRY(ID3D12Fence_SetEventOnCompletion(fence, 7, done));
  check(WaitForSingleObject(done, 0) == WAIT_TIMEOUT, "event: not yet");
  TRY(ID3D12CommandQueue_Signal(queue, fence, 7));
  check(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0 && ID3D12Fence_GetCompletedValue(fence) == 7, "event from the GPU");
  const float *z;
  TRY(ID3D12Resource_Map(readback, 0, NULL, (void **)&z));
  check(fabsf(z[0] - (N - 1) / (float)N) < 1e-6f && z[SIDE / 2] == 0.75f && z[(SIDE - 1) * PITCH / 4 + SIDE - 1] == 0.75f,
        "float and stack arguments");
  CloseHandle(done);
  for (int i = 0; i < N; i++) ID3D12Resource_Release(t[i]);
  ID3D12Fence_Release(fence), ID3D12GraphicsCommandList_Release(work), ID3D12CommandAllocator_Release(allocator);
  ID3D12CommandQueue_Release(queue), ID3D12Resource_Release(readback), ID3D12DescriptorHeap_Release(heap);
}

// ray tracing state objects: a hit group without shaders goes through a collection, which renames it, to a
// pipeline. The names and the pointers are translated; the pipeline knows the group by its new name only
// (both are ASCII: Mullion cuts the characters of ExportToRename to a byte, and an RTX has no identifier under a new
// name with others).
static void state_objects(ID3D12RootSignature *root) {
  D3D12_GLOBAL_ROOT_SIGNATURE global = {root};
  D3D12_HIT_GROUP_DESC group = {.HitGroupExport = L"Grupa", .Type = D3D12_HIT_GROUP_TYPE_TRIANGLES};
  D3D12_RAYTRACING_SHADER_CONFIG shader = {16, 8};
  D3D12_RAYTRACING_PIPELINE_CONFIG depth = {1};
  const WCHAR *names[] = {L"Grupa"};
  D3D12_STATE_SUBOBJECT parts[5] = {{D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &global},
                                    {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &group},
                                    {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &shader},
                                    {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &depth}};
  D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION association = {&parts[2], 1, names};
  parts[4] = (D3D12_STATE_SUBOBJECT){D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION, &association};
  D3D12_STATE_OBJECT_DESC desc = {D3D12_STATE_OBJECT_TYPE_COLLECTION, 5, parts};
  ID3D12Device5 *device5;
  ID3D12StateObject *collection = NULL, *object = NULL;
  ID3D12StateObjectProperties *properties;
  TRY(ID3D12Device_QueryInterface(device, &IID_ID3D12Device5, (void **)&device5));
  HRESULT r = ID3D12Device5_CreateStateObject(device5, &desc, &IID_ID3D12StateObject, (void **)&collection);
  check(r == S_OK && collection && global.pGlobalRootSignature == root && association.pSubobjectToAssociate == &parts[2] &&
        names[0][0] == 'G', "ray tracing collection");
  if (r == S_OK) {
    D3D12_EXPORT_DESC export = {L"Nowa", L"Grupa", D3D12_EXPORT_FLAG_NONE};
    D3D12_EXISTING_COLLECTION_DESC existing = {collection, 1, &export};
    D3D12_STATE_SUBOBJECT from[4] = {{D3D12_STATE_SUBOBJECT_TYPE_EXISTING_COLLECTION, &existing}, parts[0], parts[2], parts[3]};
    D3D12_STATE_OBJECT_DESC next = {D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 4, from};
    r = ID3D12Device5_CreateStateObject(device5, &next, &IID_ID3D12StateObject, (void **)&object);
    check(r == S_OK && object && object != collection, "ray pipeline from a collection");
    if (r == S_OK) {
      TRY(ID3D12StateObject_QueryInterface(object, &IID_ID3D12StateObjectProperties, (void **)&properties));
      check(ID3D12StateObjectProperties_GetShaderIdentifier(properties, L"Nowa") &&
            !ID3D12StateObjectProperties_GetShaderIdentifier(properties, L"Grupa"), "group under a new name");
      ID3D12StateObjectProperties_Release(properties), ID3D12StateObject_Release(object);
    }
    ID3D12StateObject_Release(collection);
  }
  ID3D12Device5_Release(device5);
}

// constants as the interface of PC 5.01 makes them: before each draw a copy of 15 360 bytes from an upload heap to
// the next buffer of a ring, which the draw reads as a root CBV. host/w3dx/constants.cpp leaves the copies out, and
// nothing here may see that. Each draw puts its triangle in a cell of its own, with constants of its own: a draw
// that reads another's leaves its cell empty.
// Below them one more triangle, of a colour half a step above 3, 4, 5 and 9: the game writes a material's number n to
// an 8-bit target as (n + 0.5) / 255 and wants n back. Metal rounds that up, and grass became another material.
static void constants_ring(ID3D12RootSignature *root) {
  enum { RINGS = 2, SIDE = 4, CELLS = SIDE * SIDE, CELL = 16, SIZE = SIDE * CELL, PITCH = 256, BLOCK = 15360, IMAGE = PITCH * 2 * SIZE };
  ID3D12Resource *ring[RINGS], *up, *target, *readback, *corners;
  ID3D12DescriptorHeap *heap;
  ID3D12PipelineState *state;
  ID3D12CommandQueue *queue;
  ID3D12CommandAllocator *allocator;
  ID3D12GraphicsCommandList *work;
  ID3D12Fence *fence;
  char *bytes;
  const D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, cpu = {.Type = D3D12_HEAP_TYPE_READBACK}, both = {.Type = D3D12_HEAP_TYPE_UPLOAD};
  D3D12_RESOURCE_DESC desc = buffer_desc(BLOCK);
  for (int i = 0; i < RINGS; i++)
    TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&ring[i]));
  desc = buffer_desc(CELLS * BLOCK);
  TRY(ID3D12Device_CreateCommittedResource(device, &both, 0, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&up));
  TRY(ID3D12Resource_Map(up, 0, NULL, (void **)&bytes));
  for (int i = 0; i < CELLS; i++) {
    const float c[8] = {1.0f / SIDE, 1.0f / SIDE, 1, 1, (2 * (i % SIDE) + 1.0f) / SIDE - 1, 1 - (2 * (i / SIDE) + 1.0f) / SIDE};
    memcpy(bytes + i * BLOCK, c, sizeof c);
    *(UINT *)(bytes + (i + 1) * BLOCK - 4) = 100 + i;  // the copies bring the whole block
  }
  desc = buffer_desc(2 * sizeof vertices);
  TRY(ID3D12Device_CreateCommittedResource(device, &both, 0, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&corners));
  TRY(ID3D12Resource_Map(corners, 0, NULL, (void **)&bytes));
  memcpy(bytes, vertices, sizeof vertices);
  memcpy(bytes + sizeof vertices, vertices, sizeof vertices);
  const unsigned char numbers[4] = {3, 4, 5, 9};
  float halves[4];
  for (int i = 0; i < 4; i++) halves[i] = (numbers[i] + 0.5005f) / 255;  // the 0.0005: more than interpolation is off by
  for (int i = 0; i < 3; i++) memcpy(bytes + sizeof vertices + i * sizeof(Vertex) + 16, halves, sizeof halves);  // COLOR
  desc = buffer_desc(IMAGE + 4 * BLOCK);
  TRY(ID3D12Device_CreateCommittedResource(device, &cpu, 0, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&readback));
  desc = (D3D12_RESOURCE_DESC){.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = SIZE, .Height = 2 * SIZE, .DepthOrArraySize = 1, .MipLevels = 1,
                               .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
  TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, NULL, &IID_ID3D12Resource, (void **)&target));
  const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
  TRY(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&heap));
  D3D12_CPU_DESCRIPTOR_HANDLE view;
  heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &view);
  ID3D12Device_CreateRenderTargetView(device, target, NULL, view);

  // the game gives each buffer a descriptor too, which no shader sees
  ID3D12DescriptorHeap *views;
  const D3D12_DESCRIPTOR_HEAP_DESC views_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, RINGS, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
  TRY(ID3D12Device_CreateDescriptorHeap(device, &views_desc, &IID_ID3D12DescriptorHeap, (void **)&views));
  D3D12_CPU_DESCRIPTOR_HANDLE own;
  views->lpVtbl->GetCPUDescriptorHandleForHeapStart(views, &own);
  for (int i = 0; i < RINGS; i++) {
    const D3D12_CONSTANT_BUFFER_VIEW_DESC cbv = {ID3D12Resource_GetGPUVirtualAddress(ring[i]), BLOCK};
    ID3D12Device_CreateConstantBufferView(device, &cbv, own);
    own.ptr += ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  }

  const D3D12_INPUT_ELEMENT_DESC layout[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, 0, 0},
                                             {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, 0, 0}};
  D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {
      .pRootSignature = root, .VS = {vs_code, sizeof vs_code}, .PS = {ps_code, sizeof ps_code}, .SampleMask = ~0u,
      .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
      .InputLayout = {layout, 2}, .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
      .NumRenderTargets = 1, .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM}, .SampleDesc = {1, 0}};
  pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
  TRY(ID3D12Device_CreateGraphicsPipelineState(device, &pso, &IID_ID3D12PipelineState, (void **)&state));
  const D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  TRY(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  TRY(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator));
  TRY(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, state, &IID_ID3D12GraphicsCommandList, (void **)&work));
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));

  D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES}};
#define MOVE(what, from, to) (b.Transition.pResource = (what), b.Transition.StateBefore = D3D12_RESOURCE_STATE_##from, \
                              b.Transition.StateAfter = D3D12_RESOURCE_STATE_##to, ID3D12GraphicsCommandList_ResourceBarrier(work, 1, &b))
  const D3D12_VIEWPORT viewport = {0, 0, SIZE, SIZE, 0, 1}, below = {0, SIZE, SIZE, SIZE, 0, 1};
  const D3D12_RECT scissor = {0, 0, SIZE, 2 * SIZE};
  const D3D12_VERTEX_BUFFER_VIEW vbv = {ID3D12Resource_GetGPUVirtualAddress(corners), sizeof vertices, sizeof(Vertex)},
      half = {vbv.BufferLocation + sizeof vertices, sizeof vertices, sizeof(Vertex)};
  const float black[4] = {0};
  ID3D12GraphicsCommandList_ClearRenderTargetView(work, view, black, 0, NULL);
  ID3D12GraphicsCommandList_OMSetRenderTargets(work, 1, &view, FALSE, NULL);
  ID3D12GraphicsCommandList_RSSetViewports(work, 1, &viewport);
  ID3D12GraphicsCommandList_RSSetScissorRects(work, 1, &scissor);
  ID3D12GraphicsCommandList_SetGraphicsRootSignature(work, root);
  ID3D12GraphicsCommandList_IASetPrimitiveTopology(work, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ID3D12GraphicsCommandList_IASetVertexBuffers(work, 0, 1, &vbv);
  for (int i = 0; i < CELLS; i++) {
    // the last four draws stay with one buffer, and only the first of them says so: a copy changes what is bound
    const int k = i < CELLS - 4 ? i % RINGS : 0;
    if (i >= RINGS) MOVE(ring[k], GENERIC_READ, COPY_DEST);
    ID3D12GraphicsCommandList_CopyBufferRegion(work, ring[k], 0, up, i * BLOCK, BLOCK);
    MOVE(ring[k], COPY_DEST, GENERIC_READ);
    if (i <= CELLS - 4) ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(work, 0, ID3D12Resource_GetGPUVirtualAddress(ring[k]));
    if (i == CELLS - 2) ID3D12GraphicsCommandList_SetGraphicsRootSignature(work, root);  // the same one: the arguments stay
    ID3D12GraphicsCommandList_DrawInstanced(work, 3, 1, 0, 0);
    if (i == 5) ID3D12GraphicsCommandList_CopyBufferRegion(work, readback, IMAGE, ring[1], 0, BLOCK);  // the list looks at a buffer: block 5
  }
  ID3D12GraphicsCommandList_RSSetViewports(work, 1, &below);
  ID3D12GraphicsCommandList_IASetVertexBuffers(work, 0, 1, &half);
  ID3D12GraphicsCommandList_DrawInstanced(work, 3, 1, 0, 0);  // with the last cell's constants
  MOVE(target, RENDER_TARGET, COPY_SOURCE);
  const D3D12_TEXTURE_COPY_LOCATION from = {target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}},
      to = {readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, 2 * SIZE, 1, PITCH}}}};
  ID3D12GraphicsCommandList_CopyTextureRegion(work, &to, 0, 0, 0, &from, NULL);
  TRY(ID3D12GraphicsCommandList_Close(work));
  ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&work);
  TRY(ID3D12CommandQueue_Signal(queue, fence, 1));
  TRY(ID3D12Fence_SetEventOnCompletion(fence, 1, NULL));
  // the next list finds the last blocks in the buffers: 15 in the first, 11 in the second
  TRY(ID3D12CommandAllocator_Reset(allocator));
  TRY(ID3D12GraphicsCommandList_Reset(work, allocator, NULL));
  for (int i = 0; i < RINGS; i++) ID3D12GraphicsCommandList_CopyBufferRegion(work, readback, IMAGE + (1 + i) * BLOCK, ring[i], 0, BLOCK);
  // and a part of a buffer written after a whole copy stays: 7, with its last word from block 3
  MOVE(ring[0], GENERIC_READ, COPY_DEST);
  ID3D12GraphicsCommandList_CopyBufferRegion(work, ring[0], 0, up, 7 * BLOCK, BLOCK);
  ID3D12GraphicsCommandList_CopyBufferRegion(work, ring[0], BLOCK - 4, up, 4 * BLOCK - 4, 4);
  MOVE(ring[0], COPY_DEST, GENERIC_READ);
  ID3D12GraphicsCommandList_CopyBufferRegion(work, readback, IMAGE + 3 * BLOCK, ring[0], 0, BLOCK);
  TRY(ID3D12GraphicsCommandList_Close(work));
  ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&work);
  TRY(ID3D12CommandQueue_Signal(queue, fence, 2));
  TRY(ID3D12Fence_SetEventOnCompletion(fence, 2, NULL));

  const unsigned char *p;
  TRY(ID3D12Resource_Map(readback, 0, NULL, (void **)&p));
  TRY(ID3D12Resource_Map(up, 0, NULL, (void **)&bytes));
  int drawn = 0;
  for (int i = 0; i < CELLS; i++) {
    const unsigned char *c = p + (i / SIDE * CELL + CELL / 2) * PITCH + (i % SIDE * CELL + CELL / 2) * 4;
    drawn += c[0] > 100 && c[0] < 150 && c[1] > 45 && c[1] < 85;  // the middle of the triangle: 1/2, 1/4, 1/4
  }
  check(drawn == CELLS, "constants: each draw its own");
  if (drawn != CELLS) printf("drawn: %d of %d\n", drawn, CELLS);
  const unsigned char *n = p + (2 * SIZE - CELL / 2) * PITCH + (SIZE - CELL / 2) * 4;
  check(!memcmp(n, numbers, sizeof numbers), "material number in an 8-bit target");
  if (memcmp(n, numbers, sizeof numbers)) printf("numbers: %d %d %d %d\n", n[0], n[1], n[2], n[3]);
  p += IMAGE;
  check(!memcmp(p, bytes + 5 * BLOCK, BLOCK), "constants: buffer read in the list");
  check(!memcmp(p + BLOCK, bytes + 15 * BLOCK, BLOCK) && !memcmp(p + 2 * BLOCK, bytes + 11 * BLOCK, BLOCK), "constants: buffers after the list");
  check(!memcmp(p + 3 * BLOCK, bytes + 7 * BLOCK, BLOCK - 4) && *(const UINT *)(p + 4 * BLOCK - 4) == 103, "constants: a part copied over all");
  for (int i = 0; i < RINGS; i++) ID3D12Resource_Release(ring[i]);
  ID3D12Resource_Release(up), ID3D12Resource_Release(target), ID3D12Resource_Release(readback), ID3D12Resource_Release(corners);
  ID3D12Fence_Release(fence), ID3D12GraphicsCommandList_Release(work), ID3D12CommandAllocator_Release(allocator);
  ID3D12CommandQueue_Release(queue), ID3D12DescriptorHeap_Release(heap), ID3D12DescriptorHeap_Release(views), ID3D12PipelineState_Release(state);
}

static HWND window(const WCHAR *title, int x) {
  HWND w = CreateWindowExW(0, L"w3d3d", title, WS_OVERLAPPEDWINDOW, x, 200, 800, 600, NULL, NULL, GetModuleHandleW(NULL), NULL);
  if (w) ShowWindow(w, SW_SHOW);
  return w;
}

// Frame generation as the game asks FidelityFX for it (host/w3dx/framegen.cpp has the layouts): the library makes the
// swap chain, and for each frame gets the picture without the interface, the depth, the motion and the camera. A red
// square moves 40 pixels a frame. It says where the square is in the back buffer after the last Present: where it was
// drawn, or with W3_FRAMEGEN=show halfway back to the frame before (tests/test_com.py looks). After they are handed over
// the program spoils its depth and motion, as the game may.
UINT ffxCreateContext(void **context, void *desc, void *memory), ffxDestroyContext(void **context, void *memory);
UINT ffxConfigure(void **context, void *desc), ffxDispatch(void **context, void *desc);
typedef struct { ID3D12Resource *resource; UINT description[8], state, padding; } FfxResource;
static void move(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
  const D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION, .Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to}};
  ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
}
static void frames(HWND w) {
  // half the size first, then ResizeBuffers to the window's, as after a change of the resolution
  enum { FULL_W = 784, FULL_H = 561, SIDE = 160, STEP = 40, LEFT = 200, TOP = 200, N = 6, BUFFERS = 3, PITCH = (FULL_W * 4 + 255) & ~255 };
  UINT W = FULL_W / 2, H = FULL_H / 2;
  IDXGIFactory4 *factory;
  ID3D12CommandQueue *queue;
  ID3D12CommandAllocator *allocator;
  ID3D12GraphicsCommandList *work;
  ID3D12Fence *fence;
  IDXGISwapChain3 *chain = NULL;
  ID3D12Resource *back[BUFFERS], *t[3], *readback;  // t: the picture, the motion, the depth
  ID3D12DescriptorHeap *heap, *depths;
  D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  DXGI_SWAP_CHAIN_DESC1 desc = {.Width = W, .Height = H, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = BUFFERS, .SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL};
  TRY(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory));
  TRY(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  struct { UINT64 type; void *next; IDXGISwapChain3 **out; HWND window; void *desc, *fullscreen, *factory, *queue; }
      make_chain = {0x30006, NULL, &chain, w, &desc, NULL, factory, queue};
  struct { UINT64 type; void *next; ID3D12Device *device; } backend = {2, NULL, device};
  struct { UINT64 type; void *next; UINT flags, w, h, render_w, render_h, format; } make = {0x20001, &backend, 8, FULL_W, FULL_H, FULL_W, FULL_H, 0};
  void *of_chain = NULL, *context = NULL;
  check(ffxCreateContext(&of_chain, &make_chain, NULL) == 0 && chain, "frames: swap chain of ffx");
  if (!chain) return;
  check(ffxCreateContext(&context, &make, NULL) == 0 && context, "frames: context");

  TRY(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator));
  TRY(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&work));
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  D3D12_DESCRIPTOR_HEAP_DESC rtv = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, BUFFERS + 2}, dsv = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
  TRY(ID3D12Device_CreateDescriptorHeap(device, &rtv, &IID_ID3D12DescriptorHeap, (void **)&heap));
  TRY(ID3D12Device_CreateDescriptorHeap(device, &dsv, &IID_ID3D12DescriptorHeap, (void **)&depths));
  D3D12_CPU_DESCRIPTOR_HANDLE first, z;
  heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &first);
  depths->lpVtbl->GetCPUDescriptorHandleForHeapStart(depths, &z);
  const UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
#define VIEW(k) ((D3D12_CPU_DESCRIPTOR_HANDLE){first.ptr + (k) * step})
  const D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, cpu = {.Type = D3D12_HEAP_TYPE_READBACK};
  const DXGI_FORMAT formats[3] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_D32_FLOAT};
  const D3D12_RESOURCE_STATES given = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
  const D3D12_RESOURCE_DESC buffer = buffer_desc(PITCH * FULL_H);
  TRY(ID3D12Device_CreateCommittedResource(device, &cpu, 0, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&readback));
  struct { UINT64 type; void *next, *chain, *present, *present_context, *generate, *generate_context; UINT8 enabled, async, pad[6];
           FfxResource picture; UINT flags; UINT8 only, pad2[3]; UINT rect[4]; UINT64 frame; } configure = {0x20002, NULL, chain};
  struct { UINT64 type; void *next; UINT64 frame; UINT flags, pad; void *list; UINT size[2]; float jitter[2], scale[2], ms; UINT8 reset, pad2[3];
           float near_plane, far_plane, fov, meters; FfxResource depth, motion; float position[3], up[3], right[3], forward[3]; } prepare = {0x2000c};
  _Static_assert(offsetof(typeof(configure), picture) == 0x40 && offsetof(typeof(configure), frame) == 0x88, "ffxConfigureDescFrameGeneration");
  _Static_assert(offsetof(typeof(prepare), depth) == 0x58 && offsetof(typeof(prepare), forward) == 0xdc, "ffxDispatchDescFrameGenerationPrepareV2");
  const float grey[4] = {0.2f, 0.3f, 0.3f, 1}, red[4] = {0.9f, 0.05f, 0.05f, 1}, still[4] = {0}, moved[4] = {-(float)STEP / FULL_W}, wrong[4] = {0.3f, 0.3f};
  UINT64 fenced = 0;
  UINT shown = 0;
  int right = 1;
  for (int big = 0; big < 2; big++) {
  const int part = big ? 1 : 2;
  if (big) {
    for (int i = 0; i < 3; i++) ID3D12Resource_Release(t[i]);
    for (int i = 0; i < BUFFERS; i++) ID3D12Resource_Release(back[i]);
    W = FULL_W, H = FULL_H;
    right &= SUCCEEDED(IDXGISwapChain3_ResizeBuffers(chain, 0, W, H, DXGI_FORMAT_UNKNOWN, 0));
  }
  for (int i = 0; i < 3; i++) {
    const D3D12_RESOURCE_DESC d = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1, .MipLevels = 1,
                                   .Format = formats[i], .SampleDesc = {1, 0}, .Flags = i == 2 ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &d, given, NULL, &IID_ID3D12Resource, (void **)&t[i]));
    if (i == 2) ID3D12Device_CreateDepthStencilView(device, t[i], NULL, z);
    else ID3D12Device_CreateRenderTargetView(device, t[i], NULL, VIEW(BUFFERS + i));
  }
  for (int i = 0; i < BUFFERS; i++) {
    TRY(IDXGISwapChain3_GetBuffer(chain, i, &IID_ID3D12Resource, (void **)&back[i]));
    ID3D12Device_CreateRenderTargetView(device, back[i], NULL, VIEW(i));
  }
  for (int n = 0; n < N; n++) {
    const D3D12_RECT square = {(LEFT + n * STEP) / part, TOP / part, (LEFT + n * STEP + SIDE) / part, (TOP + SIDE) / part};
    shown = IDXGISwapChain3_GetCurrentBackBufferIndex(chain);
    configure.enabled = 1, configure.picture = (FfxResource){t[0], .state = 12}, configure.frame = n;
    configure.rect[2] = W, configure.rect[3] = H;
    right &= ffxConfigure(&context, &configure) == 0;
    move(work, t[0], given, D3D12_RESOURCE_STATE_RENDER_TARGET), move(work, t[1], given, D3D12_RESOURCE_STATE_RENDER_TARGET);
    move(work, t[2], given, D3D12_RESOURCE_STATE_DEPTH_WRITE), move(work, back[shown], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    for (int k = 0; k < 2; k++) {
      ID3D12GraphicsCommandList_ClearRenderTargetView(work, VIEW(k ? BUFFERS : shown), grey, 0, NULL);
      ID3D12GraphicsCommandList_ClearRenderTargetView(work, VIEW(k ? BUFFERS : shown), red, 1, &square);
    }
    ID3D12GraphicsCommandList_ClearRenderTargetView(work, VIEW(BUFFERS + 1), still, 0, NULL);
    ID3D12GraphicsCommandList_ClearRenderTargetView(work, VIEW(BUFFERS + 1), moved, 1, &square);
    ID3D12GraphicsCommandList_ClearDepthStencilView(work, z, D3D12_CLEAR_FLAG_DEPTH, 0.002f, 0, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(work, z, D3D12_CLEAR_FLAG_DEPTH, 0.05f, 0, 1, &square);
    move(work, t[0], D3D12_RESOURCE_STATE_RENDER_TARGET, given), move(work, t[1], D3D12_RESOURCE_STATE_RENDER_TARGET, given);
    move(work, t[2], D3D12_RESOURCE_STATE_DEPTH_WRITE, given);
    prepare.frame = n, prepare.list = work, prepare.size[0] = W, prepare.size[1] = H, prepare.scale[0] = W, prepare.scale[1] = H, prepare.ms = 25;
    prepare.reset = n == 0 || (!big && n == 3) /* as the game at a cut: no picture before this frame */, prepare.near_plane = 0.2f, prepare.far_plane = 5000, prepare.fov = 1;
    prepare.up[1] = prepare.right[0] = prepare.forward[2] = 1;
    prepare.depth = (FfxResource){t[2], .state = 12}, prepare.motion = (FfxResource){t[1], .state = 12};
    right &= ffxDispatch(&context, &prepare) == 0;
    move(work, t[1], given, D3D12_RESOURCE_STATE_RENDER_TARGET), move(work, t[2], given, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ID3D12GraphicsCommandList_ClearRenderTargetView(work, VIEW(BUFFERS + 1), wrong, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(work, z, D3D12_CLEAR_FLAG_DEPTH, 0.9f, 0, 0, NULL);
    move(work, t[1], D3D12_RESOURCE_STATE_RENDER_TARGET, given), move(work, t[2], D3D12_RESOURCE_STATE_DEPTH_WRITE, given);
    move(work, back[shown], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    TRY(ID3D12GraphicsCommandList_Close(work));
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&work);
    right &= SUCCEEDED(IDXGISwapChain3_Present(chain, 0, 0));
    TRY(ID3D12CommandQueue_Signal(queue, fence, ++fenced));
    TRY(ID3D12Fence_SetEventOnCompletion(fence, fenced, NULL));
    TRY(ID3D12CommandAllocator_Reset(allocator));
    TRY(ID3D12GraphicsCommandList_Reset(work, allocator, NULL));
  }
  }
  check(right, "frames: calls");
  move(work, back[shown], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
  const D3D12_TEXTURE_COPY_LOCATION from = {back[shown], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}},
      to = {readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, W, H, 1, PITCH}}}};
  ID3D12GraphicsCommandList_CopyTextureRegion(work, &to, 0, 0, 0, &from, NULL);
  move(work, back[shown], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
  TRY(ID3D12GraphicsCommandList_Close(work));
  ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&work);
  TRY(ID3D12CommandQueue_Signal(queue, fence, ++fenced));
  TRY(ID3D12Fence_SetEventOnCompletion(fence, fenced, NULL));
  const unsigned char *p;
  TRY(ID3D12Resource_Map(readback, 0, NULL, (void **)&p));
  long long sum = 0, count = 0;
  for (UINT y = 0; y < H; y++)
    for (UINT x = 0; x < W; x++)
      if (p[y * PITCH + x * 4] > 140 && p[y * PITCH + x * 4 + 1] < 45) sum += x, count++;
  // the middle of the square in half pixels, from where it was drawn
  printf("frames: square %d from the drawn one, %d pixels\n", count ? (int)(2 * sum / count) - 2 * (LEFT + (N - 1) * STEP) - SIDE + 1 : 9999, (int)count);
  ID3D12Resource_Unmap(readback, 0, NULL);

  Sleep(400);  // the last pictures wait for the screen on a thread of their own, and go with the window
  configure.enabled = 0, configure.picture = (FfxResource){0};
  struct { UINT64 type; void *next; } wait = {0x30007};
  check(ffxConfigure(&context, &configure) == 0 && ffxDispatch(&of_chain, &wait) == 0 && ffxDestroyContext(&context, NULL) == 0 && !context, "frames: end of the context");
  for (int i = 0; i < BUFFERS; i++) ID3D12Resource_Release(back[i]);
  IDXGISwapChain3_Release(chain);
  check(ffxDestroyContext(&of_chain, NULL) == 0 && !of_chain, "frames: end of the swap chain");
  for (int i = 0; i < 3; i++) ID3D12Resource_Release(t[i]);
  ID3D12Resource_Release(readback), ID3D12DescriptorHeap_Release(heap), ID3D12DescriptorHeap_Release(depths), ID3D12Fence_Release(fence);
  ID3D12GraphicsCommandList_Release(work), ID3D12CommandAllocator_Release(allocator), ID3D12CommandQueue_Release(queue), IDXGIFactory4_Release(factory);
}

// a swap chain whose semaphore the program waits for, and the window in its description
static void waitable(HWND w) {
  IDXGIFactory4 *factory;
  ID3D12CommandQueue *queue;
  IDXGISwapChain1 *one;
  IDXGISwapChain3 *chain;
  D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  DXGI_SWAP_CHAIN_DESC1 desc = {.Width = 320, .Height = 200, .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2,
                                .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD, .Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT};
  DXGI_SWAP_CHAIN_DESC full = {0};
  TRY(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory));
  TRY(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  TRY(IDXGIFactory4_CreateSwapChainForHwnd(factory, (IUnknown *)queue, w, &desc, NULL, NULL, &one));
  TRY(IDXGISwapChain1_QueryInterface(one, &IID_IDXGISwapChain3, (void **)&chain));
  TRY(IDXGISwapChain3_GetDesc(chain, &full));
  check(full.OutputWindow == w && full.BufferDesc.Width == 320, "window in the swap chain's desc");
  HANDLE ready = IDXGISwapChain3_GetFrameLatencyWaitableObject(chain);
  check(WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0, "semaphore of the swap chain");
  CloseHandle(ready);
  ID3D12Resource *back;
  TRY(IDXGISwapChain3_GetBuffer(chain, 0, &IID_ID3D12Resource, (void **)&back));
  ID3D12Resource_Release(back);
  UINT nodes[2] = {1, 1};
  IUnknown *queues[2] = {(IUnknown *)queue, (IUnknown *)queue};
  // 0 buffers keep their number, so the arrays still have two elements
  check(SUCCEEDED(IDXGISwapChain3_ResizeBuffers1(chain, 0, 400, 240, DXGI_FORMAT_UNKNOWN, desc.Flags, nodes, queues)) &&
        SUCCEEDED(IDXGISwapChain3_GetDesc(chain, &full)) && full.BufferCount == 2 && full.BufferDesc.Width == 400, "queues with zero buffers");
  IDXGISwapChain3_Release(chain), IDXGISwapChain1_Release(one), ID3D12CommandQueue_Release(queue), IDXGIFactory4_Release(factory);
}

// Two copy queues of high priority hand a buffer to each other. The bridge gives its main queue for both
// (host/w3dx/queues.cpp), so each waits for what it signaled itself; on Windows they are two.
static void copy_queues(void) {
  enum { N = 8, BYTES = 65536 };
  ID3D12CommandQueue *q[2];
  ID3D12CommandAllocator *allocator[N];
  ID3D12GraphicsCommandList *work[N];
  ID3D12Resource *b[N + 1];
  ID3D12Fence *fence;
  UINT *p;
  const D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_COPY, .Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH};
  const D3D12_RESOURCE_DESC desc = buffer_desc(BYTES);
  for (int i = 0; i < 2; i++) TRY(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&q[i]));
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  for (int i = 0; i <= N; i++) {
    const D3D12_HEAP_PROPERTIES heap = {.Type = i == 0 ? D3D12_HEAP_TYPE_UPLOAD : i == N ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT};
    const D3D12_RESOURCE_STATES state = i == 0 ? D3D12_RESOURCE_STATE_GENERIC_READ : i == N ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON;
    TRY(ID3D12Device_CreateCommittedResource(device, &heap, 0, &desc, state, NULL, &IID_ID3D12Resource, (void **)&b[i]));
  }
  TRY(ID3D12Resource_Map(b[0], 0, NULL, (void **)&p));
  for (UINT i = 0; i < BYTES / 4; i++) p[i] = i * 2654435761u;
  for (int i = 0; i < N; i++) {
    TRY(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_COPY, &IID_ID3D12CommandAllocator, (void **)&allocator[i]));
    TRY(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_COPY, allocator[i], NULL, &IID_ID3D12GraphicsCommandList, (void **)&work[i]));
    ID3D12GraphicsCommandList_CopyBufferRegion(work[i], b[i + 1], 0, b[i], 0, BYTES);
    TRY(ID3D12GraphicsCommandList_Close(work[i]));
    if (i) TRY(ID3D12CommandQueue_Wait(q[i & 1], fence, i));
    ID3D12CommandQueue_ExecuteCommandLists(q[i & 1], 1, (ID3D12CommandList *const *)&work[i]);
    TRY(ID3D12CommandQueue_Signal(q[i & 1], fence, i + 1));
  }
  HANDLE done = CreateEventW(NULL, TRUE, FALSE, NULL);
  TRY(ID3D12Fence_SetEventOnCompletion(fence, N, done));
  int right = WaitForSingleObject(done, 5000) == WAIT_OBJECT_0;
  TRY(ID3D12Resource_Map(b[N], 0, NULL, (void **)&p));
  for (UINT i = 0; i < BYTES / 4; i++) right &= p[i] == i * 2654435761u;
  check(right, "copies on two queues in turn");
  printf("copy queues: %s\n", q[0] == q[1] ? "one" : "two");
  CloseHandle(done);
  for (int i = 0; i < N; i++) ID3D12GraphicsCommandList_Release(work[i]), ID3D12CommandAllocator_Release(allocator[i]);
  for (int i = 0; i <= N; i++) ID3D12Resource_Release(b[i]);
  ID3D12Fence_Release(fence), ID3D12CommandQueue_Release(q[0]), ID3D12CommandQueue_Release(q[1]);
}

// What a call through the bridge costs; not a check, the test prints it.
static void speed(ID3D12RootSignature *root) {
  enum { CALLS = 2000000, LISTS = 20000 };
  ID3D12Fence *fence;
  ID3D12CommandAllocator *allocator;
  ID3D12GraphicsCommandList *work;
  LARGE_INTEGER a, b, f;
  TRY(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  TRY(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&allocator));
  TRY(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&work));
  QueryPerformanceFrequency(&f);
  UINT64 sum = 0;
  QueryPerformanceCounter(&a);
  for (int i = 0; i < CALLS; i++) sum += ID3D12Fence_GetCompletedValue(fence);
  QueryPerformanceCounter(&b);
  printf("measured: GetCompletedValue %.1f ns\n", (double)(b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / CALLS + (double)sum);
  QueryPerformanceCounter(&a);
  for (int i = 0; i < LISTS; i++) ID3D12GraphicsCommandList_OMSetStencilRef(work, i & 255);
  QueryPerformanceCounter(&b);
  printf("measured: OMSetStencilRef %.1f ns\n", (double)(b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / LISTS);
  // a buffer of the size host/w3dx/constants.cpp looks for, and one of another
  ID3D12GraphicsCommandList_SetGraphicsRootSignature(work, root);
  for (int other = 0; other < 2; other++) {
    ID3D12Resource *buffer;
    const D3D12_HEAP_PROPERTIES gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT};
    const D3D12_RESOURCE_DESC desc = buffer_desc(other ? 65536 : 15360);
    TRY(ID3D12Device_CreateCommittedResource(device, &gpu, 0, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&buffer));
    const D3D12_GPU_VIRTUAL_ADDRESS at = ID3D12Resource_GetGPUVirtualAddress(buffer);
    QueryPerformanceCounter(&a);
    for (int i = 0; i < LISTS; i++) ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(work, 0, at + (i & 7) * 256);
    QueryPerformanceCounter(&b);
    printf("measured: SetGraphicsRootConstantBufferView, %s %.1f ns\n", other ? "another buffer" : "interface constants buffer", (double)(b.QuadPart - a.QuadPart) * 1e9 / f.QuadPart / LISTS);
    ID3D12Resource_Release(buffer);
  }
  ID3D12GraphicsCommandList_Close(work), ID3D12GraphicsCommandList_Release(work), ID3D12CommandAllocator_Release(allocator);
  ID3D12Fence_Release(fence);
}

void entry(void) {
  WNDCLASSEXW c = {.cbSize = sizeof c, .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"w3d3d"};
  RegisterClassExW(&c);
  bad = draw(window(L"w3dx: sample through the COM bridge", 100), 120);
  if (bad < 2) {
    ID3D12RootSignature *root = NULL;
    objects();
    dxgi();
    pipeline(&root);
    state_objects(root);
    compute();
    depth();
    constants_ring(root);
    copy_queues();
    frames(window(L"w3dx: frames in between", 550));
    waitable(window(L"w3dx: second window", 1000));
    speed(root);
  }
  printf(bad ? "[RED] %d wrong\n" : "all good\n", bad);
  ExitProcess(bad);
}
