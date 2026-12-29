#include "core/d3d12_diagnostics.h"

#include <d3d12sdklayers.h>
#include <dxgi1_3.h>
#include <dxgidebug.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace gfxbox {

using Microsoft::WRL::ComPtr;

bool D3D12Diagnostics::EnableDebugLayer(bool requested, bool strictMode) {
    debugLayerEnabled_ = false;
    if (!requested && !strictMode) {
        return true;
    }

    ComPtr<ID3D12Debug> debugController;
    const HRESULT hr = D3D12GetDebugInterface(IID_PPV_ARGS(&debugController));
    if (FAILED(hr) || !debugController) {
        if (strictMode) {
            std::fprintf(stderr, "[D3D12] Failed to enable D3D12 Debug Layer (hr=0x%08X).\n",
                static_cast<unsigned>(hr));
            return false;
        }
        std::fprintf(stderr, "[D3D12] Debug Layer unavailable (hr=0x%08X); continuing without it.\n",
            static_cast<unsigned>(hr));
        return true;
    }

    debugController->EnableDebugLayer();
    debugLayerEnabled_ = true;
    return true;
}

void D3D12Diagnostics::AttachDevice(ID3D12Device* device) {
    infoQueue_.Reset();
    if (!debugLayerEnabled_ || !device) {
        return;
    }

    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&infoQueue_))) && infoQueue_) {
        infoQueue_->ClearStoredMessages();
    }
}

void D3D12Diagnostics::PollMessages(ID3D12Device* device) {
    if (device && !hadDeviceRemoved_) {
        const HRESULT removedReason = device->GetDeviceRemovedReason();
        if (FAILED(removedReason)) {
            hadDeviceRemoved_ = true;
            ++errorCount_;
            std::fprintf(stderr, "[D3D12 ERROR] Device removed (reason=0x%08X).\n",
                static_cast<unsigned>(removedReason));
        }
    }

    if (!infoQueue_) {
        return;
    }

    const UINT64 count = infoQueue_->GetNumStoredMessages();
    std::vector<uint8_t> buffer;

    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T messageSize = 0;
        if (FAILED(infoQueue_->GetMessage(i, nullptr, &messageSize)) || messageSize == 0) {
            continue;
        }

        buffer.resize(messageSize);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        if (FAILED(infoQueue_->GetMessage(i, msg, &messageSize))) {
            continue;
        }

        const char* text = msg->pDescription ? msg->pDescription : "(no description)";
        char line[2048];
        switch (msg->Severity) {
            case D3D12_MESSAGE_SEVERITY_CORRUPTION:
                ++errorCount_;
                std::snprintf(line, sizeof(line), "[D3D12 CORRUPTION #%d] %s\n", static_cast<int>(msg->ID), text);
                std::fputs(line, stderr);
                OutputDebugStringA(line);
                break;
            case D3D12_MESSAGE_SEVERITY_ERROR:
                ++errorCount_;
                std::snprintf(line, sizeof(line), "[D3D12 ERROR #%d] %s\n", static_cast<int>(msg->ID), text);
                std::fputs(line, stderr);
                OutputDebugStringA(line);
                break;
            case D3D12_MESSAGE_SEVERITY_WARNING:
                ++warningCount_;
                std::snprintf(line, sizeof(line), "[D3D12 WARN #%d] %s\n", static_cast<int>(msg->ID), text);
                std::fputs(line, stderr);
                OutputDebugStringA(line);
                break;
            default:
                break;
        }
    }

    if (count > 0) {
        infoQueue_->ClearStoredMessages();
    }
}

void D3D12Diagnostics::DetachDevice() {
    PollMessages(nullptr);
    // Must release ID3D12InfoQueue before device teardown so it does not hold a device ref.
    infoQueue_.Reset();
}

bool D3D12Diagnostics::CheckLiveObjects() {
    ComPtr<IDXGIDebug1> dxgiDebug;
    if (FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&dxgiDebug))) || !dxgiDebug) {
        return false;
    }

    ComPtr<IDXGIInfoQueue> dxgiInfoQueue;
    const bool hasInfoQueue = SUCCEEDED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&dxgiInfoQueue))) && dxgiInfoQueue;

    UINT64 beforeCount = 0;
    if (hasInfoQueue) {
        dxgiInfoQueue->ClearStoredMessages(DXGI_DEBUG_ALL);
        beforeCount = dxgiInfoQueue->GetNumStoredMessages(DXGI_DEBUG_ALL);
    }

    dxgiDebug->ReportLiveObjects(
        DXGI_DEBUG_ALL,
        static_cast<DXGI_DEBUG_RLO_FLAGS>(DXGI_DEBUG_RLO_DETAIL | DXGI_DEBUG_RLO_IGNORE_INTERNAL)
    );

    if (!hasInfoQueue) {
        return false;
    }

    const UINT64 afterCount = dxgiInfoQueue->GetNumStoredMessages(DXGI_DEBUG_ALL);
    bool leaked = false;
    std::vector<uint8_t> buffer;

    for (UINT64 i = beforeCount; i < afterCount; ++i) {
        SIZE_T msgLen = 0;
        if (FAILED(dxgiInfoQueue->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &msgLen)) || msgLen == 0) {
            continue;
        }
        buffer.resize(msgLen);
        auto* msg = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(buffer.data());
        if (FAILED(dxgiInfoQueue->GetMessage(DXGI_DEBUG_ALL, i, msg, &msgLen))) {
            continue;
        }

        const char* desc = msg->pDescription ? msg->pDescription : "";
        const bool isLiveReport =
            (msg->Severity <= DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING) ||
            (std::strstr(desc, "Live ") != nullptr);

        if (isLiveReport) {
            leaked = true;
            std::fprintf(stderr, "[D3D12 LIVE OBJECT] %s\n", desc);
        }
    }

    dxgiInfoQueue->ClearStoredMessages(DXGI_DEBUG_ALL);
    return leaked;
}

} // namespace gfxbox
