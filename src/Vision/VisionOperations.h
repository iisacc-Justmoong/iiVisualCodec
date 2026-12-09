#pragma once

#include <iiVisualCodec/Vision.h>
#include <variant>

namespace ii::visual::vision {

// A full-frame mask and the identity supplied by the detector's caller.
struct InstanceMask final {
    std::int32_t class_id = -1;
    std::optional<std::uint64_t> track_id;
    Mask mask;
};

// Converts actual object masks to source-frame coordinates. There is no
// hidden inference or fallback from an absent mask to a rectangular box.
class InstanceMaskExtractor final {
public:
    // Inputs must remain valid until return. The result owns each mask. Invalid
    // objects, missing masks, and aggregate output beyond limits are errors.
    // This stateless operation performs no external I/O and is reentrant.
    [[nodiscard]] Result<std::vector<InstanceMask>> execute(std::span<const Object> objects,
        std::uint32_t width, std::uint32_t height, Limits limits = {}) const;
};

// The caller stores both the updated objects and the next unallocated identity.
struct AssociatedObjects final { std::vector<Object> objects; std::uint64_t next_id = 0; };

// Associates one pair of frames; retaining old frames or expired tracks is the
// caller's responsibility. No pointer or external mutable state is retained.
class TemporalObjectAssociator final {
public:
    // Greedy one-to-one class-aware matching, ordered by decreasing IoU, with
    // stable input-order tie breaking. All previous objects require distinct
    // IDs; current objects must not already have an ID. The candidate and
    // tensor budgets bound intermediate work. Errors leave inputs untouched.
    [[nodiscard]] Result<AssociatedObjects> execute(std::span<const Object> previous,
        std::span<const Object> current, std::uint32_t width, std::uint32_t height,
        std::uint64_t next_id, float minimum_iou, Limits limits = {}) const;
};

// A missing target holds the previous center; timestamps are nanoseconds.
struct ReframeSample final { std::int64_t timestamp_ns = 0; std::optional<Box> target; };
struct ReframeOptions final { double aspect_ratio = 1; double max_speed_pixels_per_second = 0; };
struct ReframeKeyframe final { std::int64_t timestamp_ns = 0; Box crop; };

// Plans a fixed-size crop; decoding frames and choosing targets are external.
class AutoReframePathPlanner final {
public:
    // Uses the largest in-frame crop at aspect_ratio. Timestamps must increase;
    // target boxes must be within the frame and speed must be finite and >= 0.
    // The returned keyframes own their data and do not mutate input samples.
    [[nodiscard]] Result<std::vector<ReframeKeyframe>> execute(std::span<const ReframeSample> samples,
        std::uint32_t width, std::uint32_t height, ReframeOptions options, Limits limits = {}) const;
};

using FocusSelection = std::variant<Point, Box, Mask>;
struct FocusOptions final {
    std::uint32_t radius = 1;
    double relative_tolerance = 0.2;
    double absolute_tolerance = 1;
};

// Estimates relative in-focus areas from a selected reference subject. This is
// an image sharpness measure, not a measurement of optical or physical depth.
class FocusAreaMaskEstimator final {
public:
    // The selection is a source-pixel point, box, or full-frame coverage mask.
    // A local mean absolute luminance Laplacian is compared to the selected
    // coverage-weighted mean. Input data is borrowed only during the call;
    // the binary full-frame output is owned. Invalid/empty selections and
    // intermediate memory exceeding tensor_bytes return an error.
    [[nodiscard]] Result<Mask> execute(image::ImageView image, const FocusSelection& selection,
        FocusOptions options, Limits limits = {}) const;
};

// Applications can supply independent inference implementations. The backend
// owns its model/runtime and must return an owned full-frame mask or an error.
class SubjectSegmentationBackend {
public:
    virtual ~SubjectSegmentationBackend() = default;
    [[nodiscard]] virtual Result<Mask> execute(image::ImageView image, Limits limits = {}) const = 0;
};

// Sky semantics are separate from general subject segmentation so a model or
// runtime may be replaced independently. No model is selected implicitly.
class SkySegmentationBackend {
public:
    virtual ~SkySegmentationBackend() = default;
    [[nodiscard]] virtual Result<Mask> execute(image::ImageView image, Limits limits = {}) const = 0;
};

}
