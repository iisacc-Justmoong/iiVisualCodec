#include "SolidBoolean.h"
#include "SolidRepair_p.h"
#include <manifold/manifold.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <new>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ii::visual::geometry {
namespace {
auto invalid(const char* message) {return std::unexpected(image::Error{image::ErrorCode::invalid_input,message});}
auto limited(const char* message) {return std::unexpected(image::Error{image::ErrorCode::limit_exceeded,message});}
auto failure(const char* message) {return std::unexpected(image::Error{image::ErrorCode::codec_failure,message});}

struct Solid final {
    Mesh mesh;
    Bounds bounds;
    std::size_t source=0;
    long double volume=0;
    std::optional<std::size_t> parent;
};
struct SourceFace final {
    std::optional<std::size_t> material;
    std::uint32_t source=std::numeric_limits<std::uint32_t>::max();
    std::uint8_t attributes=0;
};

// Bounds only choose which pairs need Boolean-work preflight; touching boxes
// count as candidates so coincident and adjacent surfaces are not skipped.
bool overlaps(const Bounds& a,const Bounds& b) noexcept {
    for (std::size_t axis=0;axis<3;++axis)
        if (a.maximum[axis]<b.minimum[axis] || b.maximum[axis]<a.minimum[axis]) return false;
    return true;
}

// A disconnected inner surface is a cavity only within the mesh instance that
// owns it. Signed volume is evaluated about a local origin to limit cancellation.
// The winding calculation uses unit vectors to avoid overflowing the solid-angle
// formula on large coordinates. An ambiguous point on a surface is rejected.
long double signed_volume6(const Mesh& mesh) noexcept {
    const auto origin=mesh.positions[mesh.indices.front()];
    long double volume=0;
    for (std::size_t i=0;i<mesh.indices.size();i+=3) {
        std::array<std::array<long double,3>,3> p{};
        for (unsigned v=0;v<3;++v) for (unsigned axis=0;axis<3;++axis)
            p[v][axis]=static_cast<long double>(mesh.positions[mesh.indices[i+v]][axis])-origin[axis];
        volume+=p[0][0]*(p[1][1]*p[2][2]-p[1][2]*p[2][1])+
                p[0][1]*(p[1][2]*p[2][0]-p[1][0]*p[2][2])+
                p[0][2]*(p[1][0]*p[2][1]-p[1][1]*p[2][0]);
    }
    return volume;
}
bool contains_bounds(const Bounds& outer,const Bounds& inner) noexcept {
    for (unsigned axis=0;axis<3;++axis)
        if (inner.minimum[axis]<outer.minimum[axis] || inner.maximum[axis]>outer.maximum[axis]) return false;
    return true;
}
std::optional<bool> contains_point(const Mesh& mesh,Vec3 point) noexcept {
    long double angle=0;
    for (std::size_t i=0;i<mesh.indices.size();i+=3) {
        std::array<std::array<long double,3>,3> p{};
        for (unsigned v=0;v<3;++v) {
            for (unsigned axis=0;axis<3;++axis)
                p[v][axis]=static_cast<long double>(mesh.positions[mesh.indices[i+v]][axis])-point[axis];
            const auto length=std::hypot(p[v][0],p[v][1],p[v][2]);
            if (!std::isfinite(length) || length==0) return std::nullopt;
            for (auto& component:p[v]) component/=length;
        }
        const auto dot=[](const auto& a,const auto& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];};
        const std::array<long double,3> cross{p[1][1]*p[2][2]-p[1][2]*p[2][1],
            p[1][2]*p[2][0]-p[1][0]*p[2][2],p[1][0]*p[2][1]-p[1][1]*p[2][0]};
        angle+=2*std::atan2(dot(p[0],cross),1+dot(p[0],p[1])+dot(p[1],p[2])+dot(p[2],p[0]));
    }
    if (!std::isfinite(angle)) return std::nullopt;
    const auto magnitude=std::abs(angle),pi=std::numbers::pi_v<long double>;
    if (magnitude<pi) return false;
    if (magnitude>3*pi) return true;
    return std::nullopt;
}

// This estimate deliberately includes copies, maps, topology and temporary
// intersection records. It is a preflight estimate, not a custom allocator:
// allocation failure is still reported and never publishes partial output.
bool charge(std::size_t& used,std::size_t count,std::size_t unit,std::size_t limit) noexcept {
    if (used>limit || (unit && count>(limit-used)/unit)) return false;
    used+=count*unit;return true;
}
bool pair_work(std::uint64_t& used,std::uint64_t a,std::uint64_t b,std::uint64_t limit) noexcept {
    if (used>limit || (a && b>(limit-used)/a)) return false;
    used+=a*b;return true;
}
bool self_work(std::uint64_t& used,std::uint64_t faces,std::uint64_t limit) noexcept {
    if (faces<2) return true;
    auto a=faces,b=faces-1;
    if (a%2==0) a/=2; else b/=2;
    return pair_work(used,a,b,limit);
}

// Each input triangle has a caller-local original ID. IDs identify its
// material and attribute availability after the kernel splits intersections;
// input vertices are welded geometrically while their UV/normal seams remain
// independent property vertices. The kernel borrows no scene data.
void append_mesh_input(manifold::MeshGL64& output,const Mesh& mesh,std::vector<SourceFace>& sources) {
    const auto vertexOffset=output.vertProperties.size()/8;
    std::map<Vec3,std::uint64_t> first;
    for (std::size_t i=0;i<mesh.positions.size();++i) {
        const auto& position=mesh.positions[i];
        output.vertProperties.insert(output.vertProperties.end(),position.begin(),position.end());
        const auto normal=mesh.normals.empty() ? Vec3{} : mesh.normals[i];
        const auto uv=mesh.texcoords.empty() ? Vec2{} : mesh.texcoords[i];
        output.vertProperties.insert(output.vertProperties.end(),normal.begin(),normal.end());
        output.vertProperties.insert(output.vertProperties.end(),uv.begin(),uv.end());
        const auto [entry,inserted]=first.emplace(position,vertexOffset+i);
        if (!inserted) {output.mergeFromVert.push_back(vertexOffset+i);output.mergeToVert.push_back(entry->second);}
    }
    for (std::size_t face=0;face<mesh.indices.size()/3;++face) {
        const auto attributes=mesh.face_attributes.empty() ?
            std::uint8_t((mesh.texcoords.empty()?0:mesh_face_uv)|(mesh.normals.empty()?0:mesh_face_normal)) :
            mesh.face_attributes[face];
        const auto material=mesh.face_materials.empty() ? mesh.material : mesh.face_materials[face];
        const auto original=mesh.source_faces.empty() ? std::numeric_limits<std::uint32_t>::max() : mesh.source_faces[face];
        sources.push_back({material,original,attributes});
        output.runOriginalID.push_back(static_cast<std::uint32_t>(sources.size()));
        output.runFlags.push_back((attributes&mesh_face_normal) ? 2U : 0U);
        output.faceID.push_back(face);
        for (std::size_t corner=0;corner<3;++corner) output.triVerts.push_back(vertexOffset+mesh.indices[face*3+corner]);
        output.runIndex.push_back(output.triVerts.size());
    }
}

image::Result<Mesh> mesh_output(const manifold::MeshGL64& input,const std::vector<SourceFace>& sources,
                                bool hasSourceFaces,const Limits& limits) {
    if (input.numProp!=8 || input.vertProperties.size()%8 || input.triVerts.empty() || input.triVerts.size()%3 ||
        input.runIndex.size()!=input.runOriginalID.size()+1 || input.runIndex.empty() ||
        input.runIndex.front()!=0 || input.runIndex.back()!=input.triVerts.size())
        return failure("The solid Boolean kernel returned malformed mesh data");
    const auto vertices=input.vertProperties.size()/8,faces=input.triVerts.size()/3;
    if (vertices>limits.vertices || vertices>std::numeric_limits<std::uint32_t>::max() || input.triVerts.size()>limits.indices)
        return limited("The solid union exceeds its output geometry budget");
    std::size_t outputBytes=0;
    if (!charge(outputBytes,vertices,sizeof(Vec3)*2+sizeof(Vec2),limits.output_bytes) ||
        !charge(outputBytes,input.triVerts.size(),sizeof(std::uint32_t),limits.output_bytes) ||
        !charge(outputBytes,faces,sizeof(std::optional<std::size_t>)+sizeof(std::uint8_t)+
                (hasSourceFaces?sizeof(std::uint32_t):0),limits.output_bytes))
        return limited("The solid union exceeds its output byte budget");
    Mesh result;result.name="Unified Scene";
    result.positions.reserve(vertices);result.normals.reserve(vertices);result.texcoords.reserve(vertices);
    result.indices.reserve(input.triVerts.size());result.face_materials.reserve(faces);result.face_attributes.reserve(faces);
    if (hasSourceFaces) result.source_faces.reserve(faces);
    for (std::size_t i=0;i<vertices;++i) {
        const auto* p=input.vertProperties.data()+i*8;
        for (unsigned k=0;k<8;++k) if (!std::isfinite(p[k])) return failure("The solid union contains a nonfinite property");
        result.positions.push_back({p[0],p[1],p[2]});
        const auto length=std::hypot(p[3],p[4],p[5]);
        if (!std::isfinite(length)) return failure("The solid union contains an invalid normal");
        result.normals.push_back(length>0 ? Vec3{p[3]/length,p[4]/length,p[5]/length} : Vec3{});
        result.texcoords.push_back({p[6],p[7]});
    }
    for (const auto index:input.triVerts) {
        if (index>=vertices) return failure("The solid union contains an invalid vertex index");
        result.indices.push_back(static_cast<std::uint32_t>(index));
    }
    for (std::size_t run=0;run<input.runOriginalID.size();++run) {
        const auto first=input.runIndex[run],last=input.runIndex[run+1];
        if (first>last || last>input.triVerts.size() || first%3 || last%3)
            return failure("The solid union contains invalid source ranges");
        if (first==last) continue;
        const auto id=input.runOriginalID[run];
        if (!id || id>sources.size()) return failure("The solid union lost source-face attribution");
        const auto& source=sources[id-1];
        for (auto face=first/3;face<last/3;++face) {
            result.face_materials.push_back(source.material);result.face_attributes.push_back(source.attributes);
            if (hasSourceFaces) result.source_faces.push_back(source.source);
        }
    }
    if (result.face_materials.size()!=faces) return failure("The solid union has incomplete source-face attribution");
    if (auto valid=validate(result,limits);!valid) return std::unexpected(valid.error());
    return result;
}
} // namespace

image::Result<Scene> SolidSceneUnion::execute(const Scene& source,const SolidBooleanLimits& limits) const try {
    if (!limits.maximum_face_pairs || !limits.maximum_working_bytes || !limits.geometry.output_bytes ||
        !limits.geometry.meshes || !limits.geometry.vertices || !limits.geometry.indices)
        return invalid("Solid Boolean limits must be positive");
    auto flattened=flatten(source,limits.geometry);
    if (!flattened) return std::unexpected(flattened.error());
    std::vector<Solid> solids;std::size_t estimated=0,totalFaces=0;bool hasSourceFaces=false;
    std::uint64_t work=0;
    for (const auto& texture:source.textures)
        if (!charge(estimated,texture.bytes.size(),2,limits.maximum_working_bytes))
            return limited("Solid union texture copies exceed the working budget");
    for (std::size_t sourceIndex=0;sourceIndex<flattened->size();++sourceIndex) {
        const auto& mesh=(*flattened)[sourceIndex];
        auto parts=split_edge_connected_components(mesh,limits.geometry.meshes,limits.geometry);
        if (!parts) return std::unexpected(parts.error());
        for (auto& part:*parts) {
            if (auto repaired=detail::repair_planar_boundaries(part,limits,work);!repaired)
                return std::unexpected(repaired.error());
            const auto faces=part.indices.size()/3;
            if (solids.size()>=limits.geometry.meshes || part.positions.empty() || !faces ||
                faces>std::size_t(std::numeric_limits<int>::max()/6) ||
                part.positions.size()>std::size_t(std::numeric_limits<int>::max()/8) ||
                totalFaces>std::size_t(std::numeric_limits<int>::max()-1)-faces ||
                !charge(estimated,part.positions.size(),256,limits.maximum_working_bytes) ||
                !charge(estimated,faces,384,limits.maximum_working_bytes))
                return limited("Solid union input exceeds the working budget");
            totalFaces+=faces;hasSourceFaces=hasSourceFaces||!part.source_faces.empty();
            Bounds bounds{part.positions.front(),part.positions.front()};
            for (const auto& point:part.positions) for (std::size_t axis=0;axis<3;++axis) {
                bounds.minimum[axis]=std::min(bounds.minimum[axis],point[axis]);
                bounds.maximum[axis]=std::max(bounds.maximum[axis],point[axis]);
            }
            const auto volume=signed_volume6(part);
            if (!std::isfinite(volume) || volume==0)
                return invalid("A solid surface has zero or unrepresentable signed volume");
            solids.push_back({std::move(part),bounds,sourceIndex,volume,{}});
        }
    }
    if (solids.empty()) return invalid("The scene has no closed solids");
    std::vector<Mesh>{}.swap(*flattened);
    for (std::size_t i=0;i<solids.size();++i) {
        const auto faces=std::uint64_t(solids[i].mesh.indices.size()/3);
        if (!self_work(work,faces,limits.maximum_face_pairs)) return limited("Solid self-intersection work exceeds its budget");
        for (std::size_t j=0;j<i;++j) {
            if (!pair_work(work,2,1,limits.maximum_face_pairs))
                return limited("Solid bounds comparisons exceed their work budget");
            if (overlaps(solids[i].bounds,solids[j].bounds) &&
                (!pair_work(work,faces,solids[j].mesh.indices.size()/3,limits.maximum_face_pairs) ||
                 !pair_work(work,faces,solids[j].mesh.indices.size()/3,limits.maximum_face_pairs)))
                return limited("Solid intersection and containment work exceeds its budget");
        }
    }
    if (work>std::numeric_limits<std::size_t>::max() ||
        !charge(estimated,static_cast<std::size_t>(work),32,limits.maximum_working_bytes))
        return limited("Solid intersection estimate exceeds the working budget");

    // Establish nesting within each original mesh, keeping separate mesh
    // instances independent. A positive island inside a cavity becomes its
    // own input; an inward shell belongs to its nearest positive parent. The
    // subsequent kernel check detects intersecting grouped boundaries.
    for (std::size_t i=0;i<solids.size();++i) for (std::size_t j=0;j<solids.size();++j) {
        if (i==j || solids[i].source!=solids[j].source ||
            std::abs(solids[j].volume)<=std::abs(solids[i].volume) ||
            !contains_bounds(solids[j].bounds,solids[i].bounds)) continue;
        const auto contained=contains_point(solids[j].mesh,solids[i].mesh.positions[solids[i].mesh.indices.front()]);
        if (!contained) return invalid("Solid shell containment is ambiguous");
        if (*contained && (!solids[i].parent ||
            std::abs(solids[j].volume)<std::abs(solids[*solids[i].parent].volume))) solids[i].parent=j;
    }
    for (const auto& solid:solids)
        if (solid.volume<0 && (!solid.parent || solids[*solid.parent].volume<0))
            return invalid("An inward solid shell has no containing outward surface");

    std::vector<SourceFace> faces;faces.reserve(totalFaces);
    std::vector<manifold::Manifold> inputs;inputs.reserve(solids.size());
    for (std::size_t i=0;i<solids.size();++i) {
        const auto& solid=solids[i];
        if (solid.volume<0) continue;
        manifold::MeshGL64 mesh;mesh.numProp=8;mesh.runIndex.push_back(0);
        append_mesh_input(mesh,solid.mesh,faces);
        for (const auto& cavity:solids)
            if (cavity.volume<0 && cavity.parent && *cavity.parent==i)
                append_mesh_input(mesh,cavity.mesh,faces);
        manifold::Manifold value(mesh);
        if (value.Status()!=manifold::Manifold::Error::NoError || value.IsEmpty() ||
            !std::isfinite(value.Volume()) || value.Volume()<=0)
            return invalid("A solid and its cavities must form a closed, correctly oriented volume");
        if (value.IsSelfIntersecting()) return invalid("A solid has intersecting surface triangles");
        inputs.push_back(std::move(value));
    }
    auto united=manifold::Manifold::BatchBoolean(inputs,manifold::OpType::Add);
    if (united.Status()!=manifold::Manifold::Error::NoError || united.IsEmpty() ||
        !std::isfinite(united.Volume()) || united.Volume()<=0)
        return failure("The geometric solid union failed");
    const auto priorWork=work;
    if (united.NumTri()>limits.geometry.indices/3 ||
        united.NumPropVert()>limits.geometry.vertices ||
        !self_work(work,united.NumTri(),limits.maximum_face_pairs) ||
        work-priorWork>std::numeric_limits<std::size_t>::max() ||
        !charge(estimated,static_cast<std::size_t>(work-priorWork),32,limits.maximum_working_bytes) ||
        !charge(estimated,united.NumTri(),256,limits.maximum_working_bytes))
        return limited("Solid union result exceeds its geometry or verification budget");
    if (united.IsSelfIntersecting()) return failure("The solid union produced intersecting surfaces");
    auto mesh=mesh_output(united.GetMeshGL64(),faces,hasSourceFaces,limits.geometry);
    if (!mesh) return std::unexpected(mesh.error());
    Scene result;result.metres_per_unit=1;result.up_axis=UpAxis::y;
    result.materials=source.materials;result.textures=source.textures;
    result.meshes.push_back(std::move(*mesh));result.nodes={{"Unified Scene",{},{},{0}}};
    if (auto valid=validate(result,limits.geometry);!valid) return std::unexpected(valid.error());
    return result;
} catch (const std::bad_alloc&) {return limited("Insufficient memory for the solid union");}
  catch (const std::length_error&) {return limited("The solid union exceeds a container limit");}
  catch (const std::exception&) {return failure("The solid Boolean kernel could not complete the union");}
} // namespace ii::visual::geometry
