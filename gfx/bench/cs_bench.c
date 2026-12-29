// Times one compute shader on the native Mullion, without the game: the time of the dispatch on the GPU and a digest
// of everything the shader wrote, to compare two builds of the library. The shader is a DXBC container with DXIL
// (of your own); its bindings are read from its PSV0 part.
//
// Usage: cs_bench <shader.dxbc> <X>x<Y>x<Z> [option]...
//   t<N>=<format>:<W>x<H>[:<mips>[:<slices>]]     texture read by the shader, filled with a fixed pattern
//   u<N>=<format>:<W>x<H>[:<mips>[:<slices>]]     texture written by it; an array of UAVs gets one mip each
//   t<N>=buffer:<bytes>[:<stride>] u<N>=...       buffer; a UAV starts as zeros
//   Either takes @<file> at its end: the contents, raw, rows without padding, every mip of slice 0, then slice 1...
//   What a UAV held is put back before each dispatch: a shader may read what it writes.
//   b<N>=<file> | b<N>=<v>,<v>,...     constants: raw bytes, or 32-bit integers and floats (a float has a dot)
//   -n <dispatches>                    how many times to time it (default 200)
//   -o <file>                          write what the shader wrote (raw, rows without padding) to a file
//   -capture <file.gputrace>           record the dispatches for Apple's GPU debugger
// Constants are bound as the game's compute root signature does: b0 as a root CBV, the rest through a table. Mullion
// checks the bounds of those in the table, which costs time, and cannot check a root CBV's, which has no size.
// Bindings that are not given get a null view. Formats: see `formats`. Built by build.sh in this directory.
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(call)                                                                                                    \
  do {                                                                                                                 \
    HRESULT hr_ = (call);                                                                                              \
    if (FAILED(hr_)) {                                                                                                 \
      fprintf(stderr, "[RED] %s:%d: %s: %#x\n", __FILE__, __LINE__, #call, (unsigned)hr_);                             \
      exit(2);                                                                                                         \
    }                                                                                                                  \
  } while (0)
#define DIE(...) (fprintf(stderr, "[RED] " __VA_ARGS__), fputc('\n', stderr), exit(2))

enum { MAX_BINDINGS = 64, MAX_VIEWS = 256 };

typedef struct { const char *name; DXGI_FORMAT format; UINT bytes; char kind; } Format; // f float, h half, u the rest
static const Format formats[] = {
    {"R32_FLOAT", DXGI_FORMAT_R32_FLOAT, 4, 'f'},           {"R16_FLOAT", DXGI_FORMAT_R16_FLOAT, 2, 'h'},
    {"RG16_FLOAT", DXGI_FORMAT_R16G16_FLOAT, 4, 'h'},       {"RGBA16_FLOAT", DXGI_FORMAT_R16G16B16A16_FLOAT, 8, 'h'},
    {"RGBA8_UNORM", DXGI_FORMAT_R8G8B8A8_UNORM, 4, 'u'},    {"R8_UNORM", DXGI_FORMAT_R8_UNORM, 1, 'u'},
    {"RG8_UNORM", DXGI_FORMAT_R8G8_UNORM, 2, 'u'},          {"R16_UNORM", DXGI_FORMAT_R16_UNORM, 2, 'u'},
    {"RGB10A2_UNORM", DXGI_FORMAT_R10G10B10A2_UNORM, 4, 'u'}, {"R11G11B10_FLOAT", DXGI_FORMAT_R11G11B10_FLOAT, 4, 'u'},
    {"R8_UINT", DXGI_FORMAT_R8_UINT, 1, 'u'},               {"R16_UINT", DXGI_FORMAT_R16_UINT, 2, 'u'},
    {"RGBA32_FLOAT", DXGI_FORMAT_R32G32B32A32_FLOAT, 16, 'f'},
    {"R32_UINT", DXGI_FORMAT_R32_UINT, 4, 'u'},             {"RG32_UINT", DXGI_FORMAT_R32G32_UINT, 8, 'u'}};

typedef struct {
  char space;               // t, u, b
  UINT number;
  const Format *format;     // NULL: a buffer
  UINT width, height, mips, slices; // of a buffer: bytes, stride
  const char *file;
  ID3D12Resource *resource, *readback;
  UINT64 readback_size;
} Binding;

void capture_start(const char *path); // capture.m
void capture_stop(void);

static ID3D12Device *device;
static ID3D12GraphicsCommandList *list;

static D3D12_RESOURCE_DESC buffer_desc(UINT64 size, D3D12_RESOURCE_FLAGS flags) {
  return (D3D12_RESOURCE_DESC){.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = size, .Height = 1,
                               .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0},
                               .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, .Flags = flags};
}

static ID3D12Resource *create(D3D12_HEAP_TYPE heap, const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state) {
  const D3D12_HEAP_PROPERTIES where = {.Type = heap};
  ID3D12Resource *resource;
  CHECK(ID3D12Device_CreateCommittedResource(device, &where, 0, desc, state, NULL, &IID_ID3D12Resource,
                                             (void **)&resource));
  return resource;
}

static void barrier(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                              .Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to}};
  ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
}

static UINT noise(UINT x, UINT y, UINT c) {
  UINT h = x * 0x9E3779B1u ^ y * 0x85EBCA77u ^ c * 0xC2B2AE3Du;
  h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12;
  return h;
}

// Floats lie in (0, 1): a slope over the picture, steps every 64 texels and a little noise. The rest are random bits.
static void fill(void *out, const Format *f, UINT x, UINT y, UINT w, UINT h) {
  for (UINT c = 0; c < f->bytes / (f->kind == 'f' ? 4 : f->kind == 'h' ? 2 : f->bytes); c++) {
    float v = 0.05f + 0.6f * x / w + 0.2f * y / h + 0.1f * ((x / 64 + y / 64 + c) & 1) +
              0.02f * (noise(x, y, c) & 0xffff) / 65536;
    __fp16 half = v;
    const UINT64 bits = noise(x, y, c) | (UINT64)noise(y, x, c + 1) << 32;
    if (f->kind == 'f')
      memcpy((float *)out + c, &v, 4);
    else if (f->kind == 'h')
      memcpy((__fp16 *)out + c, &half, 2);
    else
      memcpy(out, &bits, f->bytes);
  }
}

static UINT at_least_1(UINT v) { return v ? v : 1; }
static UINT pitch(const Binding *b, UINT mip) { return (at_least_1(b->width >> mip) * b->format->bytes + 255) & ~255u; }

static UINT64 texture_size(const Binding *b) {
  UINT64 size = 0;
  for (UINT s = 0; s < b->slices * b->mips; s++) {
    const UINT m = s % b->mips;
    size = ((size + 511) & ~511ull) + (UINT64)pitch(b, m) * at_least_1(b->height >> m);
  }
  return size;
}

static void copy_texture(const Binding *b, ID3D12Resource *buffer, bool to_texture) {
  UINT64 at = 0;
  for (UINT s = 0; s < b->slices * b->mips; s++) {
    const UINT m = s % b->mips;
    at = (at + 511) & ~511ull;
    const UINT w = at_least_1(b->width >> m), h = at_least_1(b->height >> m);
    D3D12_TEXTURE_COPY_LOCATION texture = {b->resource, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
                                           {.SubresourceIndex = s}};
    D3D12_TEXTURE_COPY_LOCATION rows = {buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                                        {.PlacedFootprint = {at, {b->format->format, w, h, 1, pitch(b, m)}}}};
    ID3D12GraphicsCommandList_CopyTextureRegion(list, to_texture ? &texture : &rows, 0, 0, 0,
                                                to_texture ? &rows : &texture, NULL);
    at += (UINT64)pitch(b, m) * h;
  }
}

static void *read_file(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  if (!f)
    DIE("cannot open %s", path);
  fseek(f, 0, SEEK_END);
  *size = ftell(f);
  rewind(f);
  void *data = calloc(1, *size + 256);
  if (fread(data, 1, *size, f) != *size)
    DIE("cannot read %s", path);
  fclose(f);
  return data;
}

static size_t constants(char *text, unsigned char *out, size_t room) {
  if (!strchr(text, ',')) {
    size_t size;
    void *data = read_file(text, &size);
    memcpy(out, data, size < room ? size : room);
    return size;
  }
  size_t n = 0;
  for (char *v = strtok(text, ","); v && n + 4 <= room; v = strtok(NULL, ","), n += 4) {
    const float f = strtof(v, NULL);
    const UINT u = strtoul(v, NULL, 0);
    memcpy(out + n, strchr(v, '.') ? (const void *)&f : (const void *)&u, 4);
  }
  return n;
}

static int compare(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

int main(int argc, char **argv) {
  UINT groups[3] = {1, 1, 1}, dispatches = 200, given = 0;
  const char *output = NULL, *capture = NULL;
  Binding bindings[MAX_BINDINGS] = {0};
  char *constant_text[16] = {0};
  if (argc < 3 || sscanf(argv[2], "%ux%ux%u", &groups[0], &groups[1], &groups[2]) != 3)
    DIE("usage: cs_bench <shader.dxbc> <X>x<Y>x<Z> [binding]... [-n dispatches] [-o file] [-capture file]");
  for (int i = 3; i < argc; i++) {
    char *is = strchr(argv[i], '=');
    if (!strcmp(argv[i], "-n") && i + 1 < argc) {
      dispatches = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
      output = argv[++i];
    } else if (!strcmp(argv[i], "-capture") && i + 1 < argc) {
      capture = argv[++i];
    } else if (is && argv[i][0] == 'b') {
      constant_text[strtoul(argv[i] + 1, NULL, 10) & 15] = is + 1;
    } else if (is && strchr("tu", argv[i][0]) && given < MAX_BINDINGS) {
      Binding *b = &bindings[given++];
      *b = (Binding){.space = argv[i][0], .number = strtoul(argv[i] + 1, NULL, 10), .mips = 1, .slices = 1};
      char *sizes = strchr(is, ':');
      if (!sizes)
        DIE("%s: no size", argv[i]);
      *sizes++ = 0;
      if ((b->file = strchr(sizes, '@')))
        *(char *)b->file++ = 0;
      if (!strcmp(is + 1, "buffer")) {
        b->height = 4;
        sscanf(sizes, "%u:%u", &b->width, &b->height);
      } else {
        for (UINT f = 0; f < sizeof(formats) / sizeof(*formats); f++)
          if (!strcmp(is + 1, formats[f].name))
            b->format = &formats[f];
        if (!b->format || sscanf(sizes, "%ux%u:%u:%u", &b->width, &b->height, &b->mips, &b->slices) < 2)
          DIE("%s: unknown format or size %s", is + 1, sizes);
      }
    } else {
      DIE("what is %s?", argv[i]);
    }
  }
  if (!dispatches)
    DIE("-n needs a number");
  if (capture)
    capture_start(capture);

  IDXGIFactory4 *factory;
  IDXGIAdapter1 *adapter;
  CHECK(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory));
  CHECK(IDXGIFactory4_EnumAdapters1(factory, 0, &adapter));
  CHECK(D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device, (void **)&device));
  ID3D12CommandQueue *queue;
  ID3D12CommandAllocator *allocator;
  const D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  CHECK(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  CHECK(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                            (void **)&allocator));
  CHECK(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL,
                                       &IID_ID3D12GraphicsCommandList, (void **)&list));
  ID3D12Fence *fence;
  CHECK(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));

  // what the shader binds: PSV0's records {type, space, first, last}
  size_t size;
  unsigned char *code = read_file(argv[1], &size);
  UINT parts, at, records = 0, record_size = 0;
  const unsigned char *record = NULL;
  memcpy(&parts, code + 28, 4);
  for (UINT p = 0; p < parts; p++) {
    memcpy(&at, code + 32 + 4 * p, 4);
    if (memcmp(code + at, "PSV0", 4))
      continue;
    UINT info;
    memcpy(&info, code + at + 8, 4);
    memcpy(&records, code + at + 12 + info, 4);
    memcpy(&record_size, code + at + 16 + info, 4);
    record = code + at + 20 + info;
  }
  if (!record)
    DIE("%s has no PSV0 part", argv[1]);
  if (records > MAX_BINDINGS)
    DIE("%s binds %u ranges, more than %d", argv[1], records, MAX_BINDINGS);

  ID3D12DescriptorHeap *heap;
  const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MAX_VIEWS,
                                                D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
  CHECK(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&heap));
  const UINT step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  D3D12_CPU_DESCRIPTOR_HANDLE view;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_view;
  heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &view);
  heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(heap, &gpu_view);

  // resources, and the pattern the shader reads
  ID3D12Resource *uploads[MAX_BINDINGS];
  for (UINT i = 0; i < given; i++) {
    Binding *b = &bindings[i];
    const bool written = b->space == 'u';
    const D3D12_RESOURCE_FLAGS flags = written ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : 0;
    D3D12_RESOURCE_DESC desc = buffer_desc(b->width, flags);
    b->readback_size = b->width;
    if (b->format) {
      desc = (D3D12_RESOURCE_DESC){.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = b->width,
                                   .Height = b->height, .DepthOrArraySize = b->slices, .MipLevels = b->mips,
                                   .Format = b->format->format, .SampleDesc = {1, 0}, .Flags = flags};
      b->readback_size = texture_size(b);
    }
    b->resource = create(D3D12_HEAP_TYPE_DEFAULT, &desc, D3D12_RESOURCE_STATE_COPY_DEST);
    desc = buffer_desc(b->readback_size, 0);
    uploads[i] = create(D3D12_HEAP_TYPE_UPLOAD, &desc, D3D12_RESOURCE_STATE_GENERIC_READ);
    unsigned char *mapped;
    CHECK(ID3D12Resource_Map(uploads[i], 0, NULL, (void **)&mapped));
    size_t file_size = 0, taken = 0;
    unsigned char *file = b->file ? read_file(b->file, &file_size) : NULL;
    UINT64 row = 0;
    for (UINT s = 0; b->format && s < b->slices * b->mips; s++) {
      const UINT m = s % b->mips;
      row = (row + 511) & ~511ull;
      const UINT w = at_least_1(b->width >> m), h = at_least_1(b->height >> m);
      for (UINT y = 0; y < h; y++, row += pitch(b, m), taken += w * b->format->bytes)
        for (UINT x = 0; x < (file ? 1 : w); x++)
          if (file && taken + w * b->format->bytes > file_size)
            DIE("%s: too short", b->file);
          else if (file)
            memcpy(mapped + row, file + taken, w * b->format->bytes);
          else
            fill(mapped + row + x * b->format->bytes, b->format, x, y, w, h);
    }
    if (file && !b->format)
      memcpy(mapped, file, file_size < b->width ? file_size : b->width);
    for (UINT x = 0; !file && !b->format && !written && x + 4 <= b->width; x += 4)
      fill(mapped + x, &formats[0], x / 4 % 1024, x / 4096, 1024, b->width / 4096 + 1);
    free(file);
    if (written)
      b->readback = create(D3D12_HEAP_TYPE_READBACK, &desc, D3D12_RESOURCE_STATE_COPY_DEST);
    if (b->format)
      copy_texture(b, uploads[i], true);
    else
      ID3D12GraphicsCommandList_CopyBufferRegion(list, b->resource, 0, uploads[i], 0, b->width);
    barrier(b->resource, D3D12_RESOURCE_STATE_COPY_DEST,
            written ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  }

  // b0 as a root CBV, and one table with every other view, in the order of the records
  D3D12_DESCRIPTOR_RANGE ranges[MAX_BINDINGS];
  D3D12_STATIC_SAMPLER_DESC samplers[16];
  UINT range_count = 0, sampler_count = 0, views = 0;
  D3D12_GPU_VIRTUAL_ADDRESS root_constants = 0;
  for (UINT r = 0; r < records; r++) {
    UINT type, space, first, last;
    memcpy(&type, record + r * record_size, 4);
    memcpy(&space, record + r * record_size + 4, 4);
    memcpy(&first, record + r * record_size + 8, 4);
    memcpy(&last, record + r * record_size + 12, 4);
    UINT shape = 0; // DXIL's ResourceKind, in the records since validator 1.6
    if (record_size >= 24)
      memcpy(&shape, record + r * record_size + 16, 4);
    const bool cube = shape == 5 || shape == 9, array = shape == 7;
    if (type == 1) {
      for (UINT s = first; s <= last && sampler_count < 16; s++)
        samplers[sampler_count++] = (D3D12_STATIC_SAMPLER_DESC){
            .Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT, .AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            .AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP, .AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
            .MaxLOD = D3D12_FLOAT32_MAX, .ShaderRegister = s, .RegisterSpace = space};
      continue;
    }
    if (type < 2 || type > 9 || last - first >= MAX_VIEWS - views)
      DIE("binding type %u, registers %u to %u: not supported", type, first, last);
    const char kind = type == 2 ? 'b' : type <= 5 ? 't' : 'u';
    const bool as_root = kind == 'b' && !space && !first && !last;
    if (!as_root)
      ranges[range_count++] = (D3D12_DESCRIPTOR_RANGE){
          kind == 'b' ? D3D12_DESCRIPTOR_RANGE_TYPE_CBV : kind == 't' ? D3D12_DESCRIPTOR_RANGE_TYPE_SRV
                                                                      : D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
          last - first + 1, first, space, views};
    for (UINT n = first; n <= last; n++) {
      Binding *b = NULL;
      for (UINT i = 0; i < given && !b; i++)
        if (bindings[i].space == kind && bindings[i].number == (bindings[i].format && kind == 'u' ? first : n))
          b = &bindings[i];
      if (kind == 'b') {
        static unsigned char bytes[65536];
        memset(bytes, 0, sizeof(bytes));
        const D3D12_RESOURCE_DESC desc = buffer_desc(sizeof(bytes), 0);
        ID3D12Resource *buffer = create(D3D12_HEAP_TYPE_UPLOAD, &desc, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (n < 16 && constant_text[n])
          constants(constant_text[n], bytes, sizeof(bytes));
        void *mapped;
        CHECK(ID3D12Resource_Map(buffer, 0, NULL, &mapped));
        memcpy(mapped, bytes, sizeof(bytes));
        if (as_root) {
          root_constants = ID3D12Resource_GetGPUVirtualAddress(buffer);
          break;
        }
        const D3D12_CONSTANT_BUFFER_VIEW_DESC cbv = {ID3D12Resource_GetGPUVirtualAddress(buffer), sizeof(bytes)};
        ID3D12Device_CreateConstantBufferView(device, &cbv, view);
      } else if (kind == 't') {
        const bool buffer = b && !b->format;
        const D3D12_SHADER_RESOURCE_VIEW_DESC nothing = {.Format = DXGI_FORMAT_R32_FLOAT,
            .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D, .Texture2D = {.MipLevels = 1},
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
        const D3D12_SHADER_RESOURCE_VIEW_DESC structured = {.ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
            .Buffer = {0, buffer ? b->width / b->height : 0, buffer ? b->height : 0, 0}};
        D3D12_SHADER_RESOURCE_VIEW_DESC whole = {.Format = b && b->format ? b->format->format : DXGI_FORMAT_R32_FLOAT,
            .ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D, .Texture2D = {.MipLevels = -1},
            .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
        if (cube)
          whole.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY,
          whole.TextureCubeArray = (D3D12_TEXCUBE_ARRAY_SRV){0, -1, 0, b ? b->slices / 6 : 1, 0};
        else if (array)
          whole.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY,
          whole.Texture2DArray = (D3D12_TEX2D_ARRAY_SRV){0, -1, 0, b ? b->slices : 1, 0, 0};
        ID3D12Device_CreateShaderResourceView(device, b ? b->resource : NULL,
                                              buffer ? &structured : !b && !cube && !array ? &nothing : &whole, view);
      } else {
        const UINT mip = b && b->format ? n - first : 0;
        const bool missing = !b || mip >= b->mips;
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav = {.Format = b && b->format ? b->format->format : DXGI_FORMAT_R32_FLOAT,
            .ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D, .Texture2D = {.MipSlice = missing ? 0 : mip}};
        if (b && !b->format)
          uav = (D3D12_UNORDERED_ACCESS_VIEW_DESC){.ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
                                                   .Buffer = {0, b->width / b->height, b->height, 0, 0}};
        if (b && !b->format && type == 7) // raw
          uav.Format = DXGI_FORMAT_R32_TYPELESS,
          uav.Buffer = (D3D12_BUFFER_UAV){0, b->width / 4, 0, 0, D3D12_BUFFER_UAV_FLAG_RAW};
        else if (array)
          uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY,
          uav.Texture2DArray = (D3D12_TEX2D_ARRAY_UAV){missing ? 0 : mip, 0, b ? b->slices : 1, 0};
        ID3D12Device_CreateUnorderedAccessView(device, missing ? NULL : b->resource, NULL, &uav, view);
      }
      if (!b && kind != 'b')
        printf("%c%u: nothing bound\n", kind, n);
      views++, view.ptr += step;
    }
  }
  ID3DBlob *blob, *error = NULL;
  ID3D12RootSignature *root;
  const D3D12_ROOT_PARAMETER parameters[2] = {
      {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {range_count, ranges}},
      {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, .Descriptor = {0, 0}}};
  const D3D12_ROOT_SIGNATURE_DESC root_desc = {root_constants ? 2 : 1, parameters, sampler_count, samplers, 0};
  CHECK(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error));
  CHECK(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                         &IID_ID3D12RootSignature, (void **)&root));
  ID3D12PipelineState *pipeline;
  const D3D12_COMPUTE_PIPELINE_STATE_DESC pso = {.pRootSignature = root, .CS = {code, size}};
  CHECK(ID3D12Device_CreateComputePipelineState(device, &pso, &IID_ID3D12PipelineState, (void **)&pipeline));

  ID3D12QueryHeap *queries;
  const D3D12_QUERY_HEAP_DESC query_desc = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
  CHECK(ID3D12Device_CreateQueryHeap(device, &query_desc, &IID_ID3D12QueryHeap, (void **)&queries));
  const D3D12_RESOURCE_DESC times_desc = buffer_desc(16, 0);
  ID3D12Resource *times = create(D3D12_HEAP_TYPE_READBACK, &times_desc, D3D12_RESOURCE_STATE_COPY_DEST);
  UINT64 frequency;
  CHECK(ID3D12CommandQueue_GetTimestampFrequency(queue, &frequency));
  double *took = calloc(dispatches, sizeof(*took));

  // a command list a dispatch, so that nothing overlaps; the last one also reads back what was written
  for (UINT d = 0; d < dispatches; d++) {
    if (d) {
      CHECK(ID3D12CommandAllocator_Reset(allocator));
      CHECK(ID3D12GraphicsCommandList_Reset(list, allocator, NULL));
    }
    for (UINT i = 0; i < given; i++)
      if (bindings[i].space == 'u') {
        barrier(bindings[i].resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST);
        if (bindings[i].format)
          copy_texture(&bindings[i], uploads[i], true);
        else
          ID3D12GraphicsCommandList_CopyBufferRegion(list, bindings[i].resource, 0, uploads[i], 0, bindings[i].width);
        barrier(bindings[i].resource, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
      }
    ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 1, &heap);
    ID3D12GraphicsCommandList_SetComputeRootSignature(list, root);
    ID3D12GraphicsCommandList_SetPipelineState(list, pipeline);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(list, 0, gpu_view);
    if (root_constants)
      ID3D12GraphicsCommandList_SetComputeRootConstantBufferView(list, 1, root_constants);
    ID3D12GraphicsCommandList_EndQuery(list, queries, D3D12_QUERY_TYPE_TIMESTAMP, 0);
    ID3D12GraphicsCommandList_Dispatch(list, groups[0], groups[1], groups[2]);
    ID3D12GraphicsCommandList_EndQuery(list, queries, D3D12_QUERY_TYPE_TIMESTAMP, 1);
    ID3D12GraphicsCommandList_ResolveQueryData(list, queries, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, times, 0);
    for (UINT i = 0; i < given && d == dispatches - 1; i++)
      if (bindings[i].space == 'u') {
        barrier(bindings[i].resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (bindings[i].format)
          copy_texture(&bindings[i], bindings[i].readback, false);
        else
          ID3D12GraphicsCommandList_CopyBufferRegion(list, bindings[i].readback, 0, bindings[i].resource, 0,
                                                     bindings[i].width);
      }
    CHECK(ID3D12GraphicsCommandList_Close(list));
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&list);
    CHECK(ID3D12CommandQueue_Signal(queue, fence, d + 1));
    CHECK(ID3D12Fence_SetEventOnCompletion(fence, d + 1, NULL));
    const UINT64 *stamps;
    CHECK(ID3D12Resource_Map(times, 0, NULL, (void **)&stamps));
    took[d] = 1000.0 * (stamps[1] - stamps[0]) / frequency;
    ID3D12Resource_Unmap(times, 0, NULL);
  }
  CHECK(ID3D12Device_GetDeviceRemovedReason(device));
  if (capture)
    capture_stop();

  FILE *out = output ? fopen(output, "wb") : NULL;
  if (output && !out)
    DIE("cannot write %s", output);
  for (UINT i = 0; i < given; i++) {
    const Binding *b = &bindings[i];
    if (b->space != 'u')
      continue;
    const unsigned char *mapped;
    CHECK(ID3D12Resource_Map(b->readback, 0, NULL, (void **)&mapped));
    UINT64 row = 0, digest = 0xcbf29ce484222325;
    for (UINT s = 0; s < (b->format ? b->slices * b->mips : 1); s++) {
      const UINT m = s % b->mips;
      row = (row + 511) & ~511ull;
      const UINT bytes = b->format ? at_least_1(b->width >> m) * b->format->bytes : b->width;
      for (UINT y = 0; y < (b->format ? at_least_1(b->height >> m) : 1); y++, row += b->format ? pitch(b, m) : 0) {
        for (UINT x = 0; x < bytes; x++)
          digest = (digest ^ mapped[row + x]) * 0x100000001b3;
        if (out)
          fwrite(mapped + row, 1, bytes, out);
      }
    }
    printf("u%u: %016llx\n", b->number, (unsigned long long)digest);
  }
  if (out)
    fclose(out);
  qsort(took, dispatches, sizeof(*took), compare);
  printf("%u dispatches, ms: median %.3f, fastest %.3f, 90th percentile %.3f\n", dispatches, took[dispatches / 2],
         took[0], took[dispatches * 9 / 10]);
  return 0;
}
