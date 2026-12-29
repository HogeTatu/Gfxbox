#include "app/app.h"
#include "app/cli_options.h"
#include "app/sample_registry.h"
#include "samples/register_samples.h"

#include <Windows.h>
#include <objbase.h>

#include <cstdio>

namespace {

class ComScope {
public:
    ComScope() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized_ = SUCCEEDED(hr);
    }
    ~ComScope() {
        if (initialized_) {
            CoUninitialize();
        }
    }
private:
    bool initialized_ = false;
};

bool HasValidStdHandle(DWORD stdHandleId) {
    const HANDLE handle = GetStdHandle(stdHandleId);
    return handle != nullptr && handle != INVALID_HANDLE_VALUE && GetFileType(handle) != FILE_TYPE_UNKNOWN;
}

void AttachParentConsoleIfAvailable() {
    if (HasValidStdHandle(STD_OUTPUT_HANDLE) || HasValidStdHandle(STD_ERROR_HANDLE)) {
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* dummyOut = nullptr;
        FILE* dummyErr = nullptr;
        freopen_s(&dummyOut, "CONOUT$", "w", stdout);
        freopen_s(&dummyErr, "CONOUT$", "w", stderr);
    }
}

} // namespace

int main(int argc, char** argv) {
    AttachParentConsoleIfAvailable();
    ComScope comScope;

    const gfxbox::CliParseResult parsed = gfxbox::ParseCliOptions(argc, argv);
    if (!parsed.ok) {
        std::fprintf(stderr, "%s\n", parsed.errorMessage.c_str());
        std::fflush(stderr);
        return parsed.exitCode;
    }

    if (parsed.options.showHelp) {
        const std::string help = gfxbox::FormatHelpText(argc > 0 && argv[0] ? argv[0] : "gfxbox.exe");
        std::printf("%s", help.c_str());
        std::fflush(stdout);
        return gfxbox::kExitOk;
    }

    gfxbox::SampleRegistry registry;
    gfxbox::RegisterAllSamples(registry);

    if (parsed.options.listSamples) {
        for (const auto& entry : registry.Entries()) {
            std::printf("%-20s  %-24s  %s\n",
                entry.info.id.c_str(),
                entry.info.name.c_str(),
                entry.info.description.c_str());
        }
        std::fflush(stdout);
        return gfxbox::kExitOk;
    }

    gfxbox::App app;
    const int exitCode = app.Run(parsed.options, registry);
    std::fflush(stdout);
    std::fflush(stderr);
    return exitCode;
}
