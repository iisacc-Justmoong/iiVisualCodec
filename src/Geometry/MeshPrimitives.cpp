#include "MeshPrimitives.h"
#include "Pixel_p.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <numbers>

namespace ii::visual::geometry {
namespace {
auto invalid(const char* message) {return std::unexpected(image::Error{image::ErrorCode::invalid_input,message});}
auto exceeded() {return std::unexpected(image::Error{image::ErrorCode::limit_exceeded,"Mesh primitive exceeds its geometry budget"});}

// Account for all generated vertex and index arrays before allocation. The
// temporary and output share no storage with a caller's source profile.
bool fits(std::size_t vertices,std::size_t indices,const Limits& limits) {
    constexpr auto per_vertex=2*sizeof(Vec3)+sizeof(Vec2);
    return vertices<=limits.vertices && indices<=limits.indices && vertices<=std::numeric_limits<std::uint32_t>::max() &&
        vertices<=limits.output_bytes/per_vertex && indices<=(limits.output_bytes-vertices*per_vertex)/sizeof(std::uint32_t);
}
void vertex(Mesh& mesh,Vec3 position,Vec3 normal,Vec2 uv) {
    mesh.positions.push_back(position);mesh.normals.push_back(normal);mesh.texcoords.push_back(uv);
}
}

Result<Mesh> surface_of_revolution(std::span<const RevolutionPoint> profile,std::uint32_t segments,Limits limits) try {
    if (profile.size()<2 || segments<3) return invalid("A surface of revolution requires a profile and at least three radial segments");
    std::size_t faces=0;
    for (std::size_t i=0;i+1<profile.size();++i) {
        const auto a=profile[i],b=profile[i+1];
        if (!std::isfinite(a.radius)||!std::isfinite(a.height)||!std::isfinite(a.v)||a.radius<0 ||
            !std::isfinite(b.radius)||!std::isfinite(b.height)||!std::isfinite(b.v)||b.radius<0 ||
            (a.radius==b.radius && a.height==b.height) || (a.radius==0 && b.radius==0))
            return invalid("Invalid surface-of-revolution profile");
        const std::size_t triangles=(a.radius==0 || b.radius==0) ? 1 : 2;
        if (segments>std::numeric_limits<std::size_t>::max()/triangles) return exceeded();
        if (faces>std::numeric_limits<std::size_t>::max()-triangles*segments) return exceeded();
        faces+=triangles*segments;
    }
    if (faces>std::numeric_limits<std::size_t>::max()/3 || !fits(faces*3,faces*3,limits)) return exceeded();
    Mesh result;result.name="Surface of revolution";
    result.positions.reserve(faces*3);result.normals.reserve(faces*3);result.texcoords.reserve(faces*3);result.indices.reserve(faces*3);
    const auto add_triangle=[&](Vec3 a,Vec3 b,Vec3 c,Vec3 na,Vec3 nb,Vec3 nc,Vec2 ua,Vec2 ub,Vec2 uc) {
        const auto start=static_cast<std::uint32_t>(result.positions.size());
        vertex(result,a,na,ua);vertex(result,b,nb,ub);vertex(result,c,nc,uc);
        result.indices.insert(result.indices.end(),{start,start+1,start+2});
    };
    for (std::size_t i=0;i+1<profile.size();++i) {
        const auto a=profile[i],b=profile[i+1];const auto dy=b.height-a.height,dr=b.radius-a.radius;
        const auto length=std::hypot(dy,dr);if (!std::isfinite(length) || length<=0) return invalid("Invalid revolution profile slope");
        for (std::uint32_t j=0;j<segments;++j) {
            const auto u0=double(j)/segments,u1=double(j+1)/segments;
            const auto t0=2*std::numbers::pi*u0,t1=2*std::numbers::pi*u1;
            const auto c0=std::cos(t0),s0=std::sin(t0);
            // Make the seam bit-identical to its first meridian so exact
            // geometry connectivity survives subsequent split operations.
            const auto c1=j+1==segments ? 1. : std::cos(t1),s1=j+1==segments ? 0. : std::sin(t1);
            const Vec3 a0{a.radius*c0,a.height,a.radius*s0},a1{a.radius*c1,a.height,a.radius*s1};
            const Vec3 b0{b.radius*c0,b.height,b.radius*s0},b1{b.radius*c1,b.height,b.radius*s1};
            const Vec3 n0{dy*c0/length,-dr/length,dy*s0/length},n1{dy*c1/length,-dr/length,dy*s1/length};
            if (b.radius>0) add_triangle(a0,b0,b1,n0,n0,n1,{u0,a.v},{u0,b.v},{u1,b.v});
            if (a.radius>0) add_triangle(a0,b1,a1,n0,n1,n1,{u0,a.v},{u1,b.v},{u1,a.v});
        }
    }
    if (auto valid=validate(result,limits);!valid) return std::unexpected(valid.error());
    return result;
} catch (const std::bad_alloc&) {return exceeded();}

Result<Mesh> textured_box(Vec3 half,bool cross_layout,Limits limits) try {
    if (std::ranges::any_of(half,[](double value){return !std::isfinite(value)||value<=0;}))
        return invalid("Box half-size must contain positive finite dimensions");
    if (!fits(24,36,limits)) return exceeded();
    Mesh result;result.name="Box";result.positions.reserve(24);result.normals.reserve(24);
    result.texcoords.reserve(24);result.indices.reserve(36);
    const auto [x,y,z]=half;
    // CCW face order is viewed from outside. Cross cells use a conventional
    // unfolded net, while per-face mapping repeats the entire image.
    const auto face=[&](std::array<Vec3,4> p,Vec3 n,unsigned column,unsigned row) {
        const auto start=static_cast<std::uint32_t>(result.positions.size());
        const double left=cross_layout ? double(column)/4 : 0,top=cross_layout ? double(row)/3 : 0;
        const double width=cross_layout ? .25 : 1,height=cross_layout ? 1./3 : 1;
        const std::array<Vec2,4> uv{{{left,top+height},{left+width,top+height},{left+width,top},{left,top}}};
        for (std::size_t k=0;k<4;++k) vertex(result,p[k],n,uv[k]);
        result.indices.insert(result.indices.end(),{start,start+1,start+2,start,start+2,start+3});
    };
    face({Vec3{-x,-y,z},Vec3{x,-y,z},Vec3{x,y,z},Vec3{-x,y,z}},{0,0,1},1,1);
    face({Vec3{x,-y,-z},Vec3{-x,-y,-z},Vec3{-x,y,-z},Vec3{x,y,-z}},{0,0,-1},3,1);
    face({Vec3{-x,-y,-z},Vec3{-x,-y,z},Vec3{-x,y,z},Vec3{-x,y,-z}},{-1,0,0},0,1);
    face({Vec3{x,-y,z},Vec3{x,-y,-z},Vec3{x,y,-z},Vec3{x,y,z}},{1,0,0},2,1);
    face({Vec3{-x,y,z},Vec3{x,y,z},Vec3{x,y,-z},Vec3{-x,y,-z}},{0,1,0},1,0);
    face({Vec3{-x,-y,-z},Vec3{x,-y,-z},Vec3{x,-y,z},Vec3{-x,-y,z}},{0,-1,0},1,2);
    if (auto valid=validate(result,limits);!valid) return std::unexpected(valid.error());
    return result;
} catch (const std::bad_alloc&) {return exceeded();}

Result<Mesh> depth_mapped_mesh(image::ImageView image,const DepthMeshOptions& options,
                               image::Limits image_limits,Limits limits) try {
    const auto stride=ii::visual::detail::stride(image,image_limits);if (!stride) return std::unexpected(stride.error());
    const auto mode=options.projection;
    const bool plane=mode==DepthMeshProjection::plane || mode==DepthMeshProjection::two_sided_plane ||
        mode==DepthMeshProjection::solid || mode==DepthMeshProjection::two_sided_solid;
    const bool mirrored=mode==DepthMeshProjection::two_sided_plane || mode==DepthMeshProjection::two_sided_solid;
    const bool solid=mode==DepthMeshProjection::solid || mode==DepthMeshProjection::two_sided_solid;
    const bool sphere=mode==DepthMeshProjection::sphere;
    const bool curved=mode==DepthMeshProjection::cylinder || sphere;
    const auto columns=std::size_t(options.horizontal_segments),rows=std::size_t(options.vertical_segments);
    if ((!plane && !curved) || !columns || !rows || (curved && columns<3) || (sphere && rows<2) ||
        !std::isfinite(options.width_metres) || options.width_metres<=0 ||
        !std::isfinite(options.height_metres) || options.height_metres<=0 ||
        !std::isfinite(options.depth_metres) || options.depth_metres<0 ||
        (curved && (!std::isfinite(options.base_radius_metres) || options.base_radius_metres<=0)) ||
        (solid && (!std::isfinite(options.thickness_metres) || options.thickness_metres<=0)))
        return invalid("Invalid depth mesh options");
    if (columns==std::numeric_limits<std::size_t>::max() || rows==std::numeric_limits<std::size_t>::max() ||
        rows+1>std::numeric_limits<std::size_t>::max()/(columns+1) || columns>std::numeric_limits<std::size_t>::max()/rows)
        return exceeded();
    const auto grid=(columns+1)*(rows+1),cells=columns*rows;
    const bool back=mirrored || solid;
    if (grid>std::numeric_limits<std::size_t>::max()/(back ? 2 : 1) || cells>std::numeric_limits<std::size_t>::max()/(back ? 12 : 6))
        return exceeded();
    auto vertices=grid*(back ? 2 : 1),indices=cells*(back ? 12 : 6);
    if (solid) {
        if (columns>std::numeric_limits<std::size_t>::max()-rows ||
            columns+rows>std::numeric_limits<std::size_t>::max()/2) return exceeded();
        const auto edges=2*(columns+rows);
        if (edges>std::numeric_limits<std::size_t>::max()/6 || edges*4>std::numeric_limits<std::size_t>::max()-vertices ||
            edges*6>std::numeric_limits<std::size_t>::max()-indices) return exceeded();
        vertices+=edges*4;indices+=edges*6;
    }
    if (!fits(vertices,indices,limits)) return exceeded();
    const auto channels=image.format==image::PixelFormat::rgba8 ? 4U : 3U;
    const auto sample=[&](double u,double v) {
        const auto x=std::min<std::uint32_t>(image.width-1,std::uint32_t(std::lround(u*(image.width-1))));
        const auto y=std::min<std::uint32_t>(image.height-1,std::uint32_t(std::lround(v*(image.height-1))));
        const auto* pixel=image.pixels.data()+std::size_t(y)*(*stride)+std::size_t(x)*channels;
        const auto value=(.2126*pixel[0]+.7152*pixel[1]+.0722*pixel[2])/255.;
        return value*(channels==4 ? double(pixel[3])/255. : 1.);
    };
    // The longitude seam and sphere poles denote one position. Average the
    // corresponding samples so the generated surface remains connected.
    double north=0,south=0;
    if (sphere) {
        for(std::size_t k=0;k<columns;++k) {
            const auto u=double(k)/columns;north+=sample(u,0);south+=sample(u,1);
        }
        north/=columns;south/=columns;
    }
    const auto height=[&](std::size_t x,std::size_t y) {
        const double v=double(y)/rows;
        if (sphere && (y==0 || y==rows)) return y==0 ? north : south;
        if (curved && (x==0 || x==columns)) return (sample(0,v)+sample(1,v))/2;
        return sample(double(x)/columns,v);
    };
    Mesh mesh;mesh.name="Depth map";mesh.positions.reserve(vertices);mesh.texcoords.reserve(vertices);mesh.indices.reserve(indices);
    const auto append_grid=[&](bool rear) {
        for (std::size_t y=0;y<=rows;++y) for (std::size_t x=0;x<=columns;++x) {
            const double u=double(x)/columns,v=double(y)/rows,h=height(x,y),offset=options.depth_metres*h;
            Vec3 position;
            if (plane) {
                const double z=rear ? (mirrored ? -offset-(solid ? options.thickness_metres : 0.) : -options.thickness_metres) : offset;
                position={(u-.5)*options.width_metres,(.5-v)*options.height_metres,z};
            } else {
                const auto theta=2*std::numbers::pi*u;
                const auto cosine=x==columns ? 1. : std::cos(theta),sine=x==columns ? 0. : std::sin(theta);
                const auto radius=options.base_radius_metres+offset;
                if (sphere) {
                    const auto phi=std::numbers::pi*(.5-v);
                    const auto ring=(y==0 || y==rows) ? 0. : std::cos(phi);
                    position={radius*ring*cosine,radius*std::sin(phi),radius*ring*sine};
                } else position={radius*cosine,(.5-v)*options.height_metres,radius*sine};
            }
            mesh.positions.push_back(position);mesh.texcoords.push_back({u,v});
        }
    };
    append_grid(false);if (back) append_grid(true);
    const auto triangle=[&](std::size_t a,std::size_t b,std::size_t c) {
        mesh.indices.insert(mesh.indices.end(),{static_cast<std::uint32_t>(a),static_cast<std::uint32_t>(b),static_cast<std::uint32_t>(c)});
    };
    for (std::size_t side=0;side<(back ? 2U : 1U);++side)
        for (std::size_t y=0;y<rows;++y) for (std::size_t x=0;x<columns;++x) {
            const auto a=side*grid+y*(columns+1)+x,b=a+1,c=a+(columns+1),d=c+1;
            const bool reverse=plane ? side==0 : false;
            if (!(sphere && y==0)) {
                if (reverse) triangle(a,d,b);else triangle(a,b,d);
            }
            if (!(sphere && y+1==rows)) {
                if (reverse) triangle(a,c,d);else triangle(a,d,c);
            }
        }
    if (solid) {
        const auto edge=[&](std::size_t first,std::size_t second) {
            const auto start=mesh.positions.size();
            for (const auto index:{first,second,grid+second,grid+first}) {
                mesh.positions.push_back(mesh.positions[index]);mesh.texcoords.push_back(mesh.texcoords[index]);
            }
            triangle(start,start+2,start+1);triangle(start,start+3,start+2);
        };
        for(std::size_t y=0;y<rows;++y) edge(y*(columns+1),(y+1)*(columns+1));
        for(std::size_t x=0;x<columns;++x) edge(rows*(columns+1)+x,rows*(columns+1)+x+1);
        for(std::size_t y=rows;y>0;--y) edge(y*(columns+1)+columns,(y-1)*(columns+1)+columns);
        for(std::size_t x=columns;x>0;--x) edge(x,x-1);
    }
    auto normal_mesh=with_normals(std::move(mesh),limits);
    if (!normal_mesh) return std::unexpected(normal_mesh.error());
    return std::move(*normal_mesh);
} catch (const std::bad_alloc&) {return exceeded();}
}
