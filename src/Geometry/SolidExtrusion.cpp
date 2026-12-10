#include "SolidExtrusion.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <new>
#include <tuple>
#include <utility>

namespace ii::visual::geometry {
namespace {
auto invalid(const char* message) {return std::unexpected(image::Error{image::ErrorCode::invalid_input,message});}
auto limit(const char* message) {return std::unexpected(image::Error{image::ErrorCode::limit_exceeded,message});}
struct Rectangle {std::uint32_t left,top,right,bottom;};
struct Edge {std::uint32_t x1,y1,x2,y2;};
using GridPoint=std::pair<std::uint32_t,std::uint32_t>;
}

image::Result<Mesh> SolidMaskExtrusion::execute(AlphaMaskView mask,SolidExtrusionOptions options,ReliefLimits limits) const try {
    if(!mask.width || !mask.height || mask.width==std::numeric_limits<std::uint32_t>::max() ||
       mask.height==std::numeric_limits<std::uint32_t>::max() || !options.minimum_alpha || !std::isfinite(options.width_metres) ||
       !std::isfinite(options.height_metres) || !std::isfinite(options.depth_metres) ||
       options.width_metres<=0 || options.height_metres<=0 || options.depth_metres<=0)
        return invalid("Solid extrusion requires nonempty dimensions and finite positive physical sizes");
    const auto stride=mask.row_stride ? mask.row_stride : mask.width;
    if(stride<mask.width || (mask.height>1 && stride>(std::numeric_limits<std::size_t>::max()-mask.width)/(mask.height-1)) ||
       (mask.height-1)*stride+mask.width>mask.values.size())return invalid("Invalid extrusion mask stride");
    const auto pixels=std::uint64_t(mask.width)*mask.height;
    if(mask.width>limits.image.dimension || mask.height>limits.image.dimension || pixels>limits.image.pixel_bytes ||
       !limits.raster_work || pixels>limits.raster_work/4 || !limits.geometry.vertices || !limits.geometry.indices)
        return limit("Solid extrusion input exceeds its work budget");
    const double sx=options.width_metres/mask.width,sy=options.height_metres/mask.height;
    if(!std::isfinite(sx)||!std::isfinite(sy)||sx<=0||sy<=0 || options.depth_metres/2==0)
        return invalid("Solid extrusion coordinates exceed numeric precision");
    std::size_t work=std::size_t(pixels)*4;
    const auto charge=[&](std::size_t n) {if(n>limits.raster_work-work)return false;work+=n;return true;};
    const auto inside=[&](std::int64_t x,std::int64_t y) {
        return x>=0 && y>=0 && x<mask.width && y<mask.height &&
            mask.values[std::size_t(y)*stride+std::size_t(x)]>=options.minimum_alpha;
    };
    std::vector<Rectangle> rectangles;
    std::map<std::pair<std::uint32_t,std::uint32_t>,std::size_t> previous;
    for(std::uint32_t y=0;y<mask.height;++y) {
        std::map<std::pair<std::uint32_t,std::uint32_t>,std::size_t> current;
        for(std::uint32_t x=0;x<mask.width;) {
            if(!inside(x,y)){++x;continue;}
            const auto left=x;while(x<mask.width && inside(x,y))++x;
            const auto key=std::pair{left,x};auto found=previous.find(key);std::size_t index;
            if(found!=previous.end()) {index=found->second;rectangles[index].bottom=y+1;}
            else {
                if(rectangles.size()>=limits.geometry.vertices || !charge(1))return limit("Solid extrusion has too many regions");
                index=rectangles.size();rectangles.push_back({left,y,x,y+1});
            }
            current.emplace(key,index);
        }
        previous=std::move(current);
    }
    if(rectangles.empty())return invalid("The silhouette has no selected pixels");
    std::vector<Edge> edges;
    const auto add_edge=[&](Edge edge) {
        if(edges.size()>=limits.geometry.indices/6 || !charge(1))return false;
        edges.push_back(edge);return true;
    };
    // Trace each oriented boundary run once. The occupied side is on the
    // right in image coordinates, giving outward-facing walls after Y flips.
    for(std::uint32_t y=0;y<=mask.height;++y)for(std::uint32_t x=0;x<mask.width;) {
        const bool above=inside(x,std::int64_t(y)-1),below=inside(x,y);
        if(above==below){++x;continue;}
        const auto start=x;do{++x;}while(x<mask.width && inside(x,std::int64_t(y)-1)==above && inside(x,y)==below);
        if(!add_edge(below ? Edge{start,y,x,y} : Edge{x,y,start,y}))return limit("Solid extrusion has too many boundary edges");
    }
    for(std::uint32_t x=0;x<=mask.width;++x)for(std::uint32_t y=0;y<mask.height;) {
        const bool left=inside(std::int64_t(x)-1,y),right=inside(x,y);
        if(left==right){++y;continue;}
        const auto start=y;do{++y;}while(y<mask.height && inside(std::int64_t(x)-1,y)==left && inside(x,y)==right);
        if(!add_edge(left ? Edge{x,start,x,y} : Edge{x,y,x,start}))return limit("Solid extrusion has too many boundary edges");
    }
    std::map<std::uint32_t,std::vector<std::uint32_t>> horizontal,vertical;
    for(const auto& rectangle:rectangles) {
        for(auto y:{rectangle.top,rectangle.bottom}) {
            horizontal[y].push_back(rectangle.left);horizontal[y].push_back(rectangle.right);
        }
        for(auto x:{rectangle.left,rectangle.right}) {
            vertical[x].push_back(rectangle.top);vertical[x].push_back(rectangle.bottom);
        }
    }
    for(const auto& edge:edges) {
        if(edge.y1==edge.y2) {horizontal[edge.y1].push_back(edge.x1);horizontal[edge.y1].push_back(edge.x2);}
        else {vertical[edge.x1].push_back(edge.y1);vertical[edge.x1].push_back(edge.y2);}
    }
    const auto sort_points=[&](auto& map) {
        for(auto& [coordinate,values]:map) {
            (void)coordinate;
            const auto factor=std::bit_width(values.size());
            if(factor && values.size()>(limits.raster_work-work)/factor)return false;
            if(!charge(values.size()*factor))return false;
            std::ranges::sort(values);values.erase(std::unique(values.begin(),values.end()),values.end());
        }
        return true;
    };
    if(!sort_points(horizontal)||!sort_points(vertical))return limit("Solid extrusion boundary sorting exceeds its work budget");
    Mesh mesh;mesh.name="solid silhouette extrusion";
    const auto world=[&](double x,double y,double z) {return Vec3{(x/double(mask.width)-.5)*options.width_metres,
        (.5-y/double(mask.height))*options.height_metres,z};};
    const auto push=[&](Vec3 position,Vec3 normal,Vec2 uv)->std::optional<std::uint32_t> {
        const auto count=mesh.positions.size();
        constexpr auto vertex_bytes=sizeof(Vec3)*2+sizeof(Vec2);
        if(count>=limits.geometry.vertices || count>=std::numeric_limits<std::uint32_t>::max() ||
           count>=limits.geometry.output_bytes/vertex_bytes || !charge(1))return {};
        const auto used=count*vertex_bytes;
        const auto remaining=limits.geometry.output_bytes-used-vertex_bytes;
        if(mesh.indices.size()>remaining/sizeof(std::uint32_t) ||
           mesh.source_faces.size()>(remaining-mesh.indices.size()*sizeof(std::uint32_t))/sizeof(std::uint32_t))return {};
        mesh.positions.push_back(position);mesh.normals.push_back(normal);mesh.texcoords.push_back(uv);
        return static_cast<std::uint32_t>(count);
    };
    const auto triangle=[&](std::uint32_t a,std::uint32_t b,std::uint32_t c,std::uint32_t surface) {
        constexpr auto vertex_bytes=sizeof(Vec3)*2+sizeof(Vec2);
        const auto used=mesh.positions.size()*vertex_bytes;
        if(mesh.indices.size()>limits.geometry.indices || limits.geometry.indices-mesh.indices.size()<3 ||
           used>limits.geometry.output_bytes || mesh.indices.size()>(limits.geometry.output_bytes-used)/sizeof(std::uint32_t) ||
           mesh.source_faces.size()>(limits.geometry.output_bytes-used-mesh.indices.size()*sizeof(std::uint32_t))/sizeof(std::uint32_t))return false;
        const auto remaining=limits.geometry.output_bytes-used-(mesh.indices.size()+mesh.source_faces.size())*sizeof(std::uint32_t);
        if(remaining<4*sizeof(std::uint32_t) || !charge(1))return false;
        mesh.indices.insert(mesh.indices.end(),{a,b,c});mesh.source_faces.push_back(surface);return true;
    };
    std::map<std::tuple<std::uint32_t,std::uint32_t,bool>,std::uint32_t> vertices;
    const auto vertex=[&](GridPoint point,bool front)->std::optional<std::uint32_t> {
        if(!charge(std::bit_width(vertices.size()+1)))return {};
        const auto key=std::tuple{point.first,point.second,front};
        if(const auto found=vertices.find(key);found!=vertices.end())return found->second;
        const auto result=push(world(point.first,point.second,front ? options.depth_metres/2 : -options.depth_metres/2),
            {0,0,front ? 1. : -1.},{double(point.first)/mask.width,double(point.second)/mask.height});
        if(result)vertices.emplace(key,*result);return result;
    };
    const auto range=[](const auto& values,std::uint32_t low,std::uint32_t high) {
        return std::pair{std::lower_bound(values.begin(),values.end(),low),std::upper_bound(values.begin(),values.end(),high)};
    };
    for(const auto& rectangle:rectangles) {
        std::vector<GridPoint> perimeter;
        auto [ta,tb]=range(horizontal.at(rectangle.top),rectangle.left,rectangle.right);
        for(auto it=ta;it!=tb;++it)perimeter.emplace_back(*it,rectangle.top);
        auto [ra,rb]=range(vertical.at(rectangle.right),rectangle.top,rectangle.bottom);
        for(auto it=ra;it!=rb;++it)if(*it>rectangle.top)perimeter.emplace_back(rectangle.right,*it);
        auto [ba,bb]=range(horizontal.at(rectangle.bottom),rectangle.left,rectangle.right);
        while(bb!=ba) {--bb;if(*bb<rectangle.right)perimeter.emplace_back(*bb,rectangle.bottom);}
        auto [la,lb]=range(vertical.at(rectangle.left),rectangle.top,rectangle.bottom);
        while(lb!=la) {--lb;if(*lb<rectangle.bottom && *lb>rectangle.top)perimeter.emplace_back(rectangle.left,*lb);}
        if(perimeter.size()<4 || !charge(perimeter.size()))return limit("Solid extrusion face exceeds its work budget");
        const double x=(double(rectangle.left)+rectangle.right)/2,y=(double(rectangle.top)+rectangle.bottom)/2;
        const auto front=push(world(x,y,options.depth_metres/2),{0,0,1},{x/mask.width,y/mask.height});
        const auto back=push(world(x,y,-options.depth_metres/2),{0,0,-1},{x/mask.width,y/mask.height});
        if(!front || !back)return limit("Solid extrusion exceeds its geometry budget");
        for(std::size_t i=0;i<perimeter.size();++i) {
            const auto a=perimeter[i],b=perimeter[(i+1)%perimeter.size()];
            const auto af=vertex(a,true),bf=vertex(b,true),ab=vertex(a,false),bb=vertex(b,false);
            if(!af || !bf || !ab || !bb || !triangle(*front,*bf,*af,0) || !triangle(*back,*ab,*bb,1))
                return limit("Solid extrusion exceeds its triangle budget");
        }
    }
    for(const auto& edge:edges) {
        const bool horizontal_edge=edge.y1==edge.y2;
        const auto start=horizontal_edge ? edge.x1 : edge.y1,end=horizontal_edge ? edge.x2 : edge.y2;
        const auto& values=horizontal_edge ? horizontal.at(edge.y1) : vertical.at(edge.x1);
        auto [first,last]=range(values,std::min(start,end),std::max(start,end));
        std::vector<std::uint32_t> points(first,last);if(start>end)std::ranges::reverse(points);
        if(points.size()<2 || !charge(points.size()))return limit("Solid extrusion wall exceeds its work budget");
        const auto dx=double(edge.x2)-edge.x1,dy=double(edge.y2)-edge.y1;
        const auto length=std::hypot(dx*sx,dy*sy);if(!std::isfinite(length)||length<=0)return invalid("Degenerate extrusion wall");
        const Vec3 normal{dy*sy/length,dx*sx/length,0};
        for(std::size_t i=1;i<points.size();++i) {
            const double ax=horizontal_edge ? points[i-1] : edge.x1,ay=horizontal_edge ? edge.y1 : points[i-1];
            const double bx=horizontal_edge ? points[i] : edge.x1,by=horizontal_edge ? edge.y1 : points[i];
            const double au=horizontal_edge ? ax/mask.width : ay/mask.height,bu=horizontal_edge ? bx/mask.width : by/mask.height;
            const auto af=push(world(ax,ay,options.depth_metres/2),normal,{au,0});
            const auto bf=push(world(bx,by,options.depth_metres/2),normal,{bu,0});
            const auto bb=push(world(bx,by,-options.depth_metres/2),normal,{bu,1});
            const auto ab=push(world(ax,ay,-options.depth_metres/2),normal,{au,1});
            if(!af || !bf || !bb || !ab || !triangle(*af,*bf,*bb,2) || !triangle(*af,*bb,*ab,2))
                return limit("Solid extrusion exceeds its wall budget");
        }
    }
    if(auto checked=validate(mesh,limits.geometry);!checked)return std::unexpected(checked.error());
    return mesh;
} catch(const std::bad_alloc&) {return limit("Solid extrusion allocation failed");}
  catch(const std::exception&) {return limit("Solid extrusion exceeded its resource limits");}
} // namespace ii::visual::geometry
