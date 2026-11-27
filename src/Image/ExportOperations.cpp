#include "ExportOperations.h"

namespace ii::visual::image {
namespace {

// One table of encoder behavior serves both reporting and validation. It
// deliberately reports only properties implemented by image::encode.
Result<ExportFormatCapabilities> describe(Format format) {
    switch (format) {
    case Format::png:  return ExportFormatCapabilities{true, true, true, true};
    case Format::jpeg: return ExportFormatCapabilities{true, false, false, true, QualityControl::jpeg_quality, true};
    case Format::bmp:
    case Format::tga:  return ExportFormatCapabilities{true, true, true, false};
    case Format::webp: return ExportFormatCapabilities{true, true, true, true, QualityControl::webp_lossless_effort};
    case Format::tiff: return ExportFormatCapabilities{true, true, true, true};
    case Format::gif:
    case Format::psd:
    case Format::unknown: return ExportFormatCapabilities{};
    }
    return std::unexpected(Error{ErrorCode::invalid_input, "Invalid image format"});
}

Result<EncodeOptions> validate_options(Format format, RequestedExportOptions options) {
    auto support = describe(format);
    if (!support) return std::unexpected(support.error());
    if (!support->writable)
        return std::unexpected(Error{ErrorCode::unsupported_format, "Image format cannot be exported"});
    if (options.quality && (support->quality == QualityControl::none || *options.quality < 1 || *options.quality > 100))
        return std::unexpected(Error{ErrorCode::invalid_input, "Unsupported or invalid quality"});
    if (options.matte_rgb && (!support->matte || *options.matte_rgb > 0xffffffu))
        return std::unexpected(Error{ErrorCode::invalid_input, "Unsupported or invalid RGB matte"});
    EncodeOptions result;
    if (options.quality) result.quality = *options.quality;
    if (options.matte_rgb) result.matte_rgb = *options.matte_rgb;
    return result;
}

}

Result<ExportFormatCapabilities> ImageExportFormatCapabilities::execute(Format format) const {
    return describe(format);
}

Result<EncodeOptions> ImageExportOptionValidator::execute(Format format, RequestedExportOptions options) const {
    return validate_options(format, options);
}

Result<EncodeOptions> JpegExportPreset::execute(int quality, std::uint32_t matte_rgb) const {
    return validate_options(Format::jpeg, {quality, matte_rgb});
}

}
