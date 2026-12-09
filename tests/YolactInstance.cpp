#include "../src/Vision/YolactInstance.h"
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <stop_token>
#include <vector>

using namespace ii::visual;
using namespace ii::visual::vision;
namespace {
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
}
int main() try {
    std::vector<std::uint8_t> rgba(4 * 2 * 4, 255); rgba[3] = 0;
    const image::ImageView image{4, 2, image::PixelFormat::rgba8, 0, rgba};
    std::vector<float> locations(8, 0), coefficients{8, -8};
    std::vector<float> scores{.01F, .90F, .05F, .01F, .10F, .91F};
    std::vector<float> prototypes{1, -1};
    const YolactTensorView tensors{2, 3, 2, 1, 1, locations, coefficients, scores, prototypes};
    YolactDecodeOptions options;
    options.input_width = options.input_height = 4; options.levels = {{2, 1, 2}}; options.aspect_ratios = {1};
    options.center_variance = .1F; options.size_variance = .2F;
    options.score_threshold = .25F; options.iou_threshold = .5F; options.mask_threshold = .5F;
    options.max_objects = 8; options.maximum_comparisons = 100; options.maximum_mask_work = 1000; options.square_anchors = true;
    auto objects = YolactInstanceDecoder{}.execute(image, tensors, options);
    require(objects && objects->size() == 2, "Two separately detected objects were not returned");
    require((*objects)[0].class_id == 1 && (*objects)[1].class_id == 0 &&
            (*objects)[0].mask && (*objects)[1].mask && (*objects)[0].box.x >= 2 && (*objects)[1].box.x == 0,
            "Scores, identities or object bounds were lost");
    const auto& right = *(*objects)[0].mask; const auto& left = *(*objects)[1].mask;
    require(right.width == 2 && right.height == 2 && left.width == 2 && left.height == 2 &&
            right.values.size() == 4 && left.values.size() == 4 && right.values[0] > 0 &&
            left.values[0] == 0 && left.values[1] > 0,
            "The actual per-object coverage or source alpha was lost");
    auto repeated = YolactInstanceDecoder{}.execute(image, tensors, options);
    require(repeated && repeated->size() == 2 && (*repeated)[0].mask->values == right.values &&
            (*repeated)[1].mask->values == left.values, "Instance decoding was not deterministic");
    auto invalid = tensors; invalid.locations = std::span<const float>(locations.data(), 7);
    require(!YolactInstanceDecoder{}.execute(image, invalid, options), "An incomplete tensor was accepted");
    auto unrepresentable = tensors;
    unrepresentable.classes = std::uint32_t(std::numeric_limits<std::int32_t>::max()) + 2U;
    auto permissive = Limits{}; permissive.classes = std::numeric_limits<std::uint32_t>::max();
    const auto oversized_class = YolactInstanceDecoder{}.execute(image, unrepresentable, options, permissive);
    require(!oversized_class && oversized_class.error().code == image::ErrorCode::limit_exceeded,
            "An unrepresentable instance class count was not rejected by its limit");
    coefficients[0] = std::numeric_limits<float>::quiet_NaN();
    require(!YolactInstanceDecoder{}.execute(image, tensors, options), "A nonfinite coefficient was accepted");
    coefficients[0] = 8;
    auto limited = Limits{}; limited.tensor_bytes = 1;
    require(!YolactInstanceDecoder{}.execute(image, tensors, options, limited), "The mask memory limit was ignored");
    auto work_limited = options; work_limited.maximum_mask_work = 1;
    require(!YolactInstanceDecoder{}.execute(image, tensors, work_limited), "The mask work limit was ignored");
    std::stop_source stop; stop.request_stop();
    const auto cancelled = YolactInstanceDecoder{}.execute(image, tensors, options, {}, stop.get_token());
    require(!cancelled && cancelled.error().code == image::ErrorCode::cancelled,
            "A cancelled instance request returned a result");
    auto overlapping = options; overlapping.levels = {{1, 1, 4}, {1, 1, 4}};
    auto distinct = YolactInstanceDecoder{}.execute(image, tensors, overlapping);
    require(distinct && distinct->size() == 2, "Different classes incorrectly suppressed overlapping objects");
    scores[1] = .9F; scores[2] = .05F; scores[4] = .8F; scores[5] = .05F;
    auto duplicate = YolactInstanceDecoder{}.execute(image, tensors, overlapping);
    require(duplicate && duplicate->size() == 1 && (*duplicate)[0].confidence == .9F,
            "Same-class duplicate suppression was not deterministic");
    scores[0] = scores[3] = .99F;
    scores[1] = scores[2] = scores[4] = scores[5] = .01F;
    auto none = YolactInstanceDecoder{}.execute(image, tensors, options);
    require(none && none->empty(), "No detections should return an empty success result");
    std::cout << "YOLACT_INSTANCE_DECODER_OK\n"; return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
