#pragma once
#include <iiVisualCodec/Geometry.h>
#include <span>

namespace ii::visual::geometry {
// One point on a meridian in metres. The texture coordinate is supplied by
// the caller and is independent of physical profile length. Adjacent points
// form a straight segment; repeated adjacent positions are invalid.
struct RevolutionPoint final { double radius{},height{},v{}; };

// Generates a textured surface by revolving a caller-owned meridian about Y.
// Profiles are traversed in the direction that places the outward normal to
// their right in the radius/height plane. Radius-zero endpoints become triangle
// fans without degenerate faces. The result owns vertices, normals and UVs;
// seams and hard profile edges remain independent. No I/O or state is retained.
// The caller controls segmentation, profile and budgets, and serializes any
// mutation of the borrowed profile during this synchronous operation.
[[nodiscard]] Result<Mesh> surface_of_revolution(std::span<const RevolutionPoint>,
                                                  std::uint32_t radial_segments,Limits = {});

// Produce six independently textured faces with outward normals and a finite
// positive half-size in metres. A cross layout places faces in a 4-by-3 UV net;
// otherwise each face receives the whole texture. Output and failures are owned
// values; the function neither observes nor modifies ambient resources.
[[nodiscard]] Result<Mesh> textured_box(Vec3 half_size,bool cross_layout,Limits = {});

enum class DepthMeshProjection { plane,two_sided_plane,cylinder,sphere,solid,two_sided_solid };
// The caller supplies physical extents and sampling resolution. Luminance is
// sampled from straight sRGB and multiplied by alpha; black or transparent
// input has zero displacement. Radius applies to cylindrical/spherical bases,
// and positive thickness supplies the back surface of solid projections.
struct DepthMeshOptions final {
    DepthMeshProjection projection=DepthMeshProjection::plane;
    std::uint32_t horizontal_segments=0,vertical_segments=0;
    double width_metres=0,height_metres=0,depth_metres=0,base_radius_metres=0,thickness_metres=0;
};
// Create a UV-mapped displacement surface or closed solid without external
// assets. Finite dimensions, pixel and geometry budgets are checked before
// output allocation. Input pixels remain borrowed and unchanged until return;
// the returned mesh owns its geometry and the caller publishes it explicitly.
[[nodiscard]] Result<Mesh> depth_mapped_mesh(image::ImageView,const DepthMeshOptions&,
                                             image::Limits = {},Limits = {});
}
