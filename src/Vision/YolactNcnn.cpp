#include "YolactNcnn.h"
#include "NcnnBudgetAllocator_p.h"
#include <net.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <system_error>
#include <utility>
#include <vector>

namespace ii::visual::vision {
namespace {
[[nodiscard]] std::unexpected<image::Error> failure(image::ErrorCode code, std::string message) {
    return std::unexpected(image::Error{code, std::move(message)});
}

// Paths and pixels are caller-granted read capabilities. Validate them before
// opening files or allocating any model workspace.
[[nodiscard]] Result<std::size_t> checked_stride(image::ImageView image, const YolactNcnnModel& model, Limits limits) {
    const auto valid_blob = [](const std::string& name) {
        return !name.empty() && name.size() <= 255 && name.find('\0') == std::string::npos;
    };
    if (!image.width || !image.height || (image.format != image::PixelFormat::rgb8 && image.format != image::PixelFormat::rgba8) ||
        !model.parameters.is_absolute() || !model.weights.is_absolute() ||
        !valid_blob(model.input_blob) || !valid_blob(model.prototype_blob) || !valid_blob(model.location_blob) ||
        !valid_blob(model.coefficients_blob) || !valid_blob(model.probabilities_blob) ||
        !model.threads || model.threads > unsigned(std::numeric_limits<int>::max()) ||
        !model.decoder.input_width || !model.decoder.input_height)
        return failure(image::ErrorCode::invalid_input, "Invalid instance image or model descriptor");
    for (std::size_t c = 0; c < 3; ++c)
        if (!std::isfinite(model.mean[c]) || !std::isfinite(model.standard_deviation[c]) ||
            model.standard_deviation[c] <= 0 || !std::isfinite(1.0F / model.standard_deviation[c]))
            return failure(image::ErrorCode::invalid_input, "Invalid instance model normalization");
    if (image.width > limits.image.dimension || image.height > limits.image.dimension ||
        model.decoder.input_width > limits.image.dimension || model.decoder.input_height > limits.image.dimension ||
        image.width > unsigned(std::numeric_limits<int>::max()) || image.height > unsigned(std::numeric_limits<int>::max()) ||
        model.decoder.input_width > unsigned(std::numeric_limits<int>::max()) || model.decoder.input_height > unsigned(std::numeric_limits<int>::max()))
        return failure(image::ErrorCode::limit_exceeded, "Instance dimensions exceed the supplied limit");
    const std::size_t channels = image.format == image::PixelFormat::rgba8 ? 4 : 3;
    const auto pixels = std::uint64_t(image.width) * image.height;
    const auto input_pixels = std::uint64_t(model.decoder.input_width) * model.decoder.input_height;
    if (pixels > limits.image.pixel_bytes / channels || pixels > limits.tensor_bytes / 3 ||
        input_pixels > limits.tensor_bytes / (3 * sizeof(float)))
        return failure(image::ErrorCode::limit_exceeded, "Instance pixels exceed the supplied limit");
    const auto row = std::size_t(image.width) * channels, stride = image.row_stride ? image.row_stride : row;
    if (stride < row || image.pixels.size() < row ||
        (image.height > 1 && stride > (image.pixels.size() - row) / (image.height - 1)))
        return failure(image::ErrorCode::invalid_input, "Instance source storage is incomplete");
    return stride;
}

[[nodiscard]] Result<void> check_files(const YolactNcnnModel& model, Limits limits) {
    std::error_code error;
    const auto graph = std::filesystem::file_size(model.parameters, error);
    if (error || !graph) return failure(image::ErrorCode::invalid_input, "The instance model graph is unavailable");
    const auto weights = std::filesystem::file_size(model.weights, error);
    if (error || !weights) return failure(image::ErrorCode::invalid_input, "The instance model weights are unavailable");
    if (graph > limits.model_bytes || weights > limits.model_bytes - graph)
        return failure(image::ErrorCode::limit_exceeded, "The instance model exceeds the supplied byte limit");
    return {};
}

[[nodiscard]] bool floats(const ncnn::Mat& value) noexcept {
    return !value.empty() && value.w > 0 && value.h > 0 && value.d == 1 && value.c > 0 &&
           value.elemsize == sizeof(float) && value.elempack == 1;
}
} // namespace

YolactInstanceNcnn::YolactInstanceNcnn(YolactNcnnModel model) : model_(std::move(model)) {}

// Each synchronous call owns its network, allocator and tensors. Cancellation
// is observed between inference stages; an individual ncnn extract is atomic.
Result<std::vector<Object>> YolactInstanceNcnn::execute(image::ImageView image, Limits limits, std::stop_token stop) const try {
    if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance inference was cancelled");
    auto stride = checked_stride(image, model_, limits);
    if (!stride) return std::unexpected(stride.error());
    if (auto files = check_files(model_, limits); !files) return std::unexpected(files.error());
    const auto count = std::size_t(image.width) * image.height;
    const auto channels = image.format == image::PixelFormat::rgba8 ? 4U : 3U;
    const auto reserved = count * 3;
    std::vector<std::uint8_t> rgb(reserved);
    for (std::size_t y = 0; y < image.height; ++y) {
        if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance inference was cancelled");
        for (std::size_t x = 0; x < image.width; ++x) {
            const auto* source = image.pixels.data() + y * *stride + x * channels;
            auto* target = rgb.data() + (y * image.width + x) * 3;
            const unsigned alpha = channels == 4 ? source[3] : 255;
            for (std::size_t c = 0; c < 3; ++c)
                target[c] = std::uint8_t((unsigned(source[c]) * alpha +
                    unsigned(model_.transparent_background[c]) * (255 - alpha) + 127) / 255);
        }
    }
    ncnn_detail::BudgetAllocator allocator(limits.tensor_bytes - reserved);
    ncnn::Net network;
    network.opt.num_threads = int(model_.threads);
    network.opt.use_vulkan_compute = false;
    network.opt.blob_allocator = &allocator;
    network.opt.workspace_allocator = &allocator;
    network.opt.use_fp16_packed = false;
    network.opt.use_fp16_storage = false;
    network.opt.use_fp16_arithmetic = false;
    network.opt.use_packing_layout = false;
    network.opt.use_winograd_convolution = false;
    network.opt.use_sgemm_convolution = false;
    if (network.load_param(model_.parameters.c_str()) != 0 || network.load_model(model_.weights.c_str()) != 0)
        return failure(allocator.exhausted() ? image::ErrorCode::limit_exceeded : image::ErrorCode::codec_failure,
                       "The instance model could not be loaded");
    if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance inference was cancelled");
    auto input = ncnn::Mat::from_pixels_resize(rgb.data(), ncnn::Mat::PIXEL_RGB, int(image.width), int(image.height),
        int(model_.decoder.input_width), int(model_.decoder.input_height), &allocator);
    if (input.empty() || input.c != 3 || input.elemsize != sizeof(float) || input.elempack != 1)
        return failure(image::ErrorCode::limit_exceeded, "The instance model input could not be allocated");
    std::array<float, 3> norm{};
    for (std::size_t c = 0; c < 3; ++c) norm[c] = 1.0F / model_.standard_deviation[c];
    input.substract_mean_normalize(model_.mean.data(), norm.data());
    auto extractor = network.create_extractor();
    extractor.set_blob_allocator(&allocator);
    extractor.set_workspace_allocator(&allocator);
    extractor.set_light_mode(true);
    if (extractor.input(model_.input_blob.c_str(), input) != 0)
        return failure(image::ErrorCode::codec_failure, "The instance model input was rejected");
    ncnn::Mat prototypes, locations, coefficients, probabilities;
    for (const auto& output : {std::pair{&model_.prototype_blob, &prototypes}, std::pair{&model_.location_blob, &locations},
                               std::pair{&model_.coefficients_blob, &coefficients}, std::pair{&model_.probabilities_blob, &probabilities}}) {
        if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance inference was cancelled");
        if (extractor.extract(output.first->c_str(), *output.second) != 0)
            return failure(allocator.exhausted() ? image::ErrorCode::limit_exceeded : image::ErrorCode::codec_failure,
                           "The instance model output could not be extracted");
    }
    if (!floats(prototypes) || !floats(locations) || !floats(coefficients) || !floats(probabilities) ||
        locations.c != 1 || coefficients.c != 1 || probabilities.c != 1 || locations.w != 4 ||
        probabilities.w < 2 || locations.h != probabilities.h || coefficients.h != probabilities.h ||
        coefficients.w != prototypes.c)
        return failure(image::ErrorCode::codec_failure, "The instance model returned incompatible tensors");
    const auto proto_plane = std::uint64_t(prototypes.w) * unsigned(prototypes.h);
    if (proto_plane > std::numeric_limits<std::size_t>::max() / unsigned(prototypes.c) ||
        proto_plane * unsigned(prototypes.c) > limits.tensor_bytes / sizeof(float))
        return failure(image::ErrorCode::limit_exceeded, "The instance prototype exceeds the supplied byte limit");
    const auto proto_count = std::size_t(proto_plane) * unsigned(prototypes.c), live = allocator.used();
    if (live > limits.tensor_bytes - reserved || proto_count > (limits.tensor_bytes - reserved - live) / sizeof(float))
        return failure(image::ErrorCode::limit_exceeded, "Instance tensors exceed the supplied byte limit");
    std::vector<float> contiguous(proto_count);
    for (int c = 0; c < prototypes.c; ++c) {
        if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance inference was cancelled");
        const ncnn::Mat channel = prototypes.channel(c);
        std::copy_n(static_cast<const float*>(channel.data), std::size_t(proto_plane),
                    contiguous.data() + std::size_t(c) * std::size_t(proto_plane));
    }
    const auto span = [](const ncnn::Mat& mat) {
        return std::span<const float>(static_cast<const float*>(mat.data), std::size_t(mat.w) * std::size_t(mat.h));
    };
    const YolactTensorView tensors{std::uint32_t(probabilities.h), std::uint32_t(probabilities.w),
        std::uint32_t(prototypes.w), std::uint32_t(prototypes.h), std::uint32_t(prototypes.c),
        span(locations), span(coefficients), span(probabilities), contiguous};
    limits.tensor_bytes -= reserved + live + proto_count * sizeof(float);
    return YolactInstanceDecoder{}.execute(image, tensors, model_.decoder, limits, stop);
} catch (const std::bad_alloc&) {
    return failure(image::ErrorCode::limit_exceeded, "Insufficient memory for instance inference");
} catch (const std::exception&) {
    return failure(image::ErrorCode::codec_failure, "The instance model could not be processed");
}
} // namespace ii::visual::vision
