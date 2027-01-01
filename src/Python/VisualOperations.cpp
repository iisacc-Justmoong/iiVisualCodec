#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#if IIVISUALCODEC_PYTHON_NCNN
#include <pybind11/stl/filesystem.h>
#include <iiVisualCodec/NeuralSegmentation.h>
#include <iiVisualCodec/YolactNcnn.h>
#endif
#include "Pixel_p.h"
#include <algorithm>
#include <cstring>
#include <optional>
#include <iiVisualCodec/ExportOperations.h>
#include <iiVisualCodec/VisionOperations.h>
#include <iiVisualCodec/YolactInstance.h>
#include <iiVisualCodec/PanoramaProjectionConverter.h>
#include <iiVisualCodec/ReliefExtrusion.h>
#include <iiVisualCodec/MeshPrimitives.h>
#include <iiVisualCodec/SolidExtrusion.h>
#include <iiVisualCodec/SolidBoolean.h>
#if IIVISUALCODEC_PYTHON_VIDEO
#include <iiVisualCodec/MediaImportProbe.h>
#endif
#if IIVISUALCODEC_PYTHON_ASSET3D
#include <iiVisualCodec/SceneAssetPayload.h>
#endif

namespace py = pybind11;
namespace v = ii::visual;
namespace {

// Python owns its tensor vectors. The synchronous decoder borrows them only
// while the Python lock is held and returns independently owned masks.
struct PythonYolactTensors final {
    std::uint32_t priors = 0, classes = 0, prototype_width = 0, prototype_height = 0, prototype_channels = 0;
    std::vector<float> locations, coefficients, probabilities, prototypes;
};

// Convert native failures at the language boundary without hiding the native
// diagnostic. The native result owns all data returned by these adapters.
template<class T> T take(v::image::Result<T> result) {
    if (!result) throw py::value_error(result.error().message);
    return std::move(*result);
}
#if IIVISUALCODEC_PYTHON_NCNN
// Copy only bounded pixel data before releasing Python's lock. The Python
// caller may mutate its Image concurrently, while native inference observes
// an independent immutable snapshot and owns its returned mask.
template<class Backend>
v::vision::Mask python_segmentation(const Backend& backend, const v::image::Image& image,
                                   std::size_t model_bytes, std::size_t tensor_bytes,
                                   std::size_t pixel_bytes, std::uint32_t dimension) {
    v::vision::Limits limits;
    limits.model_bytes = model_bytes; limits.tensor_bytes = tensor_bytes;
    limits.image.pixel_bytes = pixel_bytes; limits.image.dimension = dimension;
    if (image.rgba.size() > pixel_bytes) throw py::value_error("The source image exceeds the supplied pixel limit");
    v::image::Image snapshot{image.width, image.height, image.rgba, {}};
    auto result = [&] { py::gil_scoped_release release; return backend.execute(snapshot.view(), limits); }();
    return take(std::move(result));
}
// The immutable backend descriptor and a bounded owned image snapshot remain
// alive while the Python lock is released. Returned objects own their masks.
std::vector<v::vision::Object> python_instance_segmentation(const v::vision::YolactInstanceNcnn& backend,
        const v::image::Image& image, std::size_t model_bytes, std::size_t tensor_bytes,
        std::size_t pixel_bytes, std::uint32_t dimension) {
    v::vision::Limits limits;
    limits.model_bytes = model_bytes; limits.tensor_bytes = tensor_bytes;
    limits.image.pixel_bytes = pixel_bytes; limits.image.dimension = dimension;
    if (image.rgba.size() > pixel_bytes) throw py::value_error("The source image exceeds the supplied pixel limit");
    v::image::Image snapshot{image.width, image.height, image.rgba, {}};
    auto result = [&] { py::gil_scoped_release release; return backend.execute(snapshot.view(), limits); }();
    return take(std::move(result));
}
#endif
std::vector<std::uint8_t> read_bytes(const py::bytes& value) {
    const auto bytes=static_cast<std::string>(value);
    return {bytes.begin(),bytes.end()};
}
py::bytes write_bytes(const std::vector<std::uint8_t>& value) {
    return py::bytes(reinterpret_cast<const char*>(value.data()),value.size());
}

#if IIVISUALCODEC_PYTHON_VIDEO
// Python owns the source and callback. The returned adapter borrows them only
// during one synchronous native call and reacquires the GIL for each read.
v::video::StreamInput python_video_source(std::uint64_t length,const py::function& reader) {
    return {length,[&reader](std::uint64_t offset,std::span<std::uint8_t> destination)->v::image::Result<std::size_t> {
        py::gil_scoped_acquire acquire;
        try {
            const auto part=reader(offset,destination.size());
            if(!py::isinstance<py::bytes>(part))
                return std::unexpected(v::image::Error{v::image::ErrorCode::invalid_input,"Video source must return bytes"});
            const auto bytes=py::cast<std::string>(part);
            if(bytes.size()>destination.size())
                return std::unexpected(v::image::Error{v::image::ErrorCode::invalid_input,"Video source returned too many bytes"});
            if(!bytes.empty())std::memcpy(destination.data(),bytes.data(),bytes.size());
            return bytes.size();
        } catch(const std::exception& error) {
            return std::unexpected(v::image::Error{v::image::ErrorCode::codec_failure,error.what()});
        }
    }};
}
py::dict python_video_summary(const v::video::StreamVideoSummary& value) {
    py::dict result;
    const auto& info=value.display.video;
    result["width"]=info.width;result["height"]=info.height;
    result["time_base"]=py::make_tuple(info.time_base.numerator,info.time_base.denominator);
    result["frame_rate"]=py::make_tuple(info.frame_rate.numerator,info.frame_rate.denominator);
    result["duration"]=info.duration;result["codec"]=info.codec;result["container"]=value.display.container;
    result["sample_aspect_ratio"]=py::make_tuple(value.display.sample_aspect_ratio.numerator,value.display.sample_aspect_ratio.denominator);
    result["has_display_matrix"]=value.display.has_display_matrix;result["display_matrix"]=value.display.display_matrix;
    result["rotation_degrees"]=value.display.rotation_degrees;result["rotation_tag"]=value.display.rotation_tag;
    result["video_streams"]=value.streams.video;result["audio_streams"]=value.streams.audio;
    result["video_indices"]=value.video_indices;result["audio_indices"]=value.audio_indices;
    result["subtitle_streams"]=value.streams.subtitle;result["attachment_streams"]=value.streams.attachment;
    result["data_streams"]=value.streams.data;result["other_streams"]=value.streams.other;result["frames"]=value.frames;
    result["complete"]=value.complete;result["frame_display_matrix_differs"]=value.frame_display_matrix_differs;
    return result;
}
py::dict python_video_frame(const v::video::Frame& frame) {
    py::dict result;result["width"]=frame.image.width;result["height"]=frame.image.height;
    result["rgba"]=write_bytes(frame.image.rgba);result["pts"]=frame.pts;result["duration"]=frame.duration;
    return result;
}
#endif

// A Python override receives a temporary owned copy, so it cannot retain a
// dangling view of caller-owned native image memory after the call returns.
v::image::Image copy_image(v::image::ImageView view) {
    auto checked=v::detail::stride(view,{});
    if(!checked)throw py::value_error(checked.error().message);
    v::image::Image image{view.width,view.height,std::vector<std::uint8_t>(std::size_t(view.width)*view.height*4)};
    const auto channels=view.format==v::image::PixelFormat::rgb8?3u:4u;
    const auto stride=*checked;
    for(std::uint32_t y=0;y<view.height;++y) for(std::uint32_t x=0;x<view.width;++x){
        const auto* source=view.pixels.data()+std::size_t(y)*stride+std::size_t(x)*channels;
        auto* destination=image.rgba.data()+(std::size_t(y)*view.width+x)*4;
        std::copy_n(source,3,destination);destination[3]=channels==4?source[3]:255;
    }
    if(view.metadata)image.metadata=*view.metadata;
    return image;
}
class PythonSubjectBackend : public v::vision::SubjectSegmentationBackend {
public:
    v::image::Result<v::vision::Mask> execute(v::image::ImageView image,v::vision::Limits) const override {
        py::gil_scoped_acquire guard;
        auto method=py::get_override(this,"execute");
        if(!method)return std::unexpected(v::image::Error{v::image::ErrorCode::unsupported_format,"Subject backend has no Python implementation"});
        return method(copy_image(image)).cast<v::vision::Mask>();
    }
};
class PythonSkyBackend : public v::vision::SkySegmentationBackend {
public:
    v::image::Result<v::vision::Mask> execute(v::image::ImageView image,v::vision::Limits) const override {
        py::gil_scoped_acquire guard;
        auto method=py::get_override(this,"execute");
        if(!method)return std::unexpected(v::image::Error{v::image::ErrorCode::unsupported_format,"Sky backend has no Python implementation"});
        return method(copy_image(image)).cast<v::vision::Mask>();
    }
};
}

PYBIND11_MODULE(iivisualcodec,m) {
    m.doc()="Owned Python values and stateless iiVisualCodec operations";
    py::enum_<v::image::Format>(m,"Format")
        .value("png",v::image::Format::png).value("jpeg",v::image::Format::jpeg)
        .value("bmp",v::image::Format::bmp).value("gif",v::image::Format::gif)
        .value("tga",v::image::Format::tga).value("psd",v::image::Format::psd)
        .value("webp",v::image::Format::webp).value("tiff",v::image::Format::tiff)
        .value("unknown",v::image::Format::unknown);
    py::enum_<v::image::QualityControl>(m,"QualityControl")
        .value("none",v::image::QualityControl::none).value("jpeg_quality",v::image::QualityControl::jpeg_quality)
        .value("webp_lossless_effort",v::image::QualityControl::webp_lossless_effort);
    py::class_<v::image::Metadata>(m,"ImageMetadata").def(py::init<>())
        .def_property("icc_profile",[](const v::image::Metadata& o){return write_bytes(o.icc_profile);},[](v::image::Metadata& o,py::bytes b){o.icc_profile=read_bytes(b);})
        .def_readwrite("dots_per_meter_x",&v::image::Metadata::dots_per_meter_x)
        .def_readwrite("dots_per_meter_y",&v::image::Metadata::dots_per_meter_y)
        .def_readwrite("orientation",&v::image::Metadata::orientation);
    py::class_<v::image::Image>(m,"Image")
        .def(py::init([](std::uint32_t width,std::uint32_t height,py::bytes pixels){return v::image::Image{width,height,read_bytes(pixels)};}))
        .def_readwrite("width",&v::image::Image::width).def_readwrite("height",&v::image::Image::height)
        .def_property("rgba",[](const v::image::Image& o){return write_bytes(o.rgba);},[](v::image::Image& o,py::bytes b){o.rgba=read_bytes(b);})
        .def_readwrite("metadata",&v::image::Image::metadata);
    // Keep the GIL while native code borrows the Image's mutable pixel store.
    // Only Python-owned bytes leave the call, including on a codec fallback.
    m.def("encode_png_fast",[](const v::image::Image& image){
        return write_bytes(take(v::image::encode_png_fast(image.view())));
    },py::arg("image"),"Encode lossless PNG in memory using the interactive compression policy.");
    py::class_<v::image::ExportFormatCapabilities>(m,"ExportFormatCapabilities")
        .def_readonly("writable",&v::image::ExportFormatCapabilities::writable)
        .def_readonly("preserves_alpha",&v::image::ExportFormatCapabilities::preserves_alpha)
        .def_readonly("lossless",&v::image::ExportFormatCapabilities::lossless)
        .def_readonly("icc_profile",&v::image::ExportFormatCapabilities::icc_profile)
        .def_readonly("quality",&v::image::ExportFormatCapabilities::quality)
        .def_readonly("matte",&v::image::ExportFormatCapabilities::matte);
    py::class_<v::image::EncodeOptions>(m,"EncodeOptions")
        .def_readonly("quality",&v::image::EncodeOptions::quality).def_readonly("matte_rgb",&v::image::EncodeOptions::matte_rgb);
    py::class_<v::image::ImageExportFormatCapabilities>(m,"ImageExportFormatCapabilities").def(py::init<>())
        .def("execute",[](const v::image::ImageExportFormatCapabilities& self,v::image::Format f){return take(self.execute(f));});
    py::class_<v::image::ImageExportOptionValidator>(m,"ImageExportOptionValidator").def(py::init<>())
        .def("execute",[](const v::image::ImageExportOptionValidator& self,v::image::Format f,std::optional<int> quality,std::optional<std::uint32_t> matte){
            return take(self.execute(f,{quality,matte}));},py::arg("format"),py::arg("quality")=std::nullopt,py::arg("matte_rgb")=std::nullopt);
    py::class_<v::image::JpegExportPreset>(m,"JpegExportPreset").def(py::init<>())
        .def("execute",[](const v::image::JpegExportPreset& self,int quality,std::uint32_t matte){return take(self.execute(quality,matte));},
             py::arg("quality")=v::image::EncodeOptions{}.quality,py::arg("matte_rgb")=v::image::EncodeOptions{}.matte_rgb);

    py::class_<v::vision::Point>(m,"Point").def(py::init([](float x,float y){return v::vision::Point{x,y};}))
        .def_readwrite("x",&v::vision::Point::x).def_readwrite("y",&v::vision::Point::y);
    py::class_<v::vision::Box>(m,"Box").def(py::init([](float x,float y,float w,float h){return v::vision::Box{x,y,w,h};}))
        .def_readwrite("x",&v::vision::Box::x).def_readwrite("y",&v::vision::Box::y)
        .def_readwrite("width",&v::vision::Box::width).def_readwrite("height",&v::vision::Box::height);
    py::class_<v::vision::Mask>(m,"Mask").def(py::init([](std::uint32_t w,std::uint32_t h,py::bytes data){return v::vision::Mask{w,h,read_bytes(data)};}))
        .def_readwrite("width",&v::vision::Mask::width).def_readwrite("height",&v::vision::Mask::height)
        .def_property("values",[](const v::vision::Mask& o){return write_bytes(o.values);},[](v::vision::Mask& o,py::bytes b){o.values=read_bytes(b);});
    py::class_<v::vision::Keypoint>(m,"Keypoint").def(py::init<>())
        .def_readwrite("point",&v::vision::Keypoint::point).def_readwrite("confidence",&v::vision::Keypoint::confidence)
        .def_readwrite("name",&v::vision::Keypoint::name);
    py::class_<v::vision::Object>(m,"Object").def(py::init<>())
        .def_readwrite("class_id",&v::vision::Object::class_id).def_readwrite("confidence",&v::vision::Object::confidence)
        .def_readwrite("box",&v::vision::Object::box).def_readwrite("label",&v::vision::Object::label)
        .def_readwrite("keypoints",&v::vision::Object::keypoints).def_readwrite("mask",&v::vision::Object::mask)
        .def_readwrite("track_id",&v::vision::Object::track_id);
    py::class_<v::vision::InstanceMask>(m,"InstanceMask").def_readonly("class_id",&v::vision::InstanceMask::class_id)
        .def_readonly("track_id",&v::vision::InstanceMask::track_id).def_readonly("mask",&v::vision::InstanceMask::mask);
    py::class_<v::vision::InstanceMaskExtractor>(m,"InstanceMaskExtractor").def(py::init<>())
        .def("execute",[](const v::vision::InstanceMaskExtractor& self,const std::vector<v::vision::Object>& objects,std::uint32_t w,std::uint32_t h){return take(self.execute(objects,w,h));});
    py::class_<PythonYolactTensors>(m,"YolactTensorData").def(py::init<>())
        .def_readwrite("priors",&PythonYolactTensors::priors).def_readwrite("classes",&PythonYolactTensors::classes)
        .def_readwrite("prototype_width",&PythonYolactTensors::prototype_width)
        .def_readwrite("prototype_height",&PythonYolactTensors::prototype_height)
        .def_readwrite("prototype_channels",&PythonYolactTensors::prototype_channels)
        .def_readwrite("locations",&PythonYolactTensors::locations).def_readwrite("coefficients",&PythonYolactTensors::coefficients)
        .def_readwrite("probabilities",&PythonYolactTensors::probabilities).def_readwrite("prototypes",&PythonYolactTensors::prototypes);
    py::class_<v::vision::YolactAnchorLevel>(m,"YolactAnchorLevel")
        .def(py::init([](std::uint32_t columns,std::uint32_t rows,float scale){return v::vision::YolactAnchorLevel{columns,rows,scale};}))
        .def_readwrite("columns",&v::vision::YolactAnchorLevel::columns).def_readwrite("rows",&v::vision::YolactAnchorLevel::rows)
        .def_readwrite("scale",&v::vision::YolactAnchorLevel::scale);
    py::class_<v::vision::YolactDecodeOptions>(m,"YolactDecodeOptions").def(py::init<>())
        .def_readwrite("input_width",&v::vision::YolactDecodeOptions::input_width).def_readwrite("input_height",&v::vision::YolactDecodeOptions::input_height)
        .def_readwrite("levels",&v::vision::YolactDecodeOptions::levels).def_readwrite("aspect_ratios",&v::vision::YolactDecodeOptions::aspect_ratios)
        .def_readwrite("center_variance",&v::vision::YolactDecodeOptions::center_variance).def_readwrite("size_variance",&v::vision::YolactDecodeOptions::size_variance)
        .def_readwrite("score_threshold",&v::vision::YolactDecodeOptions::score_threshold).def_readwrite("iou_threshold",&v::vision::YolactDecodeOptions::iou_threshold)
        .def_readwrite("mask_threshold",&v::vision::YolactDecodeOptions::mask_threshold).def_readwrite("max_objects",&v::vision::YolactDecodeOptions::max_objects)
        .def_readwrite("maximum_comparisons",&v::vision::YolactDecodeOptions::maximum_comparisons)
        .def_readwrite("maximum_mask_work",&v::vision::YolactDecodeOptions::maximum_mask_work)
        .def_readwrite("square_anchors",&v::vision::YolactDecodeOptions::square_anchors);
    py::class_<v::vision::YolactInstanceDecoder>(m,"YolactInstanceDecoder").def(py::init<>())
        .def("execute",[](const v::vision::YolactInstanceDecoder& self,const v::image::Image& image,
                           const PythonYolactTensors& data,const v::vision::YolactDecodeOptions& options,
                           std::size_t tensor_bytes,std::size_t pixel_bytes,std::uint32_t dimension) {
            v::vision::Limits limits; limits.tensor_bytes=tensor_bytes; limits.image.pixel_bytes=pixel_bytes; limits.image.dimension=dimension;
            const v::vision::YolactTensorView view{data.priors,data.classes,data.prototype_width,data.prototype_height,
                data.prototype_channels,data.locations,data.coefficients,data.probabilities,data.prototypes};
            return take(self.execute(image.view(),view,options,limits));
        },py::arg("image"),py::arg("tensors"),py::arg("options"),
          py::arg("tensor_bytes")=v::vision::Limits{}.tensor_bytes,
          py::arg("pixel_bytes")=v::vision::Limits{}.image.pixel_bytes,
          py::arg("dimension")=v::vision::Limits{}.image.dimension);
    py::class_<v::vision::AssociatedObjects>(m,"AssociatedObjects").def_readonly("objects",&v::vision::AssociatedObjects::objects)
        .def_readonly("next_id",&v::vision::AssociatedObjects::next_id);
    py::class_<v::vision::TemporalObjectAssociator>(m,"TemporalObjectAssociator").def(py::init<>())
        .def("execute",[](const v::vision::TemporalObjectAssociator& self,const std::vector<v::vision::Object>& previous,const std::vector<v::vision::Object>& current,
            std::uint32_t w,std::uint32_t h,std::uint64_t next,float iou){return take(self.execute(previous,current,w,h,next,iou));});
    py::class_<v::vision::ReframeSample>(m,"ReframeSample")
        .def(py::init([](std::int64_t timestamp,std::optional<v::vision::Box> target){return v::vision::ReframeSample{timestamp,target};}))
        .def_readwrite("timestamp_ns",&v::vision::ReframeSample::timestamp_ns).def_readwrite("target",&v::vision::ReframeSample::target);
    py::class_<v::vision::ReframeOptions>(m,"ReframeOptions")
        .def(py::init([](double ratio,double speed){return v::vision::ReframeOptions{ratio,speed};}))
        .def_readwrite("aspect_ratio",&v::vision::ReframeOptions::aspect_ratio)
        .def_readwrite("max_speed_pixels_per_second",&v::vision::ReframeOptions::max_speed_pixels_per_second);
    py::class_<v::vision::ReframeKeyframe>(m,"ReframeKeyframe").def_readonly("timestamp_ns",&v::vision::ReframeKeyframe::timestamp_ns)
        .def_readonly("crop",&v::vision::ReframeKeyframe::crop);
    py::class_<v::vision::AutoReframePathPlanner>(m,"AutoReframePathPlanner").def(py::init<>())
        .def("execute",[](const v::vision::AutoReframePathPlanner& self,const std::vector<v::vision::ReframeSample>& samples,std::uint32_t w,std::uint32_t h,v::vision::ReframeOptions o){return take(self.execute(samples,w,h,o));});
    py::class_<v::vision::FocusOptions>(m,"FocusOptions")
        .def(py::init([](std::uint32_t radius,double relative,double absolute){return v::vision::FocusOptions{radius,relative,absolute};}))
        .def_readwrite("radius",&v::vision::FocusOptions::radius).def_readwrite("relative_tolerance",&v::vision::FocusOptions::relative_tolerance)
        .def_readwrite("absolute_tolerance",&v::vision::FocusOptions::absolute_tolerance);
    py::class_<v::vision::FocusAreaMaskEstimator>(m,"FocusAreaMaskEstimator").def(py::init<>())
        .def("execute",[](const v::vision::FocusAreaMaskEstimator& self,const v::image::Image& image,const v::vision::FocusSelection& selection,v::vision::FocusOptions o){return take(self.execute(image.view(),selection,o));});
    py::class_<v::vision::SubjectSegmentationBackend,PythonSubjectBackend>(m,"SubjectSegmentationBackend").def(py::init<>())
        .def("execute",[](const v::vision::SubjectSegmentationBackend& self,const v::image::Image& image){return take(self.execute(image.view()));});
    py::class_<v::vision::SkySegmentationBackend,PythonSkyBackend>(m,"SkySegmentationBackend").def(py::init<>())
        .def("execute",[](const v::vision::SkySegmentationBackend& self,const v::image::Image& image){return take(self.execute(image.view()));});
#if IIVISUALCODEC_PYTHON_NCNN
    py::class_<v::vision::YolactNcnnModel>(m,"YolactNcnnModel").def(py::init<>())
        .def_readwrite("parameters",&v::vision::YolactNcnnModel::parameters)
        .def_readwrite("weights",&v::vision::YolactNcnnModel::weights)
        .def_readwrite("input_blob",&v::vision::YolactNcnnModel::input_blob)
        .def_readwrite("prototype_blob",&v::vision::YolactNcnnModel::prototype_blob)
        .def_readwrite("location_blob",&v::vision::YolactNcnnModel::location_blob)
        .def_readwrite("coefficients_blob",&v::vision::YolactNcnnModel::coefficients_blob)
        .def_readwrite("probabilities_blob",&v::vision::YolactNcnnModel::probabilities_blob)
        .def_readwrite("decoder",&v::vision::YolactNcnnModel::decoder)
        .def_readwrite("mean",&v::vision::YolactNcnnModel::mean)
        .def_readwrite("standard_deviation",&v::vision::YolactNcnnModel::standard_deviation)
        .def_readwrite("transparent_background",&v::vision::YolactNcnnModel::transparent_background)
        .def_readwrite("threads",&v::vision::YolactNcnnModel::threads);
    py::class_<v::vision::YolactInstanceNcnn>(m,"YolactInstanceNcnn")
        .def(py::init<v::vision::YolactNcnnModel>())
        .def("execute",&python_instance_segmentation,py::arg("image"),
            py::arg("model_bytes")=v::vision::Limits{}.model_bytes,
            py::arg("tensor_bytes")=v::vision::Limits{}.tensor_bytes,
            py::arg("pixel_bytes")=v::vision::Limits{}.image.pixel_bytes,
            py::arg("dimension")=v::vision::Limits{}.image.dimension);
    py::enum_<v::vision::NcnnInputScaling>(m,"NcnnInputScaling")
        .value("byte_range",v::vision::NcnnInputScaling::byte_range)
        .value("maximum_channel",v::vision::NcnnInputScaling::maximum_channel);
    py::enum_<v::vision::NcnnOutputScaling>(m,"NcnnOutputScaling")
        .value("unit_interval",v::vision::NcnnOutputScaling::unit_interval)
        .value("observed_range",v::vision::NcnnOutputScaling::observed_range);
    py::class_<v::vision::NcnnMaskModel>(m,"NcnnMaskModel").def(py::init<>())
        .def_readwrite("parameters",&v::vision::NcnnMaskModel::parameters)
        .def_readwrite("weights",&v::vision::NcnnMaskModel::weights)
        .def_readwrite("input_blob",&v::vision::NcnnMaskModel::input_blob)
        .def_readwrite("output_blob",&v::vision::NcnnMaskModel::output_blob)
        .def_readwrite("input_width",&v::vision::NcnnMaskModel::input_width)
        .def_readwrite("input_height",&v::vision::NcnnMaskModel::input_height)
        .def_readwrite("mean",&v::vision::NcnnMaskModel::mean)
        .def_readwrite("standard_deviation",&v::vision::NcnnMaskModel::standard_deviation)
        .def_readwrite("input_scaling",&v::vision::NcnnMaskModel::input_scaling)
        .def_readwrite("output_scaling",&v::vision::NcnnMaskModel::output_scaling)
        .def_readwrite("threads",&v::vision::NcnnMaskModel::threads)
        .def_readwrite("transparent_background",&v::vision::NcnnMaskModel::transparent_background);
    const auto bind_limits = [](auto& type, auto operation) {
        type.def("execute",operation,py::arg("image"),py::arg("model_bytes")=v::vision::Limits{}.model_bytes,
            py::arg("tensor_bytes")=v::vision::Limits{}.tensor_bytes,
            py::arg("pixel_bytes")=v::vision::Limits{}.image.pixel_bytes,
            py::arg("dimension")=v::vision::Limits{}.image.dimension);
    };
    py::class_<v::vision::SubjectSegmentationNcnn,v::vision::SubjectSegmentationBackend> subject(m,"SubjectSegmentationNcnn");
    subject.def(py::init<v::vision::NcnnMaskModel>());
    bind_limits(subject,[](const v::vision::SubjectSegmentationNcnn& self,const v::image::Image& image,
                           std::size_t model_bytes,std::size_t tensor_bytes,std::size_t pixel_bytes,std::uint32_t dimension) {
        return python_segmentation(self,image,model_bytes,tensor_bytes,pixel_bytes,dimension);
    });
    py::class_<v::vision::SkySegmentationNcnn,v::vision::SkySegmentationBackend> sky(m,"SkySegmentationNcnn");
    sky.def(py::init<v::vision::NcnnMaskModel>());
    bind_limits(sky,[](const v::vision::SkySegmentationNcnn& self,const v::image::Image& image,
                       std::size_t model_bytes,std::size_t tensor_bytes,std::size_t pixel_bytes,std::uint32_t dimension) {
        return python_segmentation(self,image,model_bytes,tensor_bytes,pixel_bytes,dimension);
    });
#endif

    py::enum_<v::spatial::PanoramaTarget>(m,"PanoramaTarget").value("cubemap",v::spatial::PanoramaTarget::cubemap)
        .value("equirectangular",v::spatial::PanoramaTarget::equirectangular).value("rectilinear",v::spatial::PanoramaTarget::rectilinear);
    py::class_<v::spatial::Pose>(m,"Pose").def(py::init<>())
        .def_readwrite("translation",&v::spatial::Pose::translation).def_readwrite("rotation",&v::spatial::Pose::rotation);
    py::class_<v::spatial::PanoramaOptions>(m,"PanoramaOptions")
        .def(py::init([](v::spatial::PanoramaTarget t,std::uint32_t w,std::uint32_t h){return v::spatial::PanoramaOptions{t,w,h};}))
        .def_readwrite("target",&v::spatial::PanoramaOptions::target).def_readwrite("width",&v::spatial::PanoramaOptions::width)
        .def_readwrite("height",&v::spatial::PanoramaOptions::height).def_readwrite("horizontal_fov_degrees",&v::spatial::PanoramaOptions::horizontal_fov_degrees)
        .def_readwrite("orientation",&v::spatial::PanoramaOptions::orientation);
    py::class_<v::spatial::CubeMap>(m,"CubeMap").def(py::init<>()).def_readwrite("faces",&v::spatial::CubeMap::faces);
    py::class_<v::spatial::PanoramaProjectionConverter>(m,"PanoramaProjectionConverter").def(py::init<>())
        .def("execute",[](const v::spatial::PanoramaProjectionConverter& self,const v::image::Image& image,const v::spatial::PanoramaOptions& o){return take(self.execute(image.view(),o));})
        .def("execute",[](const v::spatial::PanoramaProjectionConverter& self,const v::spatial::CubeMap& cube,const v::spatial::PanoramaOptions& o){
            v::spatial::CubeMapView view;for(unsigned i=0;i<6;++i)view.faces[i]=cube.faces[i].view();return take(self.execute(view,o));});

    py::class_<v::geometry::Mesh>(m,"Mesh").def(py::init<>()).def_readwrite("name",&v::geometry::Mesh::name)
        .def_readwrite("positions",&v::geometry::Mesh::positions).def_readwrite("normals",&v::geometry::Mesh::normals)
        .def_readwrite("texcoords",&v::geometry::Mesh::texcoords).def_readwrite("indices",&v::geometry::Mesh::indices)
        .def_readwrite("material",&v::geometry::Mesh::material).def_readwrite("source_faces",&v::geometry::Mesh::source_faces)
        .def_readwrite("face_materials",&v::geometry::Mesh::face_materials).def_readwrite("face_attributes",&v::geometry::Mesh::face_attributes);
    m.def("split_connected_components",[](const v::geometry::Mesh& mesh,std::size_t maximum_components) {
        return take(v::geometry::split_connected_components(mesh,maximum_components));
    },py::arg("mesh"),py::arg("maximum_components"));
    m.def("split_edge_connected_components",[](const v::geometry::Mesh& mesh,std::size_t maximum_components) {
        return take(v::geometry::split_edge_connected_components(mesh,maximum_components));
    },py::arg("mesh"),py::arg("maximum_components"));
    m.def("surface_of_revolution",[](const std::vector<std::array<double,3>>& input,std::uint32_t segments) {
        std::vector<v::geometry::RevolutionPoint> profile;profile.reserve(input.size());
        for (const auto& item:input) profile.push_back({item[0],item[1],item[2]});
        return take(v::geometry::surface_of_revolution(profile,segments));
    },py::arg("profile"),py::arg("radial_segments"));
    m.def("textured_box",[](v::geometry::Vec3 half_size,bool cross_layout) {
        return take(v::geometry::textured_box(half_size,cross_layout));
    },py::arg("half_size"),py::arg("cross_layout")=false);
    py::enum_<v::geometry::DepthMeshProjection>(m,"DepthMeshProjection")
        .value("plane",v::geometry::DepthMeshProjection::plane)
        .value("two_sided_plane",v::geometry::DepthMeshProjection::two_sided_plane)
        .value("cylinder",v::geometry::DepthMeshProjection::cylinder)
        .value("sphere",v::geometry::DepthMeshProjection::sphere)
        .value("solid",v::geometry::DepthMeshProjection::solid)
        .value("two_sided_solid",v::geometry::DepthMeshProjection::two_sided_solid);
    py::class_<v::geometry::DepthMeshOptions>(m,"DepthMeshOptions").def(py::init<>())
        .def_readwrite("projection",&v::geometry::DepthMeshOptions::projection)
        .def_readwrite("horizontal_segments",&v::geometry::DepthMeshOptions::horizontal_segments)
        .def_readwrite("vertical_segments",&v::geometry::DepthMeshOptions::vertical_segments)
        .def_readwrite("width_metres",&v::geometry::DepthMeshOptions::width_metres)
        .def_readwrite("height_metres",&v::geometry::DepthMeshOptions::height_metres)
        .def_readwrite("depth_metres",&v::geometry::DepthMeshOptions::depth_metres)
        .def_readwrite("base_radius_metres",&v::geometry::DepthMeshOptions::base_radius_metres)
        .def_readwrite("thickness_metres",&v::geometry::DepthMeshOptions::thickness_metres);
    m.def("depth_mapped_mesh",[](const v::image::Image& image,const v::geometry::DepthMeshOptions& options) {
        return take(v::geometry::depth_mapped_mesh(image.view(),options));
    },py::arg("image"),py::arg("options"));
    py::class_<v::geometry::ReliefOptions>(m,"ReliefOptions")
        .def(py::init([](double pixel,double depth){return v::geometry::ReliefOptions{pixel,depth};}))
        .def_readwrite("pixel_size_metres",&v::geometry::ReliefOptions::pixel_size_metres)
        .def_readwrite("maximum_depth_metres",&v::geometry::ReliefOptions::maximum_depth_metres);
    py::class_<v::geometry::PathSegment>(m,"PathSegment")
        .def(py::init([](v::geometry::Vec2 end,std::optional<std::array<v::geometry::Vec2,2>> controls){return v::geometry::PathSegment{end,controls};}),py::arg("end"),py::arg("controls")=std::nullopt)
        .def_readwrite("end",&v::geometry::PathSegment::end).def_readwrite("controls",&v::geometry::PathSegment::controls);
    py::class_<v::geometry::PathContour>(m,"PathContour")
        .def(py::init([](v::geometry::Vec2 start,std::vector<v::geometry::PathSegment> segments){return v::geometry::PathContour{start,std::move(segments)};}))
        .def_readwrite("start",&v::geometry::PathContour::start).def_readwrite("segments",&v::geometry::PathContour::segments);
    py::class_<v::geometry::VectorPath>(m,"VectorPath").def(py::init<>())
        .def_readwrite("width",&v::geometry::VectorPath::width).def_readwrite("height",&v::geometry::VectorPath::height)
        .def_readwrite("curve_steps",&v::geometry::VectorPath::curve_steps).def_readwrite("samples_per_axis",&v::geometry::VectorPath::samples_per_axis)
        .def_readwrite("contours",&v::geometry::VectorPath::contours);
    py::class_<v::geometry::CanvasOutlineExtrusion>(m,"CanvasOutlineExtrusion").def(py::init<>())
        .def("execute",[](const v::geometry::CanvasOutlineExtrusion& self,const v::image::Image& image,v::geometry::ReliefOptions o){return take(self.execute(image.view(),o));});
    py::class_<v::geometry::SelectionMaskExtrusion>(m,"SelectionMaskExtrusion").def(py::init<>())
        .def("execute",[](const v::geometry::SelectionMaskExtrusion& self,const v::vision::Mask& mask,v::geometry::ReliefOptions o){return take(self.execute({mask.width,mask.height,0,mask.values},o));});
    py::class_<v::geometry::SolidExtrusionOptions>(m,"SolidExtrusionOptions").def(py::init<>())
        .def_readwrite("width_metres",&v::geometry::SolidExtrusionOptions::width_metres)
        .def_readwrite("height_metres",&v::geometry::SolidExtrusionOptions::height_metres)
        .def_readwrite("depth_metres",&v::geometry::SolidExtrusionOptions::depth_metres)
        .def_readwrite("minimum_alpha",&v::geometry::SolidExtrusionOptions::minimum_alpha);
    py::class_<v::geometry::SolidMaskExtrusion>(m,"SolidMaskExtrusion").def(py::init<>())
        .def("execute",[](const v::geometry::SolidMaskExtrusion& self,const v::vision::Mask& mask,v::geometry::SolidExtrusionOptions o){
            return take(self.execute({mask.width,mask.height,0,mask.values},o));});
    py::class_<v::geometry::VectorPathExtrusion>(m,"VectorPathExtrusion").def(py::init<>())
        .def("execute",[](const v::geometry::VectorPathExtrusion& self,const v::geometry::VectorPath& path,v::geometry::ReliefOptions o){return take(self.execute(path,o));});

#if IIVISUALCODEC_PYTHON_VIDEO
    m.def("inspect_video_stream",[](std::uint64_t length,const py::function& reader){
        auto source=python_video_source(length,reader);
        auto result=[&]{py::gil_scoped_release release;return v::video::inspect_stream(source);}();
        return python_video_summary(take(std::move(result)));
    },py::arg("length"),py::arg("read_at"));
    m.def("visit_video_stream",[](std::uint64_t length,const py::function& reader,const py::function& visitor,
                                   std::size_t max_frame_bytes){
        auto source=python_video_source(length,reader);v::video::Limits limits;limits.decoded_bytes=max_frame_bytes;
        v::video::StreamFrameVisitor receive=[&](std::uint64_t index,const v::video::Frame& frame)->v::image::Result<bool>{
            py::gil_scoped_acquire acquire;
            try {return py::cast<bool>(visitor(index,python_video_frame(frame)));}
            catch(const std::exception& error){return std::unexpected(v::image::Error{v::image::ErrorCode::codec_failure,error.what()});}
        };
        auto result=[&]{py::gil_scoped_release release;return v::video::decode_stream(source,receive,limits);}();
        return python_video_summary(take(std::move(result)));
    },py::arg("length"),py::arg("read_at"),py::arg("visitor"),
       py::arg("max_frame_bytes")=v::video::Limits{}.decoded_bytes);
    m.def("read_video_frame_at_pts",[](std::uint64_t length,const py::function& reader,std::int64_t pts,
                                       std::size_t max_frame_bytes){
        auto source=python_video_source(length,reader);v::video::Limits limits;limits.decoded_bytes=max_frame_bytes;
        auto result=[&]{py::gil_scoped_release release;return v::video::decode_frame_at_pts(source,pts,limits);}();
        return python_video_frame(take(std::move(result)));
    },py::arg("length"),py::arg("read_at"),py::arg("pts"),
       py::arg("max_frame_bytes")=v::video::Limits{}.decoded_bytes);
    m.def("read_video_frame_covering_pts",[](std::uint64_t length,const py::function& reader,std::int64_t pts,
                                              std::size_t max_frame_bytes){
        auto source=python_video_source(length,reader);v::video::Limits limits;limits.decoded_bytes=max_frame_bytes;
        auto result=[&]{py::gil_scoped_release release;return v::video::decode_frame_covering_pts(source,pts,limits);}();
        auto selected=take(std::move(result));auto value=python_video_frame(selected.frame);
        value["next_pts"]=py::cast(selected.next_pts);value["end_of_stream"]=selected.end_of_stream;
        value["frame_display_matrix_differs"]=selected.frame_display_matrix_differs;return value;
    },py::arg("length"),py::arg("read_at"),py::arg("pts"),
       py::arg("max_frame_bytes")=v::video::Limits{}.decoded_bytes);
    m.def("visit_audio_stream",[](std::uint64_t length,const py::function& reader,std::uint32_t stream_index,
                                   const py::function& visitor,std::optional<std::int64_t> start_pts,std::size_t max_block_bytes){
        auto source=python_video_source(length,reader);
        v::video::StreamAudioVisitor receive=[&](const v::video::AudioStreamInfo& info,const v::video::AudioChunk& chunk)->v::image::Result<bool>{
            py::gil_scoped_acquire acquire;
            try {
                py::dict block;block["sample_rate"]=info.sample_rate;block["channels"]=info.channels;
                block["time_base"]=py::make_tuple(info.time_base.numerator,info.time_base.denominator);
                block["pts"]=chunk.pts;
                block["samples_f32_native"]=py::bytes(reinterpret_cast<const char*>(chunk.samples.data()),chunk.samples.size()*sizeof(float));
                return py::cast<bool>(visitor(block));
            } catch(const std::exception& error){return std::unexpected(v::image::Error{v::image::ErrorCode::codec_failure,error.what()});}
        };
        auto result=[&]{py::gil_scoped_release release;return v::video::decode_audio_stream(source,stream_index,receive,start_pts,max_block_bytes);}();
        const auto summary=take(std::move(result));py::dict value;
        value["sample_rate"]=summary.info.sample_rate;value["channels"]=summary.info.channels;
        value["time_base"]=py::make_tuple(summary.info.time_base.numerator,summary.info.time_base.denominator);
        value["codec"]=summary.info.codec;value["sample_frames"]=summary.sample_frames;
        value["chunks"]=summary.chunks;value["complete"]=summary.complete;return value;
    },py::arg("length"),py::arg("read_at"),py::arg("stream_index"),py::arg("visitor"),
       py::arg("start_pts")=std::nullopt,py::arg("max_block_bytes")=512*1024*1024);
    // Python buffers are copied before releasing the GIL; the synchronous
    // native encoder borrows only these private snapshots and returns bytes.
    m.def("encode_video_with_audio",[](const std::vector<py::bytes>& pictures,std::uint32_t width,std::uint32_t height,
                                      py::bytes pcm,std::uint32_t sample_rate,std::uint32_t channels,
                                      int frame_rate_numerator,int frame_rate_denominator){
        v::video::Limits limits;
        if(pictures.empty() || pictures.size()>limits.frames || !width || !height ||
           width>limits.image.dimension || height>limits.image.dimension ||
           std::uint64_t(width)*height>limits.image.pixel_bytes/4 ||
           frame_rate_numerator<=0 || frame_rate_denominator<=0)
            throw py::value_error("Invalid video frame dimensions, count or rate");
        const auto frameBytes=std::size_t(width)*height*4;
        if(frameBytes>limits.decoded_bytes/pictures.size()) throw py::value_error("Video input exceeds the byte budget");
        std::vector<std::vector<std::uint8_t>> storage;storage.reserve(pictures.size());
        for(const auto& picture:pictures){auto bytes=read_bytes(picture);if(bytes.size()!=frameBytes)throw py::value_error("Each frame must be packed RGBA");storage.push_back(std::move(bytes));}
        const auto audioBytes=read_bytes(pcm);
        if(audioBytes.size()%sizeof(float) || audioBytes.size()>limits.decoded_bytes-frameBytes*pictures.size())
            throw py::value_error("Audio input exceeds the byte budget or is not float32 PCM");
        std::vector<float> samples(audioBytes.size()/sizeof(float));
        if(!audioBytes.empty())std::memcpy(samples.data(),audioBytes.data(),audioBytes.size());
        std::vector<v::video::FrameView> frames;frames.reserve(storage.size());
        for(std::size_t i=0;i<storage.size();++i)
            frames.push_back({{width,height,v::image::PixelFormat::rgba8,0,storage[i]},static_cast<std::int64_t>(i),1});
        v::video::EncodeOptions options;options.container=v::video::Container::mp4;options.codec=v::video::Codec::h264;
        options.time_base={frame_rate_denominator,frame_rate_numerator};
        auto result=[&]{py::gil_scoped_release release;return v::video::encode_with_audio(frames,{samples,sample_rate,channels},options,limits);}();
        return write_bytes(take(std::move(result)));
    },py::arg("frames_rgba"),py::arg("width"),py::arg("height"),py::arg("samples_f32_native"),
      py::arg("sample_rate"),py::arg("channels"),py::arg("frame_rate_numerator"),py::arg("frame_rate_denominator")=1);
    // The Python callback runs synchronously under the GIL. Only its current
    // returned frame and an optional owned PCM snapshot are borrowed natively.
    m.def("encode_video_sequence",[](py::function producer,std::uint32_t width,std::uint32_t height,
                                     std::size_t frame_count,int frame_rate_numerator,int frame_rate_denominator,
                                     py::object pcm,std::uint32_t sample_rate,std::uint32_t channels){
        if(frame_rate_numerator<=0 || frame_rate_denominator<=0)throw py::value_error("Invalid video frame rate");
        std::vector<float> samples;std::optional<v::video::AudioView> audio;
        if(!pcm.is_none()){
            auto bytes=read_bytes(pcm.cast<py::bytes>());
            if(bytes.size()%sizeof(float) || bytes.size()>v::video::AudioLimits{}.decoded_bytes)
                throw py::value_error("Audio must be bounded native-endian float32 PCM");
            samples.resize(bytes.size()/sizeof(float));
            if(!bytes.empty())std::memcpy(samples.data(),bytes.data(),bytes.size());
            audio=v::video::AudioView{samples,sample_rate,channels};
        }
        v::video::FrameProducer source=[&](std::size_t index)->v::image::Result<v::image::Image>{
            auto bytes=read_bytes(producer(index).cast<py::bytes>());
            return v::image::Image{width,height,std::move(bytes)};
        };
        v::video::EncodeOptions options;options.container=v::video::Container::mp4;options.codec=v::video::Codec::h264;
        options.time_base={frame_rate_denominator,frame_rate_numerator};
        return write_bytes(take(v::video::encode_sequence(width,height,frame_count,source,audio,options)));
    },py::arg("frame_rgba"),py::arg("width"),py::arg("height"),py::arg("frame_count"),
      py::arg("frame_rate_numerator"),py::arg("frame_rate_denominator")=1,
      py::arg("samples_f32_native")=py::none(),py::arg("sample_rate")=48000,py::arg("channels")=2);
    m.def("decode_audio",[](py::bytes bytes,std::uint32_t stream_index,std::size_t input_bytes,
                            std::size_t decoded_bytes,std::size_t sample_frames,std::size_t chunks,std::size_t packets){
        auto data=read_bytes(bytes);
        v::video::AudioLimits limits{input_bytes,decoded_bytes,sample_frames,chunks,packets};
        auto audio=[&] {py::gil_scoped_release release;return take(v::video::decode_audio(data,stream_index,limits));}();
        py::dict result;result["sample_rate"]=audio.sample_rate;result["channels"]=audio.channels;
        result["time_base"] = py::make_tuple(audio.time_base.numerator,audio.time_base.denominator);
        result["codec"]=audio.codec;py::list blocks;
        for(const auto& block:audio.chunks){py::dict item;item["pts"]=block.pts;
            item["samples_f32_native"]=py::bytes(reinterpret_cast<const char*>(block.samples.data()),block.samples.size()*sizeof(float));
            blocks.append(std::move(item));}
        result["chunks"]=std::move(blocks);return result;
    },py::arg("bytes"),py::arg("stream_index"),py::arg("input_bytes")=v::video::AudioLimits{}.input_bytes,
       py::arg("decoded_bytes")=v::video::AudioLimits{}.decoded_bytes,py::arg("sample_frames")=v::video::AudioLimits{}.sample_frames,
       py::arg("chunks")=v::video::AudioLimits{}.chunks,py::arg("packets")=v::video::AudioLimits{}.packets);
    m.def("inspect_video_streams",[](py::bytes bytes){
        auto data=read_bytes(bytes);const auto streams=take(v::video::inspect_streams(data));py::dict result;
        result["video"]=streams.video;result["audio"]=streams.audio;result["subtitle"]=streams.subtitle;
        result["attachment"]=streams.attachment;result["data"]=streams.data;result["other"]=streams.other;
        return result;
    });
    py::class_<v::video::MediaImportProbe>(m,"MediaImportProbe").def(py::init<>())
        .def("execute",[](const v::video::MediaImportProbe& self,py::bytes bytes){
            auto data=read_bytes(bytes);auto info=take(self.execute(data));py::dict result;
            if(const auto* image=std::get_if<v::image::Info>(&info)){
                result["kind"]="image";result["format"]=image->format;result["width"]=image->width;result["height"]=image->height;
            }else{const auto& video=std::get<v::video::DisplayInfo>(info);
                result["kind"]="video";result["width"]=video.video.width;result["height"]=video.video.height;
                result["codec"]=video.video.codec;result["container"]=video.container;
                result["rotation_degrees"]=video.rotation_degrees;result["audio_stream_count"]=video.audio_stream_count;
            }return result;});
#endif
#if IIVISUALCODEC_PYTHON_ASSET3D
    py::enum_<v::geometry::UpAxis>(m,"UpAxis").value("y",v::geometry::UpAxis::y).value("z",v::geometry::UpAxis::z);
    py::enum_<v::geometry::AuxiliaryTexture>(m,"AuxiliaryTexture")
        .value("bump",v::geometry::AuxiliaryTexture::bump)
        .value("specular_color",v::geometry::AuxiliaryTexture::specular_color)
        .value("opacity",v::geometry::AuxiliaryTexture::opacity)
        .value("shininess",v::geometry::AuxiliaryTexture::shininess)
        .value("self_illumination",v::geometry::AuxiliaryTexture::self_illumination)
        .value("reflectivity",v::geometry::AuxiliaryTexture::reflectivity)
        .value("roughness",v::geometry::AuxiliaryTexture::roughness)
        .value("depth",v::geometry::AuxiliaryTexture::depth);
    py::class_<v::geometry::Transform>(m,"Transform").def(py::init<>()).def_readwrite("matrix",&v::geometry::Transform::matrix);
    py::class_<v::geometry::Texture>(m,"Texture").def(py::init<>()).def_readwrite("name",&v::geometry::Texture::name)
        .def_readwrite("format_hint",&v::geometry::Texture::format_hint)
        .def_property("bytes",[](const v::geometry::Texture& o){return write_bytes(o.bytes);},[](v::geometry::Texture& o,py::bytes b){o.bytes=read_bytes(b);});
    py::class_<v::geometry::Material>(m,"Material").def(py::init<>()).def_readwrite("name",&v::geometry::Material::name)
        .def_readwrite("base_color",&v::geometry::Material::base_color).def_readwrite("metallic",&v::geometry::Material::metallic)
        .def_readwrite("roughness",&v::geometry::Material::roughness).def_readwrite("base_color_texture",&v::geometry::Material::base_color_texture)
        .def_readwrite("double_sided",&v::geometry::Material::double_sided).def_readwrite("alpha_mode",&v::geometry::Material::alpha_mode)
        .def_readwrite("alpha_cutoff",&v::geometry::Material::alpha_cutoff)
        .def_readwrite("auxiliary_textures",&v::geometry::Material::auxiliary_textures);
    py::class_<v::geometry::Node>(m,"Node").def(py::init<>()).def_readwrite("name",&v::geometry::Node::name)
        .def_readwrite("parent",&v::geometry::Node::parent).def_readwrite("transform",&v::geometry::Node::transform).def_readwrite("meshes",&v::geometry::Node::meshes);
    py::class_<v::geometry::Scene>(m,"Scene").def(py::init<>()).def_readwrite("metres_per_unit",&v::geometry::Scene::metres_per_unit)
        .def_readwrite("up_axis",&v::geometry::Scene::up_axis).def_readwrite("meshes",&v::geometry::Scene::meshes)
        .def_readwrite("materials",&v::geometry::Scene::materials).def_readwrite("textures",&v::geometry::Scene::textures).def_readwrite("nodes",&v::geometry::Scene::nodes);
    py::class_<v::geometry::Limits>(m,"GeometryLimits").def(py::init<>())
        .def_readwrite("input_bytes",&v::geometry::Limits::input_bytes)
        .def_readwrite("output_bytes",&v::geometry::Limits::output_bytes)
        .def_readwrite("vertices",&v::geometry::Limits::vertices).def_readwrite("indices",&v::geometry::Limits::indices)
        .def_readwrite("meshes",&v::geometry::Limits::meshes).def_readwrite("nodes",&v::geometry::Limits::nodes)
        .def_readwrite("materials",&v::geometry::Limits::materials).def_readwrite("texture_bytes",&v::geometry::Limits::texture_bytes)
        .def_readwrite("files",&v::geometry::Limits::files).def_readwrite("depth",&v::geometry::Limits::depth);
    py::class_<v::geometry::SolidBooleanLimits>(m,"SolidBooleanLimits").def(py::init<>())
        .def_readwrite("geometry",&v::geometry::SolidBooleanLimits::geometry)
        .def_readwrite("maximum_face_pairs",&v::geometry::SolidBooleanLimits::maximum_face_pairs)
        .def_readwrite("maximum_working_bytes",&v::geometry::SolidBooleanLimits::maximum_working_bytes);
    py::class_<v::geometry::SolidSceneUnion>(m,"SolidSceneUnion").def(py::init<>())
        .def("execute",[](const v::geometry::SolidSceneUnion& self,const v::geometry::Scene& scene,
                          const v::geometry::SolidBooleanLimits& limits) {
            return take(self.execute(scene,limits));
        },py::arg("scene"),py::arg("limits"));
    m.def("unify_scene",[](const v::geometry::Scene& scene) {return take(v::geometry::unify_scene(scene));},py::arg("scene"));
    py::enum_<v::asset3d::Format>(m,"AssetFormat").value("glb",v::asset3d::Format::glb).value("gltf",v::asset3d::Format::gltf)
        .value("obj",v::asset3d::Format::obj).value("stl_binary",v::asset3d::Format::stl_binary).value("stl_ascii",v::asset3d::Format::stl_ascii)
        .value("ply_binary",v::asset3d::Format::ply_binary).value("ply_ascii",v::asset3d::Format::ply_ascii)
        .value("collada",v::asset3d::Format::collada).value("fbx_binary",v::asset3d::Format::fbx_binary);
    py::class_<v::asset3d::File>(m,"AssetFile").def(py::init<>()).def_readwrite("name",&v::asset3d::File::name)
        .def_property("bytes",[](const v::asset3d::File& o){return write_bytes(o.bytes);},[](v::asset3d::File& o,py::bytes b){o.bytes=read_bytes(b);});
    py::class_<v::asset3d::Bundle>(m,"AssetBundle").def(py::init<>()).def_readwrite("main_file",&v::asset3d::Bundle::main_file).def_readwrite("files",&v::asset3d::Bundle::files);
    py::class_<v::asset3d::ImportOptions>(m,"AssetImportOptions").def(py::init<>()).def_readwrite("metres_per_unit",&v::asset3d::ImportOptions::metres_per_unit)
        .def_readwrite("up_axis",&v::asset3d::ImportOptions::up_axis).def_readwrite("generate_normals",&v::asset3d::ImportOptions::generate_normals);
    py::class_<v::asset3d::SceneAssetImportPayloadBuilder>(m,"SceneAssetImportPayloadBuilder").def(py::init<>())
        .def("execute",[](const v::asset3d::SceneAssetImportPayloadBuilder& self,const v::asset3d::Bundle& bundle,v::asset3d::ImportOptions o){return take(self.execute(bundle,o));},py::arg("bundle"),py::arg("options")=v::asset3d::ImportOptions{});
    py::class_<v::asset3d::SceneAssetExportPayloadBuilder>(m,"SceneAssetExportPayloadBuilder").def(py::init<>())
        .def("execute",[](const v::asset3d::SceneAssetExportPayloadBuilder& self,const v::geometry::Scene& scene,v::asset3d::Format format,const std::string& name){return take(self.execute(scene,format,name));});
#endif
}
