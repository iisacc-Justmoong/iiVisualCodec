#include <iiVisualCodec>
#include <cstdlib>
#include <type_traits>

int main() {
    namespace visual = ii::visual;
    const auto capabilities = visual::image::ImageExportFormatCapabilities{}.execute(visual::image::Format::jpeg);
    if (!capabilities || !capabilities->writable) return EXIT_FAILURE;
    [[maybe_unused]] visual::image::ImageExportOptionValidator validator;
    [[maybe_unused]] visual::image::JpegExportPreset jpeg;
    static_assert(std::is_abstract_v<visual::vision::SubjectSegmentationBackend>);
    static_assert(std::is_abstract_v<visual::vision::SkySegmentationBackend>);
    [[maybe_unused]] visual::vision::FocusAreaMaskEstimator focus;
    [[maybe_unused]] visual::vision::InstanceMaskExtractor masks;
    [[maybe_unused]] visual::vision::TemporalObjectAssociator tracker;
    [[maybe_unused]] visual::vision::AutoReframePathPlanner reframe;
    [[maybe_unused]] visual::spatial::PanoramaProjectionConverter panorama;
    [[maybe_unused]] visual::geometry::CanvasOutlineExtrusion canvas;
    [[maybe_unused]] visual::geometry::VectorPathExtrusion paths;
    [[maybe_unused]] visual::geometry::SelectionMaskExtrusion selection;
#if IIVISUALCODEC_TEST_VIDEO
    [[maybe_unused]] visual::video::MediaImportProbe media;
#endif
#if IIVISUALCODEC_TEST_ASSET3D
    [[maybe_unused]] visual::asset3d::SceneAssetImportPayloadBuilder importer;
    [[maybe_unused]] visual::asset3d::SceneAssetExportPayloadBuilder exporter;
#endif
    return EXIT_SUCCESS;
}
