#pragma once

#include <iiVisualCodec/ImageCodec.h>
#include <optional>

namespace ii::visual::image {

// The quality control has different meanings for the two codecs. WebP is
// always lossless in this module: its value controls compression effort.
enum class QualityControl { none, jpeg_quality, webp_lossless_effort };

// Owned, immutable-by-convention description of the encoder selected by the
// caller. A false capability says nothing about the corresponding decoder.
struct ExportFormatCapabilities final {
    bool writable = false;
    bool preserves_alpha = false;
    bool lossless = false;
    bool icc_profile = false;
    QualityControl quality = QualityControl::none;
    bool matte = false;
};

// Explicitly supplied options are distinguishable from encoder defaults, so a
// setting unsupported by a particular format is never silently discarded.
struct RequestedExportOptions final {
    std::optional<int> quality;
    std::optional<std::uint32_t> matte_rgb;
};

// Reports the capabilities of the built-in memory encoder. It neither probes
// files nor accesses global state; concurrent calls are independent.
class ImageExportFormatCapabilities final {
public:
    // Known but non-writable formats return writable=false; an invalid enum
    // value returns invalid_input. The returned description owns no resources.
    [[nodiscard]] Result<ExportFormatCapabilities> execute(Format format) const;
};

// Validates a caller's settings and converts them to the existing encoder's
// value type. It never encodes an image or changes the caller's data.
class ImageExportOptionValidator final {
public:
    // Rejects unsupported formats, unused explicit options, invalid quality,
    // and non-RGB matte values. Missing options use EncodeOptions defaults.
    // This stateless operation is safe to call concurrently.
    [[nodiscard]] Result<EncodeOptions> execute(Format format,
                                                RequestedExportOptions options = {}) const;
};

// Produces an explicit JPEG preset usable by image::encode. The caller owns
// the returned value and chooses the image and publication destination.
class JpegExportPreset final {
public:
    // The default is the existing JPEG encoder's quality and matte. Invalid
    // quality or a matte outside 24-bit RGB returns invalid_input.
    // No external state is accessed, and concurrent calls are independent.
    [[nodiscard]] Result<EncodeOptions> execute(int quality = EncodeOptions{}.quality,
                                                std::uint32_t matte_rgb = EncodeOptions{}.matte_rgb) const;
};

}
