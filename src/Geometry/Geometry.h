#pragma once
#include <iiVisualCodec/ImageCodec.h>
#include <array>
#include <optional>

namespace ii::visual::geometry {
using image::Result;
using Vec2 = std::array<double,2>;
using Vec3 = std::array<double,3>;
enum class UpAxis { y, z };
struct Limits final {
    std::size_t input_bytes = 256 * 1024 * 1024;
    std::size_t output_bytes = 256 * 1024 * 1024;
    std::size_t vertices = 10000000, indices = 30000000;
    std::size_t meshes = 100000, nodes = 100000, materials = 100000;
    std::size_t texture_bytes = 256 * 1024 * 1024;
    std::size_t files = 1024, depth = 256;
};
struct Transform final {
    // Row-major, column vectors; translation is [3,7,11]. Affine only.
    std::array<double,16> matrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
};
struct Bounds final { Vec3 minimum{}, maximum{}; };
struct Mesh final {
    std::string name;
    std::vector<Vec3> positions, normals;
    std::vector<Vec2> texcoords;
    std::vector<std::uint32_t> indices; // CCW triangles
    std::optional<std::size_t> material;
    // Optional CAD face identifier for each triangle, stable within one tessellation.
    std::vector<std::uint32_t> source_faces;
    // Optional per-triangle material assignments. Empty uses `material` for
    // every triangle; otherwise each entry is either a scene material index
    // or null for the default material, and `material` must be empty.
    std::vector<std::optional<std::size_t>> face_materials;
    // Optional per-triangle attribute flags: bit 0 = UV, bit 1 = normal.
    // Empty infers availability from the corresponding whole-mesh array.
    // This preserves mixed sources after a scene becomes one editable mesh.
    std::vector<std::uint8_t> face_attributes;
};
inline constexpr std::uint8_t mesh_face_uv=1, mesh_face_normal=2;
struct Texture final {
    std::string name, format_hint;
    std::vector<std::uint8_t> bytes; // encoded image, owned
};
// Non-diffuse painting targets are kept independently. Values are stable
// archive indices, not renderer shading models; the owner decides how each
// map is interpreted and whether an external format can represent it.
enum class AuxiliaryTexture : std::size_t {
    bump, specular_color, opacity, shininess, self_illumination,
    reflectivity, roughness, depth, count
};
struct Material final {
    std::string name;
    std::array<float,4> base_color{0.5f,0.5f,0.5f,1};
    float metallic = 0, roughness = 0.5f;
    std::optional<std::size_t> base_color_texture;
    // Preserve the glTF surface contract across archive round trips. Alpha
    // mode is OPAQUE, MASK or BLEND; callers choose how to render it.
    bool double_sided = false;
    std::string alpha_mode = "OPAQUE";
    float alpha_cutoff = 0.5f;
    // Scene-owned texture indices, indexed by AuxiliaryTexture. Sharing is
    // explicit: editing an index changes every material that references it.
    std::array<std::optional<std::size_t>,static_cast<std::size_t>(AuxiliaryTexture::count)> auxiliary_textures{};
};
struct Node final {
    std::string name;
    std::optional<std::size_t> parent; // parent must precede child; roots have no parent
    Transform transform;
    std::vector<std::size_t> meshes; // references allow instancing
};
struct Scene final {
    double metres_per_unit = 1;
    UpAxis up_axis = UpAxis::y;
    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<Texture> textures;
    std::vector<Node> nodes;
};
[[nodiscard]] Result<void> validate(const Transform&);
[[nodiscard]] Result<void> validate(const Mesh&, Limits = {});
[[nodiscard]] Result<void> validate(const Scene&, Limits = {});
[[nodiscard]] Result<Transform> compose(const Transform& parent, const Transform& local);
[[nodiscard]] Result<Vec3> transform_point(const Transform&, Vec3);
[[nodiscard]] Result<Mesh> transformed(const Mesh&, const Transform&, Limits = {});
[[nodiscard]] Result<Mesh> with_normals(Mesh, Limits = {});
// Split triangles into connected surface components. Coincident positions
// connect even when UV or normal seams use distinct vertex indices; all
// original per-vertex attributes and per-triangle source faces are retained.
// The caller owns the returned meshes, controls the maximum number and keeps
// the input stable during the call. Unused input vertices are discarded.
[[nodiscard]] Result<std::vector<Mesh>> split_connected_components(
    const Mesh&,std::size_t maximum_components,Limits = {});
// Split by shared complete edges instead of points. Coincident seam endpoints
// reconnect even with distinct normals or UVs; surfaces touching at one
// corner remain independent. Degenerate and non-manifold edges do not connect
// surfaces, avoiding accidental joins between solids that merely touch.
[[nodiscard]] Result<std::vector<Mesh>> split_edge_connected_components(
    const Mesh&,std::size_t maximum_components,Limits = {});
// Bake every scene instance and merge its triangles into one world-space
// mesh, preserving per-face materials, UV availability and normals. The
// returned scene retains its material/texture values and has one identity
// node in metres and +Y up. Inputs remain unchanged on every failure.
[[nodiscard]] Result<Scene> unify_scene(const Scene&,Limits = {});
// Bake hierarchy/instances, convert to metres and +Y up. Reverses winding for
// reflected transforms and uses inverse transpose for normals.
[[nodiscard]] Result<std::vector<Mesh>> flatten(const Scene&, Limits = {});
[[nodiscard]] Result<Bounds> bounds(const Scene&, Limits = {}); // metres, +Y up
}
