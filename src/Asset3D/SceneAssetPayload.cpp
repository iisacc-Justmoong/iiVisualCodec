#include "SceneAssetPayload.h"

namespace ii::visual::asset3d {
Result<geometry::Scene> SceneAssetImportPayloadBuilder::execute(const Bundle& bundle,
    ImportOptions options, geometry::Limits limits) const {
    return decode(bundle, options, limits);
}

Result<Bundle> SceneAssetExportPayloadBuilder::execute(const geometry::Scene& scene, Format format,
    std::string_view main_file, geometry::Limits limits) const {
    return encode(scene, format, main_file, limits);
}
}
