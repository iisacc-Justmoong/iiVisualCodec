#include <iiVisualCodec/PanoramaProjectionConverter.h>
#include <cstdlib>
#include <iostream>
#include <variant>

using namespace ii::visual;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)

int main() {
    image::Image panorama{8, 4, std::vector<std::uint8_t>(8*4*4, 255)};
    for (unsigned y=0; y<4; ++y) for (unsigned x=0; x<8; ++x)
        panorama.rgba[(y*8+x)*4] = std::uint8_t(x*32);
    spatial::PanoramaProjectionConverter convert;
    spatial::PanoramaOptions request{spatial::PanoramaTarget::cubemap, 1, 1};
    auto result = convert.execute(panorama.view(), request);
    CHECK(result && std::holds_alternative<spatial::CubeMap>(*result));
    const auto& cube = std::get<spatial::CubeMap>(*result);
    CHECK(cube.faces[0].rgba[0] == 176); // +X
    CHECK(cube.faces[1].rgba[0] == 48);  // -X
    CHECK(cube.faces[5].rgba[0] == 112); // -Z, straight ahead

    spatial::CubeMapView view;
    for (unsigned i=0; i<6; ++i) view.faces[i] = cube.faces[i].view();
    request = {spatial::PanoramaTarget::equirectangular, 8, 4};
    result = convert.execute(view, request);
    CHECK(result && std::holds_alternative<image::Image>(*result));
    CHECK(std::get<image::Image>(*result).width == 8 && std::get<image::Image>(*result).height == 4);
    request.width = 7;
    CHECK(!convert.execute(view, request));
    request = {spatial::PanoramaTarget::rectilinear, 3, 3};
    request.horizontal_fov_degrees = 90;
    result = convert.execute(panorama.view(), request);
    CHECK(result && std::get<image::Image>(*result).rgba[(1*3+1)*4] == 112);
    CHECK(!convert.execute(view, request));
    image::Limits tiny; tiny.pixel_bytes = 8;
    request = {spatial::PanoramaTarget::cubemap, 2, 2};
    CHECK(!convert.execute(panorama.view(), request, tiny));
    auto bad = panorama.view(); bad.row_stride = 1;
    CHECK(!convert.execute(bad, request));

    // Straight RGB in transparent pixels must not contaminate an interpolated
    // visible pixel. The centre of -Z samples equally from columns 3 and 4.
    image::Image alpha{8,4,std::vector<std::uint8_t>(8*4*4,0)};
    for(unsigned y=0; y<4; ++y) {
        auto red=(y*8+3)*4; alpha.rgba[red]=255; alpha.rgba[red+3]=255;
        auto blue=(y*8+4)*4; alpha.rgba[blue+2]=255;
    }
    request={spatial::PanoramaTarget::cubemap,1,1};
    auto blended=convert.execute(alpha.view(),request);
    CHECK(blended);
    const auto& forward=std::get<spatial::CubeMap>(*blended).faces[5].rgba;
    CHECK(forward[0]==255 && forward[2]==0 && forward[3]==128);
    std::cout << "panorama projection contracts passed\n";
}
