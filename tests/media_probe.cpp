#include <iiVisualCodec/MediaImportProbe.h>
#include <cstdlib>
#include <iostream>
#include <variant>

using namespace ii::visual;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)

int main() {
    image::Image image{16, 16, std::vector<std::uint8_t>(16 * 16 * 4, 255)};
    auto png = image::encode_png(image.view());
    CHECK(png);
    video::MediaImportProbe probe;
    auto still = probe.execute(*png);
    CHECK(still && std::holds_alternative<image::Info>(*still));
    CHECK(std::get<image::Info>(*still).format == image::Format::png);
    const std::vector<video::FrameView> frames{{image.view(), 0, 1}, {image.view(), 1, 1}};
    auto movie = video::encode(frames);
    CHECK(movie);
    auto moving = probe.execute(*movie);
    CHECK(moving && std::holds_alternative<video::DisplayInfo>(*moving));
    CHECK(std::get<video::DisplayInfo>(*moving).video.width == 16);
    video::MediaProbeLimits limits;
    limits.image.input_bytes = limits.video.input_bytes = 1;
    CHECK(!probe.execute(*png, limits));
    CHECK(!probe.execute(*movie, limits));
    CHECK(!probe.execute({}));
    std::cout << "image and video media probe passed\n";
}
