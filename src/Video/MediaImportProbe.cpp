#include "MediaImportProbe.h"

namespace ii::visual::video {
image::Result<MediaInfo> MediaImportProbe::execute(std::span<const std::uint8_t> bytes,
                                                  MediaProbeLimits limits) const {
    auto still = image::inspect(bytes, limits.image);
    if (still) return MediaInfo{*still};
    auto moving = inspect_display(bytes, limits.video);
    if (moving) return MediaInfo{std::move(*moving)};
    if (still.error().code == image::ErrorCode::limit_exceeded) return std::unexpected(still.error());
    return std::unexpected(moving.error());
}
}
