// D3D12 in C, for d3d.c: the screen is cleared and a triangle drawn with a root signature, and with it what the game uses
// in a frame: resources placed in a heap, a descriptor heap that shaders see, predication and stream output. The last
// frame is read back and its pixels are checked.
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shaders.h"

enum { BUFFERS = 3, DRAWS = 3, ALIGN = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT };

#define CHECK(call)                                                                                                    \
  do {                                                                                                                 \
    HRESULT hr_ = (call);                                                                                              \
    if (FAILED(hr_)) {                                                                                                 \
      fprintf(stderr, "[RED] %s:%d: %s: %#x\n", __FILE__, __LINE__, #call, (unsigned)hr_);                             \
      return 2;                                                                                                        \
    }                                                                                                                  \
  } while (0)

typedef struct { float position[4], color[4]; } Vertex;
static const Vertex vertices[3] = {
    {{0, 1, 0.5f, 1}, {1, 0, 0, 1}}, {{1, -1, 0.5f, 1}, {0, 1, 0, 1}}, {{-1, -1, 0.5f, 1}, {0, 0, 1, 1}}};
// scale and offset: the large triangle, a small one left out by predication (upper left), a small one drawn (upper right)
static const float constants[DRAWS][2][4] = {{{0.7f, 0.7f, 1, 1}, {0, -0.1f, 0, 0}},
                                             {{0.15f, 0.15f, 1, 1}, {-0.75f, 0.75f, 0, 0}},
                                             {{0.15f, 0.15f, 1, 1}, {0.75f, 0.75f, 0, 0}}};
static const float clear[4] = {0.1f, 0.2f, 0.3f, 1};

static ID3D12Device *device;
static ID3D12GraphicsCommandList *list;

static D3D12_RESOURCE_DESC buffer_desc(UINT64 size) {
  return (D3D12_RESOURCE_DESC){.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = size, .Height = 1,
                               .DepthOrArraySize = 1, .MipLevels = 1, .SampleDesc = {1, 0},
                               .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
}

static void barrier(ID3D12Resource *resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
  D3D12_RESOURCE_BARRIER b = {.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                              .Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to}};
  ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
}

static int check_pixel(const unsigned char *pixel, float r, float g, float b, const char *what) {
  const float want[3] = {r, g, b};
  int ok = 1;
  for (int i = 0; i < 3; i++)
    ok &= fabsf(pixel[i] - want[i] * 255) <= 4;
  printf("%-34s %3d %3d %3d  expected %3.0f %3.0f %3.0f  %s\n", what, pixel[0], pixel[1], pixel[2], r * 255, g * 255,
         b * 255, ok ? "OK" : "[RED] WRONG");
  return ok;
}

int draw(void *view, int frames) {
  IDXGIFactory4 *factory;
  IDXGIAdapter1 *adapter;
  CHECK(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void **)&factory));
  CHECK(IDXGIFactory4_EnumAdapters1(factory, 0, &adapter));
  CHECK(D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device, (void **)&device));

  D3D12_FEATURE_DATA_D3D12_OPTIONS options = {0};
  D3D12_FEATURE_DATA_D3D12_OPTIONS6 options6 = {0};
  D3D12_FEATURE_DATA_SHADER_MODEL model = {D3D_SHADER_MODEL_6_6};
  CHECK(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)));
  CHECK(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_D3D12_OPTIONS6, &options6, sizeof(options6)));
  CHECK(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model)));
  printf("heaps: tier %d, resource binding: tier %d, VRS: tier %d, shader model %d.%d\n",
         options.ResourceHeapTier, options.ResourceBindingTier, options6.VariableShadingRateTier,
         model.HighestShaderModel >> 4, model.HighestShaderModel & 15);

  ID3D12CommandQueue *queue;
  ID3D12CommandAllocator *allocators[BUFFERS];
  D3D12_COMMAND_QUEUE_DESC queue_desc = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
  CHECK(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue));
  for (int i = 0; i < BUFFERS; i++)
    CHECK(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                              (void **)&allocators[i]));
  CHECK(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0], NULL,
                                       &IID_ID3D12GraphicsCommandList, (void **)&list));
  CHECK(ID3D12GraphicsCommandList_Close(list));

  IDXGISwapChain1 *swapchain1;
  IDXGISwapChain3 *swapchain;
  DXGI_SWAP_CHAIN_DESC1 swapchain_desc = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {1, 0},
                                          .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = BUFFERS,
                                          .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
  CHECK(IDXGIFactory4_CreateSwapChainForHwnd(factory, (IUnknown *)queue, view, &swapchain_desc, NULL, NULL, &swapchain1));
  CHECK(IDXGISwapChain1_QueryInterface(swapchain1, &IID_IDXGISwapChain3, (void **)&swapchain));
  CHECK(IDXGISwapChain3_GetDesc1(swapchain, &swapchain_desc));
  const UINT width = swapchain_desc.Width, height = swapchain_desc.Height;
  printf("window: %u x %u pixels\n", width, height);

  ID3D12DescriptorHeap *targets, *views;
  D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, BUFFERS, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
  CHECK(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&targets));
  heap_desc = (D3D12_DESCRIPTOR_HEAP_DESC){D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, DRAWS,
                                           D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
  CHECK(ID3D12Device_CreateDescriptorHeap(device, &heap_desc, &IID_ID3D12DescriptorHeap, (void **)&views));
  const UINT target_step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  const UINT view_step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  D3D12_CPU_DESCRIPTOR_HANDLE target0, view0;
  D3D12_GPU_DESCRIPTOR_HANDLE gpu_view0;
  targets->lpVtbl->GetCPUDescriptorHandleForHeapStart(targets, &target0);
  views->lpVtbl->GetCPUDescriptorHandleForHeapStart(views, &view0);
  views->lpVtbl->GetGPUDescriptorHandleForHeapStart(views, &gpu_view0);
  ID3D12Resource *back[BUFFERS];
  for (UINT i = 0; i < BUFFERS; i++) {
    CHECK(IDXGISwapChain3_GetBuffer(swapchain, i, &IID_ID3D12Resource, (void **)&back[i]));
    ID3D12Device_CreateRenderTargetView(device, back[i], NULL,
                                        (D3D12_CPU_DESCRIPTOR_HANDLE){target0.ptr + i * target_step});
  }

  // one UPLOAD heap with two buffers placed in it: the vertices, and the constants with the predicates
  ID3D12Heap *heap;
  ID3D12Resource *vertex_buffer, *constant_buffer;
  D3D12_HEAP_DESC upload = {2 * ALIGN, {.Type = D3D12_HEAP_TYPE_UPLOAD}, ALIGN, D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS};
  CHECK(ID3D12Device_CreateHeap(device, &upload, &IID_ID3D12Heap, (void **)&heap));
  D3D12_RESOURCE_DESC desc = buffer_desc(ALIGN);
  CHECK(ID3D12Device_CreatePlacedResource(device, heap, 0, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                          &IID_ID3D12Resource, (void **)&vertex_buffer));
  CHECK(ID3D12Device_CreatePlacedResource(device, heap, ALIGN, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                          &IID_ID3D12Resource, (void **)&constant_buffer));
  char *mapped;
  CHECK(ID3D12Resource_Map(vertex_buffer, 0, NULL, (void **)&mapped));
  memcpy(mapped, vertices, sizeof(vertices));
  CHECK(ID3D12Resource_Map(constant_buffer, 0, NULL, (void **)&mapped));
  for (UINT i = 0; i < DRAWS; i++) {
    memcpy(mapped + 256 * i, constants[i], sizeof(constants[i]));
    D3D12_CONSTANT_BUFFER_VIEW_DESC cbv = {ID3D12Resource_GetGPUVirtualAddress(constant_buffer) + 256 * i, 256};
    ID3D12Device_CreateConstantBufferView(device, &cbv, (D3D12_CPU_DESCRIPTOR_HANDLE){view0.ptr + i * view_step});
  }
  // predicates: 0 leaves the drawing out with EQUAL_ZERO, 1 does not; then a zero for the counter of stream output
  const UINT64 predicates = 4096, zero = predicates + 16;
  memcpy(mapped + predicates, (const UINT64[]){0, 1, 0}, 24);

  const D3D12_HEAP_PROPERTIES in_gpu = {.Type = D3D12_HEAP_TYPE_DEFAULT}, readable = {.Type = D3D12_HEAP_TYPE_READBACK};
  ID3D12Resource *streamed, *readback;
  const UINT pitch = (width * 4 + 255) & ~255u;
  const UINT64 streamed_at = (UINT64)pitch * height;
  desc = buffer_desc(4096);
  CHECK(ID3D12Device_CreateCommittedResource(device, &in_gpu, 0, &desc, D3D12_RESOURCE_STATE_COMMON, NULL,
                                             &IID_ID3D12Resource, (void **)&streamed));
  desc = buffer_desc(streamed_at + 4096);
  CHECK(ID3D12Device_CreateCommittedResource(device, &readable, 0, &desc, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                             &IID_ID3D12Resource, (void **)&readback));

  ID3DBlob *blob, *error = NULL;
  ID3D12RootSignature *root;
  D3D12_DESCRIPTOR_RANGE range = {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 1, 0, 0, 0};
  D3D12_ROOT_PARAMETER parameter = {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
                                    .DescriptorTable = {1, &range}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX};
  D3D12_ROOT_SIGNATURE_DESC root_desc = {1, &parameter, 0, NULL,
                                         D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                                             D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT};
  CHECK(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error));
  CHECK(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                         &IID_ID3D12RootSignature, (void **)&root));

  const D3D12_INPUT_ELEMENT_DESC layout[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, 0, 0},
                                             {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, 0, 0}};
  D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {
      .pRootSignature = root, .VS = {vs_code, sizeof(vs_code)}, .PS = {ps_code, sizeof(ps_code)}, .SampleMask = ~0u,
      .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_BACK, .DepthClipEnable = TRUE},
      .InputLayout = {layout, 2}, .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE,
      .NumRenderTargets = 1, .RTVFormats = {DXGI_FORMAT_R8G8B8A8_UNORM}, .SampleDesc = {1, 0}};
  pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
  ID3D12PipelineState *plain, *streaming;
  CHECK(ID3D12Device_CreateGraphicsPipelineState(device, &pso, &IID_ID3D12PipelineState, (void **)&plain));
  const D3D12_SO_DECLARATION_ENTRY entries[] = {{0, "SV_Position", 0, 0, 4, 0}, {0, "COLOR", 0, 0, 4, 0}};
  const UINT stride = sizeof(Vertex);
  pso.StreamOutput = (D3D12_STREAM_OUTPUT_DESC){entries, 2, &stride, 1, 0};
  CHECK(ID3D12Device_CreateGraphicsPipelineState(device, &pso, &IID_ID3D12PipelineState, (void **)&streaming));

  ID3D12Fence *fence;
  CHECK(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence));
  HANDLE reached = CreateEventW(NULL, FALSE, FALSE, NULL);
  UINT64 ends[BUFFERS] = {0};
  LARGE_INTEGER began, ended, frequency;
  QueryPerformanceCounter(&began);

  for (int frame = 0; frame < frames; frame++) {
    const bool last = frame == frames - 1;
    const UINT i = IDXGISwapChain3_GetCurrentBackBufferIndex(swapchain);
    if (ID3D12Fence_GetCompletedValue(fence) < ends[i]) {
      CHECK(ID3D12Fence_SetEventOnCompletion(fence, ends[i], reached));
      WaitForSingleObject(reached, INFINITE);
    }
    CHECK(ID3D12CommandAllocator_Reset(allocators[i]));
    CHECK(ID3D12GraphicsCommandList_Reset(list, allocators[i], streaming));
    barrier(back[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    barrier(streamed, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    // the counter of the bytes that stream output wrote starts at zero
    ID3D12GraphicsCommandList_CopyBufferRegion(list, streamed, 0, constant_buffer, zero, 8);
    barrier(streamed, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
    const D3D12_CPU_DESCRIPTOR_HANDLE target = {target0.ptr + i * target_step};
    ID3D12GraphicsCommandList_ClearRenderTargetView(list, target, clear, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(list, 1, &target, FALSE, NULL);
    const D3D12_VIEWPORT viewport = {0, 0, width, height, 0, 1};
    const D3D12_RECT scissor = {0, 0, width, height};
    ID3D12GraphicsCommandList_RSSetViewports(list, 1, &viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &scissor);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, root);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 1, &views);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_VERTEX_BUFFER_VIEW vbv = {ID3D12Resource_GetGPUVirtualAddress(vertex_buffer), sizeof(vertices), stride};
    ID3D12GraphicsCommandList_IASetVertexBuffers(list, 0, 1, &vbv);
    const D3D12_GPU_VIRTUAL_ADDRESS so = ID3D12Resource_GetGPUVirtualAddress(streamed);
    const D3D12_STREAM_OUTPUT_BUFFER_VIEW sov = {so + 256, sizeof(vertices), so};
    ID3D12GraphicsCommandList_SOSetTargets(list, 0, 1, &sov);
    for (UINT n = 0; n < DRAWS; n++) {
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(
          list, 0, (D3D12_GPU_DESCRIPTOR_HANDLE){gpu_view0.ptr + n * view_step});
      if (n == 1) {
        ID3D12GraphicsCommandList_SOSetTargets(list, 0, 1, NULL);
        ID3D12GraphicsCommandList_SetPipelineState(list, plain);
      }
      if (n)
        ID3D12GraphicsCommandList_SetPredication(list, constant_buffer, predicates + 8 * (n - 1),
                                                 D3D12_PREDICATION_OP_EQUAL_ZERO);
      ID3D12GraphicsCommandList_DrawInstanced(list, 3, 1, 0, 0);
    }
    ID3D12GraphicsCommandList_SetPredication(list, NULL, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
    if (last) {
      barrier(back[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
      barrier(streamed, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
      const D3D12_TEXTURE_COPY_LOCATION
          from = {back[i], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = 0}},
          to = {readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                {.PlacedFootprint = {0, {DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, pitch}}}};
      ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL);
      ID3D12GraphicsCommandList_CopyBufferRegion(list, readback, streamed_at, streamed, 0, 4096);
      barrier(back[i], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
      barrier(streamed, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    } else {
      barrier(back[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
      barrier(streamed, D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COMMON);
    }
    CHECK(ID3D12GraphicsCommandList_Close(list));
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&list);
    CHECK(IDXGISwapChain3_Present(swapchain, 1, 0));
    ends[i] = frame + 1;
    CHECK(ID3D12CommandQueue_Signal(queue, fence, ends[i]));
  }
  // no event: the call itself waits
  CHECK(ID3D12Fence_SetEventOnCompletion(fence, frames, NULL));
  QueryPerformanceCounter(&ended);
  QueryPerformanceFrequency(&frequency);
  printf("%d frames, %.1f a second\n", frames, frames * (double)frequency.QuadPart / (ended.QuadPart - began.QuadPart));
  CHECK(ID3D12Device_GetDeviceRemovedReason(device));

  const unsigned char *pixels;
  CHECK(ID3D12Resource_Map(readback, 0, NULL, (void **)&pixels));
#define AT(x, y) (pixels + (UINT)((1.0f - (y)) / 2 * height) * pitch + (UINT)(((x) + 1.0f) / 2 * width) * 4)
  int ok = check_pixel(AT(-0.95f, -0.95f), clear[0], clear[1], clear[2], "background");
  // the point (0, 0) of the triangle: the upper vertex weighs 1/2, the lower ones 1/4 each
  ok &= check_pixel(AT(0, -0.1f), 0.5f, 0.25f, 0.25f, "middle of the triangle");
  ok &= check_pixel(AT(-0.75f, 0.75f), clear[0], clear[1], clear[2], "predication: left out");
  ok &= check_pixel(AT(0.75f, 0.75f), 0.5f, 0.25f, 0.25f, "predication: drawn");
  const UINT64 written = *(const UINT64 *)(pixels + streamed_at);
  const Vertex *out = (const Vertex *)(pixels + streamed_at + 256);
  int same = written == sizeof(vertices);
  for (int v = 0; v < 3; v++)
    for (int c = 0; c < 4; c++)
      same &= fabsf(out[v].position[c] - (vertices[v].position[c] * constants[0][0][c] + constants[0][1][c])) < 1e-5f &&
              out[v].color[c] == vertices[v].color[c];
  printf("%-34s %llu bytes  %s\n", "stream output", (unsigned long long)written, same ? "OK" : "[RED] WRONG");
  return ok && same ? 0 : 1;
}
