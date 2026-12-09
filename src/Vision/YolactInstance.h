#pragma once

#include <iiVisualCodec/Vision.h>
#include <cstdint>
#include <span>
#include <stop_token>
#include <vector>

namespace ii::visual::vision {

// Model-owned data is borrowed for one call. Prototypes are channel-major;
// locations, coefficients and class probabilities are prior-major rows.
struct YolactTensorView final {
    std::uint32_t priors = 0, classes = 0, prototype_width = 0, prototype_height = 0, prototype_channels = 0;
    std::span<const float> locations, coefficients, probabilities, prototypes;
};

// Explicit data from the chosen graph. Scale is in network-input pixels.
struct YolactAnchorLevel final { std::uint32_t columns = 0, rows = 0; float scale = 0; };
struct YolactDecodeOptions final {
    std::uint32_t input_width = 0, input_height = 0;
    std::vector<YolactAnchorLevel> levels;
    std::vector<float> aspect_ratios;
    float center_variance = 0, size_variance = 0;
    float score_threshold = 0, iou_threshold = 0, mask_threshold = 0;
    std::size_t max_objects = 0, maximum_comparisons = 0, maximum_mask_work = 0;
    bool square_anchors = false;
};

// Converts a caller-owned model output into detached, per-object masks.
// Each instance retains its own class and pixel coverage; background is not
// inferred as an object. Execution is reentrant and performs no external I/O.
struct YolactInstanceDecoder final {
    // Dimensions, storage, finite values and every budget are checked before
    // returning. A failed call leaves all borrowed tensors and image intact.
    // The image and spans must remain valid until this synchronous call ends.
    [[nodiscard]] Result<std::vector<Object>> execute(image::ImageView, const YolactTensorView&,
        const YolactDecodeOptions&, Limits = {}, std::stop_token = {}) const;
};
} // namespace ii::visual::vision
