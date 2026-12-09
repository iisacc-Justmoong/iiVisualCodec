#include <iiVisualCodec/ImageCodec.h>

// This consumer deliberately owns another complete stb implementation. Its
// external symbols must coexist with the private implementation in the codec.
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cstdint>
#include <vector>

namespace {
void append(void* context, void* bytes, int size) {
    auto& output = *static_cast<std::vector<std::uint8_t>*>(context);
    const auto* begin = static_cast<const std::uint8_t*>(bytes);
    output.insert(output.end(), begin, begin + size);
}
}

int main() {
    using namespace ii::visual::image;
    const std::vector<std::uint8_t> rgba{16, 32, 64, 255, 128, 96, 48, 255};
    const ImageView image{2, 1, PixelFormat::rgba8, 0, rgba};
    auto encoded = encode(image, Format::bmp);
    if (!encoded) return 1;
    int width = 0, height = 0, channels = 0;
    auto* decoded = stbi_load_from_memory(encoded->data(), int(encoded->size()), &width, &height, &channels, 4);
    if (!decoded || width != 2 || height != 1) { stbi_image_free(decoded); return 2; }
    for (std::size_t i = 0; i < rgba.size(); ++i) if (decoded[i] != rgba[i]) { stbi_image_free(decoded); return 3; }
    stbi_image_free(decoded);
    std::vector<std::uint8_t> external;
    if (!stbi_write_bmp_to_func(append, &external, 2, 1, 4, rgba.data())) return 4;
    auto read = decode(external);
    return read && read->rgba == rgba ? 0 : 5;
}
