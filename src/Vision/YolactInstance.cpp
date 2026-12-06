#include "YolactInstance.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace ii::visual::vision {
namespace {
[[nodiscard]] std::unexpected<image::Error> failure(image::ErrorCode code, const char* message) {
    return std::unexpected(image::Error{code, message});
}
[[nodiscard]] bool finite_range(float value, float minimum, float maximum) noexcept {
    return std::isfinite(value) && value >= minimum && value <= maximum;
}
[[nodiscard]] bool add_bytes(std::size_t& used, std::size_t count, std::size_t unit, std::size_t limit) noexcept {
    if (unit && count > (limit - used) / unit) return false;
    used += count * unit; return true;
}
struct Candidate final {
    Box box;
    std::size_t prior = 0;
    std::int32_t class_id = -1;
    float score = 0;
};
[[nodiscard]] double iou(const Box& a, const Box& b) noexcept {
    const double w = std::max(0.0, std::min(double(a.x + a.width), double(b.x + b.width)) - std::max(double(a.x), double(b.x)));
    const double h = std::max(0.0, std::min(double(a.y + a.height), double(b.y + b.height)) - std::max(double(a.y), double(b.y)));
    const double intersection = w * h, total = double(a.width) * a.height + double(b.width) * b.height - intersection;
    return total > 0 ? intersection / total : 0;
}
} // namespace

Result<std::vector<Object>> YolactInstanceDecoder::execute(
    image::ImageView source, const YolactTensorView& tensors, const YolactDecodeOptions& options, Limits limits, std::stop_token stop) const try {
    if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance decoding was cancelled");
    if (!source.width || !source.height || (source.format != image::PixelFormat::rgb8 && source.format != image::PixelFormat::rgba8) ||
        !options.input_width || !options.input_height || options.levels.empty() || options.aspect_ratios.empty() ||
        !tensors.priors || tensors.classes < 2 || !tensors.prototype_width || !tensors.prototype_height || !tensors.prototype_channels ||
        !finite_range(options.center_variance, std::numeric_limits<float>::min(), std::numeric_limits<float>::max()) ||
        !finite_range(options.size_variance, std::numeric_limits<float>::min(), std::numeric_limits<float>::max()) ||
        !finite_range(options.score_threshold, 0, 1) || !finite_range(options.iou_threshold, 0, 1) ||
        !finite_range(options.mask_threshold, 0, 1) || !options.max_objects || !options.maximum_comparisons || !options.maximum_mask_work)
        return failure(image::ErrorCode::invalid_input, "Invalid instance image, tensors or decoder options");
    if (source.width > limits.image.dimension || source.height > limits.image.dimension ||
        options.input_width > limits.image.dimension || options.input_height > limits.image.dimension ||
        tensors.prototype_width > limits.image.dimension || tensors.prototype_height > limits.image.dimension ||
        tensors.classes > limits.classes || std::uint64_t(tensors.classes) > std::uint64_t(std::numeric_limits<std::int32_t>::max()) + 1 ||
        options.max_objects > limits.objects)
        return failure(image::ErrorCode::limit_exceeded, "Instance dimensions or counts exceed limits");
    const std::size_t channels = source.format == image::PixelFormat::rgba8 ? 4 : 3;
    const auto pixels = std::uint64_t(source.width) * source.height;
    if (pixels > limits.image.pixel_bytes / channels)
        return failure(image::ErrorCode::limit_exceeded, "Instance image exceeds the pixel limit");
    const std::size_t row = std::size_t(source.width) * channels, stride = source.row_stride ? source.row_stride : row;
    if (stride < row || source.pixels.size() < row ||
        (source.height > 1 && stride > (source.pixels.size() - row) / (source.height - 1)))
        return failure(image::ErrorCode::invalid_input, "Instance image storage is incomplete");
    for (const auto ratio : options.aspect_ratios)
        if (!std::isfinite(ratio) || ratio <= 0) return failure(image::ErrorCode::invalid_input, "Invalid anchor ratio");
    std::uint64_t anchor_count = 0;
    for (const auto& level : options.levels) {
        if (!level.columns || !level.rows || !std::isfinite(level.scale) || level.scale <= 0)
            return failure(image::ErrorCode::invalid_input, "Invalid anchor level");
        const auto cells = std::uint64_t(level.columns) * level.rows;
        if (options.aspect_ratios.size() > (std::numeric_limits<std::uint64_t>::max() - anchor_count) / cells)
            return failure(image::ErrorCode::limit_exceeded, "Anchor count overflows");
        anchor_count += cells * options.aspect_ratios.size();
    }
    const auto proto_pixels = std::uint64_t(tensors.prototype_width) * tensors.prototype_height;
    if (anchor_count != tensors.priors || std::uint64_t(tensors.priors) * 4 != tensors.locations.size() ||
        std::uint64_t(tensors.priors) * tensors.classes != tensors.probabilities.size() ||
        std::uint64_t(tensors.priors) * tensors.prototype_channels != tensors.coefficients.size() ||
        proto_pixels > std::numeric_limits<std::uint64_t>::max() / tensors.prototype_channels ||
        proto_pixels * tensors.prototype_channels != tensors.prototypes.size())
        return failure(image::ErrorCode::invalid_input, "Instance tensor shapes do not match the anchors");
    std::size_t used = 0;
    for (const auto count : {tensors.locations.size(), tensors.probabilities.size(), tensors.coefficients.size(), tensors.prototypes.size()})
        if (!add_bytes(used, count, sizeof(float), limits.tensor_bytes))
            return failure(image::ErrorCode::limit_exceeded, "Instance tensors exceed the byte limit");
    const auto finite = [](float value) { return std::isfinite(value); };
    if (!std::ranges::all_of(tensors.locations, finite) || !std::ranges::all_of(tensors.coefficients, finite) ||
        !std::ranges::all_of(tensors.prototypes, finite) ||
        !std::ranges::all_of(tensors.probabilities, [](float value) { return finite_range(value, 0, 1); }))
        return failure(image::ErrorCode::invalid_input, "Instance tensors contain invalid values");
    if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance decoding was cancelled");
    const auto candidate_capacity = std::min<std::size_t>(tensors.priors, limits.candidates);
    if (!add_bytes(used, candidate_capacity, sizeof(Candidate), limits.tensor_bytes))
        return failure(image::ErrorCode::limit_exceeded, "Instance candidates exceed the byte limit");
    std::vector<Candidate> candidates; candidates.reserve(candidate_capacity);
    std::size_t index = 0;
    for (const auto& level : options.levels) for (std::uint32_t y = 0; y < level.rows; ++y)
        for (std::uint32_t x = 0; x < level.columns; ++x) for (const auto ratio : options.aspect_ratios) {
            if ((index & 255U) == 0 && stop.stop_requested())
                return failure(image::ErrorCode::cancelled, "Instance decoding was cancelled");
            const auto score_offset = index * tensors.classes;
            std::uint32_t best_class = 0; float best_score = 0;
            for (std::uint32_t c = 1; c < tensors.classes; ++c) if (tensors.probabilities[score_offset + c] > best_score) {
                best_class = c; best_score = tensors.probabilities[score_offset + c];
            }
            if (best_class && best_score > options.score_threshold) {
                if (candidates.size() == candidate_capacity)
                    return failure(image::ErrorCode::limit_exceeded, "Too many instance candidates");
                const auto root = std::sqrt(double(ratio));
                const auto anchor_width = double(level.scale) * root / options.input_width;
                const auto anchor_height = options.square_anchors ? anchor_width : double(level.scale) / root / options.input_height;
                const auto loc = index * 4;
                const double cx = (double(x) + .5) / level.columns + options.center_variance * tensors.locations[loc] * anchor_width;
                const double cy = (double(y) + .5) / level.rows + options.center_variance * tensors.locations[loc + 1] * anchor_height;
                const double width = anchor_width * std::exp(double(options.size_variance) * tensors.locations[loc + 2]);
                const double height = anchor_height * std::exp(double(options.size_variance) * tensors.locations[loc + 3]);
                if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(width) || !std::isfinite(height))
                    return failure(image::ErrorCode::invalid_input, "Instance bounds are not finite");
                const double x0 = std::clamp((cx - width / 2) * source.width, 0.0, double(source.width));
                const double y0 = std::clamp((cy - height / 2) * source.height, 0.0, double(source.height));
                const double x1 = std::clamp((cx + width / 2) * source.width, 0.0, double(source.width));
                const double y1 = std::clamp((cy + height / 2) * source.height, 0.0, double(source.height));
                if (x1 > x0 && y1 > y0) candidates.push_back({Box{float(x0), float(y0), float(x1-x0), float(y1-y0)},
                    index, static_cast<std::int32_t>(best_class - 1), best_score});
            }
            ++index;
        }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.score != b.score ? a.score > b.score : a.prior < b.prior;
    });
    const auto output_capacity = std::min(options.max_objects, candidates.size());
    if (!add_bytes(used, output_capacity, sizeof(Object) + sizeof(Candidate), limits.tensor_bytes))
        return failure(image::ErrorCode::limit_exceeded, "Instance output exceeds the byte limit");
    std::vector<Object> result; result.reserve(output_capacity);
    std::vector<Candidate> kept; kept.reserve(output_capacity);
    std::size_t comparisons = 0, work = 0;
    const auto prototype_plane = std::size_t(proto_pixels);
    for (const auto& candidate : candidates) {
        if (stop.stop_requested()) return failure(image::ErrorCode::cancelled, "Instance decoding was cancelled");
        if (result.size() == options.max_objects) break;
        bool duplicate = false;
        for (const auto& previous : kept) if (previous.class_id == candidate.class_id) {
            if (++comparisons > options.maximum_comparisons)
                return failure(image::ErrorCode::limit_exceeded, "Instance suppression exceeds the comparison limit");
            if (iou(previous.box, candidate.box) > options.iou_threshold) { duplicate = true; break; }
        }
        if (duplicate) continue;
        const auto x0 = std::uint32_t(std::floor(candidate.box.x)), y0 = std::uint32_t(std::floor(candidate.box.y));
        const auto x1 = std::min(source.width, std::uint32_t(std::ceil(double(candidate.box.x) + candidate.box.width)));
        const auto y1 = std::min(source.height, std::uint32_t(std::ceil(double(candidate.box.y) + candidate.box.height)));
        const auto mask_width = x1 - x0, mask_height = y1 - y0;
        const auto count = std::size_t(mask_width) * mask_height;
        if (count > (options.maximum_mask_work - work) / tensors.prototype_channels)
            return failure(image::ErrorCode::limit_exceeded, "Instance masks exceed the work limit");
        work += count * tensors.prototype_channels;
        if (!add_bytes(used, count, 1, limits.tensor_bytes))
            return failure(image::ErrorCode::limit_exceeded, "Instance masks exceed the byte limit");
        Mask mask{mask_width, mask_height, std::vector<std::uint8_t>(count)};
        bool visible = false;
        for (std::uint32_t y = y0; y < y1; ++y) for (std::uint32_t x = x0; x < x1; ++x) {
            if (x == x0 && stop.stop_requested())
                return failure(image::ErrorCode::cancelled, "Instance decoding was cancelled");
            const auto fx = std::clamp((double(x) + .5) * tensors.prototype_width / source.width - .5, 0.0, double(tensors.prototype_width - 1));
            const auto fy = std::clamp((double(y) + .5) * tensors.prototype_height / source.height - .5, 0.0, double(tensors.prototype_height - 1));
            const auto px0 = std::uint32_t(fx), py0 = std::uint32_t(fy);
            const auto px1 = std::min(px0 + 1, tensors.prototype_width - 1), py1 = std::min(py0 + 1, tensors.prototype_height - 1);
            const double dx = fx - px0, dy = fy - py0;
            double logit = 0;
            for (std::uint32_t c = 0; c < tensors.prototype_channels; ++c) {
                const auto offset = std::size_t(c) * prototype_plane;
                const auto sample = [&](std::uint32_t px, std::uint32_t py) { return tensors.prototypes[offset + std::size_t(py) * tensors.prototype_width + px]; };
                const auto top = sample(px0, py0) * (1-dx) + sample(px1, py0) * dx;
                const auto bottom = sample(px0, py1) * (1-dx) + sample(px1, py1) * dx;
                logit += tensors.coefficients[candidate.prior * tensors.prototype_channels + c] * (top * (1-dy) + bottom * dy);
            }
            if (!std::isfinite(logit)) return failure(image::ErrorCode::invalid_input, "Instance mask calculation is not finite");
            const double probability = logit >= 0 ? 1 / (1 + std::exp(-logit)) : std::exp(logit) / (1 + std::exp(logit));
            const unsigned alpha = channels == 4 ? source.pixels[std::size_t(y) * stride + std::size_t(x) * channels + 3] : 255;
            const auto value = probability > options.mask_threshold ? std::uint8_t(std::lround(probability * alpha)) : std::uint8_t{0};
            mask.values[std::size_t(y-y0) * mask_width + x-x0] = value; visible |= value != 0;
        }
        if (!visible) { used -= count; continue; }
        Object object; object.class_id = candidate.class_id; object.confidence = candidate.score;
        object.box = {float(x0), float(y0), float(mask_width), float(mask_height)}; object.mask = std::move(mask);
        kept.push_back(candidate); result.push_back(std::move(object));
    }
    return result;
} catch (const std::bad_alloc&) {
    return failure(image::ErrorCode::limit_exceeded, "Insufficient memory for instance decoding");
} catch (const std::length_error&) {
    return failure(image::ErrorCode::limit_exceeded, "Instance allocation exceeds representable size");
} catch (const std::exception&) {
    return failure(image::ErrorCode::codec_failure, "Instance decoding failed");
}
} // namespace ii::visual::vision
