#include "VisionOperations.h"
#include "Pixel_p.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace ii::visual::vision {
namespace {
auto invalid(const char* message) { return detail::error(image::ErrorCode::invalid_input, message); }
auto exceeded(const char* message) { return detail::error(image::ErrorCode::limit_exceeded, message); }

bool valid_box(Box box, std::uint32_t width, std::uint32_t height) {
    return std::isfinite(box.x) && std::isfinite(box.y) && std::isfinite(box.width) && std::isfinite(box.height) &&
        box.x >= 0 && box.y >= 0 && box.width > 0 && box.height > 0 &&
        double(box.x) + box.width <= width && double(box.y) + box.height <= height;
}
}

Result<std::vector<InstanceMask>> InstanceMaskExtractor::execute(std::span<const Object> objects,
    std::uint32_t width, std::uint32_t height, Limits limits) const try {
    if (!width || !height) return invalid("Empty source frame");
    if (width > limits.image.dimension || height > limits.image.dimension || objects.size() > limits.objects)
        return exceeded("Instance dimensions or count exceed budget");
    const auto pixels = std::uint64_t(width) * height;
    if (pixels > limits.tensor_bytes || (pixels && objects.size() > limits.tensor_bytes / pixels))
        return exceeded("Instance masks exceed aggregate byte budget");
    std::vector<InstanceMask> result;
    result.reserve(objects.size());
    for (const auto& object : objects) {
        auto valid = validate(object, width, height, limits);
        if (!valid) return std::unexpected(valid.error());
        if (!object.mask) return invalid("Instance has no segmentation mask");
        Mask full{width, height, std::vector<std::uint8_t>(std::size_t(pixels), 0)};
        const auto& source = *object.mask;
        const auto x0 = std::uint32_t(std::floor(object.box.x));
        const auto y0 = std::uint32_t(std::floor(object.box.y));
        const auto x1 = std::min(width, std::uint32_t(std::ceil(double(object.box.x) + object.box.width)));
        const auto y1 = std::min(height, std::uint32_t(std::ceil(double(object.box.y) + object.box.height)));
        for (auto y = y0; y < y1; ++y) for (auto x = x0; x < x1; ++x) {
            const double u = (x + 0.5 - object.box.x) / object.box.width;
            const double v = (y + 0.5 - object.box.y) / object.box.height;
            if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
            const auto sx = std::min(source.width - 1, std::uint32_t(u * source.width));
            const auto sy = std::min(source.height - 1, std::uint32_t(v * source.height));
            full.values[std::size_t(y) * width + x] = source.values[std::size_t(sy) * source.width + sx];
        }
        result.push_back({object.class_id, object.track_id, std::move(full)});
    }
    return result;
} catch (const std::bad_alloc&) { return exceeded("Instance mask allocation failed"); }

Result<AssociatedObjects> TemporalObjectAssociator::execute(std::span<const Object> previous,
    std::span<const Object> current, std::uint32_t width, std::uint32_t height,
    std::uint64_t next_id, float minimum_iou, Limits limits) const try {
    if (!width || !height || !std::isfinite(minimum_iou) || minimum_iou < 0 || minimum_iou > 1)
        return invalid("Invalid association dimensions or IoU");
    if (width > limits.image.dimension || height > limits.image.dimension ||
        previous.size() > limits.objects || current.size() > limits.objects)
        return exceeded("Association dimensions or object count exceed budget");
    if (!previous.empty() && current.size() > limits.candidates / previous.size())
        return exceeded("Association comparisons exceed candidate budget");
    std::unordered_set<std::uint64_t> used;
    for (const auto& object : previous) {
        auto valid = validate(object, width, height, limits);
        if (!valid) return std::unexpected(valid.error());
        if (!object.track_id || !used.insert(*object.track_id).second)
            return invalid("Previous track IDs must be present and unique");
    }
    std::size_t copied_bytes = 0;
    auto account = [&](std::size_t bytes) {
        if (bytes > limits.tensor_bytes - copied_bytes) return false;
        copied_bytes += bytes;
        return true;
    };
    for (const auto& object : current) {
        auto valid = validate(object, width, height, limits);
        if (!valid) return std::unexpected(valid.error());
        if (object.track_id) return invalid("Current track IDs must be unassigned");
        if (!account(object.label.size()) ||
            object.keypoints.size() > limits.tensor_bytes / sizeof(Keypoint) ||
            !account(object.keypoints.size() * sizeof(Keypoint)) ||
            (object.mask && !account(object.mask->values.size())))
            return exceeded("Associated object payload exceeds tensor budget");
        for (const auto& keypoint : object.keypoints)
            if (!account(keypoint.name.size())) return exceeded("Associated object payload exceeds tensor budget");
    }
    struct Pair { float score; std::size_t previous, current; };
    std::vector<Pair> pairs;
    for (std::size_t p = 0; p < previous.size(); ++p) for (std::size_t c = 0; c < current.size(); ++c) {
        if (previous[p].class_id != current[c].class_id) continue;
        const auto score = intersection_over_union(previous[p].box, current[c].box);
        if (score <= 0 || score < minimum_iou) continue;
        if (pairs.size() >= limits.candidates || pairs.size() >= limits.tensor_bytes / sizeof(Pair))
            return exceeded("Association candidates exceed budget");
        pairs.push_back({score, p, c});
    }
    std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.score > b.score; });
    AssociatedObjects result{std::vector<Object>(current.begin(), current.end()), next_id};
    std::vector<bool> assigned_previous(previous.size(), false);
    for (const auto& pair : pairs) {
        if (assigned_previous[pair.previous] || result.objects[pair.current].track_id) continue;
        result.objects[pair.current].track_id = previous[pair.previous].track_id;
        assigned_previous[pair.previous] = true;
    }
    for (auto& object : result.objects) if (!object.track_id) {
        while (used.contains(result.next_id)) {
            if (result.next_id == std::numeric_limits<std::uint64_t>::max()) return exceeded("Track IDs exhausted");
            ++result.next_id;
        }
        if (result.next_id == std::numeric_limits<std::uint64_t>::max()) return exceeded("Track IDs exhausted");
        object.track_id = result.next_id;
        used.insert(result.next_id++);
    }
    return result;
} catch (const std::bad_alloc&) { return exceeded("Association allocation failed"); }

Result<std::vector<ReframeKeyframe>> AutoReframePathPlanner::execute(std::span<const ReframeSample> samples,
    std::uint32_t width, std::uint32_t height, ReframeOptions options, Limits limits) const try {
    if (!width || !height || !std::isfinite(options.aspect_ratio) || options.aspect_ratio <= 0 ||
        !std::isfinite(options.max_speed_pixels_per_second) || options.max_speed_pixels_per_second < 0)
        return invalid("Invalid reframe dimensions, aspect ratio or speed");
    if (width > limits.image.dimension || height > limits.image.dimension ||
        samples.size() > limits.candidates || samples.size() > limits.tensor_bytes / sizeof(ReframeKeyframe))
        return exceeded("Reframe path exceeds budget");
    const double crop_width = std::min(double(width), double(height) * options.aspect_ratio);
    const double crop_height = crop_width / options.aspect_ratio;
    if (!std::isfinite(crop_width) || !std::isfinite(crop_height) || crop_width <= 0 || crop_height <= 0)
        return invalid("Reframe crop is not representable");
    double cx = width / 2.0, cy = height / 2.0;
    std::vector<ReframeKeyframe> result;
    result.reserve(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& sample = samples[i];
        if (i && sample.timestamp_ns <= samples[i-1].timestamp_ns) return invalid("Reframe timestamps must increase");
        double target_x = cx, target_y = cy;
        if (sample.target) {
            if (!valid_box(*sample.target, width, height)) return invalid("Invalid reframe target box");
            target_x = sample.target->x + sample.target->width / 2.0;
            target_y = sample.target->y + sample.target->height / 2.0;
        }
        target_x = std::clamp(target_x, crop_width / 2, width - crop_width / 2);
        target_y = std::clamp(target_y, crop_height / 2, height - crop_height / 2);
        if (i) {
            const auto seconds = (static_cast<long double>(sample.timestamp_ns) - samples[i-1].timestamp_ns) / 1e9L;
            const auto distance = std::hypot(target_x - cx, target_y - cy);
            const auto maximum = seconds * options.max_speed_pixels_per_second;
            if (distance > maximum && distance > 0) {
                const double fraction = double(maximum / distance);
                target_x = cx + (target_x - cx) * fraction;
                target_y = cy + (target_y - cy) * fraction;
            }
        }
        cx = target_x; cy = target_y;
        result.push_back({sample.timestamp_ns, {float(cx-crop_width/2), float(cy-crop_height/2), float(crop_width), float(crop_height)}});
    }
    return result;
} catch (const std::bad_alloc&) { return exceeded("Reframe allocation failed"); }

Result<Mask> FocusAreaMaskEstimator::execute(image::ImageView image, const FocusSelection& selection,
    FocusOptions options, Limits limits) const try {
    auto step = detail::stride(image, limits.image);
    if (!step) return std::unexpected(step.error());
    if (!options.radius || !std::isfinite(options.relative_tolerance) || options.relative_tolerance < 0 ||
        !std::isfinite(options.absolute_tolerance) || options.absolute_tolerance < 0)
        return invalid("Invalid focus radius or tolerance");
    const std::size_t width = image.width, height = image.height, pixels = width * height;
    const auto iw = width + 1, ih = height + 1;
    if (iw > std::numeric_limits<std::size_t>::max() / ih || iw * ih > limits.tensor_bytes / sizeof(double) ||
        pixels > limits.tensor_bytes - iw * ih * sizeof(double))
        return exceeded("Focus intermediate exceeds tensor budget");
    std::vector<double> integral(iw * ih, 0);
    const auto channels = image.format == image::PixelFormat::rgb8 ? 3u : 4u;
    auto alpha = [&](std::size_t x, std::size_t y) { return channels == 3 ? 255 : image.pixels[y * *step + x * channels + 3]; };
    auto luminance = [&](std::size_t x, std::size_t y) {
        const auto* p = image.pixels.data() + y * *step + x * channels;
        return 0.2126*p[0] + 0.7152*p[1] + 0.0722*p[2];
    };
    for (std::size_t y = 0; y < height; ++y) {
        double row = 0;
        for (std::size_t x = 0; x < width; ++x) {
            const auto left = x ? x-1 : x, right = std::min(x+1, width-1);
            const auto top = y ? y-1 : y, bottom = std::min(y+1, height-1);
            row += std::abs(4*luminance(x,y)-luminance(left,y)-luminance(right,y)-luminance(x,top)-luminance(x,bottom));
            integral[(y+1)*iw+x+1] = integral[y*iw+x+1] + row;
        }
    }
    auto sharpness = [&](std::size_t x, std::size_t y) {
        const auto r = std::size_t(options.radius);
        const auto x0 = x > r ? x-r : 0, y0 = y > r ? y-r : 0;
        const auto x1 = x + std::min(r, width-1-x) + 1, y1 = y + std::min(r, height-1-y) + 1;
        return (integral[y1*iw+x1] - integral[y0*iw+x1] - integral[y1*iw+x0] + integral[y0*iw+x0]) / double((x1-x0)*(y1-y0));
    };
    const auto* point = std::get_if<Point>(&selection);
    const auto* box = std::get_if<Box>(&selection);
    const auto* mask = std::get_if<Mask>(&selection);
    if (point && (!std::isfinite(point->x) || !std::isfinite(point->y) || point->x < 0 || point->y < 0 || point->x >= width || point->y >= height))
        return invalid("Invalid focus point");
    if (box && !valid_box(*box, image.width, image.height)) return invalid("Invalid focus box");
    if (mask) {
        auto valid = validate(*mask, limits);
        if (!valid) return std::unexpected(valid.error());
        if (mask->width != width || mask->height != height) return invalid("Focus mask must cover the frame");
    }
    double weighted_sum = 0, weight_sum = 0;
    for (std::size_t y = 0; y < height; ++y) for (std::size_t x = 0; x < width; ++x) {
        if (!alpha(x,y)) continue;
        unsigned weight = 0;
        if (point) weight = (x == std::size_t(point->x) && y == std::size_t(point->y)) ? 255 : 0;
        else if (box) weight = x+0.5 >= box->x && x+0.5 < box->x+box->width && y+0.5 >= box->y && y+0.5 < box->y+box->height ? 255 : 0;
        else if (mask) weight = mask->values[y*width+x];
        weighted_sum += weight * sharpness(x,y); weight_sum += weight;
    }
    if (!weight_sum) return invalid("Focus reference selection is empty or transparent");
    const double reference = weighted_sum / weight_sum;
    const double tolerance = options.absolute_tolerance + reference * options.relative_tolerance;
    if (!std::isfinite(tolerance)) return invalid("Focus tolerance exceeds finite range");
    Mask output{image.width, image.height, std::vector<std::uint8_t>(pixels)};
    for (std::size_t y = 0; y < height; ++y) for (std::size_t x = 0; x < width; ++x)
        output.values[y*width+x] = alpha(x,y) && std::abs(sharpness(x,y)-reference) <= tolerance ? 255 : 0;
    return output;
} catch (const std::bad_alloc&) { return exceeded("Focus mask allocation failed"); }

}
