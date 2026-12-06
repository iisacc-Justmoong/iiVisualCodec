#include <iiVisualCodec/NeuralSegmentation.h>
#include <iiVisualCodec/ImageCodec.h>
#include <iiVisualCodec>
#ifndef IISDK_IMPORT_IIVISUALCODEC_NEURAL_SEGMENTATION
#error "The neural segmentation target must expose its extensionless module capability"
#endif
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace ii::visual;
namespace {
// All fixtures are synthetic; no user document, window, clipboard or remote
// service is touched. The caller owns the model resources and image bytes.
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
vision::NcnnMaskModel model(const std::filesystem::path& graph, const std::filesystem::path& weights,
                            std::string input, std::string output, unsigned side,
                            vision::NcnnInputScaling in, vision::NcnnOutputScaling out) {
    return {graph, weights, std::move(input), std::move(output), side, side,
            {0.485f, 0.456f, 0.406f}, {0.229f, 0.224f, 0.225f}, in, out, 1};
}
image::Image fixture() {
    image::Image result{320, 320, std::vector<std::uint8_t>(320 * 320 * 4), {}};
    for (unsigned y = 0; y < result.height; ++y) for (unsigned x = 0; x < result.width; ++x) {
        const auto i = (y * result.width + x) * 4;
        const int dx = int(x) - 160, dy = int(y) - 177;
        if (dx * dx + dy * dy < 54 * 54) {
            result.rgba[i] = 210; result.rgba[i + 1] = 48; result.rgba[i + 2] = 25;
        } else if (y < 160) {
            result.rgba[i] = std::uint8_t(35 + x % 11); result.rgba[i + 1] = std::uint8_t(120 + y / 8);
            result.rgba[i + 2] = 210;
        } else {
            result.rgba[i] = 35; result.rgba[i + 1] = 120; result.rgba[i + 2] = 45;
        }
        result.rgba[i + 3] = x < 4 ? 0 : 255;
    }
    return result;
}
void check_mask(const vision::Mask& mask, const image::Image& image) {
    check(mask.width == image.width && mask.height == image.height &&
          mask.values.size() == std::size_t(image.width) * image.height, "Mask dimensions are wrong");
    for (unsigned y = 0; y < image.height; ++y)
        for (unsigned x = 0; x < 4; ++x)
            check(mask.values[std::size_t(y) * image.width + x] == 0, "Transparent source pixels were selected");
}
// Use regions well inside the synthetic scene so this checks the model's
// semantic output without depending on uncertain boundary pixels.
double region_mean(const vision::Mask& mask, unsigned left, unsigned top, unsigned right, unsigned bottom) {
    std::uint64_t sum = 0;
    for (unsigned y = top; y < bottom; ++y)
        for (unsigned x = left; x < right; ++x)
            sum += mask.values[std::size_t(y) * mask.width + x];
    return double(sum) / double((right - left) * (bottom - top));
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 6, "Subject, sky and reference model resource paths are required");
    auto source = fixture(); const auto original = source.rgba;
    auto subject_model = model(argv[1], argv[2], "in0", "out0", 320,
        vision::NcnnInputScaling::maximum_channel, vision::NcnnOutputScaling::observed_range);
    auto sky_model = model(argv[3], argv[4], "input.1", "1959", 384,
        vision::NcnnInputScaling::byte_range, vision::NcnnOutputScaling::unit_interval);
    vision::SubjectSegmentationNcnn subject(subject_model);
    vision::SkySegmentationNcnn sky(sky_model);
    auto foreground = subject.execute(source.view());
    auto atmosphere = sky.execute(source.view());
    if (!foreground) std::cerr << "Subject: " << foreground.error().message << '\n';
    if (!atmosphere) std::cerr << "Sky: " << atmosphere.error().message << '\n';
    check(bool(foreground) && bool(atmosphere), "Real local segmentation models could not run");
    check_mask(*foreground, source); check_mask(*atmosphere, source);
    check(region_mean(*atmosphere, 20, 25, 300, 75) > 192 &&
          region_mean(*atmosphere, 20, 245, 300, 295) < 64 &&
          region_mean(*atmosphere, 140, 155, 180, 195) < 64,
          "The sky model failed to distinguish the synthetic sky, ground and foreground");
    std::ifstream reference_file(argv[5], std::ios::binary);
    check(bool(reference_file), "The independent ONNX reference is unavailable");
    const std::vector<std::uint8_t> reference{std::istreambuf_iterator<char>(reference_file), {}};
    check(reference.size() == foreground->values.size(), "The ONNX reference has the wrong dimensions");
    std::uint64_t difference = 0, outliers = 0;
    for (std::size_t i = 0; i < reference.size(); ++i) {
        const auto delta = std::abs(int(reference[i]) - int(foreground->values[i]));
        difference += unsigned(delta); outliers += delta > 12;
    }
    check(difference <= reference.size() * 3 && outliers <= reference.size() / 100,
          "Converted subject model differs from the original ONNX reference");
    check(source.rgba == original, "Segmentation mutated the source image");
    auto repeated = subject.execute(source.view());
    check(repeated && repeated->values == foreground->values, "CPU segmentation was not deterministic");
    auto empty = source.view(); empty.width = 0;
    check(!subject.execute(empty), "An empty image was accepted");
    auto short_image = source.view(); short_image.pixels = short_image.pixels.first(3);
    check(!sky.execute(short_image), "A truncated image was accepted");
    auto invalid = subject_model; invalid.weights = invalid.weights.parent_path() / "missing-model.bin";
    check(!vision::SubjectSegmentationNcnn(invalid).execute(source.view()), "A missing model was accepted");
    auto bad_blob = sky_model; bad_blob.output_blob = "not-a-model-output";
    check(!vision::SkySegmentationNcnn(bad_blob).execute(source.view()), "A missing output blob was accepted");
    auto invalid_normalization = subject_model;
    invalid_normalization.standard_deviation[0] = std::numeric_limits<float>::quiet_NaN();
    check(!vision::SubjectSegmentationNcnn(invalid_normalization).execute(source.view()),
          "Nonfinite normalization was accepted");
    vision::Limits limited; limited.model_bytes = 1;
    check(!subject.execute(source.view(), limited), "The model memory limit was ignored");
    limited = {}; limited.image.pixel_bytes = 1;
    check(!sky.execute(source.view(), limited), "The image pixel limit was ignored");
    limited = {}; limited.tensor_bytes = 1;
    check(!sky.execute(source.view(), limited), "The tensor work limit was ignored");
    std::cout << "NEURAL_SEGMENTATION_OK\n"; return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}
