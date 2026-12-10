#pragma once

#include <iiVisualCodec/Geometry.h>
#include <cstddef>
#include <cstdint>

namespace ii::visual::geometry {
// Caller-owned limits for one detached solid union. Face-pair work covers
// source self-intersection checks and candidate solid intersections; bytes
// bound adapter-owned inputs/results and a conservative kernel work estimate.
// A zero limit is invalid. Geometry also bounds the returned scene.
struct SolidBooleanLimits final {
    Limits geometry;
    std::uint64_t maximum_face_pairs=0;
    std::size_t maximum_working_bytes=0;
};

// Repair projectable open boundaries and union triangle solids in world space.
// An inward shell nested inside an outward shell of the same source mesh forms
// a cavity; separately nested outward shells remain independent solid islands.
// Ambiguous or non-manifold boundaries return an error. The caller
// owns and synchronizes the input, controls all limits and publishes the
// returned scene. Materials, UVs and normals are transferred from the
// contributing source faces. An invalid/open input, a detected self-intersection,
// an unrepresentable result or an exhausted budget returns no partial result.
// The geometric self-intersection check is not an exact certificate.
// The implementation has no filesystem, device or shared mutable state.
class SolidSceneUnion final {
public:
    [[nodiscard]] image::Result<Scene> execute(const Scene&,const SolidBooleanLimits&) const;
};
} // namespace ii::visual::geometry
