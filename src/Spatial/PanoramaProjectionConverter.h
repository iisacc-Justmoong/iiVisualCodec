#pragma once

#include <iiVisualCodec/Spatial.h>
#include <variant>

namespace ii::visual::spatial {

// Face order is +X, -X, +Y, -Y, +Z, -Z. Views borrow caller-owned pixels.
struct CubeMapView final { std::array<image::ImageView, 6> faces; };
struct CubeMap final { std::array<image::Image, 6> faces; };
enum class PanoramaTarget { cubemap, equirectangular, rectilinear };
using PanoramaSource = std::variant<image::ImageView, CubeMapView>;
using PanoramaResult = std::variant<image::Image, CubeMap>;

// Width/height are explicit output dimensions. Rectilinear requests use the
// same orientation and horizontal field of view as spatial::render_view.
struct PanoramaOptions final {
    PanoramaTarget target = PanoramaTarget::cubemap;
    std::uint32_t width = 0, height = 0;
    double horizontal_fov_degrees = 90;
    Pose orientation;
};

// Converts a full mono equirectangular image to/from six cube faces, or to a
// perspective image. No file access, shared state or implicit pose occurs.
class PanoramaProjectionConverter final {
public:
    // Equirectangular inputs and outputs must be 2:1, and cube faces must be
    // equally sized squares. The returned image(s) own their pixels. Invalid
    // combinations or insufficient pixel budgets are explicit errors; input
    // views are borrowed only for this call. Concurrent calls are independent.
    [[nodiscard]] image::Result<PanoramaResult> execute(const PanoramaSource& source,
        const PanoramaOptions& options, image::Limits limits = {}) const;
};

}
