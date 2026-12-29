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

} // namespace

int main(int argc, char** argv) {
    ComScope comScope;

    const gfxbox::CliParseResult parsed = gfxbox::ParseCliOptions(argc, argv);
    if (!parsed.ok) {
        std::fprintf(stderr, "%s\n", parsed.errorMessage.c_str());
        return parsed.exitCode;
    }

    if (parsed.options.showHelp) {
        const std::string help = gfxbox::FormatHelpText(argc > 0 && argv[0] ? argv[0] : "gfxbox.exe");
        std::printf("%s", help.c_str());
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
        return gfxbox::kExitOk;
    }

    gfxbox::App app;
    return app.Run(parsed.options, registry);
}
