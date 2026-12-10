#pragma once

#include "SolidBoolean.h"

namespace ii::visual::geometry::detail {
// Close oriented boundary loops with a simple, nondegenerate projection before
// a solid Boolean operation. Planar contours can contain nested openings;
// nonplanar contours receive individually oriented triangular caps.
// The candidate is caller-owned and may be modified only within this detached
// operation; callers discard it on failure. Ambiguous or non-manifold openings
// are rejected. Each cap receives a geometric normal and default material;
// source faces retain their original vertex and material data. Both the shared
// face-pair counter and all memory/geometry budgets are caller-controlled.
[[nodiscard]] image::Result<void> repair_planar_boundaries(
    Mesh&,const SolidBooleanLimits&,std::uint64_t& facePairWork);
} // namespace ii::visual::geometry::detail
