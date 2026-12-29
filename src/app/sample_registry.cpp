#include "app/sample_registry.h"

#include <cstdio>
#include <utility>

namespace gfxbox {

bool SampleRegistry::Register(SampleEntry entry) {
    if (entry.info.id.empty() || !entry.factory) {
        std::fprintf(stderr, "[SampleRegistry] Rejected invalid sample entry.\n");
        return false;
    }
    if (Find(entry.info.id) != nullptr) {
        std::fprintf(stderr, "[SampleRegistry] Duplicate sample ID '%s'.\n", entry.info.id.c_str());
        return false;
    }
    entries_.push_back(std::move(entry));
    return true;
}

const SampleEntry* SampleRegistry::Find(std::string_view id) const {
    for (const auto& entry : entries_) {
        if (entry.info.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

std::unique_ptr<ISample> SampleRegistry::Create(std::string_view id) const {
    const SampleEntry* entry = Find(id);
    if (!entry) {
        return nullptr;
    }
    return entry->factory();
}

} // namespace gfxbox
