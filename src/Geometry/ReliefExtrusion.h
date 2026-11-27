#pragma once

#include <iiVisualCodec/Geometry.h>

namespace ii::visual::geometry {

// Pixel coordinates map to metres in +X and -Y; the normalized alpha maps to
// a height in +Z. Both lengths must be finite and strictly positive.
struct ReliefOptions final { double pixel_size_metres = 0, maximum_depth_metres = 0; };
struct ReliefLimits final {
    image::Limits image;
    geometry::Limits geometry;
    std::size_t raster_work = 32000000; // maximum pixel samples times contour edges
};
struct AlphaMaskView final {
    std::uint32_t width = 0, height = 0;
    std::size_t row_stride = 0;
    std::span<const std::uint8_t> values;
};

// Each segment ends at end. Omitted controls mean a line; two controls mean a
// cubic Bézier. Contours close from their final end back to their start.
struct PathSegment final { Vec2 end; std::optional<std::array<Vec2,2>> controls; };
struct PathContour final { Vec2 start; std::vector<PathSegment> segments; };
struct VectorPath final {
    std::uint32_t width = 0, height = 0;
    std::uint32_t curve_steps = 0, samples_per_axis = 0;
    std::vector<PathContour> contours;
};

// Produces a triangle relief from the alpha channel of a caller-owned image.
class CanvasOutlineExtrusion final {
public:
    // RGB is opaque. RGBA alpha zero creates no geometry. Inputs are borrowed
    // until return and the mesh owns its data. No I/O or shared state occurs.
    [[nodiscard]] image::Result<Mesh> execute(image::ImageView canvas, ReliefOptions options,
                                               ReliefLimits limits = {}) const;
};

// Rasterizes closed vector contours with even-odd filling before extrusion.
class VectorPathExtrusion final {
public:
    // Curve subdivision and sampling are caller-selected. Invalid coordinates,
    // zero sample counts, or work/output beyond limits return an error without
    // a partial mesh. Inputs are not changed and can be released after return.
    [[nodiscard]] image::Result<Mesh> execute(const VectorPath& path, ReliefOptions options,
                                               ReliefLimits limits = {}) const;
};

// Converts 8-bit selection coverage into a normalized piecewise-constant relief.
class SelectionMaskExtrusion final {
public:
    // A zero stride means tightly packed. The caller owns input; output is an
    // independent mesh. Bounds, lengths and all resource limits are checked.
    [[nodiscard]] image::Result<Mesh> execute(AlphaMaskView mask, ReliefOptions options,
                                               ReliefLimits limits = {}) const;
};

}
