// Sharpening after MetalFX's upscaling, for the game's option of that name. PC 5.02 asks FSR for it in ffxDispatch
// (enableSharpening, sharpness), and MetalFX has none. MetalFX writes to our texture, and shaders/sharpen.hlsl from
// there to the game's. The strength follows the scale of FSR's own: 1 is all of it, 0.5 a half, 0 a quarter.
//
// ffxDispatch may leave its own root signature, pipeline and descriptor heap on the command list (FidelityFX API: the
// application sets them again after it), so nothing is put back.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace sharpen_code {
const uint32_t dxil[] = {
#include "shaders/sharpen.inc"
};
}

class Sharpen {
public:
    // Where the upscaler is to write instead of `output`, in the state of an unordered access; nullptr: not possible, no sharpening
    ID3D12Resource *target(ID3D12Resource *output) {
        D3D12_RESOURCE_DESC d = output->GetDesc();
        if (between) {
            const D3D12_RESOURCE_DESC b = between->GetDesc();
            if (b.Width == d.Width && b.Height == d.Height && b.Format == d.Format) return between;
            old.push_back(between), between = nullptr;  // the GPU may still read it
        }
        if (failed || (!pipeline && !prepare(output))) return nullptr;
        D3D12_HEAP_PROPERTIES h{};
        h.Type = D3D12_HEAP_TYPE_DEFAULT;
        d.Alignment = 0;
        if (!check(device->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                   __uuidof(ID3D12Resource), (void **)&between), "no texture")) return nullptr;
        return between;
    }

    // After the upscale to target(output); sharpness from 0 to 1. `output` is in the state of an unordered access and stays in it
    void run(ID3D12GraphicsCommandList *list, ID3D12Resource *output, float sharpness) {
        const D3D12_RESOURCE_DESC d = output->GetDesc();
        const UINT pair = 2 * (turn++ % PAIRS);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu;
        D3D12_GPU_DESCRIPTOR_HANDLE gpu;
        cpu = heap->GetCPUDescriptorHandleForHeapStart(), gpu = heap->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += pair * step, gpu.ptr += pair * step;
        device->CreateShaderResourceView(between, nullptr, cpu);
        cpu.ptr += step;
        device->CreateUnorderedAccessView(output, nullptr, nullptr, cpu);

        change(list, between, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        struct { UINT w, h; float strength; } c{(UINT)d.Width, d.Height, exp2f(2 * std::clamp(sharpness, 0.f, 1.f) - 2)};
        list->SetDescriptorHeaps(1, &heap);
        list->SetComputeRootSignature(root);
        list->SetPipelineState(pipeline);
        list->SetComputeRoot32BitConstants(0, 3, &c, 0);
        list->SetComputeRootDescriptorTable(1, gpu);
        list->Dispatch((c.w + 7) / 8, (c.h + 7) / 8, 1);
        change(list, between, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV, b.UAV.pResource = output;
        list->ResourceBarrier(1, &b);
    }

    // The GPU is done with it: so ffxDestroyContext wants it from the game
    ~Sharpen() {
        for (ID3D12Resource *r : old) r->Release();
        for (IUnknown *x : {(IUnknown *)between, (IUnknown *)pipeline, (IUnknown *)root, (IUnknown *)heap, (IUnknown *)device})
            if (x) x->Release();
    }

private:
    static constexpr UINT PAIRS = 16;  // of descriptors, one a frame: more than the frames on their way to the GPU
    ID3D12Device *device = nullptr;
    ID3D12RootSignature *root = nullptr;
    ID3D12PipelineState *pipeline = nullptr;
    ID3D12DescriptorHeap *heap = nullptr;
    ID3D12Resource *between = nullptr;
    std::vector<ID3D12Resource *> old;
    UINT step = 0, turn = 0;
    bool failed = false;

    bool check(HRESULT r, const char *what) {
        if (r >= 0) return true;
        fprintf(stderr, "[RED] w3dx: no sharpening: %s (%#x)\n", what, (unsigned)r);
        failed = true;
        return false;
    }
    static void change(ID3D12GraphicsCommandList *list, ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &b);
    }
    bool prepare(ID3D12Resource *any) {
        if (!check(any->GetDevice(__uuidof(ID3D12Device), (void **)&device), "no device")) return false;
        const D3D12_DESCRIPTOR_RANGE ranges[] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
        D3D12_ROOT_PARAMETER p[2]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, p[0].Constants = {0, 0, 3};
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, p[1].DescriptorTable = {2, ranges};
        const D3D12_ROOT_SIGNATURE_DESC rd{2, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ID3DBlob *blob = nullptr;
        if (!check(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "no root signature")) return false;
        const HRESULT made = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), (void **)&root);
        blob->Release();
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * PAIRS, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root, pd.CS = {sharpen_code::dxil, sizeof sharpen_code::dxil};
        step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        return check(made, "no root signature") &&
               check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void **)&heap), "no descriptor heap") &&
               check(device->CreateComputePipelineState(&pd, __uuidof(ID3D12PipelineState), (void **)&pipeline), "no pipeline");
    }
};
