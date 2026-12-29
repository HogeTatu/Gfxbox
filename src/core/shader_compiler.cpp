#include "core/shader_compiler.h"

#include <cstdio>

namespace gfxbox {

using Microsoft::WRL::ComPtr;

namespace {

std::wstring Utf8ToWide(const std::string& str) {
    if (str.empty()) {
        return {};
    }
    const int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (len <= 1) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, wide.data(), len);
    return wide;
}

std::filesystem::path GetExecutableDirectory() {
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    return std::filesystem::path(buf).parent_path();
}

} // namespace

bool ShaderCompiler::Initialize() {
    if (utils_ && compiler_ && includeHandler_) {
        return true;
    }

    HRESULT hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils_));
    if (FAILED(hr) || !utils_) {
        std::fprintf(stderr, "[ShaderCompiler] Failed to create IDxcUtils (hr=0x%08X).\n", static_cast<unsigned>(hr));
        return false;
    }

    hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler_));
    if (FAILED(hr) || !compiler_) {
        std::fprintf(stderr, "[ShaderCompiler] Failed to create IDxcCompiler3 (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        return false;
    }

    hr = utils_->CreateDefaultIncludeHandler(&includeHandler_);
    if (FAILED(hr) || !includeHandler_) {
        std::fprintf(stderr, "[ShaderCompiler] Failed to create default include handler (hr=0x%08X).\n",
            static_cast<unsigned>(hr));
        return false;
    }

    return true;
}

std::filesystem::path ShaderCompiler::ResolveShaderPath(const std::filesystem::path& relativeOrAbsolute) {
    if (relativeOrAbsolute.empty()) {
        return {};
    }

    std::error_code ec;
    if (relativeOrAbsolute.is_absolute() && std::filesystem::exists(relativeOrAbsolute, ec)) {
        return relativeOrAbsolute;
    }

#ifdef GFXBOX_SOURCE_DIR
    const std::filesystem::path sourceSamplesCandidate =
        std::filesystem::path(GFXBOX_SOURCE_DIR) / "src" / "samples" / relativeOrAbsolute;
    if (std::filesystem::exists(sourceSamplesCandidate, ec)) {
        return sourceSamplesCandidate;
    }
#endif

    const std::filesystem::path exeCandidate = GetExecutableDirectory() / "shaders" / relativeOrAbsolute;
    if (std::filesystem::exists(exeCandidate, ec)) {
        return exeCandidate;
    }

    const std::filesystem::path cwdCandidate = std::filesystem::current_path(ec) / "src" / "samples" / relativeOrAbsolute;
    if (std::filesystem::exists(cwdCandidate, ec)) {
        return cwdCandidate;
    }

    return relativeOrAbsolute;
}

ShaderCompileResult ShaderCompiler::CompileFromFile(const ShaderCompileDesc& desc) {
    ShaderCompileResult result{};
    if (!Initialize()) {
        result.errorMessage = "DXC compiler initialization failed.";
        return result;
    }

    result.resolvedPath = ResolveShaderPath(desc.sourcePath);
    if (!std::filesystem::exists(result.resolvedPath)) {
        result.errorMessage = "Shader file not found: " + result.resolvedPath.string();
        std::fprintf(stderr, "[ShaderCompiler] %s\n", result.errorMessage.c_str());
        return result;
    }

    ComPtr<IDxcBlobEncoding> sourceBlob;
    const HRESULT hr = utils_->LoadFile(result.resolvedPath.wstring().c_str(), nullptr, &sourceBlob);
    if (FAILED(hr) || !sourceBlob) {
        result.errorMessage = "Failed to load shader file: " + result.resolvedPath.string();
        std::fprintf(stderr, "[ShaderCompiler] %s (hr=0x%08X)\n",
            result.errorMessage.c_str(), static_cast<unsigned>(hr));
        return result;
    }

    return CompileInternal(
        sourceBlob->GetBufferPointer(),
        static_cast<uint32_t>(sourceBlob->GetBufferSize()),
        result.resolvedPath,
        desc
    );
}

ShaderCompileResult ShaderCompiler::CompileFromSource(
    const std::string& hlslSource,
    const std::string& sourceName,
    const ShaderCompileDesc& desc) {
    ShaderCompileResult result{};
    if (!Initialize()) {
        result.errorMessage = "DXC compiler initialization failed.";
        return result;
    }

    return CompileInternal(
        hlslSource.data(),
        static_cast<uint32_t>(hlslSource.size()),
        std::filesystem::path(sourceName),
        desc
    );
}

ShaderCompileResult ShaderCompiler::CompileInternal(
    const void* sourceData,
    uint32_t sourceSize,
    const std::filesystem::path& sourcePath,
    const ShaderCompileDesc& desc) {
    ShaderCompileResult result{};
    result.resolvedPath = sourcePath;

    const std::wstring wPath = sourcePath.wstring();
    const std::wstring wEntry = Utf8ToWide(desc.entryPoint);
    const std::wstring wProfile = Utf8ToWide(desc.targetProfile);
    const std::wstring wLocalDir = sourcePath.has_parent_path() ? sourcePath.parent_path().wstring() : L".";

    std::vector<std::wstring> ownedArgs;
    ownedArgs.push_back(wPath);
    ownedArgs.push_back(L"-E");
    ownedArgs.push_back(wEntry);
    ownedArgs.push_back(L"-T");
    ownedArgs.push_back(wProfile);
    ownedArgs.push_back(L"-HV");
    ownedArgs.push_back(L"2021");
    ownedArgs.push_back(L"-encoding");
    ownedArgs.push_back(L"utf8");
    ownedArgs.push_back(L"-I");
    ownedArgs.push_back(wLocalDir);

#ifdef GFXBOX_SOURCE_DIR
    const std::filesystem::path commonDir = std::filesystem::path(GFXBOX_SOURCE_DIR) / "shaders" / "common";
    if (std::filesystem::exists(commonDir)) {
        ownedArgs.push_back(L"-I");
        ownedArgs.push_back(commonDir.wstring());
    }
#endif

    if (desc.debugInfo) {
        ownedArgs.push_back(L"-Zi");
        ownedArgs.push_back(L"-Qembed_debug");
        ownedArgs.push_back(L"-Od");
    } else {
        ownedArgs.push_back(L"-O3");
    }

    for (const std::string& def : desc.defines) {
        ownedArgs.push_back(L"-D");
        ownedArgs.push_back(Utf8ToWide(def));
    }

    std::vector<LPCWSTR> argPtrs;
    argPtrs.reserve(ownedArgs.size());
    for (const auto& s : ownedArgs) {
        argPtrs.push_back(s.c_str());
    }

    DxcBuffer buffer{};
    buffer.Ptr = sourceData;
    buffer.Size = sourceSize;
    buffer.Encoding = DXC_CP_UTF8;

    ComPtr<IDxcResult> dxcResult;
    const HRESULT compileHr = compiler_->Compile(
        &buffer,
        argPtrs.data(),
        static_cast<UINT32>(argPtrs.size()),
        includeHandler_.Get(),
        IID_PPV_ARGS(&dxcResult)
    );

    if (FAILED(compileHr) || !dxcResult) {
        result.errorMessage = "IDxcCompiler3::Compile failed.";
        return result;
    }

    ComPtr<IDxcBlobUtf8> errors;
    dxcResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
    if (errors && errors->GetStringLength() > 0) {
        result.errorMessage.assign(errors->GetStringPointer(), errors->GetStringLength());
    }

    HRESULT statusHr = S_OK;
    dxcResult->GetStatus(&statusHr);
    if (FAILED(statusHr)) {
        if (result.errorMessage.empty()) {
            result.errorMessage = "HLSL compilation failed with status error.";
        }
        const std::string formatted = "[ShaderCompiler] Failed compiling '" + sourcePath.string() +
            "' (" + desc.entryPoint + " / " + desc.targetProfile + "):\n" + result.errorMessage + "\n";
        std::fputs(formatted.c_str(), stderr);
        OutputDebugStringA(formatted.c_str());
        return result;
    }

    if (!result.errorMessage.empty()) {
        const std::string formatted = "[ShaderCompiler] Warnings compiling '" + sourcePath.string() +
            "' (" + desc.entryPoint + " / " + desc.targetProfile + "):\n" + result.errorMessage + "\n";
        std::fputs(formatted.c_str(), stderr);
        OutputDebugStringA(formatted.c_str());
    }

    ComPtr<IDxcBlob> objectBlob;
    const HRESULT objHr = dxcResult->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&objectBlob), nullptr);
    if (FAILED(objHr) || !objectBlob || objectBlob->GetBufferSize() == 0) {
        result.errorMessage = "DXC succeeded but produced empty DXIL output.";
        return result;
    }

    result.bytecode = std::move(objectBlob);
    result.success = true;
    return result;
}

} // namespace gfxbox
