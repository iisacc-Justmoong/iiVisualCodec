#include "NeuralSegmentation.h"
#include "NcnnBudgetAllocator_p.h"
#include <net.h>
#include <allocator.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <new>
#include <system_error>
#include <utility>
#include <vector>

namespace ii::visual::vision {
namespace {
using ncnn_detail::BudgetAllocator;

[[nodiscard]] std::unexpected<image::Error> failure(image::ErrorCode code, std::string message) {
    return std::unexpected(image::Error{code, std::move(message)});
}

// Validate both the image's last accessible byte and its declared work
// authority before allocating or opening files. Pixel storage is borrowed.
[[nodiscard]] Result<std::size_t> checked_stride(image::ImageView image, const NcnnMaskModel& model, Limits limits) {
    if (!image.width || !image.height || !model.input_width || !model.input_height ||
        (image.format != image::PixelFormat::rgb8 && image.format != image::PixelFormat::rgba8) ||
        !model.parameters.is_absolute() || !model.weights.is_absolute() || model.input_blob.empty() ||
        model.output_blob.empty() || model.input_blob.size() > 255 || model.output_blob.size() > 255 ||
        model.input_blob.find('\0') != std::string::npos || model.output_blob.find('\0') != std::string::npos ||
        !model.threads || model.threads > unsigned(std::numeric_limits<int>::max()) ||
        (model.input_scaling != NcnnInputScaling::byte_range && model.input_scaling != NcnnInputScaling::maximum_channel) ||
        (model.output_scaling != NcnnOutputScaling::unit_interval && model.output_scaling != NcnnOutputScaling::observed_range))
        return failure(image::ErrorCode::invalid_input, "Invalid segmentation image or model descriptor");
    for (std::size_t c = 0; c < 3; ++c)
        if (!std::isfinite(model.mean[c]) || !std::isfinite(model.standard_deviation[c]) || model.standard_deviation[c] <= 0)
            return failure(image::ErrorCode::invalid_input, "Invalid model normalization");
    if (image.width > limits.image.dimension || image.height > limits.image.dimension ||
        model.input_width > limits.image.dimension || model.input_height > limits.image.dimension ||
        image.width > unsigned(std::numeric_limits<int>::max()) || image.height > unsigned(std::numeric_limits<int>::max()) ||
        model.input_width > unsigned(std::numeric_limits<int>::max()) || model.input_height > unsigned(std::numeric_limits<int>::max()))
        return failure(image::ErrorCode::limit_exceeded, "Segmentation dimensions exceed the supplied limit");
    const std::size_t channels = image.format == image::PixelFormat::rgba8 ? 4 : 3;
    const auto pixels = std::uint64_t(image.width) * image.height;
    const auto model_pixels = std::uint64_t(model.input_width) * model.input_height;
    if (pixels > limits.image.pixel_bytes / channels || pixels > limits.tensor_bytes / 4 ||
        model_pixels > limits.tensor_bytes / (3 * sizeof(float)))
        return failure(image::ErrorCode::limit_exceeded, "Segmentation exceeds the supplied pixel or tensor limit");
    const auto row = std::size_t(image.width) * channels;
    const auto stride = image.row_stride ? image.row_stride : row;
    if (stride < row || image.pixels.size() < row ||
        (image.height > 1 && stride > (image.pixels.size() - row) / (image.height - 1)))
        return failure(image::ErrorCode::invalid_input, "The source image storage is incomplete");
    return stride;
}

// Model paths are explicit capabilities. A failed stat or a budget failure
// rejects the operation before the inference runtime opens either file.
[[nodiscard]] Result<void> check_model_files(const NcnnMaskModel& model, Limits limits) {
    std::error_code error;
    const auto graph = std::filesystem::file_size(model.parameters, error);
    if (error || graph == 0) return failure(image::ErrorCode::invalid_input, "The model graph is unavailable");
    const auto weights = std::filesystem::file_size(model.weights, error);
    if (error || weights == 0) return failure(image::ErrorCode::invalid_input, "The model weights are unavailable");
    if (graph > limits.model_bytes || weights > limits.model_bytes - graph)
        return failure(image::ErrorCode::limit_exceeded, "The model files exceed the supplied limit");
    return {};
}

// All mutable inference state and allocators are local to this invocation.
// The caller supplies trusted model files and keeps the input immutable until
// return; no partial mask or changed document is published on failure.
[[nodiscard]] Result<Mask> run_model(image::ImageView image, const NcnnMaskModel& model, Limits limits) {
    auto checked = checked_stride(image, model, limits);
    if (!checked) return std::unexpected(checked.error());
    if (auto files = check_model_files(model, limits); !files) return std::unexpected(files.error());
    try {
        const auto count = std::size_t(image.width) * image.height;
        const auto channels = image.format == image::PixelFormat::rgba8 ? 4U : 3U;
        const auto reserved = count * 4; // one RGB staging image and one owned mask
        std::vector<std::uint8_t> rgb(count * 3);
        for (std::size_t y = 0; y < image.height; ++y) {
            for (std::size_t x = 0; x < image.width; ++x) {
                const auto* source = image.pixels.data() + y * *checked + x * channels;
                const unsigned alpha = channels == 4 ? source[3] : 255;
                auto* target = rgb.data() + (y * image.width + x) * 3;
                for (std::size_t c = 0; c < 3; ++c)
                    target[c] = std::uint8_t((unsigned(source[c]) * alpha +
                        unsigned(model.transparent_background[c]) * (255 - alpha) + 127) / 255);
            }
        }
        BudgetAllocator allocator(limits.tensor_bytes - reserved);
        ncnn::Net network;
        network.opt.num_threads = int(model.threads);
        network.opt.use_vulkan_compute = false;
        network.opt.blob_allocator = &allocator;
        network.opt.workspace_allocator = &allocator;
        network.opt.use_fp16_packed = false;
        network.opt.use_fp16_storage = false;
        network.opt.use_fp16_arithmetic = false;
        network.opt.use_packing_layout = false;
        // Bound inference workspace for full-resolution masks. The direct CPU
        // convolution path avoids large Winograd and matrix-multiplication
        // work buffers while retaining the same caller-owned tensor budget.
        network.opt.use_winograd_convolution = false;
        network.opt.use_sgemm_convolution = false;
        if (network.load_param(model.parameters.c_str()) != 0 || network.load_model(model.weights.c_str()) != 0)
            return failure(allocator.exhausted() ? image::ErrorCode::limit_exceeded : image::ErrorCode::codec_failure,
                           "The segmentation model could not be loaded");
        auto input = ncnn::Mat::from_pixels_resize(rgb.data(), ncnn::Mat::PIXEL_RGB, int(image.width), int(image.height),
                                                   int(model.input_width), int(model.input_height), &allocator);
        if (input.empty() || input.c != 3 || input.elemsize != sizeof(float) || input.elempack != 1)
            return failure(image::ErrorCode::limit_exceeded, "The model input could not be allocated");
        const auto input_count = std::size_t(model.input_width) * model.input_height;
        float divisor = 255.0f;
        if (model.input_scaling == NcnnInputScaling::maximum_channel) {
            divisor = 0;
            for (int c = 0; c < 3; ++c) {
                const auto plane = input.channel(c);
                const auto* values = static_cast<const float*>(plane.data);
                for (std::size_t i = 0; i < input_count; ++i) divisor = std::max(divisor, values[i]);
            }
            divisor = std::max(divisor, 0.000001f);
        }
        std::array<float, 3> mean{}, norm{};
        for (std::size_t c = 0; c < 3; ++c) {
            mean[c] = model.mean[c] * divisor;
            norm[c] = 1.0f / (model.standard_deviation[c] * divisor);
            if (!std::isfinite(mean[c]) || !std::isfinite(norm[c]))
                return failure(image::ErrorCode::invalid_input, "Model normalization exceeds the finite range");
        }
        input.substract_mean_normalize(mean.data(), norm.data());
        auto extractor = network.create_extractor();
        extractor.set_blob_allocator(&allocator);
        extractor.set_workspace_allocator(&allocator);
        extractor.set_light_mode(true);
        ncnn::Mat output;
        const auto input_status = extractor.input(model.input_blob.c_str(), input);
        const auto output_status = input_status == 0 ? extractor.extract(model.output_blob.c_str(), output) : 0;
        if (input_status != 0 || output_status != 0)
            return failure(allocator.exhausted() ? image::ErrorCode::limit_exceeded : image::ErrorCode::codec_failure,
                           "The segmentation inference failed (input status " + std::to_string(input_status) +
                           ", output status " + std::to_string(output_status) + ")");
        if (output.empty() || output.w <= 0 || output.h <= 0 || output.c != 1 || output.d != 1 ||
            output.elemsize != sizeof(float) || output.elempack != 1 ||
            std::uint64_t(output.w) * output.h > limits.tensor_bytes / sizeof(float))
            return failure(image::ErrorCode::codec_failure, "The model returned an unsupported mask tensor");
        const auto* values = static_cast<const float*>(output.data);
        const auto output_count = std::size_t(output.w) * output.h;
        float low = std::numeric_limits<float>::infinity(), high = -low;
        for (std::size_t i = 0; i < output_count; ++i) {
            if (!std::isfinite(values[i])) return failure(image::ErrorCode::codec_failure, "The model returned nonfinite values");
            low = std::min(low, values[i]); high = std::max(high, values[i]);
        }
        Mask mask{image.width, image.height, std::vector<std::uint8_t>(count)};
        const auto sample = [&](int x, int y) { return values[std::size_t(y) * std::size_t(output.w) + std::size_t(x)]; };
        for (std::uint32_t y = 0; y < image.height; ++y) {
            const auto fy = std::clamp((double(y) + 0.5) * output.h / image.height - 0.5, 0.0, double(output.h - 1));
            const int y0 = int(fy), y1 = std::min(y0 + 1, output.h - 1);
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const auto fx = std::clamp((double(x) + 0.5) * output.w / image.width - 0.5, 0.0, double(output.w - 1));
                const int x0 = int(fx), x1 = std::min(x0 + 1, output.w - 1);
                const double dx = fx - x0, dy = fy - y0;
                double value = (sample(x0,y0) * (1 - dx) + sample(x1,y0) * dx) * (1 - dy) +
                               (sample(x0,y1) * (1 - dx) + sample(x1,y1) * dx) * dy;
                if (model.output_scaling == NcnnOutputScaling::observed_range)
                    value = high > low ? (value - low) / (high - low) : 0;
                value = std::clamp(value, 0.0, 1.0);
                const unsigned alpha = channels == 4 ? image.pixels[std::size_t(y) * *checked + std::size_t(x) * channels + 3] : 255;
                mask.values[std::size_t(y) * image.width + x] = std::uint8_t(std::lround(value * alpha));
            }
        }
        return mask;
    } catch (const std::bad_alloc&) {
        return failure(image::ErrorCode::limit_exceeded, "Insufficient memory for segmentation");
    } catch (const std::exception&) {
        return failure(image::ErrorCode::codec_failure, "The segmentation model could not be processed");
    }
}
} // namespace

SubjectSegmentationNcnn::SubjectSegmentationNcnn(NcnnMaskModel model) : model_(std::move(model)) {}
Result<Mask> SubjectSegmentationNcnn::execute(image::ImageView input, Limits limits) const {
    return run_model(input, model_, limits);
}
SkySegmentationNcnn::SkySegmentationNcnn(NcnnMaskModel model) : model_(std::move(model)) {}
Result<Mask> SkySegmentationNcnn::execute(image::ImageView input, Limits limits) const {
    return run_model(input, model_, limits);
}
} // namespace ii::visual::vision
