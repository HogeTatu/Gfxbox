#pragma once

#include "core/sample.h"

#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace gfxbox {

struct SampleEntry {
    SampleInfo info;
    std::function<std::unique_ptr<ISample>()> factory;
};

class SampleRegistry {
public:
    bool Register(SampleEntry entry);

    const std::vector<SampleEntry>& Entries() const { return entries_; }
    const SampleEntry* Find(std::string_view id) const;
    std::unique_ptr<ISample> Create(std::string_view id) const;

private:
    std::vector<SampleEntry> entries_;
};

} // namespace gfxbox
