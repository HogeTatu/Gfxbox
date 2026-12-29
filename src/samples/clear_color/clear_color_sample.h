#pragma once

#include "app/sample_registry.h"
#include "core/sample.h"

namespace gfxbox {

class ClearColorSample final : public ISample {
public:
    bool OnInit(GfxContext& gfx) override;
    void OnRender(GfxContext& gfx, const FrameContext& frame) override;
    void OnGui(GfxContext& gfx) override;

private:
    float clearColor_[4] = { 0.12f, 0.26f, 0.42f, 1.0f };
};

SampleEntry MakeClearColorSample();

} // namespace gfxbox
