#include "core/screen_capture.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <unordered_set>

namespace gfxbox {

using Microsoft::WRL::ComPtr;

namespace {

void SetError(std::string* outError, const std::string& msg) {
    if (outError) {
        *outError = msg;
    }
}

std::string FormatHr(const char* prefix, HRESULT hr) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s (hr=0x%08X)", prefix, static_cast<unsigned>(hr));
    return std::string(buf);
}

} // namespace

bool ScreenCapture::CaptureBackBufferAndPresent(
    ID3D12Device* device,
    ID3D12CommandQueue* queue,
    ID3D12GraphicsCommandList* cmdList,
    ID3D12Resource* backBuffer,
    const std::function<bool()>& waitForGpuIdle,
    const std::filesystem::path& outputPath,
    std::string* outError) {
    if (!device || !queue || !cmdList || !backBuffer || !waitForGpuIdle) {
        SetError(outError, "Invalid null argument passed to CaptureBackBufferAndPresent.");
        return false;
    }

    const D3D12_RESOURCE_DESC desc = backBuffer->GetDesc();
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        SetError(outError, "Unsupported backbuffer format for PNG screen capture.");
        return false;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT numRows = 0;
    UINT64 rowSizeInBytes = 0;
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &numRows, &rowSizeInBytes, &totalBytes);

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = totalBytes;
    readbackDesc.Height = 1;
    readbackDesc.DepthOrArraySize = 1;
    readbackDesc.MipLevels = 1;
    readbackDesc.SampleDesc.Count = 1;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> readbackBuffer;
    HRESULT hr = device->CreateCommittedResource(
        &readbackHeap,
        D3D12_HEAP_FLAG_NONE,
        &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&readbackBuffer)
    );
    if (FAILED(hr)) {
        SetError(outError, FormatHr("Failed to create D3D12 readback buffer", hr));
        return false;
    }

    D3D12_RESOURCE_BARRIER toCopySource{};
    toCopySource.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toCopySource.Transition.pResource = backBuffer;
    toCopySource.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    toCopySource.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    toCopySource.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    cmdList->ResourceBarrier(1, &toCopySource);

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = backBuffer;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = readbackBuffer.Get();
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dstLoc.PlacedFootprint = footprint;

    cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

    D3D12_RESOURCE_BARRIER toPresent{};
    toPresent.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toPresent.Transition.pResource = backBuffer;
    toPresent.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    toPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    toPresent.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmdList->ResourceBarrier(1, &toPresent);

    hr = cmdList->Close();
    if (FAILED(hr)) {
        SetError(outError, FormatHr("Failed to close command list before screenshot readback", hr));
        return false;
    }

    ID3D12CommandList* lists[] = { cmdList };
    queue->ExecuteCommandLists(1, lists);

    if (!waitForGpuIdle()) {
        SetError(outError, "GPU idle wait failed during screenshot readback.");
        return false;
    }

    void* mappedData = nullptr;
    const D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(totalBytes) };
    hr = readbackBuffer->Map(0, &readRange, &mappedData);
    if (FAILED(hr) || !mappedData) {
        SetError(outError, FormatHr("Failed to map D3D12 readback buffer", hr));
        return false;
    }

    const uint32_t width = static_cast<uint32_t>(desc.Width);
    const uint32_t height = static_cast<uint32_t>(desc.Height);
    const auto* baseBytes = static_cast<const uint8_t*>(mappedData) + footprint.Offset;

    std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4);
    const bool isBgra = (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* srcRow = baseBytes + static_cast<size_t>(y) * footprint.Footprint.RowPitch;
        uint8_t* dstRow = rgba.data() + static_cast<size_t>(y) * width * 4;
        if (!isBgra) {
            std::copy_n(srcRow, static_cast<size_t>(width) * 4, dstRow);
        } else {
            for (uint32_t x = 0; x < width; ++x) {
                dstRow[x * 4 + 0] = srcRow[x * 4 + 2];
                dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                dstRow[x * 4 + 2] = srcRow[x * 4 + 0];
                dstRow[x * 4 + 3] = srcRow[x * 4 + 3];
            }
        }
    }

    const D3D12_RANGE emptyWriteRange{ 0, 0 };
    readbackBuffer->Unmap(0, &emptyWriteRange);

    return SavePngRgba(outputPath, width, height, rgba.data(), width * 4, outError);
}

bool ScreenCapture::SavePngRgba(
    const std::filesystem::path& outputPath,
    uint32_t width,
    uint32_t height,
    const uint8_t* rgbaBytes,
    uint32_t rowStrideBytes,
    std::string* outError) {
    if (outputPath.empty() || width == 0 || height == 0 || !rgbaBytes) {
        SetError(outError, "Invalid arguments passed to SavePngRgba.");
        return false;
    }

    std::error_code ec;
    const auto parent = outputPath.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            SetError(outError, "Failed to create screenshot directory: " + ec.message());
            return false;
        }
    }

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)
    );
    if (FAILED(hr)) {
        SetError(outError, FormatHr("CoCreateInstance(CLSID_WICImagingFactory) failed", hr));
        return false;
    }

    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICImagingFactory::CreateStream failed", hr));
        return false;
    }

    hr = stream->InitializeFromFilename(outputPath.wstring().c_str(), GENERIC_WRITE);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICStream::InitializeFromFilename failed", hr));
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("CreateEncoder(PNG) failed", hr));
        return false;
    }

    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapEncoder::Initialize failed", hr));
        return false;
    }

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    hr = encoder->CreateNewFrame(&frame, &props);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapEncoder::CreateNewFrame failed", hr));
        return false;
    }

    hr = frame->Initialize(props.Get());
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapFrameEncode::Initialize failed", hr));
        return false;
    }

    hr = frame->SetSize(width, height);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapFrameEncode::SetSize failed", hr));
        return false;
    }

    // WIC PNG encoder reliably accepts 32bppBGRA. Swizzle RGBA -> BGRA with opaque alpha fallback preserved.
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&pixelFormat);
    if (FAILED(hr) || !IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA)) {
        SetError(outError, FormatHr("IWICBitmapFrameEncode::SetPixelFormat(32bppBGRA) failed", hr));
        return false;
    }

    const uint32_t bgraStride = width * 4;
    std::vector<uint8_t> bgra(static_cast<size_t>(bgraStride) * height);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* srcRow = rgbaBytes + static_cast<size_t>(y) * rowStrideBytes;
        uint8_t* dstRow = bgra.data() + static_cast<size_t>(y) * bgraStride;
        for (uint32_t x = 0; x < width; ++x) {
            dstRow[x * 4 + 0] = srcRow[x * 4 + 2];
            dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
            dstRow[x * 4 + 2] = srcRow[x * 4 + 0];
            dstRow[x * 4 + 3] = 255; // Ensure saved PNG screenshots are cleanly opaque for inspection.
        }
    }

    hr = frame->WritePixels(height, bgraStride, static_cast<UINT>(bgra.size()), bgra.data());
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapFrameEncode::WritePixels failed", hr));
        return false;
    }

    hr = frame->Commit();
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapFrameEncode::Commit failed", hr));
        return false;
    }

    hr = encoder->Commit();
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapEncoder::Commit failed", hr));
        return false;
    }

    return true;
}

bool ScreenCapture::LoadPngRgba(
    const std::filesystem::path& inputPath,
    PngImage& outImage,
    std::string* outError) {
    outImage = {};

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory)
    );
    if (FAILED(hr)) {
        SetError(outError, FormatHr("CoCreateInstance(CLSID_WICImagingFactory) failed", hr));
        return false;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromFilename(
        inputPath.wstring().c_str(),
        nullptr,
        GENERIC_READ,
        WICDecodeMetadataCacheOnDemand,
        &decoder
    );
    if (FAILED(hr)) {
        SetError(outError, FormatHr("CreateDecoderFromFilename failed", hr));
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICBitmapDecoder::GetFrame(0) failed", hr));
        return false;
    }

    UINT width = 0;
    UINT height = 0;
    hr = frame->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0) {
        SetError(outError, FormatHr("IWICBitmapFrameDecode::GetSize failed", hr));
        return false;
    }

    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr)) {
        SetError(outError, FormatHr("CreateFormatConverter failed", hr));
        return false;
    }

    hr = converter->Initialize(
        frame.Get(),
        GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom
    );
    if (FAILED(hr)) {
        SetError(outError, FormatHr("IWICFormatConverter::Initialize failed", hr));
        return false;
    }

    const UINT stride = width * 4;
    outImage.width = width;
    outImage.height = height;
    outImage.rgba.resize(static_cast<size_t>(stride) * height);
    hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(outImage.rgba.size()), outImage.rgba.data());
    if (FAILED(hr)) {
        outImage = {};
        SetError(outError, FormatHr("IWICFormatConverter::CopyPixels failed", hr));
        return false;
    }

    return true;
}

PngUniformityStats ScreenCapture::AnalyzeUniformity(const PngImage& image) {
    PngUniformityStats stats{};
    stats.width = image.width;
    stats.height = image.height;
    if (image.width == 0 || image.height == 0 || image.rgba.size() < static_cast<size_t>(image.width) * image.height * 4) {
        return stats;
    }

    std::unordered_set<uint32_t> uniqueColors;
    const size_t pixelCount = static_cast<size_t>(image.width) * image.height;
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t r = image.rgba[i * 4 + 0];
        const uint8_t g = image.rgba[i * 4 + 1];
        const uint8_t b = image.rgba[i * 4 + 2];

        stats.minR = std::min<uint32_t>(stats.minR, r);
        stats.maxR = std::max<uint32_t>(stats.maxR, r);
        stats.minG = std::min<uint32_t>(stats.minG, g);
        stats.maxG = std::max<uint32_t>(stats.maxG, g);
        stats.minB = std::min<uint32_t>(stats.minB, b);
        stats.maxB = std::max<uint32_t>(stats.maxB, b);

        // Cap set growth after a clear threshold so high-res images remain fast.
        if (uniqueColors.size() < 4096) {
            const uint32_t key = (static_cast<uint32_t>(r) << 16) |
                                 (static_cast<uint32_t>(g) << 8) |
                                 static_cast<uint32_t>(b);
            uniqueColors.insert(key);
        }
    }

    stats.distinctRgbCount = uniqueColors.size();
    stats.isUniform = (stats.distinctRgbCount <= 1);
    return stats;
}

} // namespace gfxbox
