#include "Geometry.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <new>
#include <numeric>
#include <unordered_map>

namespace ii::visual::geometry {
namespace {
auto fail(image::ErrorCode c, std::string s) { return std::unexpected(image::Error{c,std::move(s)}); }
auto invalid(std::string s) { return fail(image::ErrorCode::invalid_input,std::move(s)); }
auto limit() { return fail(image::ErrorCode::limit_exceeded,"Geometry budget exceeded"); }
template<class T> bool finite(const T& a) { return std::all_of(a.begin(),a.end(),[](auto v){return std::isfinite(v);}); }
double determinant(const Transform& t) {
    const auto& m=t.matrix;
    return m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
}
Vec3 point(const Transform& t, Vec3 p) {
    const auto& m=t.matrix;
    return {m[0]*p[0]+m[1]*p[1]+m[2]*p[2]+m[3],m[4]*p[0]+m[5]*p[1]+m[6]*p[2]+m[7],m[8]*p[0]+m[9]*p[1]+m[10]*p[2]+m[11]};
}
Vec3 cross(Vec3 a, Vec3 b) {return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
Vec3 subtract(Vec3 a,Vec3 b) {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
void normalize(Vec3& n) { double d=std::hypot(n[0],n[1],n[2]);if(d>0)for(auto& x:n)x/=d; }
}
Result<void> validate(const Transform& t) {
    const auto& m=t.matrix;
    if(!finite(m)||m[12]!=0||m[13]!=0||m[14]!=0||m[15]!=1) return invalid("Expected a finite affine column-vector matrix");
    if(!std::isfinite(determinant(t))||determinant(t)==0) return invalid("Singular geometry transform");
    return {};
}
Result<void> validate(const Mesh& m, Limits l) {
    if(m.positions.empty()||m.indices.empty()||m.indices.size()%3) return invalid("Mesh requires vertices and triangle indices");
    if(m.positions.size()>l.vertices||m.indices.size()>l.indices||m.positions.size()>UINT32_MAX) return limit();
    if((!m.normals.empty()&&m.normals.size()!=m.positions.size())||(!m.texcoords.empty()&&m.texcoords.size()!=m.positions.size())||
       (!m.source_faces.empty()&&m.source_faces.size()!=m.indices.size()/3)||
       (!m.face_materials.empty()&&(m.face_materials.size()!=m.indices.size()/3||m.material))||
       (!m.face_attributes.empty()&&m.face_attributes.size()!=m.indices.size()/3)) return invalid("Mesh attribute count mismatch");
    for(const auto& p:m.positions)if(!finite(p))return invalid("Nonfinite vertex");
    for(const auto& p:m.normals)if(!finite(p))return invalid("Nonfinite normal");
    for(const auto& p:m.texcoords)if(!finite(p))return invalid("Nonfinite texture coordinate");
    for(auto i:m.indices)if(i>=m.positions.size())return invalid("Triangle index out of range");
    for(auto flags:m.face_attributes)
        if ((flags&~std::uint8_t(mesh_face_uv|mesh_face_normal)) ||
            ((flags&mesh_face_uv)&&m.texcoords.empty()) || ((flags&mesh_face_normal)&&m.normals.empty()))
            return invalid("Invalid per-face mesh attributes");
    return {};
}
Result<void> validate(const Scene& s, Limits l) {
    if(!std::isfinite(s.metres_per_unit)||s.metres_per_unit<=0||(s.up_axis!=UpAxis::y&&s.up_axis!=UpAxis::z))return invalid("Invalid scene units or up axis");
    if(s.meshes.empty()||s.nodes.empty())return invalid("Scene requires meshes and nodes");
    if(s.meshes.size()>l.meshes||s.nodes.size()>l.nodes||s.materials.size()>l.materials||s.textures.size()>l.files)return limit();
    std::size_t v=0,i=0,b=0;
    for(const auto& m:s.meshes) {
        if(auto r=validate(m,l);!r)return r;
        if(m.positions.size()>l.vertices-v||m.indices.size()>l.indices-i)return limit();
        v+=m.positions.size();i+=m.indices.size();
        if(m.material&&*m.material>=s.materials.size())return invalid("Material index out of range");
        for(const auto material:m.face_materials)
            if(material && *material>=s.materials.size())return invalid("Face material index out of range");
    }
    for(const auto& t:s.textures){if(t.bytes.empty())return invalid("Empty encoded texture");if(t.bytes.size()>l.texture_bytes-b)return limit();b+=t.bytes.size();}
    for(const auto& m:s.materials) {
        if(!finite(m.base_color)||!std::isfinite(m.metallic)||!std::isfinite(m.roughness))return invalid("Nonfinite material");
        for(auto x:m.base_color)if(x<0||x>1)return invalid("Material colour outside [0,1]");
        if(m.metallic<0||m.metallic>1||m.roughness<0||m.roughness>1)return invalid("Material factor outside [0,1]");
        if((m.alpha_mode!="OPAQUE" && m.alpha_mode!="MASK" && m.alpha_mode!="BLEND") ||
           !std::isfinite(m.alpha_cutoff) || m.alpha_cutoff<0 || m.alpha_cutoff>1)
            return invalid("Invalid material alpha mode or cutoff");
        if(m.base_color_texture&&*m.base_color_texture>=s.textures.size())return invalid("Texture index out of range");
        for(const auto texture:m.auxiliary_textures)
            if(texture && *texture>=s.textures.size())return invalid("Auxiliary texture index out of range");
    }
    // Parent ordering guarantees acyclic traversal; bound references as well as nodes.
    std::vector<std::size_t> depths;
    try {depths.resize(s.nodes.size());}catch(const std::bad_alloc&){return limit();}
    std::size_t references=0;
    for(std::size_t n=0;n<s.nodes.size();++n) {
        const auto& node=s.nodes[n];
        if(node.parent&&*node.parent>=n)return invalid("Parent must precede child");
        depths[n]=node.parent?depths[*node.parent]+1:1;
        if(depths[n]>l.depth||node.meshes.size()>l.nodes-references)return limit();
        references+=node.meshes.size();
        if(auto r=validate(node.transform);!r)return r;
        for(auto k:node.meshes)if(k>=s.meshes.size())return invalid("Node mesh index out of range");
    }
    return {};
}
Result<Transform> compose(const Transform& a,const Transform& b) {
    if(auto r=validate(a);!r)return std::unexpected(r.error());
    if(auto r=validate(b);!r)return std::unexpected(r.error());
    Transform c;c.matrix.fill(0);
    for(int r=0;r<4;++r)for(int col=0;col<4;++col)for(int k=0;k<4;++k)c.matrix[r*4+col]+=a.matrix[r*4+k]*b.matrix[k*4+col];
    if(auto r=validate(c);!r)return std::unexpected(r.error());
    return c;
}
Result<Vec3> transform_point(const Transform& t,Vec3 p) {
    if(auto r=validate(t);!r)return std::unexpected(r.error());
    if(!finite(p))return invalid("Nonfinite point");
    auto v=point(t,p);if(!finite(v))return invalid("Point transform overflow");return v;
}
Result<Mesh> transformed(const Mesh& src,const Transform& t,Limits l) try {
    if(auto r=validate(src,l);!r)return std::unexpected(r.error());
    if(auto r=validate(t);!r)return std::unexpected(r.error());
    Mesh m=src;const auto& a=t.matrix;const double d=determinant(t);
    const std::array<double,9> cofactor{a[5]*a[10]-a[6]*a[9],a[6]*a[8]-a[4]*a[10],a[4]*a[9]-a[5]*a[8],a[2]*a[9]-a[1]*a[10],a[0]*a[10]-a[2]*a[8],a[1]*a[8]-a[0]*a[9],a[1]*a[6]-a[2]*a[5],a[2]*a[4]-a[0]*a[6],a[0]*a[5]-a[1]*a[4]};
    for(auto& p:m.positions)p=point(t,p);
    for(auto& n:m.normals){Vec3 v=n;for(int r=0;r<3;++r)n[r]=(cofactor[r*3]*v[0]+cofactor[r*3+1]*v[1]+cofactor[r*3+2]*v[2])/d;normalize(n);}
    if(d<0)for(std::size_t i=0;i<m.indices.size();i+=3)std::swap(m.indices[i+1],m.indices[i+2]);
    if(auto r=validate(m,l);!r)return std::unexpected(r.error());return m;
}catch(const std::bad_alloc&){return limit();}
Result<Mesh> with_normals(Mesh m,Limits l) try {
    if(auto r=validate(m,l);!r)return std::unexpected(r.error());
    m.normals.assign(m.positions.size(),{});
    for(std::size_t i=0;i<m.indices.size();i+=3) {
        auto a=m.indices[i],b=m.indices[i+1],c=m.indices[i+2];
        auto n=cross(subtract(m.positions[b],m.positions[a]),subtract(m.positions[c],m.positions[a]));
        if(!finite(n))return invalid("Normal calculation overflow");
        for(auto idx:{a,b,c})for(int k=0;k<3;++k)m.normals[idx][k]+=n[k];
    }
    for(auto& n:m.normals)normalize(n);
    for(auto& flags:m.face_attributes)flags|=mesh_face_normal;
    if(auto r=validate(m,l);!r)return std::unexpected(r.error());return m;
}catch(const std::bad_alloc&){return limit();}
static Result<std::vector<Mesh>> split_components(const Mesh& source,std::size_t maximum_components,Limits l,bool edge_connected) try {
    if (auto valid=validate(source,l);!valid) return std::unexpected(valid.error());
    if (!maximum_components || !l.meshes) return limit();
    const auto count=source.indices.size()/3;
    struct EdgeOwners {std::size_t first=0,second=0,count=0;};
    constexpr std::size_t per_triangle=3*(sizeof(std::pair<Vec3,Vec3>)+sizeof(EdgeOwners)+4*sizeof(void*));
    if (edge_connected && count>l.output_bytes/per_triangle) return limit();
    std::vector<std::size_t> parent(count);std::iota(parent.begin(),parent.end(),0);
    const auto root=[&](std::size_t index) {
        while (parent[index]!=index) {parent[index]=parent[parent[index]];index=parent[index];}
        return index;
    };
    // Exact positions reconnect exported seams without collapsing distinct
    // texture coordinates or normals in the returned geometry. The edge
    // variant deliberately keeps corner-touching solids independent.
    const auto connect=[&](std::size_t a,std::size_t b) {
        a=root(a);b=root(b);if (a!=b) parent[std::max(a,b)]=std::min(a,b);
    };
    if (edge_connected) {
        std::map<std::pair<Vec3,Vec3>,EdgeOwners> owners;
        for (std::size_t triangle=0;triangle<count;++triangle) for (std::size_t corner=0;corner<3;++corner) {
            auto a=source.positions[source.indices[triangle*3+corner]];
            auto b=source.positions[source.indices[triangle*3+(corner+1)%3]];
            if (a==b) continue;
            if (b<a) std::swap(a,b);
            auto& entry=owners[std::pair{a,b}];
            if (!entry.count) entry.first=triangle;
            else if (entry.count==1) entry.second=triangle;
            ++entry.count;
        }
        for (const auto& [edge,entry]:owners) {
            (void)edge;
            if (entry.count==2) connect(entry.first,entry.second);
        }
    } else {
        std::map<Vec3,std::size_t> first;
        for (std::size_t triangle=0;triangle<count;++triangle) for (int corner=0;corner<3;++corner) {
            const auto index=source.indices[triangle*3+std::size_t(corner)];
            const auto [entry,inserted]=first.emplace(source.positions[index],triangle);
            if (!inserted) connect(triangle,entry->second);
        }
    }
    std::map<std::size_t,std::vector<std::size_t>> components;
    for (std::size_t triangle=0;triangle<count;++triangle) {
        const auto key=root(triangle);
        auto entry=components.find(key);
        if (entry==components.end()) {
            if (components.size()>=maximum_components || components.size()>=l.meshes) return limit();
            entry=components.emplace(key,std::vector<std::size_t>{}).first;
        }
        entry->second.push_back(triangle);
    }
    std::vector<Mesh> result;result.reserve(components.size());
    for (const auto& [key,triangles]:components) {
        (void)key;Mesh part;part.name=source.name;part.material=source.material;
        if (components.size()>1) part.name+=" "+std::to_string(result.size()+1);
        part.indices.reserve(triangles.size()*3);
        if (!source.source_faces.empty()) part.source_faces.reserve(triangles.size());
        std::unordered_map<std::uint32_t,std::uint32_t> remap;
        for (const auto triangle:triangles) {
            for (int corner=0;corner<3;++corner) {
                const auto original=source.indices[triangle*3+std::size_t(corner)];
                auto [entry,inserted]=remap.emplace(original,static_cast<std::uint32_t>(part.positions.size()));
                if (inserted) {
                    part.positions.push_back(source.positions[original]);
                    if (!source.normals.empty()) part.normals.push_back(source.normals[original]);
                    if (!source.texcoords.empty()) part.texcoords.push_back(source.texcoords[original]);
                }
                part.indices.push_back(entry->second);
            }
            if (!source.source_faces.empty()) part.source_faces.push_back(source.source_faces[triangle]);
            if (!source.face_materials.empty()) part.face_materials.push_back(source.face_materials[triangle]);
            if (!source.face_attributes.empty()) part.face_attributes.push_back(source.face_attributes[triangle]);
        }
        result.push_back(std::move(part));
    }
    return result;
} catch (const std::bad_alloc&) {return limit();}
Result<std::vector<Mesh>> split_connected_components(const Mesh& source,std::size_t maximum_components,Limits l) {
    return split_components(source,maximum_components,l,false);
}
Result<std::vector<Mesh>> split_edge_connected_components(const Mesh& source,std::size_t maximum_components,Limits l) {
    return split_components(source,maximum_components,l,true);
}
Result<std::vector<Mesh>> flatten(const Scene& s,Limits l) try {
    if(auto r=validate(s,l);!r)return std::unexpected(r.error());
    Transform basis;const double u=s.metres_per_unit;
    basis.matrix={u,0,0,0, 0,u,0,0, 0,0,u,0, 0,0,0,1};
    if(s.up_axis==UpAxis::z)basis.matrix={u,0,0,0, 0,0,u,0, 0,-u,0,0, 0,0,0,1};
    std::vector<Transform> world;world.reserve(s.nodes.size());std::vector<Mesh> result;
    std::size_t vertices=0,indices=0;
    for(const auto& n:s.nodes) {
        auto t=compose(n.parent?world[*n.parent]:basis,n.transform);if(!t)return std::unexpected(t.error());world.push_back(*t);
        for(auto k:n.meshes) {
            const auto& m=s.meshes[k];
            if(result.size()>=l.meshes||m.positions.size()>l.vertices-vertices||m.indices.size()>l.indices-indices)return limit();
            auto copy=transformed(m,*t,l);if(!copy)return std::unexpected(copy.error());
            vertices+=m.positions.size();indices+=m.indices.size();result.push_back(std::move(*copy));
        }
    }
    if(result.empty())return invalid("Scene has no mesh instances");return result;
}catch(const std::bad_alloc&){return limit();}
Result<Scene> unify_scene(const Scene& source,Limits limits) try {
    auto flattened=flatten(source,limits);if(!flattened)return std::unexpected(flattened.error());
    if(flattened->empty())return invalid("The scene has no mesh instances");
    std::size_t vertices=0,indices=0;bool any_uv=false,any_normals=false,any_faces=false;
    for(const auto& mesh:*flattened) {
        if(mesh.positions.size()>limits.vertices-vertices || mesh.indices.size()>limits.indices-indices)return limit();
        vertices+=mesh.positions.size();indices+=mesh.indices.size();
        any_uv=any_uv||!mesh.texcoords.empty();any_normals=any_normals||!mesh.normals.empty();
        any_faces=any_faces||!mesh.source_faces.empty();
    }
    if(vertices>std::numeric_limits<std::uint32_t>::max())return limit();
    Mesh merged;merged.name="Unified Scene";merged.positions.reserve(vertices);merged.indices.reserve(indices);
    if(any_uv)merged.texcoords.reserve(vertices);if(any_normals)merged.normals.reserve(vertices);
    if(any_faces)merged.source_faces.reserve(indices/3);
    merged.face_materials.reserve(indices/3);merged.face_attributes.reserve(indices/3);
    for(const auto& mesh:*flattened) {
        const auto base=static_cast<std::uint32_t>(merged.positions.size());
        merged.positions.insert(merged.positions.end(),mesh.positions.begin(),mesh.positions.end());
        if(any_uv) {
            if(mesh.texcoords.empty())merged.texcoords.insert(merged.texcoords.end(),mesh.positions.size(),Vec2{});
            else merged.texcoords.insert(merged.texcoords.end(),mesh.texcoords.begin(),mesh.texcoords.end());
        }
        if(any_normals) {
            if(mesh.normals.empty())merged.normals.insert(merged.normals.end(),mesh.positions.size(),Vec3{});
            else merged.normals.insert(merged.normals.end(),mesh.normals.begin(),mesh.normals.end());
        }
        for(auto index:mesh.indices)merged.indices.push_back(base+index);
        for(std::size_t face=0;face<mesh.indices.size()/3;++face) {
            merged.face_materials.push_back(mesh.face_materials.empty() ? mesh.material : mesh.face_materials[face]);
            merged.face_attributes.push_back(mesh.face_attributes.empty() ?
                std::uint8_t((mesh.texcoords.empty()?0:mesh_face_uv)|(mesh.normals.empty()?0:mesh_face_normal)) : mesh.face_attributes[face]);
            if(any_faces)merged.source_faces.push_back(mesh.source_faces.empty() ? std::numeric_limits<std::uint32_t>::max() : mesh.source_faces[face]);
        }
    }
    Scene result=source;result.metres_per_unit=1;result.up_axis=UpAxis::y;
    result.meshes.clear();result.meshes.push_back(std::move(merged));result.nodes={{"Unified Scene",{},{},{0}}};
    if(auto checked=validate(result,limits);!checked)return std::unexpected(checked.error());
    return result;
} catch(const std::bad_alloc&) {return limit();}
Result<Bounds> bounds(const Scene& s,Limits l) {
    auto meshes=flatten(s,l);if(!meshes)return std::unexpected(meshes.error());
    Bounds b{meshes->front().positions.front(),meshes->front().positions.front()};
    for(const auto& m:*meshes)for(auto p:m.positions)for(int k=0;k<3;++k){b.minimum[k]=std::min(b.minimum[k],p[k]);b.maximum[k]=std::max(b.maximum[k],p[k]);}
    return b;
}
}
