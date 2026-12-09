#include "ReliefExtrusion.h"
#include "Pixel_p.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ii::visual::geometry {
namespace {
auto invalid(const char* message) { return detail::error(image::ErrorCode::invalid_input,message); }
auto exceeded(const char* message) { return detail::error(image::ErrorCode::limit_exceeded,message); }

image::Result<void> validate_options(ReliefOptions options) {
    if (!std::isfinite(options.pixel_size_metres) || options.pixel_size_metres<=0 ||
        !std::isfinite(options.maximum_depth_metres) || options.maximum_depth_metres<=0)
        return invalid("Relief pixel size and depth must be positive finite metres");
    return {};
}

// Faces are kept independent so an application may choose its own welding,
// normal and UV policy. Each boundary face is emitted only by the taller cell.
template<class Sample>
image::Result<Mesh> build_relief(std::uint32_t width, std::uint32_t height, Sample sample,
                                ReliefOptions options, ReliefLimits limits) {
    auto valid=validate_options(options); if (!valid) return std::unexpected(valid.error());
    if (!width || !height) return invalid("Relief dimensions are empty");
    if (width>limits.image.dimension || height>limits.image.dimension ||
        std::uint64_t(width)*height>limits.image.pixel_bytes)
        return exceeded("Relief source exceeds pixel budget");
    if (!std::isfinite(width*options.pixel_size_metres) || !std::isfinite(height*options.pixel_size_metres))
        return invalid("Relief coordinates exceed finite range");
    Mesh result; result.name="alpha relief";
    auto quad=[&](Vec3 a,Vec3 b,Vec3 c,Vec3 d)->bool {
        const auto count=result.positions.size();
        if (count>limits.geometry.vertices || limits.geometry.vertices-count<4 ||
            count>std::numeric_limits<std::uint32_t>::max()-4 ||
            result.indices.size()>limits.geometry.indices || limits.geometry.indices-result.indices.size()<6)
            return false;
        constexpr auto vertex_bytes=sizeof(Vec3)*4, index_bytes=sizeof(std::uint32_t)*6;
        if (count>limits.geometry.output_bytes/sizeof(Vec3)) return false;
        const auto position_bytes=count*sizeof(Vec3);
        if (result.indices.size()>(limits.geometry.output_bytes-position_bytes)/sizeof(std::uint32_t)) return false;
        const auto current=position_bytes+result.indices.size()*sizeof(std::uint32_t);
        if (limits.geometry.output_bytes-current<vertex_bytes+index_bytes)
            return false;
        result.positions.insert(result.positions.end(),{a,b,c,d});
        const auto n=std::uint32_t(count);
        result.indices.insert(result.indices.end(),{n,n+1,n+2,n,n+2,n+3});
        return true;
    };
    auto at=[&](std::int64_t x,std::int64_t y) {
        if (x<0 || y<0 || x>=width || y>=height) return 0.0;
        return (double(sample(std::uint32_t(x),std::uint32_t(y)))/255)*options.maximum_depth_metres;
    };
    for (std::uint32_t y=0; y<height; ++y) for (std::uint32_t x=0; x<width; ++x) {
        const double z=at(x,y); if (z<=0) continue;
        const double x0=x*options.pixel_size_metres, x1=(double(x)+1)*options.pixel_size_metres;
        const double y0=-double(y)*options.pixel_size_metres, y1=-(double(y)+1)*options.pixel_size_metres;
        if (!quad({x0,y0,z},{x0,y1,z},{x1,y1,z},{x1,y0,z}) ||
            !quad({x0,y1,0},{x0,y0,0},{x1,y0,0},{x1,y1,0})) return exceeded("Relief mesh exceeds geometry budget");
        const double left=at(std::int64_t(x)-1,y), right=at(std::int64_t(x)+1,y);
        const double top=at(x,std::int64_t(y)-1), bottom=at(x,std::int64_t(y)+1);
        if (z>left && !quad({x0,y0,left},{x0,y1,left},{x0,y1,z},{x0,y0,z})) return exceeded("Relief mesh exceeds geometry budget");
        if (z>right && !quad({x1,y1,right},{x1,y0,right},{x1,y0,z},{x1,y1,z})) return exceeded("Relief mesh exceeds geometry budget");
        if (z>top && !quad({x1,y0,top},{x0,y0,top},{x0,y0,z},{x1,y0,z})) return exceeded("Relief mesh exceeds geometry budget");
        if (z>bottom && !quad({x0,y1,bottom},{x1,y1,bottom},{x1,y1,z},{x0,y1,z})) return exceeded("Relief mesh exceeds geometry budget");
    }
    return result;
}

bool finite(Vec2 point) { return std::isfinite(point[0]) && std::isfinite(point[1]); }
struct Edge { Vec2 a,b; };
}

image::Result<Mesh> CanvasOutlineExtrusion::execute(image::ImageView canvas, ReliefOptions options,
                                                      ReliefLimits limits) const try {
    auto stride=detail::stride(canvas,limits.image);
    if (!stride) return std::unexpected(stride.error());
    const auto channels=canvas.format==image::PixelFormat::rgb8?3u:4u;
    return build_relief(canvas.width,canvas.height,[&](std::uint32_t x,std::uint32_t y) {
        return channels==3 ? std::uint8_t(255) : canvas.pixels[std::size_t(y)**stride+std::size_t(x)*channels+3];
    },options,limits);
} catch (const std::bad_alloc&) { return exceeded("Relief allocation failed"); }

image::Result<Mesh> SelectionMaskExtrusion::execute(AlphaMaskView mask, ReliefOptions options,
                                                      ReliefLimits limits) const try {
    if (!mask.width || !mask.height) return invalid("Mask dimensions are empty");
    const auto stride=mask.row_stride?mask.row_stride:mask.width;
    if (stride<mask.width || (mask.height>1 && stride>(std::numeric_limits<std::size_t>::max()-mask.width)/(mask.height-1)) ||
        (mask.height-1)*stride+mask.width>mask.values.size()) return invalid("Mask stride or extent is invalid");
    return build_relief(mask.width,mask.height,[&](std::uint32_t x,std::uint32_t y) {
        return mask.values[std::size_t(y)*stride+x];
    },options,limits);
} catch (const std::bad_alloc&) { return exceeded("Relief allocation failed"); }

image::Result<Mesh> VectorPathExtrusion::execute(const VectorPath& path, ReliefOptions options,
                                                  ReliefLimits limits) const try {
    auto valid=validate_options(options); if (!valid) return std::unexpected(valid.error());
    if (!path.width || !path.height || !path.curve_steps || !path.samples_per_axis || path.contours.empty())
        return invalid("Vector path requires dimensions, contours and sampling settings");
    const auto pixels=std::uint64_t(path.width)*path.height;
    if (path.width>limits.image.dimension || path.height>limits.image.dimension || pixels>limits.image.pixel_bytes)
        return exceeded("Vector raster exceeds pixel budget");
    std::vector<Edge> edges;
    auto add_edge=[&](Vec2 a,Vec2 b)->bool {
        if (!finite(a) || !finite(b) || !std::isfinite(b[0]-a[0]) || !std::isfinite(b[1]-a[1])) return false;
        if (edges.size()>=limits.raster_work || edges.size()>=limits.geometry.input_bytes/sizeof(Edge)) return false;
        edges.push_back({a,b}); return true;
    };
    for (const auto& contour:path.contours) {
        if (!finite(contour.start) || contour.segments.empty()) return invalid("Invalid or empty vector contour");
        auto previous=contour.start;
        for (const auto& segment:contour.segments) {
            if (!finite(segment.end)) return invalid("Nonfinite vector endpoint");
            if (segment.controls) {
                if (!finite((*segment.controls)[0]) || !finite((*segment.controls)[1])) return invalid("Nonfinite vector control point");
                const auto start=previous;
                for (std::uint32_t k=0; k<path.curve_steps; ++k) {
                    const double t=(double(k)+1)/path.curve_steps, q=1-t;
                    Vec2 point{};
                    for (unsigned axis=0; axis<2; ++axis)
                        point[axis]=q*q*q*start[axis]+3*q*q*t*(*segment.controls)[0][axis]+3*q*t*t*(*segment.controls)[1][axis]+t*t*t*segment.end[axis];
                    if (!add_edge(previous,point)) return exceeded("Vector curve is invalid or exceeds edge budget");
                    previous=point;
                }
            } else {
                if (!add_edge(previous,segment.end)) return exceeded("Vector edge is invalid or exceeds edge budget");
                previous=segment.end;
            }
        }
        if (!add_edge(previous,contour.start)) return exceeded("Vector closure is invalid or exceeds edge budget");
    }
    const auto n=std::uint64_t(path.samples_per_axis);
    if (n>limits.raster_work/n || pixels>limits.raster_work/(n*n) || edges.size()>limits.raster_work/(pixels*n*n))
        return exceeded("Vector raster work exceeds budget");
    std::vector<std::uint8_t> alpha(std::size_t(pixels),0);
    for (std::uint32_t y=0; y<path.height; ++y) for (std::uint32_t x=0; x<path.width; ++x) {
        std::uint64_t inside_samples=0;
        for (std::uint32_t sy=0; sy<path.samples_per_axis; ++sy) for (std::uint32_t sx=0; sx<path.samples_per_axis; ++sx) {
            const double px=x+(sx+0.5)/n, py=y+(sy+0.5)/n;
            bool inside=false;
            for (const auto& edge:edges) if ((edge.a[1]>py)!=(edge.b[1]>py)) {
                const double crossing=edge.a[0]+(py-edge.a[1])/(edge.b[1]-edge.a[1])*(edge.b[0]-edge.a[0]);
                if (!std::isfinite(crossing)) return invalid("Vector intersection exceeds finite range");
                if (px<crossing) inside=!inside;
            }
            inside_samples+=inside;
        }
        alpha[std::size_t(y)*path.width+x]=std::uint8_t(std::lround(255.0*inside_samples/(n*n)));
    }
    return build_relief(path.width,path.height,[&](std::uint32_t x,std::uint32_t y) {
        return alpha[std::size_t(y)*path.width+x];
    },options,limits);
} catch (const std::bad_alloc&) { return exceeded("Vector relief allocation failed"); }

}
