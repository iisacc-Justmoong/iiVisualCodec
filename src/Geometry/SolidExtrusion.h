#pragma once
#include <iiVisualCodec/ReliefExtrusion.h>

namespace ii::visual::geometry {
// A bounded, binary silhouette in raster space. Physical dimensions, depth,
// alpha threshold and work limits are explicit caller policy; the image is
// centered at the origin with its front face toward +Z and +Y pointing up.
// source_faces identifies front (0), back (1), and side walls (2).
struct SolidExtrusionOptions final {
    double width_metres=0,height_metres=0,depth_metres=0;
    std::uint8_t minimum_alpha=0;
};
// Build a constant-depth textured solid. Unlike height-map relief, all
// accepted pixels share the same front and back planes. Four-connected raster
// regions and holes retain their silhouette; top/bottom rectangles are split
// at shared boundary vertices so adjacent faces meet without T-junctions.
class SolidMaskExtrusion final {
public:
    // The input and limits are borrowed only during execution. Output owns
    // positions, face normals, UVs and triangle indices; failures return no
    // partial mesh and never access files, devices or shared mutable state.
    [[nodiscard]] image::Result<Mesh> execute(AlphaMaskView,SolidExtrusionOptions,ReliefLimits={}) const;
};
} // namespace ii::visual::geometry
