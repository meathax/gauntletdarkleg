#pragma once
// D3D12 debug layer for the game and the scene tools: GDL_SCENE_D3D_DEBUG=1 (needs the Windows "Graphics Tools" feature).
// enable() before the device is created, watch() right after it, report() when the work is done. Without the variable
// nothing happens.
//
// The message queue of a device keeps 1024 messages and drops the rest. Every pipeline that is not in the on-disk library yet
// stores one ("library does not have a pipeline stored with name"), so a run with an empty cache filled the queue during
// start-up and a report of "0 errors" said nothing about the frames after it. watch() leaves that message out and raises the
// limit; report() says when messages were dropped all the same.
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace gdl::gpu::d3d_debug {

inline bool requested() {
    static const bool on = [] { const char* e = std::getenv("GDL_SCENE_D3D_DEBUG"); return e && *e && std::string(e) != "0"; }();
    return on;
}

inline void enable() {
    if (!requested()) return;
    ID3D12Debug* debug = nullptr;
    if (SUCCEEDED(D3D12GetDebugInterface(__uuidof(ID3D12Debug), reinterpret_cast<void**>(&debug))) && debug) { debug->EnableDebugLayer(); debug->Release(); }
    else std::fprintf(stderr, "D3D12 debug layer not available\n");
}

inline void watch(ID3D12Device* device) {
    ID3D12InfoQueue* queue = nullptr;
    if (!requested() || !device || FAILED(device->QueryInterface(__uuidof(ID3D12InfoQueue), reinterpret_cast<void**>(&queue))) || !queue) return;
    queue->SetMessageCountLimit(65536);
    D3D12_MESSAGE_ID expected[] = {D3D12_MESSAGE_ID_LOADPIPELINE_NAMENOTFOUND};
    D3D12_INFO_QUEUE_FILTER filter{};
    filter.DenyList.NumIDs = 1;
    filter.DenyList.pIDList = expected;
    queue->AddStorageFilterEntries(&filter);
    queue->Release();
}

// One line per kind of message (severity and id) with its count and the first text. Returns the number of errors.
inline uint64_t report(ID3D12Device* device, std::FILE* out) {
    ID3D12InfoQueue* queue = nullptr;
    if (!requested() || !device || FAILED(device->QueryInterface(__uuidof(ID3D12InfoQueue), reinterpret_cast<void**>(&queue))) || !queue) return 0;
    struct Kind { uint64_t count = 0; std::string text; };
    std::map<std::pair<int, int>, Kind> kinds;      // severity first: corruption and errors before warnings
    const UINT64 total = queue->GetNumStoredMessages(), dropped = queue->GetNumMessagesDiscardedByMessageCountLimit();
    uint64_t errors = 0;
    std::vector<char> buffer;
    for (UINT64 k = 0; k < total; ++k) {
        SIZE_T bytes = 0;
        if (FAILED(queue->GetMessage(k, nullptr, &bytes)) || bytes == 0) continue;
        buffer.resize(bytes);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        if (FAILED(queue->GetMessage(k, message, &bytes))) continue;
        if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++errors;
        Kind& kind = kinds[{static_cast<int>(message->Severity), static_cast<int>(message->ID)}];
        if (kind.count++ == 0) kind.text = message->pDescription ? message->pDescription : "";
    }
    std::fprintf(out, "D3D12 debug layer: %llu messages, %llu errors", static_cast<unsigned long long>(total), static_cast<unsigned long long>(errors));
    if (dropped) std::fprintf(out, " (%llu more were dropped: the counts are incomplete)", static_cast<unsigned long long>(dropped));
    std::fprintf(out, "\n");
    for (const auto& [key, kind] : kinds)
        std::fprintf(out, "  D3D12 [%d] #%d x%llu %s\n", key.first, key.second, static_cast<unsigned long long>(kind.count), kind.text.c_str());
    std::fflush(out);
    queue->Release();
    return errors;
}

} // namespace gdl::gpu::d3d_debug
