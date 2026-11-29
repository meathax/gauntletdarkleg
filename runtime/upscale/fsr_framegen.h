// gdl::upscale::fsrfg: AMD FSR 3.1 frame generation. No FidelityFX header is needed by the caller.
//
// FSR frame generation replaces the swap chain: the object returned by createSwapChain implements
// IDXGISwapChain4, presents real and generated frames from its own threads and owns the pacing.
//
//   start-up              nothing (the DLL is loaded on first use)
//   swap-chain creation   fsrfg::createSwapChain(factory, queue, hwnd, desc, &swapChain)   instead of CreateSwapChainForHwnd
//                         fsrfg::createContext(device, sizes, back-buffer format)
//   every displayed frame fsrfg::frame(cmd, frameData, inputs, enabled) on the frame's command list, before
//                         ExecuteCommandLists; then swapChain->Present as usual
//   resize                destroyContext, ResizeBuffers on the swap chain, createContext
//   shutdown / toggle off frame(..., enabled = false) once, destroyContext, release the swap chain,
//                         destroySwapChainContext
//
// It cannot be combined with the Streamline swap-chain proxy: the presenter creates its swap chain
// through exactly one of streamline::createFactory (DLSS-G), fsrfg::createSwapChain (FSR) or plain DXGI.
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <string>

#include "upscaler.h"

namespace gdl::upscale::fsrfg {

bool available(std::string* reason);

bool createSwapChain(IDXGIFactory* factory, ID3D12CommandQueue* queue, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain4** swapChain, std::string* error);
bool createContext(ID3D12Device* device, uint32_t outW, uint32_t outH, uint32_t renderW, uint32_t renderH, DXGI_FORMAT backBufferFormat, std::string* error);

struct Inputs {
    ID3D12Resource* depth = nullptr;        // render resolution, conventions of upscaler.h
    ID3D12Resource* motion = nullptr;       // render resolution
    ID3D12Resource* hudless = nullptr;      // output resolution, the image before the 2D layer (the back buffer contains the 2D layer); may be null
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    uint32_t renderW = 0, renderH = 0, outW = 0, outH = 0;
    uint32_t pictureX = 0, pictureY = 0, pictureW = 0, pictureH = 0;   // generationRect; 0 x 0 = the whole back buffer
};
void frame(ID3D12GraphicsCommandList* cmd, const FrameData& frame, const Inputs& in, bool enabled);

void destroyContext();
void destroySwapChainContext();     // after the swap chain has been released

} // namespace gdl::upscale::fsrfg
