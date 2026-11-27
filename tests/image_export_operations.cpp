#include <iiVisualCodec/ExportOperations.h>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace ii::visual::image;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)

int main() {
    ImageExportFormatCapabilities capabilities;
    for (auto format : {Format::png, Format::bmp, Format::tga, Format::webp, Format::tiff}) {
        const auto value = capabilities.execute(format);
        CHECK(value && value->writable && value->preserves_alpha && value->lossless);
    }
    auto jpeg = capabilities.execute(Format::jpeg);
    CHECK(jpeg && jpeg->writable && !jpeg->preserves_alpha && !jpeg->lossless);
    CHECK(jpeg->icc_profile && jpeg->quality == QualityControl::jpeg_quality && jpeg->matte);
    auto webp = capabilities.execute(Format::webp);
    CHECK(webp && webp->quality == QualityControl::webp_lossless_effort && webp->icc_profile && !webp->matte);
    CHECK(!capabilities.execute(Format::bmp)->icc_profile);
    for (auto format : {Format::gif, Format::psd, Format::unknown}) {
        const auto value = capabilities.execute(format);
        CHECK(value && !value->writable);
    }
    CHECK(!capabilities.execute(static_cast<Format>(-1)));

    ImageExportOptionValidator validator;
    auto defaults = validator.execute(Format::jpeg, {});
    CHECK(defaults && defaults->quality == 90 && defaults->matte_rgb == 0xffffff);
    auto chosen = validator.execute(Format::jpeg, {75, 0xff0000});
    CHECK(chosen && chosen->quality == 75 && chosen->matte_rgb == 0xff0000);
    CHECK(validator.execute(Format::webp, {1, {}}));
    CHECK(validator.execute(Format::webp, {100, {}}));
    CHECK(!validator.execute(Format::jpeg, {0, {}}));
    CHECK(!validator.execute(Format::jpeg, {101, {}}));
    CHECK(!validator.execute(Format::jpeg, {{}, 0x1000000}));
    CHECK(!validator.execute(Format::png, {90, {}}));
    CHECK(!validator.execute(Format::webp, {{}, 0xffffff}));
    CHECK(!validator.execute(Format::gif, {}));
    CHECK(!validator.execute(static_cast<Format>(-1), {}));

    JpegExportPreset preset;
    auto standard = preset.execute();
    CHECK(standard && standard->quality == defaults->quality && standard->matte_rgb == defaults->matte_rgb);
    CHECK(!preset.execute(101, 0));
    CHECK(!preset.execute(90, 0x1000000));
    auto custom = preset.execute(95, 0xff0000);
    CHECK(custom);
    std::vector<std::uint8_t> transparent(8 * 8 * 4, 0);
    auto encoded = encode({8, 8, PixelFormat::rgba8, 0, transparent}, Format::jpeg, *custom);
    CHECK(encoded);
    auto decoded = decode(*encoded);
    CHECK(decoded && decoded->rgba[0] >= 250 && decoded->rgba[1] <= 5 && decoded->rgba[2] <= 5);
    std::cout << "image export contracts passed\n";
}
