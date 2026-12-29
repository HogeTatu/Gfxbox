#include "utils/gpu_timer.h"

#include <algorithm>
#include <cstdio>

namespace gfxbox {

GpuTimer::~GpuTimer() {
    Shutdown();
}

bool GpuTimer::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, uint32_t frameCount) {
    Shutdown();

    if (!device || !queue || frameCount == 0) {
        return false;
    }

    if (FAILED(queue->GetTimestampFrequency(&gpuFrequency_)) || gpuFrequency_ == 0) {
        supported_ = false;
        return false;
    }

    frameCount_ = frameCount;
    hasRecorded_.assign(frameCount_, false);

    D3D12_QUERY_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    heapDesc.Count = frameCount_ * 2;
    if (FAILED(device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&queryHeap_))) || !queryHeap_) {
        Shutdown();
        return false;
    }

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC bufDesc{};
    bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufDesc.Width = static_cast<UINT64>(frameCount_) * 2 * sizeof(uint64_t);
    bufDesc.Height = 1;
    bufDesc.DepthOrArraySize = 1;
    bufDesc.MipLevels = 1;
    bufDesc.SampleDesc.Count = 1;
    bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    if (FAILED(device->CreateCommittedResource(
            &readbackHeap,
            D3D12_HEAP_FLAG_NONE,
            &bufDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_PPV_ARGS(&readbackBuffer_))) ||
        !readbackBuffer_) {
        Shutdown();
        return false;
    }

    supported_ = true;
    return true;
}

void GpuTimer::Shutdown() {
    readbackBuffer_.Reset();
    queryHeap_.Reset();
    hasRecorded_.clear();
    frameCount_ = 0;
    gpuFrequency_ = 0;
    lastPassMs_ = 0.0;
    smoothedPassMs_ = 0.0;
    supported_ = false;
}

void GpuTimer::BeginPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex) {
    if (!supported_ || !cmdList || frameIndex >= frameCount_) {
        return;
    }

    if (hasRecorded_[frameIndex]) {
        const size_t byteOffset = static_cast<size_t>(frameIndex) * 2 * sizeof(uint64_t);
        const D3D12_RANGE readRange{ byteOffset, byteOffset + 2 * sizeof(uint64_t) };
        void* mapped = nullptr;
        if (SUCCEEDED(readbackBuffer_->Map(0, &readRange, &mapped)) && mapped) {
            const auto* stamps = reinterpret_cast<const uint64_t*>(static_cast<const uint8_t*>(mapped) + byteOffset);
            if (stamps[1] >= stamps[0]) {
                const double ms = (static_cast<double>(stamps[1] - stamps[0]) / static_cast<double>(gpuFrequency_)) * 1000.0;
                lastPassMs_ = ms;
                smoothedPassMs_ = (smoothedPassMs_ <= 0.0) ? ms : (smoothedPassMs_ * 0.9 + ms * 0.1);
            }
            const D3D12_RANGE emptyWrite{ 0, 0 };
            readbackBuffer_->Unmap(0, &emptyWrite);
        }
    }

    cmdList->EndQuery(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, frameIndex * 2);
}

void GpuTimer::EndPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameIndex) {
    if (!supported_ || !cmdList || frameIndex >= frameCount_) {
        return;
    }

    const UINT startIndex = frameIndex * 2;
    cmdList->EndQuery(queryHeap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, startIndex + 1);
    cmdList->ResolveQueryData(
        queryHeap_.Get(),
        D3D12_QUERY_TYPE_TIMESTAMP,
        startIndex,
        2,
        readbackBuffer_.Get(),
        static_cast<UINT64>(startIndex) * sizeof(uint64_t)
    );
    hasRecorded_[frameIndex] = true;
}

} // namespace gfxbox
