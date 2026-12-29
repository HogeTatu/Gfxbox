#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace gfxbox {

inline constexpr int kExitOk = 0;
inline constexpr int kExitRuntimeError = 1;
inline constexpr int kExitCliError = 2;
inline constexpr int kExitD3D12ValidationFailed = 3;
inline constexpr int kExitScreenshotFailed = 4;

struct CliOptions {
    bool showHelp = false;
    bool listSamples = false;
    bool strictD3D12 = false;
    bool useWarp = false;
    bool noUi = false;
    std::optional<std::string> sampleId;
    std::optional<uint64_t> maxFrames;
    std::optional<std::filesystem::path> screenshotPath;
};

struct CliParseResult {
    bool ok = true;
    int exitCode = kExitOk;
    CliOptions options;
    std::string errorMessage;
};

CliParseResult ParseCliOptions(int argc, const char* const* argv);
std::string FormatHelpText(const char* programName = "gfxbox.exe");

} // namespace gfxbox
