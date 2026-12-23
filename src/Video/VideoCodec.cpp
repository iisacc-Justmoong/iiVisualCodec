#include "VideoCodec.h"
#include "Visual_p.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/rational.h>
#include <libavutil/samplefmt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/spherical.h>
#include <libavutil/stereo3d.h>
#include <libswscale/swscale.h>
}
#include <climits>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <memory>
#include <limits>
#include <optional>
#include <numbers>
#include <string_view>
#include <utility>

namespace ii::visual::video {
namespace {
auto failure(std::string message,int code=0) {
    if(code<0){char text[AV_ERROR_MAX_STRING_SIZE]{};av_strerror(code,text,sizeof(text));message+=" : ";message+=text;}
    return detail::error(image::ErrorCode::codec_failure,std::move(message));
}
bool safe_license(){
    const std::string license=avcodec_license(),config=avcodec_configuration();
    return license.find("LGPL")!=std::string::npos && config.find("--enable-gpl")==std::string::npos && config.find("--enable-nonfree")==std::string::npos;
}
struct Input final {
    std::span<const std::uint8_t> bytes;const StreamInput* source=nullptr;
    std::uint64_t position=0,length=0;std::optional<image::Error> sourceError;
    AVFormatContext* format=nullptr;AVIOContext* io=nullptr;
    ~Input(){if(format)avformat_close_input(&format);if(io){av_freep(&io->buffer);avio_context_free(&io);}}
    static int read(void* opaque,std::uint8_t* data,int count){
        auto& self=*static_cast<Input*>(opaque);
        if(count<=0 || self.position>self.length)return AVERROR(EINVAL);
        if(self.position==self.length)return AVERROR_EOF;
        const auto size=static_cast<std::size_t>(std::min<std::uint64_t>(static_cast<unsigned>(count),self.length-self.position));
        if(self.source){
            try {
                auto result=self.source->read_at(self.position,std::span(data,size));
                if(!result){self.sourceError=result.error();return AVERROR(EIO);}
                if(!*result || *result>size){self.sourceError=image::Error{image::ErrorCode::invalid_input,"Video source returned an invalid read length"};return AVERROR(EIO);}
                self.position+=*result;return static_cast<int>(*result);
            } catch(const std::exception& error) {
                self.sourceError=image::Error{image::ErrorCode::codec_failure,error.what()};return AVERROR(EIO);
            } catch(...) {
                self.sourceError=image::Error{image::ErrorCode::codec_failure,"Video source callback failed"};return AVERROR(EIO);
            }
        }
        std::memcpy(data,self.bytes.data()+static_cast<std::size_t>(self.position),size);self.position+=size;return int(size);
    }
    static std::int64_t seek(void* opaque,std::int64_t offset,int whence){
        auto& self=*static_cast<Input*>(opaque);
        whence&=~AVSEEK_FORCE;
        if(whence==AVSEEK_SIZE)return static_cast<std::int64_t>(self.length);
        const auto base=whence==SEEK_SET?std::int64_t{0}:whence==SEEK_CUR?std::int64_t(self.position):whence==SEEK_END?std::int64_t(self.length):-1;
        if(base<0 || offset < -base || offset>std::int64_t(self.length)-base)return AVERROR(EINVAL);
        self.position=static_cast<std::uint64_t>(base+offset);return std::int64_t(self.position);
    }
};
int deny_open(AVFormatContext*,AVIOContext**,const char*,int,AVDictionary**){return AVERROR(EPERM);}
image::Result<std::unique_ptr<Input>> open_input(std::unique_ptr<Input> input,bool audio){
    if(!safe_license())return detail::error(image::ErrorCode::unsupported_format,"Video backend requires a GPL/nonfree-disabled LGPL FFmpeg build");
    if(!input->length)return detail::error(image::ErrorCode::invalid_input,"Empty video input");
    if(input->length>std::uint64_t(INT64_MAX))return detail::error(image::ErrorCode::limit_exceeded,"Video source exceeds the backend offset range");
    auto* buffer=static_cast<std::uint8_t*>(av_malloc(32768));if(!buffer)return failure("Cannot allocate video input buffer");
    input->io=avio_alloc_context(buffer,32768,0,input.get(),Input::read,nullptr,Input::seek);
    if(!input->io){av_free(buffer);return failure("Cannot allocate video input context");}
    input->format=avformat_alloc_context();if(!input->format)return failure("Cannot allocate demuxer");
    input->format->pb=input->io;input->format->flags|=AVFMT_FLAG_CUSTOM_IO;input->format->io_open=deny_open;
    input->format->probesize=std::min<std::int64_t>(std::int64_t(input->length),5*1024*1024);
    input->format->max_analyze_duration=AV_TIME_BASE;
    input->format->max_streams=32;
    AVDictionary* dict=nullptr;
    av_dict_set(&dict,"format_whitelist",audio ? "matroska,webm,mov,avi,wav,mp3,flac,ogg,aac" : "matroska,webm,mov,avi",0);
    av_dict_set(&dict,"protocol_whitelist","",0);
    auto code=avformat_open_input(&input->format,nullptr,nullptr,&dict);av_dict_free(&dict);
    if(input->sourceError)return std::unexpected(*input->sourceError);
    if(code<0)return failure("Cannot open video input",code);
    code=avformat_find_stream_info(input->format,nullptr);
    if(input->sourceError)return std::unexpected(*input->sourceError);
    if(code<0)return failure("Cannot inspect video streams",code);
    return input;
}
image::Result<std::unique_ptr<Input>> open(std::span<const std::uint8_t> bytes,Limits limits,bool audio=false){
    if(bytes.size()>limits.input_bytes)return detail::error(image::ErrorCode::limit_exceeded,"Compressed video exceeds input budget");
    auto input=std::make_unique<Input>();input->bytes=bytes;input->length=bytes.size();
    return open_input(std::move(input),audio);
}
image::Result<std::unique_ptr<Input>> open(const StreamInput& source,bool audio=false){
    if(!source.read_at)return detail::error(image::ErrorCode::invalid_input,"A video source reader is required");
    auto input=std::make_unique<Input>();input->source=&source;input->length=source.length;
    return open_input(std::move(input),audio);
}
Result<Info> information(Input& input,Limits limits,int& index){
    index=av_find_best_stream(input.format,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);
    if(index<0)return detail::error(image::ErrorCode::unsupported_format,"Input has no decodable video stream");
    auto* stream=input.format->streams[index];auto* par=stream->codecpar;
    if(par->width<=0 || par->height<=0 || std::uint64_t(par->width)>limits.image.dimension ||
       std::uint64_t(par->height)>limits.image.dimension || std::uint64_t(par->width)*par->height>limits.image.pixel_bytes/4)
        return detail::error(image::ErrorCode::limit_exceeded,"Video dimensions exceed pixel budget");
    Info info;info.width=par->width;info.height=par->height;
    info.time_base={stream->time_base.num,stream->time_base.den};
    auto rate=av_guess_frame_rate(input.format,stream,nullptr);info.frame_rate={rate.num,rate.den};
    info.duration=stream->duration==AV_NOPTS_VALUE?0:stream->duration;
    info.codec=avcodec_get_name(par->codec_id);
    if(auto* side=av_packet_side_data_get(par->coded_side_data,par->nb_coded_side_data,AV_PKT_DATA_STEREO3D);side && side->size>=sizeof(AVStereo3D)){
        auto* stereo=reinterpret_cast<const AVStereo3D*>(side->data);
        if(stereo->flags&AV_STEREO3D_FLAG_INVERT)return detail::error(image::ErrorCode::unsupported_format,"Inverted stereo eye order is unsupported");
        if(stereo->type==AV_STEREO3D_SIDEBYSIDE)info.spatial.stereo=spatial::StereoLayout::side_by_side;
        else if(stereo->type==AV_STEREO3D_TOPBOTTOM)info.spatial.stereo=spatial::StereoLayout::top_bottom;
        else if(stereo->type!=AV_STEREO3D_2D)return detail::error(image::ErrorCode::unsupported_format,"Unsupported stereo packing");
    }
    if(auto* side=av_packet_side_data_get(par->coded_side_data,par->nb_coded_side_data,AV_PKT_DATA_SPHERICAL);side && side->size>=sizeof(AVSphericalMapping)){
        auto* sphere=reinterpret_cast<const AVSphericalMapping*>(side->data);
        if(sphere->projection!=AV_SPHERICAL_EQUIRECTANGULAR)return detail::error(image::ErrorCode::unsupported_format,"Unsupported spherical projection");
        info.spatial.projection=spatial::Projection::equirectangular;
        // FFmpeg stores Euler angles as signed 16.16 degrees. Convert the
        // yaw/pitch/roll orientation to a camera-to-world quaternion.
        const double factor=std::numbers::pi/(180.0*65536.0*2);
        const double y=sphere->yaw*factor,p=sphere->pitch*factor,r=sphere->roll*factor;
        const double cy=std::cos(y),sy=std::sin(y),cp=std::cos(p),sp=std::sin(p),cr=std::cos(r),sr=std::sin(r);
        info.spatial.pose.rotation={cy*sp*cr+sy*cp*sr,sy*cp*cr-cy*sp*sr,cy*cp*sr-sy*sp*cr,cy*cp*cr+sy*sp*sr};
    }
    if(auto* entry=av_dict_get(stream->metadata,"stereo_mode",nullptr,0)){
        const std::string value=entry->value;
        if(value=="left_right")info.spatial.stereo=spatial::StereoLayout::side_by_side;
        else if(value=="top_bottom")info.spatial.stereo=spatial::StereoLayout::top_bottom;
    }
    return info;
}
struct Context final{AVCodecContext* ptr=nullptr;~Context(){avcodec_free_context(&ptr);}};
struct Packet final{AVPacket* ptr=av_packet_alloc();~Packet(){av_packet_free(&ptr);}};
struct AvFrame final{AVFrame* ptr=av_frame_alloc();~AvFrame(){av_frame_free(&ptr);}};
struct Scaler final{SwsContext* ptr=nullptr;~Scaler(){sws_freeContext(ptr);}};
struct Output final {
    AVFormatContext* format=nullptr;AVIOContext* io=nullptr;std::vector<std::uint8_t> bytes;std::size_t position=0,extent=0,limit=0;bool exceeded=false;
    const StreamOutput* sink=nullptr;std::optional<image::Error> sinkError;
    ~Output(){if(format)avformat_free_context(format);if(io){av_freep(&io->buffer);avio_context_free(&io);}}
    static int write(void* opaque,const std::uint8_t* data,int count){
        auto& self=*static_cast<Output*>(opaque);
        if(count<0 || std::size_t(count)>self.limit-self.position){self.exceeded=true;return AVERROR(ENOSPC);}
        try{
            const auto end=self.position+std::size_t(count);
            if(self.sink){
                auto written=self.sink->write(std::span<const std::uint8_t>(data,static_cast<std::size_t>(count)));
                if(!written){self.sinkError=written.error();return AVERROR(EIO);}
            }else{
                if(end>self.bytes.size())self.bytes.resize(end);
                std::memcpy(self.bytes.data()+self.position,data,count);
            }
            self.position=end;self.extent=std::max(self.extent,end);return count;
        }catch(...){return AVERROR(ENOMEM);}
    }
    static std::int64_t seek(void* opaque,std::int64_t offset,int whence){
        auto& self=*static_cast<Output*>(opaque);if(whence==AVSEEK_SIZE)return std::int64_t(self.extent);whence&=~AVSEEK_FORCE;
        const std::int64_t base=whence==SEEK_SET?0:whence==SEEK_CUR?std::int64_t(self.position):whence==SEEK_END?std::int64_t(self.extent):-1;
        if(base<0 || offset< -base || offset>std::int64_t(self.limit)-base)return AVERROR(EINVAL);
        const auto target=std::size_t(base+offset);
        if(self.sink){
            try {auto moved=self.sink->seek(target);if(!moved){self.sinkError=moved.error();return AVERROR(EIO);}}
            catch(...){return AVERROR(EIO);}
        }
        self.position=target;return std::int64_t(self.position);
    }
};
AVCodecID codec_id(Codec codec){
    switch(codec){case Codec::ffv1:return AV_CODEC_ID_FFV1;case Codec::mpeg4:return AV_CODEC_ID_MPEG4;case Codec::mjpeg:return AV_CODEC_ID_MJPEG;
    case Codec::h264:return AV_CODEC_ID_H264;case Codec::hevc:return AV_CODEC_ID_HEVC;case Codec::vp9:return AV_CODEC_ID_VP9;case Codec::av1:return AV_CODEC_ID_AV1;}
    return AV_CODEC_ID_NONE;
}
const char* container_name(Container c){switch(c){case Container::matroska:return "matroska";case Container::mp4:return "mp4";case Container::mov:return "mov";case Container::avi:return "avi";}return nullptr;}
std::optional<AVRational> constant_rate(std::span<const FrameView> frames,Rational time_base){
    const auto duration=frames.front().duration;
    for(std::size_t i=0;i<frames.size();++i){
        if(frames[i].duration!=duration || (i && frames[i].pts-frames[i-1].pts!=duration))return {};
    }
    if(duration>INT64_MAX/time_base.numerator)return {};
    int numerator=0,denominator=0;
    if(!av_reduce(&numerator,&denominator,time_base.denominator,
                  std::int64_t(time_base.numerator)*duration,INT_MAX))return {};
    return AVRational{numerator,denominator};
}
Result<void> set_spatial(AVStream* stream,const spatial::Metadata& metadata){
    auto valid=spatial::validate(metadata);if(!valid)return valid;
    if(metadata.pose.translation!=std::array<double,3>{} || metadata.pose.rotation!=std::array<double,4>{0,0,0,1})
        return detail::error(image::ErrorCode::unsupported_format,"Video export supports identity spatial pose; transform the view before encoding");
    if(metadata.stereo!=spatial::StereoLayout::mono){
        auto* side=av_packet_side_data_new(&stream->codecpar->coded_side_data,&stream->codecpar->nb_coded_side_data,AV_PKT_DATA_STEREO3D,sizeof(AVStereo3D),0);
        if(!side)return failure("Cannot allocate stereo metadata");
        auto* stereo=reinterpret_cast<AVStereo3D*>(side->data);*stereo={};
        stereo->type=metadata.stereo==spatial::StereoLayout::side_by_side?AV_STEREO3D_SIDEBYSIDE:AV_STEREO3D_TOPBOTTOM;
        // Packing is carried by the Matroska stereo mode / MP4 st3d box.
        // An additional Apple "eyes" box describes native views, not this
        // packing, and FFmpeg would replace st3d with an unspecified layout.
        stereo->view=AV_STEREO3D_VIEW_UNSPEC;
        av_dict_set(&stream->metadata,"stereo_mode",metadata.stereo==spatial::StereoLayout::side_by_side?"left_right":"top_bottom",0);
    }
    if(metadata.projection==spatial::Projection::equirectangular){
        auto* side=av_packet_side_data_new(&stream->codecpar->coded_side_data,&stream->codecpar->nb_coded_side_data,AV_PKT_DATA_SPHERICAL,sizeof(AVSphericalMapping),0);
        if(!side)return failure("Cannot allocate spherical metadata");
        auto* sphere=reinterpret_cast<AVSphericalMapping*>(side->data);*sphere={};sphere->projection=AV_SPHERICAL_EQUIRECTANGULAR;
    }
    return {};
}
}
BackendInfo backend_info(){return {av_version_info(),avcodec_license(),avcodec_configuration()};}
Result<Info> inspect(std::span<const std::uint8_t> bytes,Limits limits)try{
    auto input=open(bytes,limits);if(!input)return std::unexpected(input.error());int index=0;return information(**input,limits,index);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video inspection allocation failed");}
static Result<StreamInventory> stream_inventory(Input& input,Limits limits){
    int index=0;auto info=information(input,limits,index);if(!info)return std::unexpected(info.error());
    StreamInventory result;
    const auto* format=input.format;
    for(unsigned i=0;i<format->nb_streams;++i) {
        const auto* parameters=format->streams[i]->codecpar;
        if(!parameters){++result.other;continue;}
        switch(parameters->codec_type) {
        case AVMEDIA_TYPE_VIDEO:++result.video;break;
        case AVMEDIA_TYPE_AUDIO:++result.audio;break;
        case AVMEDIA_TYPE_SUBTITLE:++result.subtitle;break;
        case AVMEDIA_TYPE_ATTACHMENT:++result.attachment;break;
        case AVMEDIA_TYPE_DATA:++result.data;break;
        default:++result.other;break;
        }
    }
    return result;
}
Result<StreamInventory> inspect_streams(std::span<const std::uint8_t> bytes,Limits limits)try{
    auto input=open(bytes,limits);if(!input)return std::unexpected(input.error());
    return stream_inventory(**input,limits);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video stream inspection allocation failed");}
static Result<DisplayInfo> display_info(Input& input,Limits limits){
    int index=0;auto info=information(input,limits,index);if(!info)return std::unexpected(info.error());
    auto* format=input.format;auto* stream=format->streams[index];auto* parameters=stream->codecpar;
    DisplayInfo result;result.video=std::move(*info);
    const auto aspect=av_guess_sample_aspect_ratio(format,stream,nullptr);
    if(aspect.num>0 && aspect.den>0)result.sample_aspect_ratio={aspect.num,aspect.den};
    if(format->iformat && format->iformat->name)result.container=format->iformat->name;
    if(parameters->format>=0)if(const auto* value=av_get_pix_fmt_name(AVPixelFormat(parameters->format)))result.pixel_format=value;
    for(unsigned i=0;i<format->nb_streams;++i)
        if(format->streams[i]->codecpar && format->streams[i]->codecpar->codec_type==AVMEDIA_TYPE_AUDIO)++result.audio_stream_count;
    if(const auto* tag=av_dict_get(stream->metadata,"rotate",nullptr,0);tag && tag->value){
        std::size_t length=0;
        while(length<=128 && tag->value[length]!='\0')++length;
        if(length>128)return detail::error(image::ErrorCode::limit_exceeded,"Video rotation tag exceeds its byte budget");
        result.rotation_tag.assign(tag->value,length);
    }
    if(const auto* side=av_packet_side_data_get(parameters->coded_side_data,parameters->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX)){
        if(side->size<sizeof(std::int32_t)*result.display_matrix.size())
            return detail::error(image::ErrorCode::invalid_input,"Video display matrix is truncated");
        std::memcpy(result.display_matrix.data(),side->data,sizeof(std::int32_t)*result.display_matrix.size());
        result.rotation_degrees=av_display_rotation_get(result.display_matrix.data());
        if(!std::isfinite(result.rotation_degrees))return detail::error(image::ErrorCode::invalid_input,"Video display matrix is singular");
        result.has_display_matrix=true;
    }
    return result;
}
// Stream indices are scoped to the probed container and are exposed by the
// new range-reader summary without changing the older inventory ABI.
static void stream_indices(Input& input,StreamVideoSummary& summary){
    for(unsigned i=0;i<input.format->nb_streams;++i){
        const auto* parameters=input.format->streams[i]->codecpar;
        if(!parameters)continue;
        if(parameters->codec_type==AVMEDIA_TYPE_VIDEO)summary.video_indices.push_back(i);
        if(parameters->codec_type==AVMEDIA_TYPE_AUDIO)summary.audio_indices.push_back(i);
    }
}
Result<DisplayInfo> inspect_display(std::span<const std::uint8_t> bytes,Limits limits)try{
    auto input=open(bytes,limits);if(!input)return std::unexpected(input.error());
    return display_info(**input,limits);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video display inspection allocation failed");}

Result<StreamVideoSummary> inspect_stream(const StreamInput& source,Limits limits,
                                          const std::function<bool()>& cancelled)try{
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Video inspection was cancelled");
    auto input=open(source);if(!input)return std::unexpected(input.error());
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Video inspection was cancelled");
    auto display=display_info(**input,limits);if(!display)return std::unexpected(display.error());
    auto inventory=stream_inventory(**input,limits);if(!inventory)return std::unexpected(inventory.error());
    StreamVideoSummary summary{std::move(*display),*inventory};stream_indices(**input,summary);
    return summary;
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video inspection allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Video inspection callback failed");}

// The caller keeps Input and the visitor alive. This decoder owns only the
// current frame and backend buffers; no callback or source reference escapes.
// A target PTS is resolved exactly after seeking back to a decodable keyframe.
static Result<StreamVideoSummary> visit_stream(Input& input,const StreamFrameVisitor* visitor,
    std::optional<std::int64_t> target,std::optional<Frame>* found,std::optional<std::int64_t>* next,
    Limits limits,
    const std::function<bool()>& cancelled){
    const auto stopped=[](){return detail::error(image::ErrorCode::cancelled,"Video decoding was cancelled");};
    if(cancelled && cancelled())return stopped();
    auto display=display_info(input,limits);if(!display)return std::unexpected(display.error());
    auto inventory=stream_inventory(input,limits);if(!inventory)return std::unexpected(inventory.error());
    int index=0;auto info=information(input,limits,index);if(!info)return std::unexpected(info.error());
    if(info->time_base.numerator<=0 || info->time_base.denominator<=0)
        return detail::error(image::ErrorCode::unsupported_format,"Video stream has no valid timestamp time base");
    if(info->width>std::uint32_t(INT_MAX/4))
        return detail::error(image::ErrorCode::limit_exceeded,"Video frame stride exceeds the backend range");
    auto* stream=input.format->streams[index];auto* codec=avcodec_find_decoder(stream->codecpar->codec_id);
    if(!codec)return detail::error(image::ErrorCode::unsupported_format,"No decoder for video codec");
    if(target && *target==AV_NOPTS_VALUE)return detail::error(image::ErrorCode::invalid_input,"Video frame timestamp is invalid");
    if(target){
        const auto status=av_seek_frame(input.format,index,*target,AVSEEK_FLAG_BACKWARD);
        if(input.sourceError)return std::unexpected(*input.sourceError);
        if(status<0)return failure("Cannot seek to the requested video timestamp",status);
    }
    Context context{avcodec_alloc_context3(codec)};if(!context.ptr)return failure("Cannot allocate video decoder");
    auto code=avcodec_parameters_to_context(context.ptr,stream->codecpar);if(code<0)return failure("Cannot configure video decoder",code);
    context.ptr->thread_count=1;context.ptr->max_pixels=limits.image.pixel_bytes/4;
    context.ptr->err_recognition=AV_EF_CAREFUL|AV_EF_EXPLODE;
    code=avcodec_open2(context.ptr,codec,nullptr);if(code<0)return failure("Cannot open video decoder",code);
    Packet packet;AvFrame frame;Scaler scaler;if(!packet.ptr || !frame.ptr)return failure("Cannot allocate video frame");
    StreamVideoSummary summary{std::move(*display),*inventory};stream_indices(input,summary);
    std::array<std::int32_t,9> matrix{65536,0,0,0,65536,0,0,0,1073741824};
    constexpr auto matrixBytes=sizeof(std::int32_t)*9;
    const auto* side=av_packet_side_data_get(stream->codecpar->coded_side_data,
        stream->codecpar->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX);
    const bool matrixValid=!side || (side->data && side->size>=matrixBytes);
    if(side && matrixValid)std::memcpy(matrix.data(),side->data,matrixBytes);
    std::optional<std::int64_t> previous;bool done=false;
    auto receive=[&]()->Result<void>{
        for(;;){
            if(cancelled && cancelled())return stopped();
            const auto status=avcodec_receive_frame(context.ptr,frame.ptr);
            if(status==AVERROR(EAGAIN) || status==AVERROR_EOF)return {};
            if(status<0)return failure("Cannot decode video frame",status);
            if(frame.ptr->flags&AV_FRAME_FLAG_CORRUPT)return failure("Corrupt decoded video frame");
            const auto pts=frame.ptr->best_effort_timestamp;
            if(pts==AV_NOPTS_VALUE || (previous && pts<=*previous))
                return detail::error(image::ErrorCode::unsupported_format,"Video requires unique increasing presentation timestamps");
            previous=pts;
            if(frame.ptr->width<=0 || frame.ptr->height<=0 ||
               std::uint32_t(frame.ptr->width)!=info->width || std::uint32_t(frame.ptr->height)!=info->height)
                return detail::error(image::ErrorCode::unsupported_format,"Video frame dimensions changed");
            if(const auto* frameSide=av_frame_get_side_data(frame.ptr,AV_FRAME_DATA_DISPLAYMATRIX))
                if(!matrixValid || !frameSide->data || frameSide->size<matrixBytes ||
                   std::memcmp(frameSide->data,matrix.data(),matrixBytes)!=0)summary.frame_display_matrix_differs=true;
            if(target && pts<*target && !next){av_frame_unref(frame.ptr);continue;}
            if(target && pts>*target){
                if(next && found && *found){*next=pts;done=true;av_frame_unref(frame.ptr);return {};}
                return detail::error(image::ErrorCode::invalid_input,"The requested video timestamp is absent");
            }
            const auto size=std::uint64_t(info->width)*info->height*4;
            if(size>limits.decoded_bytes || size>std::numeric_limits<std::size_t>::max())
                return detail::error(image::ErrorCode::limit_exceeded,"A video frame exceeds the working-memory budget");
            Frame output{{info->width,info->height,std::vector<std::uint8_t>(static_cast<std::size_t>(size))},pts,frame.ptr->duration};
            scaler.ptr=sws_getCachedContext(scaler.ptr,frame.ptr->width,frame.ptr->height,AVPixelFormat(frame.ptr->format),
                frame.ptr->width,frame.ptr->height,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
            if(!scaler.ptr)return failure("Unsupported decoded pixel format");
            std::uint8_t* pixels[]{output.image.rgba.data()};int strides[]{frame.ptr->width*4};
            if(sws_scale(scaler.ptr,frame.ptr->data,frame.ptr->linesize,0,frame.ptr->height,pixels,strides)!=frame.ptr->height)
                return failure("Cannot convert decoded video frame");
            if(target){*found=std::move(output);done=!next;}
            else {
                if(summary.frames==std::numeric_limits<std::uint64_t>::max())
                    return detail::error(image::ErrorCode::limit_exceeded,"Video frame count is unrepresentable");
                auto keepGoing=(*visitor)(summary.frames,output);if(!keepGoing)return std::unexpected(keepGoing.error());
                ++summary.frames;done=!*keepGoing;
            }
            av_frame_unref(frame.ptr);
            if(done)return {};
        }
    };
    for(;;){
        if(cancelled && cancelled())return stopped();
        code=av_read_frame(input.format,packet.ptr);
        if(input.sourceError)return std::unexpected(*input.sourceError);
        if(code<0)break;
        if(packet.ptr->stream_index==index){
            if(packet.ptr->flags&AV_PKT_FLAG_CORRUPT)return failure("Corrupt video packet");
            const auto sent=avcodec_send_packet(context.ptr,packet.ptr);if(sent<0)return failure("Cannot submit video packet",sent);
            auto result=receive();if(!result)return std::unexpected(result.error());
        }
        av_packet_unref(packet.ptr);
        if(done)return summary;
    }
    if(code!=AVERROR_EOF)return failure("Video demuxing failed",code);
    code=avcodec_send_packet(context.ptr,nullptr);if(code<0)return failure("Cannot flush video decoder",code);
    auto result=receive();if(!result)return std::unexpected(result.error());
    if(target && (!found || !*found))return detail::error(image::ErrorCode::invalid_input,"The requested video timestamp is absent");
    if(!target && !summary.frames)return failure("Video contains no complete frames");
    summary.complete=!done;
    return summary;
}

Result<StreamVideoSummary> decode_stream(const StreamInput& source,const StreamFrameVisitor& visitor,
                                        Limits limits,const std::function<bool()>& cancelled)try{
    if(!visitor)return detail::error(image::ErrorCode::invalid_input,"A video frame visitor is required");
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Video decoding was cancelled");
    auto input=open(source);if(!input)return std::unexpected(input.error());
    return visit_stream(**input,&visitor,std::nullopt,nullptr,nullptr,limits,cancelled);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video decoding allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Video decode callback failed");}

Result<Frame> decode_frame_at_pts(const StreamInput& source,std::int64_t pts,Limits limits,
                                 const std::function<bool()>& cancelled)try{
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Video decoding was cancelled");
    auto input=open(source);if(!input)return std::unexpected(input.error());
    std::optional<Frame> found;
    auto result=visit_stream(**input,nullptr,pts,&found,nullptr,limits,cancelled);
    if(!result)return std::unexpected(result.error());
    if(!found)return detail::error(image::ErrorCode::invalid_input,"The requested video timestamp is absent");
    return std::move(*found);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video decoding allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Video decode callback failed");}

Result<TimedStreamFrame> decode_frame_covering_pts(const StreamInput& source,std::int64_t pts,Limits limits,
                                                  const std::function<bool()>& cancelled)try{
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Video decoding was cancelled");
    auto input=open(source);if(!input)return std::unexpected(input.error());
    std::optional<Frame> found;std::optional<std::int64_t> next;
    auto result=visit_stream(**input,nullptr,pts,&found,&next,limits,cancelled);
    if(!result)return std::unexpected(result.error());
    if(!found)return detail::error(image::ErrorCode::invalid_input,"The requested video timestamp is absent");
    return TimedStreamFrame{std::move(*found),next,result->complete,result->frame_display_matrix_differs};
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video decoding allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Video decode callback failed");}

Result<TimedVideo> decode_with_timing(std::span<const std::uint8_t> bytes,Limits limits,
                                     const std::function<bool()>& cancelled)try{
    auto cancelled_error=[](){return detail::error(image::ErrorCode::cancelled,"Video decoding was cancelled");};
    if(cancelled && cancelled())return cancelled_error();
    auto input=open(bytes,limits);if(!input)return std::unexpected(input.error());int index=0;auto info=information(**input,limits,index);if(!info)return std::unexpected(info.error());
    if(cancelled && cancelled())return cancelled_error();
    auto* stream=(*input)->format->streams[index];auto* codec=avcodec_find_decoder(stream->codecpar->codec_id);
    std::array<std::int32_t,9> stream_matrix{65536,0,0,0,65536,0,0,0,1073741824};
    constexpr std::size_t matrix_bytes=9*sizeof(std::int32_t);
    const auto* stream_side=av_packet_side_data_get(stream->codecpar->coded_side_data,
        stream->codecpar->nb_coded_side_data,AV_PKT_DATA_DISPLAYMATRIX);
    const bool stream_matrix_valid=!stream_side || (stream_side->data && stream_side->size>=matrix_bytes);
    if(stream_side && stream_matrix_valid)std::memcpy(stream_matrix.data(),stream_side->data,matrix_bytes);
    if(!codec)return detail::error(image::ErrorCode::unsupported_format,"No decoder for video codec");
    Context context{avcodec_alloc_context3(codec)};if(!context.ptr)return failure("Cannot allocate decoder");
    auto code=avcodec_parameters_to_context(context.ptr,stream->codecpar);if(code<0)return failure("Cannot configure decoder",code);
    context.ptr->thread_count=1;context.ptr->max_pixels=limits.image.pixel_bytes/4;context.ptr->err_recognition=AV_EF_CAREFUL|AV_EF_EXPLODE;
    code=avcodec_open2(context.ptr,codec,nullptr);if(code<0)return failure("Cannot open decoder",code);
    Packet packet;AvFrame frame;Scaler scaler;if(!packet.ptr || !frame.ptr)return failure("Cannot allocate decoded frame");
    TimedVideo timed{{*info,{}},false,false};auto& result=timed.video;std::size_t decoded_size=0,packets=0;
    auto receive=[&]()->Result<void>{
        for(;;){
            if(cancelled && cancelled())return cancelled_error();
            auto status=avcodec_receive_frame(context.ptr,frame.ptr);if(status==AVERROR(EAGAIN)||status==AVERROR_EOF)return {};
            if(status<0)return failure("Cannot decode frame",status);
            if(frame.ptr->width<=0 || frame.ptr->height<=0 || std::uint64_t(frame.ptr->width)>limits.image.dimension ||
               std::uint64_t(frame.ptr->height)>limits.image.dimension || std::uint64_t(frame.ptr->width)*frame.ptr->height>limits.image.pixel_bytes/4)
                return detail::error(image::ErrorCode::limit_exceeded,"Decoded frame exceeds dimensions");
            const auto size=std::size_t(frame.ptr->width)*frame.ptr->height*4;
            if(result.frames.size()>=limits.frames || size>limits.decoded_bytes-decoded_size)
                return detail::error(image::ErrorCode::limit_exceeded,"Video frame count or decoded byte budget exceeded");
            if(frame.ptr->flags&AV_FRAME_FLAG_CORRUPT)return failure("Corrupt decoded video frame");
            if(const auto* side=av_frame_get_side_data(frame.ptr,AV_FRAME_DATA_DISPLAYMATRIX)){
                if(!stream_matrix_valid || !side->data || side->size<matrix_bytes ||
                   std::memcmp(side->data,stream_matrix.data(),matrix_bytes)!=0)
                    timed.frame_display_matrix_differs=true;
            }
            image::Image image{std::uint32_t(frame.ptr->width),std::uint32_t(frame.ptr->height),std::vector<std::uint8_t>(size)};
            scaler.ptr=sws_getCachedContext(scaler.ptr,frame.ptr->width,frame.ptr->height,AVPixelFormat(frame.ptr->format),frame.ptr->width,frame.ptr->height,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
            if(!scaler.ptr)return failure("Unsupported decoded pixel format");
            std::uint8_t* output[]{image.rgba.data()};int strides[]{frame.ptr->width*4};
            if(sws_scale(scaler.ptr,frame.ptr->data,frame.ptr->linesize,0,frame.ptr->height,output,strides)!=frame.ptr->height)return failure("Cannot convert decoded frame");
            auto pts=frame.ptr->best_effort_timestamp;
            if(pts==AV_NOPTS_VALUE){
                timed.used_fallback_timestamps=true;
                if(result.frames.empty())pts=0;
                else{
                    const auto step=std::max<std::int64_t>(1,result.frames.back().duration);
                    if(result.frames.back().pts>INT64_MAX-step)
                        return detail::error(image::ErrorCode::invalid_input,"Synthesized video timestamp overflows");
                    pts=result.frames.back().pts+step;
                }
            }
            result.frames.push_back({std::move(image),pts,frame.ptr->duration});decoded_size+=size;av_frame_unref(frame.ptr);
        }
    };
    for(;;){
        if(cancelled && cancelled())return cancelled_error();
        code=av_read_frame((*input)->format,packet.ptr);if(code<0)break;
        if(++packets>limits.packets)return detail::error(image::ErrorCode::limit_exceeded,"Demuxed packet budget exceeded");
        if(packet.ptr->stream_index==index){
            if(packet.ptr->flags&AV_PKT_FLAG_CORRUPT)return failure("Corrupt encoded video packet");
            auto status=avcodec_send_packet(context.ptr,packet.ptr);if(status<0)return failure("Cannot submit video packet",status);
            auto received=receive();if(!received)return std::unexpected(received.error());
        }
        av_packet_unref(packet.ptr);
    }
    if(code!=AVERROR_EOF)return failure("Video demuxing failed",code);
    code=avcodec_send_packet(context.ptr,nullptr);if(code<0)return failure("Cannot flush video decoder",code);
    auto received=receive();if(!received)return std::unexpected(received.error());
    if(cancelled && cancelled())return cancelled_error();
    if(result.frames.empty())return failure("Video contains no complete frames");
    return timed;
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video decoding allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Video decode callback failed");}
Result<Video> decode(std::span<const std::uint8_t> bytes,Limits limits){
    auto timed=decode_with_timing(bytes,limits);
    if(!timed)return std::unexpected(std::move(timed.error()));
    return std::move(timed->video);
}
struct AudioDecodeState final {
    Audio audio;
    std::uint64_t sample_frames=0,chunks=0;
    bool complete=false;
};
// The caller supplies an open source and optional block visitor. In streaming
// mode only one PCM block is retained; in memory mode aggregate budgets apply.
static Result<AudioDecodeState> decode_audio_impl(Input& input,std::uint32_t stream_index,AudioLimits limits,
    const StreamAudioVisitor* visitor,std::optional<std::int64_t> start_pts,const std::function<bool()>& cancelled){
    const auto stopped=[](){return detail::error(image::ErrorCode::cancelled,"Audio decoding was cancelled");};
    if(cancelled && cancelled())return stopped();
    if(!limits.decoded_bytes || (!visitor && (!limits.input_bytes || !limits.sample_frames || !limits.chunks || !limits.packets)))
        return detail::error(image::ErrorCode::invalid_input,"Audio decode budgets must be positive");
    auto* format=input.format;
    if(stream_index>=format->nb_streams || !format->streams[stream_index] ||
       !format->streams[stream_index]->codecpar || format->streams[stream_index]->codecpar->codec_type!=AVMEDIA_TYPE_AUDIO)
        return detail::error(image::ErrorCode::invalid_input,"The requested container stream is not audio");
    auto* stream=format->streams[stream_index];
    if(stream->time_base.num<=0 || stream->time_base.den<=0)
        return detail::error(image::ErrorCode::invalid_input,"Audio stream has no valid time base");
    if(start_pts){
        if(*start_pts==AV_NOPTS_VALUE)return detail::error(image::ErrorCode::invalid_input,"Audio timestamp is invalid");
        const auto status=av_seek_frame(format,static_cast<int>(stream_index),*start_pts,AVSEEK_FLAG_BACKWARD);
        if(input.sourceError)return std::unexpected(*input.sourceError);
        if(status<0)return failure("Cannot seek to the requested audio timestamp",status);
    }
    const auto* codec=avcodec_find_decoder(stream->codecpar->codec_id);
    if(!codec)return detail::error(image::ErrorCode::unsupported_format,"No decoder for audio codec");
    Context context{avcodec_alloc_context3(codec)};if(!context.ptr)return failure("Cannot allocate audio decoder");
    auto code=avcodec_parameters_to_context(context.ptr,stream->codecpar);if(code<0)return failure("Cannot configure audio decoder",code);
    context.ptr->thread_count=1;context.ptr->pkt_timebase=stream->time_base;
    context.ptr->err_recognition=AV_EF_CAREFUL|AV_EF_EXPLODE;
    code=avcodec_open2(context.ptr,codec,nullptr);if(code<0)return failure("Cannot open audio decoder",code);
    Packet packet;AvFrame frame;if(!packet.ptr || !frame.ptr)return failure("Cannot allocate audio decode buffers");
    AudioDecodeState state;auto& result=state.audio;
    result.time_base={stream->time_base.num,stream->time_base.den};result.codec=avcodec_get_name(stream->codecpar->codec_id);
    AudioStreamInfo streamInfo{0,0,result.time_base,result.codec};
    std::size_t decoded_bytes=0,packets=0;bool endedEarly=false;
    auto receive=[&]()->Result<void>{
        for(;;){
            if(cancelled && cancelled())return stopped();
            const auto status=avcodec_receive_frame(context.ptr,frame.ptr);
            if(status==AVERROR(EAGAIN) || status==AVERROR_EOF)return {};
            if(status<0)return failure("Cannot decode audio frame",status);
            const auto channels=frame.ptr->ch_layout.nb_channels;
            const auto rate=frame.ptr->sample_rate;
            if(frame.ptr->flags&AV_FRAME_FLAG_CORRUPT)return failure("Corrupt decoded audio frame");
            if(channels<1 || channels>2 || rate<8000 || rate>192000 || frame.ptr->nb_samples<=0 ||
               frame.ptr->best_effort_timestamp==AV_NOPTS_VALUE)
                return detail::error(image::ErrorCode::unsupported_format,"Audio requires timed mono/stereo samples at 8000..192000 Hz");
            if(frame.ptr->ch_layout.order==AV_CHANNEL_ORDER_NATIVE &&
               frame.ptr->ch_layout.u.mask!=(channels==1 ? AV_CH_LAYOUT_MONO : AV_CH_LAYOUT_STEREO))
                return detail::error(image::ErrorCode::unsupported_format,"Audio channel layout is not mono or stereo");
            if(frame.ptr->ch_layout.order!=AV_CHANNEL_ORDER_NATIVE && frame.ptr->ch_layout.order!=AV_CHANNEL_ORDER_UNSPEC)
                return detail::error(image::ErrorCode::unsupported_format,"Audio channel order is unsupported");
            if(result.sample_rate && (result.sample_rate!=std::uint32_t(rate) || result.channels!=std::uint32_t(channels)))
                return detail::error(image::ErrorCode::unsupported_format,"Audio format changes within the stream");
            const auto frames=std::size_t(frame.ptr->nb_samples),count=frames*std::size_t(channels);
            if((visitor && count>limits.decoded_bytes/sizeof(float)) || (!visitor &&
               (frames>limits.sample_frames-state.sample_frames || result.chunks.size()>=limits.chunks ||
               count>(limits.decoded_bytes-decoded_bytes)/sizeof(float))))
                return detail::error(image::ErrorCode::limit_exceeded,"Decoded audio exceeds the supplied budget");
            if(frames>std::numeric_limits<std::uint64_t>::max()-state.sample_frames ||
               state.chunks==std::numeric_limits<std::uint64_t>::max())
                return detail::error(image::ErrorCode::limit_exceeded,"Audio sample count is unrepresentable");
            const auto format_value=AVSampleFormat(frame.ptr->format);
            const auto packed=av_get_packed_sample_fmt(format_value);
            const auto bytes_per_sample=av_get_bytes_per_sample(format_value);
            const bool planar=av_sample_fmt_is_planar(format_value)!=0;
            if(bytes_per_sample<=0 || !frame.ptr->extended_data || frame.ptr->linesize[0]<0 ||
               std::size_t(frame.ptr->linesize[0])/std::size_t(bytes_per_sample)<frames*(planar ? 1u : std::size_t(channels)))
                return detail::error(image::ErrorCode::invalid_input,"Decoded audio buffer is incomplete");
            if(packed!=AV_SAMPLE_FMT_U8 && packed!=AV_SAMPLE_FMT_S16 && packed!=AV_SAMPLE_FMT_S32 &&
               packed!=AV_SAMPLE_FMT_S64 && packed!=AV_SAMPLE_FMT_FLT && packed!=AV_SAMPLE_FMT_DBL)
                return detail::error(image::ErrorCode::unsupported_format,"Decoded audio sample format is unsupported");
            AudioChunk chunk;chunk.pts=frame.ptr->best_effort_timestamp;chunk.samples.resize(count);
            for(std::size_t i=0;i<frames;++i)for(int channel=0;channel<channels;++channel){
                const auto* plane=frame.ptr->extended_data[planar ? channel : 0];
                if(!plane)return detail::error(image::ErrorCode::invalid_input,"Decoded audio plane is missing");
                const auto* sample=plane+(planar ? i : i*std::size_t(channels)+std::size_t(channel))*std::size_t(bytes_per_sample);
                double value=0;
                switch(packed){
                case AV_SAMPLE_FMT_U8:value=(double(*sample)-128.)/128.;break;
                case AV_SAMPLE_FMT_S16:{std::int16_t v;std::memcpy(&v,sample,sizeof(v));value=double(v)/32768.;break;}
                case AV_SAMPLE_FMT_S32:{std::int32_t v;std::memcpy(&v,sample,sizeof(v));value=double(v)/2147483648.;break;}
                case AV_SAMPLE_FMT_S64:{std::int64_t v;std::memcpy(&v,sample,sizeof(v));value=double(v)/9223372036854775808.;break;}
                case AV_SAMPLE_FMT_FLT:{float v;std::memcpy(&v,sample,sizeof(v));value=v;break;}
                case AV_SAMPLE_FMT_DBL:{double v;std::memcpy(&v,sample,sizeof(v));value=v;break;}
                default:break;
                }
                if(!std::isfinite(value) || std::abs(value)>std::numeric_limits<float>::max())
                    return detail::error(image::ErrorCode::invalid_input,"Decoded audio contains a non-finite sample");
                chunk.samples[i*std::size_t(channels)+std::size_t(channel)]=float(value);
            }
            result.sample_rate=std::uint32_t(rate);result.channels=std::uint32_t(channels);
            streamInfo.sample_rate=result.sample_rate;streamInfo.channels=result.channels;
            state.sample_frames+=frames;++state.chunks;
            if(visitor){
                auto keepGoing=(*visitor)(streamInfo,chunk);if(!keepGoing)return std::unexpected(keepGoing.error());
                endedEarly=!*keepGoing;
            }else {decoded_bytes+=count*sizeof(float);result.chunks.push_back(std::move(chunk));}
            av_frame_unref(frame.ptr);
            if(endedEarly)return {};
        }
    };
    for(;;){
        if(cancelled && cancelled())return stopped();
        code=av_read_frame(format,packet.ptr);
        if(input.sourceError)return std::unexpected(*input.sourceError);
        if(code<0)break;
        if(!visitor && ++packets>limits.packets)return detail::error(image::ErrorCode::limit_exceeded,"Audio packet budget exceeded");
        if(packet.ptr->stream_index==int(stream_index)){
            if(packet.ptr->flags&AV_PKT_FLAG_CORRUPT)return failure("Corrupt encoded audio packet");
            const auto sent=avcodec_send_packet(context.ptr,packet.ptr);if(sent<0)return failure("Cannot submit audio packet",sent);
            auto received=receive();if(!received)return std::unexpected(received.error());
        }
        av_packet_unref(packet.ptr);
        if(endedEarly)return state;
    }
    if(code!=AVERROR_EOF)return failure("Audio demuxing failed",code);
    code=avcodec_send_packet(context.ptr,nullptr);if(code<0)return failure("Cannot flush audio decoder",code);
    auto received=receive();if(!received)return std::unexpected(received.error());
    if(cancelled && cancelled())return stopped();
    if(!state.chunks)return failure("Audio contains no complete samples");
    state.complete=!endedEarly;
    return state;
}
Result<Audio> decode_audio(std::span<const std::uint8_t> bytes,std::uint32_t stream_index,AudioLimits limits,
                           const std::function<bool()>& cancelled)try{
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Audio decoding was cancelled");
    if(!limits.input_bytes || !limits.decoded_bytes || !limits.sample_frames || !limits.chunks || !limits.packets)
        return detail::error(image::ErrorCode::invalid_input,"Audio decode budgets must be positive");
    Limits inputLimits;inputLimits.input_bytes=limits.input_bytes;
    auto input=open(bytes,inputLimits,true);if(!input)return std::unexpected(input.error());
    auto state=decode_audio_impl(**input,stream_index,limits,nullptr,std::nullopt,cancelled);
    if(!state)return std::unexpected(state.error());
    return std::move(state->audio);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Audio decoding allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Audio decode callback failed");}
Result<StreamAudioSummary> decode_audio_stream(const StreamInput& source,std::uint32_t stream_index,
    const StreamAudioVisitor& visitor,std::optional<std::int64_t> start_pts,std::size_t max_block_bytes,
    const std::function<bool()>& cancelled)try{
    if(!visitor || !max_block_bytes)return detail::error(image::ErrorCode::invalid_input,"An audio visitor and positive block budget are required");
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Audio decoding was cancelled");
    auto input=open(source,true);if(!input)return std::unexpected(input.error());
    AudioLimits limits;limits.decoded_bytes=max_block_bytes;
    auto state=decode_audio_impl(**input,stream_index,limits,&visitor,start_pts,cancelled);
    if(!state)return std::unexpected(state.error());
    return StreamAudioSummary{{state->audio.sample_rate,state->audio.channels,state->audio.time_base,
        std::move(state->audio.codec)},state->sample_frames,state->chunks,state->complete};
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Audio decoding allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Audio decode callback failed");}
// The inputs and optional sink are borrowed only during this synchronous call.
// Without a sink the established APIs retain their bounded in-memory result.
static Result<std::vector<std::uint8_t>> encode_impl(std::span<const FrameView> frames,
        std::optional<AudioView> audio,EncodeOptions options,Limits limits,AudioLimits audioLimits,
        const FrameProducer* producer=nullptr,std::size_t generatedCount=0,const StreamOutput* sink=nullptr,
        const StreamAudio* streamAudio=nullptr,const std::function<bool()>* cancelled=nullptr)try{
    if(!safe_license())return detail::error(image::ErrorCode::unsupported_format,"Video backend requires an LGPL build without GPL/nonfree options");
    if(frames.empty() || options.time_base.numerator<=0 || options.time_base.denominator<=0 || options.bit_rate<=0 || !container_name(options.container))
        return detail::error(image::ErrorCode::invalid_input,"Invalid video frames, time base, bitrate or container");
    const auto count=generatedCount?generatedCount:frames.size();
    if(count>std::size_t(INT64_MAX) || (!sink && (count>limits.frames || limits.output_bytes>std::size_t(INT64_MAX))))
        return detail::error(image::ErrorCode::limit_exceeded,"Video output or frame count exceeds budget");
    if((generatedCount && !producer) || (sink && (!sink->write || !sink->seek)) || (audio && streamAudio))
        return detail::error(image::ErrorCode::invalid_input,"Invalid streaming source or sink");
    if(cancelled && *cancelled && (*cancelled)())return detail::error(image::ErrorCode::cancelled,"Video encoding canceled");
    const auto width=frames[0].image.width,height=frames[0].image.height;std::size_t total=0;
    for(std::size_t i=0;i<frames.size();++i){
        auto step=detail::stride(frames[i].image,limits.image);if(!step)return std::unexpected(step.error());
        const auto size=std::size_t(width)*height*4;
        if(!producer || i==0){
            // A generated sequence keeps its first and current images alive;
            // the remaining FrameViews hold timestamps, not pixel buffers.
            const auto copies=producer && count>1?std::size_t{2}:std::size_t{1};
            if(size>(limits.decoded_bytes-total)/copies)return detail::error(image::ErrorCode::limit_exceeded,"Input video pixels exceed byte budget");
            total+=size*copies;
        }
        if(frames[i].image.width!=width || frames[i].image.height!=height || frames[i].pts<0 || frames[i].duration<=0 ||
           frames[i].pts>INT64_MAX-frames[i].duration || (i && frames[i].pts<=frames[i-1].pts))
            return detail::error(image::ErrorCode::invalid_input,"Frames require fixed dimensions and increasing nonnegative timestamps");
    }
    if(audio){
        if(audio->samples.empty() || (audio->channels!=1 && audio->channels!=2) ||
           audio->sample_rate<8000 || audio->sample_rate>192000 || audio->bit_rate<=0 ||
           audio->samples.size()%audio->channels ||
           !std::ranges::all_of(audio->samples,[](float sample){return std::isfinite(sample);}))
            return detail::error(image::ErrorCode::invalid_input,"Audio requires finite interleaved mono or stereo PCM");
        const auto samples=audio->samples.size()/audio->channels;
        if(samples>audioLimits.sample_frames || samples>std::size_t(INT64_MAX) ||
           audio->samples.size()>audioLimits.decoded_bytes/sizeof(float) ||
           audio->samples.size()>(limits.decoded_bytes-total)/sizeof(float))
            return detail::error(image::ErrorCode::limit_exceeded,"Audio input exceeds the supplied budget");
    }
    if(streamAudio && (!streamAudio->produce || !streamAudio->sample_frames ||
       streamAudio->sample_frames>std::uint64_t(INT64_MAX) || (streamAudio->channels!=1 && streamAudio->channels!=2) ||
       streamAudio->sample_rate<8000 || streamAudio->sample_rate>192000 || streamAudio->bit_rate<=0))
        return detail::error(image::ErrorCode::invalid_input,"Invalid streaming audio source");
    const bool hasAudio=audio.has_value() || streamAudio;
    const auto audioRate=streamAudio?streamAudio->sample_rate:audio?audio->sample_rate:0;
    const auto audioChannels=streamAudio?streamAudio->channels:audio?audio->channels:0;
    const auto audioBitrate=streamAudio?streamAudio->bit_rate:audio?audio->bit_rate:0;
    const std::uint64_t audioTotal=streamAudio?streamAudio->sample_frames:audio?audio->samples.size()/audio->channels:0;
    auto valid=spatial::validate(options.spatial);if(!valid)return std::unexpected(valid.error());
    const auto eye_width=width/(options.spatial.stereo==spatial::StereoLayout::side_by_side?2:1);
    const auto eye_height=height/(options.spatial.stereo==spatial::StereoLayout::top_bottom?2:1);
    if((options.spatial.stereo==spatial::StereoLayout::side_by_side && width%2) || (options.spatial.stereo==spatial::StereoLayout::top_bottom && height%2) ||
       (options.spatial.projection==spatial::Projection::equirectangular && std::uint64_t(eye_height)*2!=eye_width))
        return detail::error(image::ErrorCode::invalid_input,"Invalid packed stereo or panorama aspect ratio");
    if(options.container==Container::avi && (options.spatial.stereo!=spatial::StereoLayout::mono || options.spatial.projection!=spatial::Projection::rectilinear))
        return detail::error(image::ErrorCode::unsupported_format,"AVI cannot carry the spatial metadata contract");
    if(options.container==Container::mov && options.spatial.stereo!=spatial::StereoLayout::mono)
        return detail::error(image::ErrorCode::unsupported_format,"Packed stereo export requires MP4 or Matroska; MOV native view metadata does not retain the packing layout");
    const auto id=codec_id(options.codec);
    const auto* codec=options.codec==Codec::h264?avcodec_find_encoder_by_name("libopenh264"):nullptr;
    if(!codec)codec=avcodec_find_encoder(id);
    if(!codec)return detail::error(image::ErrorCode::unsupported_format,"Requested encoder is unavailable in the selected backend");
    if(std::string_view(codec->name)=="libopenh264" && (width<16 || height<16))
        return detail::error(image::ErrorCode::invalid_input,"The OpenH264 encoder requires width and height of at least 16 pixels");
    Output output;output.sink=sink;output.limit=sink?std::min<std::size_t>(SIZE_MAX,INT64_MAX):limits.output_bytes;
    auto code=avformat_alloc_output_context2(&output.format,nullptr,container_name(options.container),nullptr);if(code<0 || !output.format)return failure("Cannot create video container",code);
    // AAC packets begin before zero because the encoder needs priming. In a
    // fragmented MP4, shifting timestamps after the first video packet has
    // already been accepted stretches that first frame and desynchronizes the
    // tracks. Keep the original timestamps and let the delayed movie header
    // carry the audio edit that aligns the decoded samples with video time.
    if(sink)output.format->avoid_negative_ts=AVFMT_AVOID_NEG_TS_DISABLED;
    // FFmpeg gates the established Spherical Video v2 st3d/sv3d MP4 boxes
    // behind its unofficial-extensions mode. Without this, the muxer silently
    // omits the metadata even when the codec parameters contain it.
    if(options.container==Container::mp4 && (options.spatial.stereo!=spatial::StereoLayout::mono || options.spatial.projection!=spatial::Projection::rectilinear))
        output.format->strict_std_compliance=FF_COMPLIANCE_UNOFFICIAL;
    if(avformat_query_codec(output.format->oformat,id,FF_COMPLIANCE_NORMAL)==0)return detail::error(image::ErrorCode::unsupported_format,"Codec is unsupported in the requested container");
    auto* buffer=static_cast<std::uint8_t*>(av_malloc(32768));if(!buffer)return failure("Cannot allocate encoded output");
    output.io=avio_alloc_context(buffer,32768,1,&output,nullptr,Output::write,Output::seek);if(!output.io){av_free(buffer);return failure("Cannot allocate output context");}
    output.format->pb=output.io;output.format->flags|=AVFMT_FLAG_CUSTOM_IO;output.format->io_open=deny_open;
    auto* stream=avformat_new_stream(output.format,nullptr);if(!stream)return failure("Cannot allocate encoded stream");
    Context context{avcodec_alloc_context3(codec)};if(!context.ptr)return failure("Cannot allocate encoder");
    context.ptr->width=width;context.ptr->height=height;context.ptr->time_base={options.time_base.numerator,options.time_base.denominator};
    const auto rate=generatedCount?std::optional(AVRational{options.time_base.denominator,options.time_base.numerator}):constant_rate(frames,options.time_base);
    context.ptr->framerate=rate.value_or(AVRational{options.time_base.denominator,options.time_base.numerator});context.ptr->bit_rate=options.bit_rate;
    context.ptr->thread_count=1;context.ptr->gop_size=12;context.ptr->max_b_frames=0;
    if(std::string_view(codec->name)=="libopenh264")context.ptr->profile=AV_PROFILE_H264_BASELINE;
    context.ptr->pix_fmt=options.codec==Codec::ffv1?AV_PIX_FMT_BGRA:options.codec==Codec::mjpeg?AV_PIX_FMT_YUVJ420P:AV_PIX_FMT_YUV420P;
    if(context.ptr->pix_fmt==AV_PIX_FMT_YUV420P || context.ptr->pix_fmt==AV_PIX_FMT_YUVJ420P){if(width%2 || height%2)return detail::error(image::ErrorCode::invalid_input,"4:2:0 encoders require even dimensions");}
    if(output.format->oformat->flags&AVFMT_GLOBALHEADER)context.ptr->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
    code=avcodec_open2(context.ptr,codec,nullptr);if(code<0)return failure("Cannot open video encoder",code);
    stream->time_base=context.ptr->time_base;if(rate)stream->avg_frame_rate=*rate;
    code=avcodec_parameters_from_context(stream->codecpar,context.ptr);if(code<0)return failure("Cannot export codec parameters",code);
    auto metadata=set_spatial(stream,options.spatial);if(!metadata)return std::unexpected(metadata.error());
    Context audioContext;AVStream* audioStream=nullptr;
    if(hasAudio){
        const auto* audioCodec=avcodec_find_encoder(AV_CODEC_ID_AAC);
        if(!audioCodec || avformat_query_codec(output.format->oformat,AV_CODEC_ID_AAC,FF_COMPLIANCE_NORMAL)==0)
            return detail::error(image::ErrorCode::unsupported_format,"AAC audio encoding is unavailable for this container");
        audioStream=avformat_new_stream(output.format,nullptr);if(!audioStream)return failure("Cannot allocate audio stream");
        audioContext.ptr=avcodec_alloc_context3(audioCodec);if(!audioContext.ptr)return failure("Cannot allocate audio encoder");
        audioContext.ptr->sample_rate=static_cast<int>(audioRate);
        audioContext.ptr->time_base={1,static_cast<int>(audioRate)};
        audioContext.ptr->sample_fmt=AV_SAMPLE_FMT_FLTP;audioContext.ptr->bit_rate=audioBitrate;
        audioContext.ptr->thread_count=1;
        av_channel_layout_default(&audioContext.ptr->ch_layout,static_cast<int>(audioChannels));
        if(output.format->oformat->flags&AVFMT_GLOBALHEADER)audioContext.ptr->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
        code=avcodec_open2(audioContext.ptr,audioCodec,nullptr);if(code<0)return failure("Cannot open AAC encoder",code);
        if(audioContext.ptr->frame_size<=0 || audioContext.ptr->sample_fmt!=AV_SAMPLE_FMT_FLTP)
            return detail::error(image::ErrorCode::unsupported_format,"AAC encoder does not support the requested PCM format");
        audioStream->time_base=audioContext.ptr->time_base;
        code=avcodec_parameters_from_context(audioStream->codecpar,audioContext.ptr);
        if(code<0)return failure("Cannot export audio codec parameters",code);
    }
    // The ordinary MP4 muxer retains an index entry for every packet until the
    // trailer. Fragments plus a bounded GOP let long streams publish their
    // indexes incrementally; omit the optional final random-access index. The
    // delayed header can account for the initial negative AAC packet without
    // keeping the full sequence or corrupting video presentation times.
    AVDictionary* muxOptions=nullptr;
    if(sink)av_dict_set(&muxOptions,"movflags","+delay_moov+frag_keyframe+default_base_moof+skip_trailer",0);
    code=avformat_write_header(output.format,&muxOptions);av_dict_free(&muxOptions);
    if(code<0){if(output.sinkError)return std::unexpected(*output.sinkError);
        return output.exceeded?detail::error(image::ErrorCode::limit_exceeded,"Encoded output exceeds byte budget"):failure("Cannot write video header",code);}
    Packet packet;AvFrame frame;Scaler scaler;if(!packet.ptr || !frame.ptr)return failure("Cannot allocate encoder frame");
    frame.ptr->width=width;frame.ptr->height=height;frame.ptr->format=context.ptr->pix_fmt;
    code=av_frame_get_buffer(frame.ptr,32);if(code<0)return failure("Cannot allocate encoder pixels",code);
    auto drain=[&]()->Result<void>{for(;;){
        auto status=avcodec_receive_packet(context.ptr,packet.ptr);if(status==AVERROR(EAGAIN)||status==AVERROR_EOF)return {};
        if(status<0)return failure("Cannot receive encoded packet",status);
        if(packet.ptr->duration<=0 && generatedCount)packet.ptr->duration=1;
        else if(packet.ptr->duration<=0){
            auto found=std::lower_bound(frames.begin(),frames.end(),packet.ptr->pts,[](const FrameView& frame,std::int64_t pts){return frame.pts<pts;});
            packet.ptr->duration=found!=frames.end() && found->pts==packet.ptr->pts?found->duration:1;
        }
        av_packet_rescale_ts(packet.ptr,context.ptr->time_base,stream->time_base);packet.ptr->stream_index=stream->index;
        status=av_interleaved_write_frame(output.format,packet.ptr);av_packet_unref(packet.ptr);
        if(status<0){if(output.sinkError)return std::unexpected(*output.sinkError);
            return output.exceeded?detail::error(image::ErrorCode::limit_exceeded,"Encoded output exceeds byte budget"):failure("Cannot write encoded packet",status);}
    }};
    AvFrame audioFrame;std::uint64_t audioPosition=0;
    if(hasAudio){
        if(!audioFrame.ptr)return failure("Cannot allocate audio frame");
        audioFrame.ptr->nb_samples=audioContext.ptr->frame_size;
        audioFrame.ptr->format=audioContext.ptr->sample_fmt;
        audioFrame.ptr->sample_rate=audioContext.ptr->sample_rate;
        code=av_channel_layout_copy(&audioFrame.ptr->ch_layout,&audioContext.ptr->ch_layout);
        if(code<0)return failure("Cannot prepare audio channel layout",code);
        code=av_frame_get_buffer(audioFrame.ptr,0);if(code<0)return failure("Cannot allocate audio samples",code);
    }
    auto drainAudio=[&]()->Result<void>{for(;;){
        const auto received=avcodec_receive_packet(audioContext.ptr,packet.ptr);
        if(received==AVERROR(EAGAIN)||received==AVERROR_EOF)return {};
        if(received<0)return failure("Cannot receive encoded audio",received);
        av_packet_rescale_ts(packet.ptr,audioContext.ptr->time_base,audioStream->time_base);
        packet.ptr->stream_index=audioStream->index;
        const auto written=av_interleaved_write_frame(output.format,packet.ptr);av_packet_unref(packet.ptr);
        if(written<0){if(output.sinkError)return std::unexpected(*output.sinkError);
            return output.exceeded?detail::error(image::ErrorCode::limit_exceeded,"Encoded output exceeds byte budget"):failure("Cannot write encoded audio",written);}
    }};
    auto submitAudio=[&]()->Result<void>{
        if(cancelled && *cancelled && (*cancelled)())return detail::error(image::ErrorCode::cancelled,"Video encoding canceled");
        const auto block=static_cast<std::size_t>(std::min<std::uint64_t>(audioContext.ptr->frame_size,audioTotal-audioPosition));
        audioFrame.ptr->nb_samples=audioContext.ptr->frame_size;
        auto status=av_frame_make_writable(audioFrame.ptr);if(status<0)return failure("Cannot reuse audio frame",status);
        std::vector<float> streamed;
        if(streamAudio){
            if(block>(limits.decoded_bytes-total)/(audioChannels*sizeof(float)))
                return detail::error(image::ErrorCode::limit_exceeded,"Streaming audio block exceeds the working-memory budget");
            streamed.resize(block*audioChannels);
            auto produced=streamAudio->produce(audioPosition,streamed);if(!produced)return std::unexpected(produced.error());
            if(!std::ranges::all_of(streamed,[](float sample){return std::isfinite(sample);}))
                return detail::error(image::ErrorCode::invalid_input,"Streaming audio contains non-finite samples");
        }
        for(std::size_t channel=0;channel<audioChannels;++channel){
            auto* destination=reinterpret_cast<float*>(audioFrame.ptr->extended_data[channel]);
            for(std::size_t i=0;i<block;++i)destination[i]=streamAudio?streamed[i*audioChannels+channel]:
                audio->samples[(static_cast<std::size_t>(audioPosition)+i)*audioChannels+channel];
        }
        audioFrame.ptr->nb_samples=static_cast<int>(block);audioFrame.ptr->pts=static_cast<std::int64_t>(audioPosition);
        status=avcodec_send_frame(audioContext.ptr,audioFrame.ptr);if(status<0)return failure("Cannot submit audio frame",status);
        audioPosition+=block;return drainAudio();
    };
    for(std::size_t index=0;index<count;++index){
        if(cancelled && *cancelled && (*cancelled)())return detail::error(image::ErrorCode::cancelled,"Video encoding canceled");
        auto source=generatedCount?FrameView{frames.front().image,static_cast<std::int64_t>(index),1}:frames[index];
        std::optional<image::Image> generated;
        if(producer && index){
            auto next=(*producer)(index);if(!next)return std::unexpected(next.error());
            generated.emplace(std::move(*next));
            if(generated->width!=width || generated->height!=height ||
               generated->rgba.size()!=std::size_t(width)*height*4)
                return detail::error(image::ErrorCode::invalid_input,"Generated video frame dimensions or RGBA bytes changed");
            source.image=generated->view();
        }
        code=av_frame_make_writable(frame.ptr);if(code<0)return failure("Cannot reuse encoder frame",code);
        auto step=detail::stride(source.image,limits.image);if(!step)return std::unexpected(step.error());
        if(*step>INT_MAX)return detail::error(image::ErrorCode::limit_exceeded,"Video input stride exceeds backend range");
        const auto format=source.image.format==image::PixelFormat::rgb8?AV_PIX_FMT_RGB24:AV_PIX_FMT_RGBA;
        scaler.ptr=sws_getCachedContext(scaler.ptr,width,height,format,width,height,context.ptr->pix_fmt,SWS_BILINEAR,nullptr,nullptr,nullptr);
        if(!scaler.ptr)return failure("Cannot create encoder colour converter");
        const std::uint8_t* data[]{source.image.pixels.data()};int strides[]{int(*step)};
        if(sws_scale(scaler.ptr,data,strides,0,height,frame.ptr->data,frame.ptr->linesize)!=int(height))return failure("Cannot convert encoder pixels");
        frame.ptr->pts=source.pts;frame.ptr->duration=source.duration;
        code=avcodec_send_frame(context.ptr,frame.ptr);if(code<0)return failure("Cannot submit encoder frame",code);
        auto drained=drain();if(!drained)return std::unexpected(drained.error());
        while(hasAudio && audioPosition<audioTotal &&
              av_compare_ts(static_cast<std::int64_t>(audioPosition),audioContext.ptr->time_base,
                            source.pts+source.duration,context.ptr->time_base)<0){
            auto submitted=submitAudio();if(!submitted)return std::unexpected(submitted.error());
        }
    }
    code=avcodec_send_frame(context.ptr,nullptr);if(code<0)return failure("Cannot flush video encoder",code);
    auto drained=drain();if(!drained)return std::unexpected(drained.error());
    if(hasAudio){
        while(audioPosition<audioTotal){auto submitted=submitAudio();if(!submitted)return std::unexpected(submitted.error());}
        code=avcodec_send_frame(audioContext.ptr,nullptr);if(code<0)return failure("Cannot flush audio encoder",code);
        auto audioDrained=drainAudio();if(!audioDrained)return std::unexpected(audioDrained.error());
    }
    if(cancelled && *cancelled && (*cancelled)())return detail::error(image::ErrorCode::cancelled,"Video encoding canceled");
    code=av_write_trailer(output.format);avio_flush(output.io);
    if(output.sinkError)return std::unexpected(*output.sinkError);
    if(output.exceeded)return detail::error(image::ErrorCode::limit_exceeded,"Encoded output exceeds byte budget");
    if(code<0 || output.io->error<0)return failure("Cannot finish video container",code<0?code:output.io->error);
    return std::move(output.bytes);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Video encoding allocation failed");}
Result<std::vector<std::uint8_t>> encode(std::span<const FrameView> frames,EncodeOptions options,Limits limits){
    return encode_impl(frames,std::nullopt,std::move(options),limits,{});
}
Result<std::vector<std::uint8_t>> encode_with_audio(std::span<const FrameView> frames,AudioView audio,
        EncodeOptions options,Limits limits,AudioLimits audioLimits){
    return encode_impl(frames,audio,std::move(options),limits,audioLimits);
}
Result<std::vector<std::uint8_t>> encode_sequence(std::uint32_t width,std::uint32_t height,
        std::size_t count,const FrameProducer& producer,std::optional<AudioView> audio,
        EncodeOptions options,Limits limits,AudioLimits audioLimits)try{
    if(!producer || !count || !width || !height)
        return detail::error(image::ErrorCode::invalid_input,"A video frame producer, dimensions and frame count are required");
    if(count>limits.frames || count>std::size_t(INT64_MAX) || width>limits.image.dimension || height>limits.image.dimension ||
       std::uint64_t(width)*height>limits.image.pixel_bytes/4 ||
       std::uint64_t(width)*height>limits.decoded_bytes/(count>1?8:4))
        return detail::error(image::ErrorCode::limit_exceeded,"Generated video dimensions or frame count exceed the budget");
    auto first=producer(0);if(!first)return std::unexpected(first.error());
    if(first->width!=width || first->height!=height || first->rgba.size()!=std::size_t(width)*height*4)
        return detail::error(image::ErrorCode::invalid_input,"Generated video frame dimensions or RGBA bytes are invalid");
    std::vector<FrameView> metadata;metadata.reserve(count);
    for(std::size_t index=0;index<count;++index)
        metadata.push_back({first->view(),static_cast<std::int64_t>(index),1});
    return encode_impl(metadata,audio,std::move(options),limits,audioLimits,&producer);
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Generated video allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Video frame producer failed");}

Result<void> encode_sequence_stream(std::uint32_t width,std::uint32_t height,std::size_t count,
        const FrameProducer& producer,const StreamOutput& sink,std::optional<StreamAudio> audio,
        EncodeOptions options,Limits limits,const std::function<bool()>& cancelled)try{
    if(!producer || !sink.write || !sink.seek || !count || !width || !height)
        return detail::error(image::ErrorCode::invalid_input,"A frame producer, dimensions and seekable sink are required");
    if(options.container!=Container::mp4)
        return detail::error(image::ErrorCode::unsupported_format,"Streaming video requires fragmented MP4");
    if(count>std::size_t(INT64_MAX) || width>limits.image.dimension || height>limits.image.dimension ||
       std::uint64_t(width)*height>limits.image.pixel_bytes/4 ||
       std::uint64_t(width)*height>limits.decoded_bytes/(count>1?8:4))
        return detail::error(image::ErrorCode::limit_exceeded,"Video dimensions exceed the streaming working-memory budget");
    if(cancelled && cancelled())return detail::error(image::ErrorCode::cancelled,"Video encoding canceled");
    auto first=producer(0);if(!first)return std::unexpected(first.error());
    if(first->width!=width || first->height!=height || first->rgba.size()!=std::size_t(width)*height*4)
        return detail::error(image::ErrorCode::invalid_input,"Generated video frame dimensions or RGBA bytes are invalid");
    const FrameView initial{first->view(),0,1};
    auto encoded=encode_impl(std::span(&initial,1),std::nullopt,std::move(options),limits,{},
                             &producer,count,&sink,audio?&*audio:nullptr,&cancelled);
    if(!encoded)return std::unexpected(encoded.error());
    return {};
}catch(const std::bad_alloc&){return detail::error(image::ErrorCode::limit_exceeded,"Streaming video allocation failed");}
 catch(const std::exception& error){return detail::error(image::ErrorCode::codec_failure,error.what());}
 catch(...){return detail::error(image::ErrorCode::codec_failure,"Streaming video callback failed");}
}
