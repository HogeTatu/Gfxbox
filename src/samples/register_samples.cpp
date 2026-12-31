#include "samples/register_samples.h"

#include "samples/clear_color/clear_color_sample.h"
#include "samples/hello_triangle/hello_triangle_sample.h"
#include "samples/impostor/impostor_sample.h"
#include "samples/meshlet/meshlet_sample.h"
#include "samples/meshlet_lod/meshlet_lod_sample.h"
#include "samples/shadow_csm/shadow_csm_sample.h"
#include "samples/virtual_shadow_map/vsm_sample.h"

namespace gfxbox {

void RegisterAllSamples(SampleRegistry& registry) {
    registry.Register(MakeClearColorSample());
    registry.Register(MakeHelloTriangleSample());
    registry.Register(MakeMeshletSample());
    registry.Register(MakeMeshletLodSample());
    registry.Register(MakeImpostorSample());
    registry.Register(MakeShadowCsmSample());
    registry.Register(MakeVirtualShadowMapSample());
}

} // namespace gfxbox
