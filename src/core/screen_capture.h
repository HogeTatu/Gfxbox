#pragma once

#include <d3d12.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace gfxbox {

struct PngImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

struct PngUniformityStats {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t minR = 255, maxR = 0;
    uint32_t minG = 255, maxG = 0;
    uint32_t minB = 255, maxB = 0;
    size_t distinctRgbCount = 0;
    bool isUniform = true;
};

class ScreenCapture {
public:
    // Records a copy from backBuffer (expected in RENDER_TARGET state) into a readback buffer,
    // transitions backBuffer to PRESENT, executes & waits on queue, and encodes a PNG file.
    // Note: Caller must NOT call Close()/ExecuteCommandLists on cmdList after this returns true;
    // this function closes and executes cmdList on queue before reading back.
    static bool CaptureBackBufferAndPresent(
        ID3D12Device* device,
        ID3D12CommandQueue* queue,
        ID3D12GraphicsCommandList* cmdList,
        ID3D12Resource* backBuffer,
        const std::function<bool()>& waitForGpuIdle,
        const std::filesystem::path& outputPath,
        std::string* outError = nullptr
    );

    static bool SavePngRgba(
        const std::filesystem::path& outputPath,
        uint32_t width,
        uint32_t height,
        const uint8_t* rgbaBytes,
        uint32_t rowStrideBytes,
        std::string* outError = nullptr
    );

    static bool LoadPngRgba(
        const std::filesystem::path& inputPath,
        PngImage& outImage,
        std::string* outError = nullptr
    );

    static PngUniformityStats AnalyzeUniformity(const PngImage& image);
};

} // namespace gfxbox
