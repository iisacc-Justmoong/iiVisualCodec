#include "SolidRepair_p.h"
#include <manifold/polygon.h>
#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace ii::visual::geometry::detail {
namespace {
auto invalid(const char* message) {return std::unexpected(image::Error{image::ErrorCode::invalid_input,message});}
auto limited(const char* message) {return std::unexpected(image::Error{image::ErrorCode::limit_exceeded,message});}
struct Edge final {std::uint32_t from=0,to=0;unsigned count=0;};
struct Loop final {std::vector<std::uint32_t> vertices;Vec3 normal{},origin{};double area=0,tolerance=0;bool planar=true;};
struct Plane final {std::vector<std::size_t> loops;Vec3 normal{},origin{};double area=0,tolerance=0;bool planar=true;};

double dot(Vec3 a,Vec3 b) noexcept {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
Vec3 subtract(Vec3 a,Vec3 b) noexcept {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
Vec3 cross(Vec3 a,Vec3 b) noexcept {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}

// Classify a point against a simple projected boundary. Returning no value
// means the point lies on an edge within the supplied geometric tolerance;
// touching contours cannot be safely interpreted as a printable cap.
std::optional<bool> inside(const std::vector<manifold::vec2>& polygon,manifold::vec2 point,double tolerance) {
    bool result=false;
    for (std::size_t i=0;i<polygon.size();++i) {
        const auto a=polygon[i],b=polygon[(i+1)%polygon.size()];
        const long double dx=static_cast<long double>(b.x)-a.x,dy=static_cast<long double>(b.y)-a.y;
        const long double px=static_cast<long double>(point.x)-a.x,py=static_cast<long double>(point.y)-a.y;
        const auto length=std::hypot(dx,dy),area=dx*py-dy*px;
        if (length>0 && std::abs(area)<=static_cast<long double>(tolerance)*length &&
            px*dx+py*dy>=-static_cast<long double>(tolerance)*length &&
            px*dx+py*dy<=length*length+static_cast<long double>(tolerance)*length) return std::nullopt;
        if ((a.y>point.y)!=(b.y>point.y)) {
            const auto intersection=static_cast<long double>(a.x)+dx*(static_cast<long double>(point.y)-a.y)/dy;
            if (intersection>point.x) result=!result;
        }
    }
    return result;
}

// Detect crossings and tolerance-level contact before handing contours to the
// triangulator. Endpoints of consecutive edges in one contour are handled by
// the caller; all other contacts would make cap ownership ambiguous. Long
// double intermediates retain accuracy without changing the stored geometry.
bool segments_touch(manifold::vec2 a,manifold::vec2 b,manifold::vec2 c,manifold::vec2 d,double tolerance) noexcept {
    const auto orientation=[tolerance](manifold::vec2 p,manifold::vec2 q,manifold::vec2 r) {
        const long double dx=static_cast<long double>(q.x)-p.x,dy=static_cast<long double>(q.y)-p.y;
        const long double rx=static_cast<long double>(r.x)-p.x,ry=static_cast<long double>(r.y)-p.y;
        const auto crossProduct=dx*ry-dy*rx;
        const auto threshold=static_cast<long double>(tolerance)*std::hypot(dx,dy);
        return crossProduct>threshold ? 1 : crossProduct<-threshold ? -1 : 0;
    };
    const auto onSegment=[tolerance](manifold::vec2 p,manifold::vec2 q,manifold::vec2 r) {
        const long double margin=tolerance;
        return static_cast<long double>(r.x)>=std::min(p.x,q.x)-margin &&
               static_cast<long double>(r.x)<=std::max(p.x,q.x)+margin &&
               static_cast<long double>(r.y)>=std::min(p.y,q.y)-margin &&
               static_cast<long double>(r.y)<=std::max(p.y,q.y)+margin;
    };
    const auto abc=orientation(a,b,c),abd=orientation(a,b,d),cda=orientation(c,d,a),cdb=orientation(c,d,b);
    if (abc*abd<0 && cda*cdb<0) return true;
    return (!abc && onSegment(a,b,c)) || (!abd && onSegment(a,b,d)) ||
           (!cda && onSegment(c,d,a)) || (!cdb && onSegment(c,d,b));
}
bool charge_pairs(std::uint64_t& work,std::size_t count,std::uint64_t maximum) noexcept {
    if (count<2) return true;
    auto a=std::uint64_t(count),b=a-1;if (a%2==0) a/=2; else b/=2;
    if (work>maximum || (a && b>(maximum-work)/a)) return false;
    work+=a*b;return true;
}
}

image::Result<void> repair_planar_boundaries(Mesh& mesh,const SolidBooleanLimits& limits,std::uint64_t& work) try {
    if (auto valid=validate(mesh,limits.geometry);!valid) return std::unexpected(valid.error());
    const auto originalFaces=mesh.indices.size()/3;
    // Tree nodes, oriented edge records, loop indices and copies all count
    // against the caller's explicit estimate before allocating these maps.
    if (originalFaces>limits.maximum_working_bytes/384 || mesh.positions.size()>limits.maximum_working_bytes/128 ||
        originalFaces*384>limits.maximum_working_bytes-mesh.positions.size()*128)
        return limited("Solid boundary analysis exceeds its memory budget");
    std::map<Vec3,std::uint32_t> positionIds;
    std::vector<Vec3> positions;positions.reserve(mesh.positions.size());
    std::vector<std::uint32_t> welded;welded.reserve(mesh.positions.size());
    for (const auto& point:mesh.positions) {
        const auto found=positionIds.find(point);
        if (found!=positionIds.end()) {welded.push_back(found->second);continue;}
        if (positions.size()>=std::size_t(std::numeric_limits<int>::max()))
            return limited("Solid boundary vertices exceed their index range");
        const auto id=static_cast<std::uint32_t>(positions.size());
        positionIds.emplace(point,id);positions.push_back(point);welded.push_back(id);
    }
    std::map<std::pair<std::uint32_t,std::uint32_t>,Edge> edges;
    for (std::size_t face=0;face<originalFaces;++face) for (unsigned corner=0;corner<3;++corner) {
        const auto a=welded[mesh.indices[face*3+corner]],b=welded[mesh.indices[face*3+(corner+1)%3]];
        if (a==b) return invalid("A solid boundary contains a degenerate edge");
        const auto key=std::minmax(a,b);auto& edge=edges[{key.first,key.second}];
        if (!edge.count) edge={a,b,1};
        else if (edge.count==1 && edge.from==b && edge.to==a) edge.count=2;
        else return invalid("A solid surface has a non-manifold or inconsistently oriented edge");
    }
    std::map<std::uint32_t,std::uint32_t> next;
    std::set<std::uint32_t> destinations;
    for (const auto& [key,edge]:edges) if (edge.count==1) {
        (void)key;
        // A cap must traverse every open edge opposite the existing surface.
        if (!next.emplace(edge.to,edge.from).second || !destinations.insert(edge.from).second)
            return invalid("A solid boundary branches or touches itself");
    }
    if (next.empty()) return {};
    // Charge independently for projected intersection checks, nesting queries,
    // and triangulation. Each can require quadratic work in the edge count.
    if (next.size()!=destinations.size() || next.size()>limits.geometry.indices ||
        !charge_pairs(work,next.size(),limits.maximum_face_pairs) ||
        !charge_pairs(work,next.size(),limits.maximum_face_pairs) ||
        !charge_pairs(work,next.size(),limits.maximum_face_pairs))
        return limited("Solid boundary triangulation exceeds its work budget");
    for (const auto& [from,to]:next) if (!destinations.contains(from) || !next.contains(to))
        return invalid("A solid boundary does not form closed loops");

    Vec3 lo=positions.front(),hi=positions.front();double maxAbs=0;
    for (const auto& point:positions) for (unsigned axis=0;axis<3;++axis) {
        lo[axis]=std::min(lo[axis],point[axis]);hi[axis]=std::max(hi[axis],point[axis]);
        maxAbs=std::max(maxAbs,std::abs(point[axis]));
    }
    const auto span=subtract(hi,lo);const auto scale=std::hypot(span[0],span[1],span[2]);
    const auto tolerance=std::max(scale*1e-10,maxAbs*std::numeric_limits<double>::epsilon()*64);
    if (!std::isfinite(scale) || scale<=0 || !std::isfinite(tolerance))
        return invalid("A solid boundary has unrepresentable coordinates");
    std::vector<Loop> loops;
    while (!next.empty()) {
        Loop loop;const auto first=next.begin()->first;auto current=first;
        do {
            const auto found=next.find(current);
            if (found==next.end()) return invalid("A solid boundary contains a broken loop");
            loop.vertices.push_back(current);current=found->second;next.erase(found);
            if (loop.vertices.size()>positions.size()) return invalid("A solid boundary loops more than once");
        } while (current!=first);
        if (loop.vertices.size()<3) return invalid("A solid boundary has fewer than three vertices");
        loop.origin=positions[loop.vertices.front()];loop.tolerance=tolerance;
        long double nx=0,ny=0,nz=0;
        for (std::size_t i=0;i<loop.vertices.size();++i) {
            const auto a=subtract(positions[loop.vertices[i]],loop.origin);
            const auto b=subtract(positions[loop.vertices[(i+1)%loop.vertices.size()]],loop.origin);
            nx+=static_cast<long double>(a[1])*b[2]-static_cast<long double>(a[2])*b[1];
            ny+=static_cast<long double>(a[2])*b[0]-static_cast<long double>(a[0])*b[2];
            nz+=static_cast<long double>(a[0])*b[1]-static_cast<long double>(a[1])*b[0];
        }
        const auto magnitude=std::hypot(nx,ny,nz);
        if (!std::isfinite(magnitude) || magnitude<=0 || magnitude>std::numeric_limits<double>::max())
            return invalid("A solid boundary has no stable plane");
        loop.area=static_cast<double>(magnitude);
        loop.normal={double(nx/magnitude),double(ny/magnitude),double(nz/magnitude)};
        for (const auto vertex:loop.vertices)
            if (std::abs(dot(subtract(positions[vertex],loop.origin),loop.normal))>loop.tolerance)
                loop.planar=false;
        loops.push_back(std::move(loop));
    }
    std::vector<Plane> planes;
    for (std::size_t i=0;i<loops.size();++i) {
        const auto& loop=loops[i];std::optional<std::size_t> selected;
        if (!loop.planar) {planes.push_back({{i},loop.normal,loop.origin,loop.area,loop.tolerance,false});continue;}
        for (std::size_t p=0;p<planes.size();++p) {
            const auto& plane=planes[p];
            if (plane.planar && std::abs(dot(plane.normal,loop.normal))>=1-1e-10 &&
                std::abs(dot(subtract(loop.origin,plane.origin),plane.normal))<=std::max(plane.tolerance,loop.tolerance)) {
                selected=p;break;
            }
        }
        if (!selected) {planes.push_back({{i},loop.normal,loop.origin,loop.area,loop.tolerance,true});continue;}
        auto& plane=planes[*selected];plane.loops.push_back(i);plane.tolerance=std::max(plane.tolerance,loop.tolerance);
        if (loop.area>plane.area) {plane.normal=loop.normal;plane.origin=loop.origin;plane.area=loop.area;}
    }
    const auto oldFlags=std::uint8_t((mesh.texcoords.empty()?0:mesh_face_uv)|(mesh.normals.empty()?0:mesh_face_normal));
    if (mesh.face_attributes.empty()) mesh.face_attributes.assign(originalFaces,oldFlags);
    if (mesh.face_materials.empty()) {mesh.face_materials.assign(originalFaces,mesh.material);mesh.material.reset();}
    if (mesh.normals.empty()) mesh.normals.resize(mesh.positions.size());
    for (const auto& plane:planes) {
        unsigned dominant=0;
        if (std::abs(plane.normal[1])>std::abs(plane.normal[dominant])) dominant=1;
        if (std::abs(plane.normal[2])>std::abs(plane.normal[dominant])) dominant=2;
        const auto project=[&](Vec3 point,Vec3 normal) {
            const auto local=subtract(point,plane.origin);
            double x=dominant==0 ? local[1] : dominant==1 ? local[2] : local[0];
            double y=dominant==0 ? local[2] : dominant==1 ? local[0] : local[1];
            if (normal[dominant]<0) std::swap(x,y);
            return manifold::vec2{x,y};
        };
        std::vector<std::vector<manifold::vec2>> projected;projected.reserve(plane.loops.size());
        for (const auto id:plane.loops) {
            std::vector<manifold::vec2> points;points.reserve(loops[id].vertices.size());
            for (const auto vertex:loops[id].vertices) points.push_back(project(positions[vertex],plane.normal));
            projected.push_back(std::move(points));
        }
        for (std::size_t i=0;i<projected.size();++i) for (std::size_t edge=0;edge<projected[i].size();++edge) {
            const auto a=projected[i][edge],b=projected[i][(edge+1)%projected[i].size()];
            if (std::hypot(static_cast<long double>(b.x)-a.x,static_cast<long double>(b.y)-a.y)<=plane.tolerance)
                return invalid("A solid boundary has a degenerate projected edge");
            for (std::size_t j=i;j<projected.size();++j) {
                const auto first=j==i ? edge+1 : std::size_t{0};
                for (std::size_t other=first;other<projected[j].size();++other) {
                    if (j==i && (other==edge+1 || (edge==0 && other+1==projected[i].size()))) continue;
                    const auto c=projected[j][other],d=projected[j][(other+1)%projected[j].size()];
                    if (segments_touch(a,b,c,d,plane.tolerance))
                        return invalid("Solid boundary contours cross or touch in projection");
                }
            }
        }
        // Coplanar holes are grouped under their smallest containing outer
        // contour. Independent contours may point in opposite directions and
        // are triangulated separately with their own outward cap normal.
        std::vector<std::optional<std::size_t>> parent(plane.loops.size());
        for (std::size_t i=0;i<plane.loops.size();++i) for (std::size_t j=0;j<plane.loops.size();++j) {
            if (i==j || loops[plane.loops[j]].area<=loops[plane.loops[i]].area) continue;
            const auto contained=inside(projected[j],projected[i].front(),plane.tolerance);
            if (!contained) return invalid("Solid boundary contours touch");
            if (*contained && (!parent[i] || loops[plane.loops[j]].area<loops[plane.loops[*parent[i]]].area)) parent[i]=j;
        }
        for (std::size_t root=0;root<plane.loops.size();++root) {
            if (parent[root]) continue;
            const auto normal=loops[plane.loops[root]].normal;
            manifold::PolygonsIdx contours;
            for (std::size_t i=0;i<plane.loops.size();++i) {
                auto current=i;std::size_t nesting=0;
                while (parent[current]) {current=*parent[current];if (++nesting>plane.loops.size()) return invalid("Solid boundary nesting is cyclic");}
                if (current!=root) continue;
                const auto alignment=dot(loops[plane.loops[i]].normal,normal);
                if ((nesting%2==0 && alignment<=0) || (nesting%2==1 && alignment>=0))
                    return invalid("Nested solid boundaries have inconsistent winding");
                manifold::SimplePolygonIdx contour;contour.reserve(loops[plane.loops[i]].vertices.size());
                for (const auto vertex:loops[plane.loops[i]].vertices)
                    contour.push_back({project(positions[vertex],normal),int(vertex)});
                contours.push_back(std::move(contour));
            }
            const auto triangles=manifold::TriangulateIdx(contours,plane.tolerance,false);
            if (triangles.empty()) return invalid("A solid boundary cannot be triangulated");
            if (mesh.indices.size()>limits.geometry.indices || triangles.size()>(limits.geometry.indices-mesh.indices.size())/3)
                return limited("Solid caps exceed the triangle budget");
            std::map<std::uint32_t,std::uint32_t> capVertices;
            for (const auto& triangle:triangles) {
                for (unsigned corner=0;corner<3;++corner)
                    if (triangle[corner]<0 || std::size_t(triangle[corner])>=positions.size())
                        return invalid("A solid cap references an invalid boundary vertex");
                auto capNormal=normal;
                if (!plane.planar) {
                    capNormal=cross(subtract(positions[triangle[1]],positions[triangle[0]]),
                                    subtract(positions[triangle[2]],positions[triangle[0]]));
                    const auto length=std::hypot(capNormal[0],capNormal[1],capNormal[2]);
                    if (!std::isfinite(length) || length<=0 || dot(capNormal,normal)<=0)
                        return invalid("A curved solid boundary produced a degenerate cap");
                    for (auto& component:capNormal) component/=length;
                }
                for (unsigned corner=0;corner<3;++corner) {
                    const auto vertex=std::uint32_t(triangle[corner]);
                    auto found=capVertices.find(vertex);
                    if (!plane.planar || found==capVertices.end()) {
                        if (mesh.positions.size()>=limits.geometry.vertices || mesh.positions.size()>=std::numeric_limits<std::uint32_t>::max())
                            return limited("Solid caps exceed the vertex budget");
                        const auto id=static_cast<std::uint32_t>(mesh.positions.size());
                        mesh.positions.push_back(positions[vertex]);mesh.normals.push_back(capNormal);
                        if (!mesh.texcoords.empty()) mesh.texcoords.push_back({});
                        if (plane.planar) found=capVertices.emplace(vertex,id).first;
                        else {mesh.indices.push_back(id);continue;}
                    }
                    mesh.indices.push_back(found->second);
                }
                mesh.face_materials.push_back(std::nullopt);mesh.face_attributes.push_back(mesh_face_normal);
                if (!mesh.source_faces.empty()) mesh.source_faces.push_back(std::numeric_limits<std::uint32_t>::max());
            }
        }
    }
    constexpr std::size_t vertexBytes=sizeof(Vec3)*2+sizeof(Vec2);
    constexpr std::size_t faceBytes=3*sizeof(std::uint32_t)+sizeof(std::uint32_t)+sizeof(std::optional<std::size_t>)+sizeof(std::uint8_t);
    if (mesh.positions.size()>limits.geometry.output_bytes/vertexBytes ||
        mesh.indices.size()/3>(limits.geometry.output_bytes-mesh.positions.size()*vertexBytes)/faceBytes)
        return limited("Solid caps exceed the output byte budget");
    return validate(mesh,limits.geometry);
} catch (const std::bad_alloc&) {return limited("Insufficient memory to repair solid boundaries");}
  catch (const std::exception&) {return invalid("The solid boundary could not be repaired");}
} // namespace ii::visual::geometry::detail
