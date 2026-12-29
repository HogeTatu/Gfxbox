#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>

namespace gfxbox {

class D3D12Diagnostics {
public:
    bool EnableDebugLayer(bool requested, bool strictMode);
    void AttachDevice(ID3D12Device* device);
    void PollMessages(ID3D12Device* device);
    void DetachDevice();

    // Must be called after ALL D3D12/DXGI ComPtrs have been released.
    // Returns true if any live D3D12/DXGI objects were reported.
    static bool CheckLiveObjects();

    bool IsDebugLayerEnabled() const { return debugLayerEnabled_; }
    uint32_t ErrorCount() const { return errorCount_; }
    uint32_t WarningCount() const { return warningCount_; }
    bool HadDeviceRemoved() const { return hadDeviceRemoved_; }

private:
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue_;
    bool debugLayerEnabled_ = false;
    uint32_t errorCount_ = 0;
    uint32_t warningCount_ = 0;
    bool hadDeviceRemoved_ = false;
};

} // namespace gfxbox
