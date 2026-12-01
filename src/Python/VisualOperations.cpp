#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include "Pixel_p.h"
#include <algorithm>
#include <iiVisualCodec/ExportOperations.h>
#include <iiVisualCodec/VisionOperations.h>
#include <iiVisualCodec/PanoramaProjectionConverter.h>
#include <iiVisualCodec/ReliefExtrusion.h>
#if IIVISUALCODEC_PYTHON_VIDEO
#include <iiVisualCodec/MediaImportProbe.h>
#endif
#if IIVISUALCODEC_PYTHON_ASSET3D
#include <iiVisualCodec/SceneAssetPayload.h>
#endif

namespace py = pybind11;
namespace v = ii::visual;
namespace {

// Convert native failures at the language boundary without hiding the native
// diagnostic. The native result owns all data returned by these adapters.
template<class T> T take(v::image::Result<T> result) {
    if (!result) throw py::value_error(result.error().message);
    return std::move(*result);
}
std::vector<std::uint8_t> read_bytes(const py::bytes& value) {
    const auto bytes=static_cast<std::string>(value);
    return {bytes.begin(),bytes.end()};
}
py::bytes write_bytes(const std::vector<std::uint8_t>& value) {
    return py::bytes(reinterpret_cast<const char*>(value.data()),value.size());
}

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
        .def_readwrite("material",&v::geometry::Mesh::material).def_readwrite("source_faces",&v::geometry::Mesh::source_faces);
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
    py::class_<v::geometry::VectorPathExtrusion>(m,"VectorPathExtrusion").def(py::init<>())
        .def("execute",[](const v::geometry::VectorPathExtrusion& self,const v::geometry::VectorPath& path,v::geometry::ReliefOptions o){return take(self.execute(path,o));});

#if IIVISUALCODEC_PYTHON_VIDEO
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
    py::class_<v::geometry::Transform>(m,"Transform").def(py::init<>()).def_readwrite("matrix",&v::geometry::Transform::matrix);
    py::class_<v::geometry::Texture>(m,"Texture").def(py::init<>()).def_readwrite("name",&v::geometry::Texture::name)
        .def_readwrite("format_hint",&v::geometry::Texture::format_hint)
        .def_property("bytes",[](const v::geometry::Texture& o){return write_bytes(o.bytes);},[](v::geometry::Texture& o,py::bytes b){o.bytes=read_bytes(b);});
    py::class_<v::geometry::Material>(m,"Material").def(py::init<>()).def_readwrite("name",&v::geometry::Material::name)
        .def_readwrite("base_color",&v::geometry::Material::base_color).def_readwrite("metallic",&v::geometry::Material::metallic)
        .def_readwrite("roughness",&v::geometry::Material::roughness).def_readwrite("base_color_texture",&v::geometry::Material::base_color_texture);
    py::class_<v::geometry::Node>(m,"Node").def(py::init<>()).def_readwrite("name",&v::geometry::Node::name)
        .def_readwrite("parent",&v::geometry::Node::parent).def_readwrite("transform",&v::geometry::Node::transform).def_readwrite("meshes",&v::geometry::Node::meshes);
    py::class_<v::geometry::Scene>(m,"Scene").def(py::init<>()).def_readwrite("metres_per_unit",&v::geometry::Scene::metres_per_unit)
        .def_readwrite("up_axis",&v::geometry::Scene::up_axis).def_readwrite("meshes",&v::geometry::Scene::meshes)
        .def_readwrite("materials",&v::geometry::Scene::materials).def_readwrite("textures",&v::geometry::Scene::textures).def_readwrite("nodes",&v::geometry::Scene::nodes);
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
