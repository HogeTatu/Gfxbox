#pragma once

#include <Windows.h>
#include <objbase.h>
#include <dxcapi.h>
#include <wrl/client.h>

#include <filesystem>
#include <string>
#include <vector>

namespace gfxbox {

struct ShaderCompileDesc {
    // Relative path under src/samples/ or <exe_dir>/shaders/ (e.g. "hello_triangle/hello_triangle.hlsl"),
    // or an absolute file path.
    std::filesystem::path sourcePath;
    std::string entryPoint;
    std::string targetProfile; // e.g. "vs_6_0", "ps_6_0", "cs_6_0"
    std::vector<std::string> defines;
#if defined(_DEBUG)
    bool debugInfo = true;
#else
    bool debugInfo = false;
#endif
};

struct ShaderCompileResult {
    bool success = false;
    Microsoft::WRL::ComPtr<IDxcBlob> bytecode;
    std::string errorMessage;
    std::filesystem::path resolvedPath;
};

class ShaderCompiler {
public:
    ShaderCompiler() = default;
    ~ShaderCompiler() = default;

    bool Initialize();

    // Resolves a relative shader path across <exe_dir>/shaders/ and <source_root>/src/samples/.
    static std::filesystem::path ResolveShaderPath(const std::filesystem::path& relativeOrAbsolute);

    ShaderCompileResult CompileFromFile(const ShaderCompileDesc& desc);
    ShaderCompileResult CompileFromSource(
        const std::string& hlslSource,
        const std::string& sourceName,
        const ShaderCompileDesc& desc
    );

private:
    ShaderCompileResult CompileInternal(
        const void* sourceData,
        uint32_t sourceSize,
        const std::filesystem::path& sourcePath,
        const ShaderCompileDesc& desc
    );

    Microsoft::WRL::ComPtr<IDxcUtils> utils_;
    Microsoft::WRL::ComPtr<IDxcCompiler3> compiler_;
    Microsoft::WRL::ComPtr<IDxcIncludeHandler> includeHandler_;
};

} // namespace gfxbox
