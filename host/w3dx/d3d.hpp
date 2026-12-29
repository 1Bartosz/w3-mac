// The D3D12 and DXGI headers of the Mullion fork, for recomp/com.py and
// host/w3dx/com.cpp. Methods that return a structure take a pointer to it as their second argument, as on
// Windows x64 (WIDL_EXPLICIT_AGGREGATE_RETURNS).
#pragma once
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <dxgidebug.h>
#include "d3d12_device_interfaces.hpp"  // ID3D12Device11 to 15

// From the D3D12 documentation: newer than the mingw-w64 headers, and Mullion declares them in a private header.
MIDL_INTERFACE("ee936ef9-599d-4d28-938e-23c4ad05ce51")
ID3D12GraphicsCommandList8 : public ID3D12GraphicsCommandList7 {
    virtual void STDMETHODCALLTYPE OMSetFrontAndBackStencilRef(UINT FrontStencilRef, UINT BackStencilRef) = 0;
};
__CRT_UUID_DECL(ID3D12GraphicsCommandList8, 0xee936ef9, 0x599d, 0x4d28, 0x93, 0x8e, 0x23, 0xc4, 0xad, 0x05, 0xce, 0x51)
MIDL_INTERFACE("34ed2808-ffe6-4c2b-b11a-cabd2b0c59e1")
ID3D12GraphicsCommandList9 : public ID3D12GraphicsCommandList8 {
    virtual void STDMETHODCALLTYPE RSSetDepthBias(FLOAT DepthBias, FLOAT DepthBiasClamp, FLOAT SlopeScaledDepthBias) = 0;
    virtual void STDMETHODCALLTYPE IASetIndexBufferStripCutValue(D3D12_INDEX_BUFFER_STRIP_CUT_VALUE IBStripCutValue) = 0;
};
__CRT_UUID_DECL(ID3D12GraphicsCommandList9, 0x34ed2808, 0xffe6, 0x4c2b, 0xb1, 0x1a, 0xca, 0xbd, 0x2b, 0x0c, 0x59, 0xe1)

// prepare.cpp: the game made a root signature from this blob
void prepare_pipelines(ID3D12Device *device, const void *blob, size_t size, const void *signature);
// shaders.cpp: puts our compute shader in the place of the game's, if there is one
bool own_shader(D3D12_SHADER_BYTECODE &shader);
// framegen.cpp: the game presents
void framegen_present(IDXGISwapChain *chain, UINT flags);
