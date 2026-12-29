#include "app/cli_options.h"

#include <charconv>
#include <sstream>
#include <string_view>

namespace gfxbox {

namespace {

bool ParsePositiveUInt64(std::string_view text, uint64_t& outValue) {
    if (text.empty() || text.front() == '-' || text.front() == '+') {
        return false;
    }
    uint64_t value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size() || value == 0) {
        return false;
    }
    outValue = value;
    return true;
}

} // namespace

CliParseResult ParseCliOptions(int argc, const char* const* argv) {
    CliParseResult result{};

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i] ? std::string_view(argv[i]) : std::string_view{};

        if (arg == "--help" || arg == "-h") {
            result.options.showHelp = true;
        } else if (arg == "--list") {
            result.options.listSamples = true;
        } else if (arg == "--strict-d3d12") {
            result.options.strictD3D12 = true;
        } else if (arg == "--warp") {
            result.options.useWarp = true;
        } else if (arg == "--no-ui") {
            result.options.noUi = true;
        } else if (arg == "--sample" || arg == "-s") {
            if (i + 1 >= argc || argv[i + 1] == nullptr || std::string_view(argv[i + 1]).empty()) {
                result.ok = false;
                result.exitCode = kExitCliError;
                result.errorMessage = "Missing value for " + std::string(arg) + ".";
                return result;
            }
            result.options.sampleId = std::string(argv[++i]);
        } else if (arg == "--frames") {
            if (i + 1 >= argc || argv[i + 1] == nullptr) {
                result.ok = false;
                result.exitCode = kExitCliError;
                result.errorMessage = "Missing value for --frames.";
                return result;
            }
            uint64_t frames = 0;
            if (!ParsePositiveUInt64(argv[++i], frames)) {
                result.ok = false;
                result.exitCode = kExitCliError;
                result.errorMessage = std::string("Invalid --frames value '") + argv[i] + "' (expected positive integer >= 1).";
                return result;
            }
            result.options.maxFrames = frames;
        } else if (arg == "--screenshot") {
            if (i + 1 >= argc || argv[i + 1] == nullptr || std::string_view(argv[i + 1]).empty()) {
                result.ok = false;
                result.exitCode = kExitCliError;
                result.errorMessage = "Missing value for --screenshot.";
                return result;
            }
            result.options.screenshotPath = std::filesystem::path(argv[++i]);
        } else {
            result.ok = false;
            result.exitCode = kExitCliError;
            result.errorMessage = "Unknown CLI argument: '" + std::string(arg) + "'. Run with --help for usage.";
            return result;
        }
    }

    return result;
}

std::string FormatHelpText(const char* programName) {
    std::ostringstream oss;
    oss << "Gfxbox - DirectX 12 Graphics Research Sandbox\n\n"
        << "Usage:\n"
        << "  " << (programName ? programName : "gfxbox.exe") << " [options]\n\n"
        << "Options:\n"
        << "  -s, --sample <id>       Launch the specified sample directly, skipping the boot menu\n"
        << "      --list              Print all registered sample IDs and names, then exit\n"
        << "  -h, --help              Show this help message and exit\n"
        << "      --frames <N>        Render N frames (N >= 1) and exit cleanly\n"
        << "      --screenshot <path> Save the final frame backbuffer as a PNG image\n"
        << "      --strict-d3d12      Enable D3D12 Debug Layer and fail (exit code 3) on any\n"
        << "                          Error/Corruption, Device Removed, or Live Object leak\n"
        << "      --warp              Use the D3D12 WARP software adapter instead of hardware GPU\n"
        << "      --no-ui             Suppress ImGui overlay rendering (useful for raw output tests)\n";
    return oss.str();
}

} // namespace gfxbox
