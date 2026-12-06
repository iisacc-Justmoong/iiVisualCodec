#pragma once

#include "YolactInstance.h"
#include <array>
#include <filesystem>
#include <stop_token>
#include <string>

namespace ii::visual::vision {

// All graph identities, model paths and preprocessing data are caller-owned
// values. No model registry, display or network authority is acquired.
struct YolactNcnnModel final {
    std::filesystem::path parameters, weights;
    std::string input_blob, prototype_blob, location_blob, coefficients_blob, probabilities_blob;
    YolactDecodeOptions decoder;
    std::array<float, 3> mean{}, standard_deviation{1, 1, 1};
    std::array<std::uint8_t, 3> transparent_background{};
    unsigned threads = 1;
};

// Owns only its immutable descriptor; each execution creates an independent
// CPU inference context. The caller controls scheduling, model-file lifetime,
// resource limits and cancellation; no document or global state is retained.
class YolactInstanceNcnn final {
public:
    explicit YolactInstanceNcnn(YolactNcnnModel);
    // The borrowed source remains immutable until return. Invalid descriptors,
    // inaccessible files, malformed tensors, cancellation and resource limits
    // produce explicit errors with no partially published objects.
    [[nodiscard]] Result<std::vector<Object>> execute(image::ImageView, Limits = {}, std::stop_token = {}) const;
private:
    YolactNcnnModel model_;
};
} // namespace ii::visual::vision
