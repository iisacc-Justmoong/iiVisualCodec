#pragma once

#include <iiVisualCodec/VideoCodec.h>
#include <variant>

namespace ii::visual::video {

// Image and video have independent resource budgets; a caller may lower either.
struct MediaProbeLimits final { image::Limits image; video::Limits video; };
using MediaInfo = std::variant<image::Info, DisplayInfo>;

// Identifies a memory-resident still image or video without opening a path or
// URL. The input is borrowed for the call and the result owns its strings.
class MediaImportProbe final {
public:
    // Image inspection is attempted before video inspection. Successful
    // inspection describes headers, not full decode integrity. If both fail,
    // input budget errors take precedence; otherwise the video error is
    // returned. It does not retain or modify input and is safe to call in
    // parallel subject to the linked codec backends' contracts.
    [[nodiscard]] image::Result<MediaInfo> execute(std::span<const std::uint8_t> bytes,
                                                   MediaProbeLimits limits = {}) const;
};

}
