#include "../src/Vision/YolactNcnn.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <stop_token>
#include <string_view>
#include <vector>

using namespace ii::visual;
using namespace ii::visual::vision;
namespace {
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
YolactNcnnModel descriptor(const std::filesystem::path& graph, const std::filesystem::path& weights) {
    YolactNcnnModel model; model.parameters = graph; model.weights = weights;
    model.input_blob = "input.1"; model.prototype_blob = "619"; model.location_blob = "816";
    model.coefficients_blob = "818"; model.probabilities_blob = "820";
    model.mean = {123.68F, 116.78F, 103.94F}; model.standard_deviation = {58.40F, 57.12F, 57.38F};
    auto& options = model.decoder; options.input_width = options.input_height = 550;
    options.levels = {{69,69,24}, {35,35,48}, {18,18,96}, {9,9,192}, {5,5,384}};
    options.aspect_ratios = {1, .5F, 2}; options.square_anchors = true;
    options.center_variance = .1F; options.size_variance = .2F; options.score_threshold = .15F;
    options.iou_threshold = .5F; options.mask_threshold = .5F;
    options.max_objects = 100; options.maximum_comparisons = 1000000; options.maximum_mask_work = 50000000;
    return model;
}
}
int main(int argc, char** argv) try {
    require(argc >= 3 && argc <= 5, "Pinned graph and weights are required");
    auto model = descriptor(std::filesystem::absolute(argv[1]), std::filesystem::absolute(argv[2]));
    if (argc == 5) {
        require(std::string_view(argv[4]) == "pnnx", "The graph layout is not recognized");
        model.input_blob = "in0"; model.prototype_blob = "149"; model.location_blob = "out0";
        model.coefficients_blob = "out2"; model.probabilities_blob = "scores";
    }
    std::vector<std::uint8_t> rgba(32 * 32 * 4, 255);
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        rgba[i] = std::uint8_t((i / 4) % 255); rgba[i + 1] = 120; rgba[i + 2] = 190;
        if ((i / 4) % 7 == 0) rgba[i + 3] = 0;
    }
    const auto original = rgba; const image::ImageView image{32, 32, image::PixelFormat::rgba8, 0, rgba};
    Limits limits; limits.tensor_bytes = std::size_t{1} << 30;
    const auto result = YolactInstanceNcnn(model).execute(image, limits);
    require(bool(result), "Valid instance model was rejected");
    require(rgba == original, "Instance inference changed borrowed pixels");
    for (const auto& object : *result)
        require(object.mask && bool(validate(object, image.width, image.height, limits)), "An invalid instance escaped inference");
    auto tiny = limits; tiny.model_bytes = 1;
    require(!YolactInstanceNcnn(model).execute(image, tiny), "The model byte limit was ignored");
    auto invalid = model; invalid.parameters = "relative.param";
    require(!YolactInstanceNcnn(invalid).execute(image, limits), "A relative model path was accepted");
    std::stop_source stop; stop.request_stop();
    const auto cancelled = YolactInstanceNcnn(model).execute(image, limits, stop.get_token());
    require(!cancelled && cancelled.error().code == image::ErrorCode::cancelled, "A cancelled model was executed");
    if (argc >= 4) {
        // The external fixture is a resized public-domain photograph of two
        // cats. It is supplied explicitly and is never read by production code.
        std::ifstream stream(argv[3], std::ios::binary);
        std::vector<std::uint8_t> photo((std::istreambuf_iterator<char>(stream)), {});
        require(photo.size() == 384 * 288 * 3, "The instance photo fixture is incomplete");
        const auto before = photo;
        const image::ImageView cats{384, 288, image::PixelFormat::rgb8, 0, photo};
        const auto found = YolactInstanceNcnn(model).execute(cats, limits);
        if (!found) std::cerr << found.error().message << '\n';
        require(bool(found), "Instance inference failed on the photo");
        std::size_t cat_count = 0;
        for (const auto& object : *found) {
            require(object.mask && bool(validate(object, cats.width, cats.height, limits)), "A photo instance was invalid");
            std::cout << "PHOTO_OBJECT " << object.class_id << ' ' << object.confidence << ' ' << object.box.x << ' ' << object.box.y << ' ' << object.box.width << ' ' << object.box.height << '\n';
            if (object.class_id == 15) ++cat_count;
        }
        std::cout << "PHOTO_DETECTIONS " << found->size() << " cats " << cat_count << '\n';
        require(cat_count >= 2, "The photograph did not produce two independent cat masks");
        require(photo == before, "Photo inference changed borrowed pixels");
    }
    std::cout << "YOLACT_NCNN_INFERENCE_OK " << result->size() << " objects\n"; return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
