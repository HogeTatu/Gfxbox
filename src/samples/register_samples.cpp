#include "samples/register_samples.h"

#include "samples/clear_color/clear_color_sample.h"
#include "samples/hello_triangle/hello_triangle_sample.h"
#include "samples/meshlet/meshlet_sample.h"

namespace gfxbox {

void RegisterAllSamples(SampleRegistry& registry) {
    registry.Register(MakeClearColorSample());
    registry.Register(MakeHelloTriangleSample());
    registry.Register(MakeMeshletSample());
}

} // namespace gfxbox
