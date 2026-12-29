#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace gfxbox {

class GpuTimer {
public:
    GpuTimer() = default;
    ~GpuTimer();

    GpuTimer(const GpuTimer&) = delete;
    GpuTimer& operator=(const GpuTimer&) = delete;

    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, uint32_t frameCount);
    void Shutdown();

    void BeginPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex);
    void EndPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex);

    double LastPassMs() const { return lastPassMs_; }
    double SmoothedPassMs() const { return smoothedPassMs_; }
    bool IsSupported() const { return supported_; }

private:
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> queryHeap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> readbackBuffer_;
    uint64_t gpuFrequency_ = 0;
    uint32_t frameCount_ = 0;
    std::vector<bool> hasRecorded_;
    double lastPassMs_ = 0.0;
    double smoothedPassMs_ = 0.0;
    bool supported_ = false;
};

} // namespace gfxbox
