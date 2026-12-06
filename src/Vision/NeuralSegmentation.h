#pragma once

#include <iiVisualCodec/VisionOperations.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace ii::visual::vision {

// Each model supplies its own training-time input and output conventions.
// The caller controls these values; the library never selects a model or
// accesses a model registry implicitly.
enum class NcnnInputScaling { byte_range, maximum_channel };
enum class NcnnOutputScaling { unit_interval, observed_range };

// Immutable descriptor for a trusted ncnn graph and its weights. Both paths
// are absolute and remain caller-owned; each execution opens them read-only.
// A descriptor contains data only and may be shared across threads if its
// owner does not mutate it. The backend does not retain file handles.
struct NcnnMaskModel final {
    std::filesystem::path parameters, weights;
    std::string input_blob, output_blob;
    std::uint32_t input_width = 0, input_height = 0;
    std::array<float, 3> mean{}, standard_deviation{1, 1, 1};
    NcnnInputScaling input_scaling = NcnnInputScaling::byte_range;
    NcnnOutputScaling output_scaling = NcnnOutputScaling::unit_interval;
    unsigned threads = 1;
    std::array<std::uint8_t, 3> transparent_background{};
};

// The subject backend owns only its detached model descriptor. Each call
// creates an independent CPU context; the caller owns the source image, model
// files and scheduling. Inference does not access a display, network, clipboard
// or shared mutable document. A validated, owned source-size mask is returned.
class SubjectSegmentationNcnn final : public SubjectSegmentationBackend {
public:
    explicit SubjectSegmentationNcnn(NcnnMaskModel model);
    // Invalid inputs, inaccessible/oversized files, unsupported output, memory
    // limits and inference failures return an error without changing inputs.
    [[nodiscard]] Result<Mask> execute(image::ImageView, Limits = {}) const override;
private:
    NcnnMaskModel model_;
};

// Sky semantics are independent of subject detection, even when the two
// explicitly supplied models happen to use the same execution engine.
class SkySegmentationNcnn final : public SkySegmentationBackend {
public:
    explicit SkySegmentationNcnn(NcnnMaskModel model);
    // The lifetime, synchronization, ownership and failure contracts match
    // the subject backend; no inference context is retained between calls.
    [[nodiscard]] Result<Mask> execute(image::ImageView, Limits = {}) const override;
private:
    NcnnMaskModel model_;
};
} // namespace ii::visual::vision
