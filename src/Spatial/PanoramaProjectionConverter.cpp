#include "PanoramaProjectionConverter.h"
#include "Pixel_p.h"
#include <cmath>
#include <numbers>

namespace ii::visual::spatial {
namespace {
using Vec = std::array<double, 3>;
using Color = std::array<double, 4>; // RGB is premultiplied by alpha / 255

Vec face_ray(unsigned face, double u, double v) {
    switch (face) {
    case 0: return {1, -v, -u};
    case 1: return {-1, -v, u};
    case 2: return {u, 1, v};
    case 3: return {u, -1, -v};
    case 4: return {u, -v, 1};
    default: return {-u, -v, -1};
    }
}

struct FaceCoordinate { unsigned face; double u, v; };
FaceCoordinate face_coordinate(Vec ray) {
    const auto ax=std::abs(ray[0]), ay=std::abs(ray[1]), az=std::abs(ray[2]);
    if (ax >= ay && ax >= az) return ray[0] >= 0 ? FaceCoordinate{0,-ray[2]/ax,-ray[1]/ax} : FaceCoordinate{1,ray[2]/ax,-ray[1]/ax};
    if (ay >= az) return ray[1] >= 0 ? FaceCoordinate{2,ray[0]/ay,ray[2]/ay} : FaceCoordinate{3,ray[0]/ay,-ray[2]/ay};
    return ray[2] >= 0 ? FaceCoordinate{4,ray[0]/az,-ray[1]/az} : FaceCoordinate{5,-ray[0]/az,-ray[1]/az};
}

Color pixel(image::ImageView image, std::size_t stride, std::uint32_t x, std::uint32_t y) {
    const auto channels = image.format == image::PixelFormat::rgb8 ? 3u : 4u;
    const auto* p = image.pixels.data() + std::size_t(y)*stride + std::size_t(x)*channels;
    const double alpha = channels == 4 ? p[3] : 255;
    return {p[0]*alpha/255, p[1]*alpha/255, p[2]*alpha/255, alpha};
}
void accumulate(Color& result, Color value, double weight) {
    for (unsigned c=0; c<4; ++c) result[c] += value[c]*weight;
}
void write(std::uint8_t* out, const Color& value) {
    out[3] = std::uint8_t(std::clamp(std::lround(value[3]), 0l, 255l));
    for (unsigned c=0; c<3; ++c)
        out[c] = value[3] > 0 ? std::uint8_t(std::clamp(std::lround(value[c]*255/value[3]), 0l, 255l)) : 0;
}

Color sample_sphere(image::ImageView image, std::size_t stride, Vec ray) {
    const double length=std::hypot(ray[0],ray[1],ray[2]);
    const double u=std::atan2(ray[0],-ray[2])/(2*std::numbers::pi)+0.5;
    const double v=std::acos(std::clamp(ray[1]/length,-1.0,1.0))/std::numbers::pi;
    const double sx=u*image.width-0.5, sy=v*image.height-0.5;
    const auto ix=std::int64_t(std::floor(sx)), iy=std::int64_t(std::floor(sy));
    Color result{};
    for (unsigned j=0; j<2; ++j) for (unsigned i=0; i<2; ++i) {
        auto x=(ix+i)%image.width; if (x<0) x+=image.width;
        const auto y=std::clamp<std::int64_t>(iy+j,0,image.height-1);
        const auto weight=(i?sx-ix:1-(sx-ix))*(j?sy-iy:1-(sy-iy));
        accumulate(result,pixel(image,stride,std::uint32_t(x),std::uint32_t(y)),weight);
    }
    return result;
}

Color sample_cube(const CubeMapView& cube, const std::array<std::size_t,6>& strides, Vec ray) {
    const auto face=face_coordinate(ray);
    const auto size=cube.faces[0].width;
    const double sx=(face.u+1)*size/2-0.5, sy=(face.v+1)*size/2-0.5;
    const auto ix=std::int64_t(std::floor(sx)), iy=std::int64_t(std::floor(sy));
    Color result{};
    for (unsigned j=0; j<2; ++j) for (unsigned i=0; i<2; ++i) {
        const auto x=ix+i, y=iy+j;
        const auto adjacent=face_coordinate(face_ray(face.face,2*(x+0.5)/size-1,2*(y+0.5)/size-1));
        const auto px=std::clamp<std::int64_t>(std::int64_t(std::floor((adjacent.u+1)*size/2)),0,size-1);
        const auto py=std::clamp<std::int64_t>(std::int64_t(std::floor((adjacent.v+1)*size/2)),0,size-1);
        const auto weight=(i?sx-ix:1-(sx-ix))*(j?sy-iy:1-(sy-iy));
        accumulate(result,pixel(cube.faces[adjacent.face],strides[adjacent.face],std::uint32_t(px),std::uint32_t(py)),weight);
    }
    return result;
}
}

image::Result<PanoramaResult> PanoramaProjectionConverter::execute(const PanoramaSource& source,
    const PanoramaOptions& options, image::Limits limits) const try {
    if (!options.width || !options.height)
        return detail::error(image::ErrorCode::invalid_input,"Invalid panorama output dimensions");
    if (options.width>limits.dimension || options.height>limits.dimension)
        return detail::error(image::ErrorCode::limit_exceeded,"Panorama dimensions exceed budget");
    const auto output_pixels=std::uint64_t(options.width)*options.height;
    if (output_pixels>limits.pixel_bytes/4)
        return detail::error(image::ErrorCode::limit_exceeded,"Panorama output exceeds pixel budget");
    if (const auto* sphere=std::get_if<image::ImageView>(&source)) {
        auto stride=detail::stride(*sphere,limits);
        if (!stride) return std::unexpected(stride.error());
        if (std::uint64_t(sphere->height)*2 != sphere->width)
            return detail::error(image::ErrorCode::invalid_input,"Equirectangular source must be 2:1");
        if (options.target==PanoramaTarget::rectilinear) {
            ViewOptions view; view.width=options.width; view.height=options.height;
            view.horizontal_fov_degrees=options.horizontal_fov_degrees; view.orientation=options.orientation;
            auto rendered=render_view(*sphere,{Projection::equirectangular},view,limits);
            if (!rendered) return std::unexpected(rendered.error());
            return PanoramaResult{std::move(*rendered)};
        }
        if (options.target!=PanoramaTarget::cubemap || options.width!=options.height)
            return detail::error(image::ErrorCode::invalid_input,"Equirectangular source requires a square cubemap target");
        if (output_pixels>limits.pixel_bytes/24)
            return detail::error(image::ErrorCode::limit_exceeded,"Cube faces exceed aggregate pixel budget");
        CubeMap cube;
        for (unsigned face=0; face<6; ++face) {
            auto& out=cube.faces[face];
            out={options.width,options.height,std::vector<std::uint8_t>(std::size_t(output_pixels)*4)};
            if (sphere->metadata) out.metadata=*sphere->metadata;
            for (std::uint32_t y=0; y<out.height; ++y) for (std::uint32_t x=0; x<out.width; ++x) {
                const auto ray=face_ray(face,2*(x+0.5)/out.width-1,2*(y+0.5)/out.height-1);
                write(out.rgba.data()+(std::size_t(y)*out.width+x)*4,sample_sphere(*sphere,*stride,ray));
            }
        }
        return PanoramaResult{std::move(cube)};
    }
    const auto& cube=std::get<CubeMapView>(source);
    if (options.target!=PanoramaTarget::equirectangular || std::uint64_t(options.height)*2!=options.width)
        return detail::error(image::ErrorCode::invalid_input,"Cubemap source requires a 2:1 equirectangular target");
    std::array<std::size_t,6> strides{};
    for (unsigned i=0; i<6; ++i) {
        auto stride=detail::stride(cube.faces[i],limits);
        if (!stride) return std::unexpected(stride.error());
        if (cube.faces[i].width!=cube.faces[i].height || cube.faces[i].width!=cube.faces[0].width)
            return detail::error(image::ErrorCode::invalid_input,"Cube faces must be equal squares");
        strides[i]=*stride;
    }
    image::Image result{options.width,options.height,std::vector<std::uint8_t>(std::size_t(output_pixels)*4)};
    if (cube.faces[0].metadata) result.metadata=*cube.faces[0].metadata;
    for (std::uint32_t y=0; y<result.height; ++y) for (std::uint32_t x=0; x<result.width; ++x) {
        const double longitude=(double(x+0.5)/result.width-0.5)*2*std::numbers::pi;
        const double latitude=std::numbers::pi*double(y+0.5)/result.height;
        const Vec ray{std::sin(latitude)*std::sin(longitude),std::cos(latitude),-std::sin(latitude)*std::cos(longitude)};
        write(result.rgba.data()+(std::size_t(y)*result.width+x)*4,sample_cube(cube,strides,ray));
    }
    return PanoramaResult{std::move(result)};
} catch (const std::bad_alloc&) { return detail::error(image::ErrorCode::limit_exceeded,"Panorama allocation failed"); }
}
