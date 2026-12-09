#pragma once

#include <iiVisualCodec/Asset3D.h>

namespace ii::visual::asset3d {

// Converts a caller-owned virtual file bundle into an owned static scene.
// Parser I/O is confined to the provided bundle, including all sidecars.
class SceneAssetImportPayloadBuilder final {
public:
    // Source units/up-axis and budgets are explicit; decode errors propagate.
    // References are borrowed only during execution, inputs are not mutated,
    // and no host path or ambient resource is accessed by this adapter.
    [[nodiscard]] Result<geometry::Scene> execute(const Bundle& bundle,
        ImportOptions options = {}, geometry::Limits limits = {}) const;
};

// Converts an owned scene to a virtual file bundle for external publication.
class SceneAssetExportPayloadBuilder final {
public:
    // All required sidecars are returned with the main file. This does not
    // write files. Format restrictions, normalization and errors are the same
    // as asset3d::encode. Inputs are borrowed only until return.
    [[nodiscard]] Result<Bundle> execute(const geometry::Scene& scene, Format format,
        std::string_view main_file, geometry::Limits limits = {}) const;
};

}
