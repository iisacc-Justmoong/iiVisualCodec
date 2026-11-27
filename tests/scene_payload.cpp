#include <iiVisualCodec/SceneAssetPayload.h>
#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace ii::visual;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (false)

int main() {
    geometry::Scene scene;
    scene.meshes = {{"triangle", {{0,0,0},{1,0,0},{0,1,0}}, {}, {}, {0,1,2}}};
    scene.nodes = {{"root", {}, {}, {0}}};
    asset3d::SceneAssetExportPayloadBuilder exporter;
    auto bundle = exporter.execute(scene, asset3d::Format::gltf, "scene.gltf");
    CHECK(bundle && bundle->files.size() > 1);
    asset3d::SceneAssetImportPayloadBuilder importer;
    auto imported = importer.execute(*bundle);
    CHECK(imported && imported->meshes.size() == 1);
    auto bounds = geometry::bounds(*imported);
    CHECK(bounds && std::abs(bounds->maximum[0] - 1.0) < 1e-5);
    auto broken = *bundle;
    broken.files.clear();
    CHECK(!importer.execute(broken));
    CHECK(!exporter.execute(scene, asset3d::Format::glb, "../escape.glb"));
    geometry::Limits limits;
    limits.output_bytes = 1;
    CHECK(!exporter.execute(scene, asset3d::Format::glb, "scene.glb", limits));
    std::cout << "scene asset payload round trip passed\n";
}
