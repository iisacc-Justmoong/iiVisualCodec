#include <iiVisualCodec/VideoCodec.h>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <cstring>
using namespace ii::visual;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while(false)
int main(int argc,char** argv) {
    const auto backend=video::backend_info();
    CHECK(backend.license.find("LGPL")!=std::string::npos);
    CHECK(backend.configuration.find("--enable-gpl")==std::string::npos);
    image::Image image{16,16,std::vector<std::uint8_t>(16*16*4)};
    for(std::size_t i=0;i<image.rgba.size();i+=4){image.rgba[i]=47;image.rgba[i+1]=81;image.rgba[i+2]=129;image.rgba[i+3]=255;}
    std::vector<video::FrameView> frames{{image.view(),0,1},{image.view(),1,1},{image.view(),3,1}};
    video::EncodeOptions options;options.time_base={1,30};
    auto bytes=video::encode(frames,options);if(!bytes)std::cerr<<bytes.error().message<<'\n';CHECK(bytes);
    auto save=[&](const char* name,const std::vector<std::uint8_t>& data){if(argc==2){std::filesystem::create_directories(argv[1]);std::ofstream out(std::filesystem::path(argv[1])/name,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size());CHECK(out.good());}};
    save("lossless.mkv",*bytes);
    auto info=video::inspect(*bytes);CHECK(info && info->width==16 && info->height==16 && info->codec=="ffv1");
    auto decoded=video::decode(*bytes);if(!decoded)std::cerr<<decoded.error().message<<'\n';CHECK(decoded && decoded->frames.size()==3);
    for(const auto& frame:decoded->frames)CHECK(frame.image.rgba==image.rgba);
    CHECK(decoded->frames[0].pts==0 && decoded->frames[1].pts>0 && decoded->frames[2].pts>decoded->frames[1].pts);
    // A real MP4 interframe codec exercises delayed packets and the final flush.
    options.container=video::Container::mp4;options.codec=video::Codec::mpeg4;
    auto mp4=video::encode(frames,options);CHECK(mp4);auto read=video::decode(*mp4);
    if(!read)std::cerr<<read.error().message<<'\n';CHECK(read && read->frames.size()==3);save("movie.mp4",*mp4);
    std::vector<float> pcm(6400*2,0.25f);
    auto withAudio=video::encode_with_audio(frames,{pcm,48000,2},options);
    if(!withAudio)std::cerr<<withAudio.error().message<<'\n';CHECK(withAudio);
    const auto streams=video::inspect_streams(*withAudio);CHECK(streams && streams->video==1 && streams->audio==1);
    const auto audio=video::decode_audio(*withAudio,1);CHECK(audio && audio->channels==2 && audio->sample_rate==48000);
    bool audible=false;for(const auto& block:audio->chunks)for(float value:block.samples)if(std::abs(value)>.05f)audible=true;
    CHECK(audible && video::decode(*withAudio));
    auto invalidPcm=pcm;invalidPcm[0]=std::numeric_limits<float>::quiet_NaN();
    CHECK(!video::encode_with_audio(frames,{invalidPcm,48000,2},options));
    CHECK(!video::encode_with_audio(frames,{pcm,48000,3},options));
    video::AudioLimits audioLimit;audioLimit.sample_frames=2;
    CHECK(!video::encode_with_audio(frames,{pcm,48000,2},options,{},audioLimit));
    // Thirty generated frames exceed the input budget if all pixels are
    // retained together; the sequence encoder must retain only two frames.
    std::vector<float> sequencePcm(1600*2,0.25f);std::size_t produced=0;
    video::FrameProducer producer=[&](std::size_t index)->ii::visual::image::Result<ii::visual::image::Image>{
        CHECK(index==produced++);auto frame=image;
        for(std::size_t at=0;at<frame.rgba.size();at+=4)frame.rgba[at]=static_cast<std::uint8_t>(index*7);
        return frame;
    };
    video::Limits sequenceLimit;sequenceLimit.decoded_bytes=2*image.rgba.size()+sequencePcm.size()*sizeof(float);
    auto sequence=video::encode_sequence(16,16,30,producer,video::AudioView{sequencePcm,48000,2},options,sequenceLimit);
    if(!sequence)std::cerr<<sequence.error().message<<'\n';CHECK(sequence && produced==30);
    auto sequenceRead=video::decode(*sequence);auto sequenceStreams=video::inspect_streams(*sequence);
    CHECK(sequenceRead && sequenceRead->frames.size()==30 && sequenceStreams && sequenceStreams->audio==1 &&
          sequenceRead->frames.back().image.rgba[0]>sequenceRead->frames.front().image.rgba[0]+100);
    video::FrameProducer failing=[&](std::size_t index)->ii::visual::image::Result<ii::visual::image::Image>{
        if(index==2)return std::unexpected(ii::visual::image::Error{ii::visual::image::ErrorCode::invalid_input,"Frame is unavailable"});
        return image;
    };
    CHECK(!video::encode_sequence(16,16,4,failing));
    // The streaming path must not inherit the in-memory API's total frame,
    // output-byte or audio-duration budgets. The sink and audio producer are
    // caller-owned, and only one bounded audio block is requested at a time.
    constexpr std::size_t longFrames=4200;std::size_t position=0,producedLong=0,maximumAudioBlock=0;
    std::vector<std::uint8_t> streamed;
    video::StreamOutput sink{
        [&](std::span<const std::uint8_t> block)->image::Result<void>{
            if(position>streamed.size())return std::unexpected(image::Error{image::ErrorCode::invalid_input,"Invalid sink position"});
            if(block.size()>std::numeric_limits<std::size_t>::max()-position)
                return std::unexpected(image::Error{image::ErrorCode::limit_exceeded,"Sink overflow"});
            if(position+block.size()>streamed.size())streamed.resize(position+block.size());
            std::memcpy(streamed.data()+position,block.data(),block.size());position+=block.size();return {};
        },
        [&](std::uint64_t target)->image::Result<void>{
            if(target>streamed.size())return std::unexpected(image::Error{image::ErrorCode::invalid_input,"Invalid sink seek"});
            position=static_cast<std::size_t>(target);return {};
        }};
    video::FrameProducer longProducer=[&](std::size_t index)->image::Result<image::Image>{
        CHECK(index==producedLong++);return image;
    };
    video::StreamAudio longAudio{48000,2,48000ULL*35,192000,
        [&](std::uint64_t,std::span<float> samples)->image::Result<void>{
            maximumAudioBlock=std::max(maximumAudioBlock,samples.size());
            std::fill(samples.begin(),samples.end(),0.25f);return {};
        }};
    video::Limits streamingLimits;streamingLimits.frames=2;streamingLimits.output_bytes=1;
    streamingLimits.decoded_bytes=64*1024;
    video::EncodeOptions streamingOptions;streamingOptions.container=video::Container::mp4;
    streamingOptions.codec=video::Codec::mpeg4;streamingOptions.time_base={1,120};
    auto streaming=video::encode_sequence_stream(16,16,longFrames,longProducer,sink,longAudio,streamingOptions,streamingLimits);
    if(!streaming)std::cerr<<streaming.error().message<<'\n';
    CHECK(streaming && producedLong==longFrames && maximumAudioBlock>0 && maximumAudioBlock<=4096 && streamed.size()>1);
    save("streamed-audio.mp4",streamed);
    auto streamedStreams=video::inspect_streams(streamed);
    video::Limits readLimits;readLimits.frames=longFrames+1;readLimits.decoded_bytes=16*1024*1024;
    auto streamedVideo=video::decode(streamed,readLimits);
    CHECK(streamedStreams && streamedStreams->video==1 && streamedStreams->audio==1 &&
          streamedVideo && streamedVideo->frames.size()==longFrames);
    // The input interface is independent of files and of the in-memory
    // decoder's total byte/frame/packet limits. Deliberately short reads also
    // verify that the codec respects a caller-owned random-access source.
    std::size_t sourceReads=0;
    video::StreamInput source{streamed.size(),[&](std::uint64_t offset,std::span<std::uint8_t> destination)->image::Result<std::size_t>{
        ++sourceReads;
        if(offset>streamed.size())return std::unexpected(image::Error{image::ErrorCode::invalid_input,"Out of range"});
        const auto count=std::min({destination.size(),std::size_t{97},streamed.size()-static_cast<std::size_t>(offset)});
        if(count)std::memcpy(destination.data(),streamed.data()+offset,count);
        return count;
    }};
    video::Limits inputLimits;inputLimits.input_bytes=1;inputLimits.frames=1;inputLimits.packets=1;
    inputLimits.decoded_bytes=64*1024;
    auto metadata=video::inspect_stream(source,inputLimits);
    CHECK(metadata && metadata->streams.video==1 && metadata->streams.audio==1 &&
          metadata->video_indices==std::vector<std::uint32_t>{0} &&
          metadata->audio_indices==std::vector<std::uint32_t>{1} && !metadata->complete);
    std::vector<std::int64_t> timestamps;timestamps.reserve(longFrames);
    auto scanned=video::decode_stream(source,[&](std::uint64_t index,const video::Frame& frame)->image::Result<bool>{
        CHECK(index==timestamps.size() && frame.image.width==16 && frame.image.height==16);
        timestamps.push_back(frame.pts);return true;
    },inputLimits);
    if(!scanned)std::cerr<<scanned.error().message<<'\n';
    CHECK(scanned && scanned->complete && scanned->frames==longFrames && timestamps.size()==longFrames && sourceReads>1);
    // AAC priming must not lengthen the first video frame in fragmented MP4.
    // Compare presentation times, since the muxer may choose a finer time base.
    const auto videoTimeBase=metadata->display.video.time_base;
    for(std::size_t index=0;index<timestamps.size();++index){
        const auto actual=static_cast<long double>(timestamps[index]-timestamps.front())*videoTimeBase.numerator/videoTimeBase.denominator;
        const auto expected=static_cast<long double>(index)/120;
        if(std::abs(actual-expected)>static_cast<long double>(videoTimeBase.numerator)/videoTimeBase.denominator)
            std::cerr<<"Unexpected video PTS at "<<index<<": "<<timestamps[index]<<"\n";
        CHECK(std::abs(actual-expected)<=static_cast<long double>(videoTimeBase.numerator)/videoTimeBase.denominator);
    }
    for(const auto index:{std::size_t{0},longFrames/2,longFrames-1}){
        auto frame=video::decode_frame_at_pts(source,timestamps[index],inputLimits);
        if(!frame)std::cerr<<frame.error().message<<'\n';
        CHECK(frame && frame->pts==timestamps[index] && frame->image.width==16);
    }
    CHECK(timestamps[1]>timestamps[0]+1 && !video::decode_frame_at_pts(source,timestamps[0]+1,inputLimits));
    // Playback requests time, not a pre-decoded array index. Preserve the
    // actual PTS on either side, including after a seek near the end.
    auto covering=video::decode_frame_covering_pts(source,timestamps[0]+1,inputLimits);
    CHECK(covering && covering->frame.pts==timestamps[0] &&
          covering->next_pts==std::optional<std::int64_t>{timestamps[1]} && !covering->end_of_stream);
    auto coveringMiddle=video::decode_frame_covering_pts(source,timestamps[longFrames/2],inputLimits);
    CHECK(coveringMiddle && coveringMiddle->frame.pts==timestamps[longFrames/2] &&
          coveringMiddle->next_pts==std::optional<std::int64_t>{timestamps[longFrames/2+1]});
    auto coveringLast=video::decode_frame_covering_pts(source,timestamps.back(),inputLimits);
    CHECK(coveringLast && coveringLast->frame.pts==timestamps.back() &&
          !coveringLast->next_pts && coveringLast->end_of_stream);
    CHECK(!video::decode_frame_covering_pts(source,timestamps.front()-1,inputLimits));
    auto partial=video::decode_stream(source,[](std::uint64_t index,const video::Frame&)->image::Result<bool>{return index<2;},inputLimits);
    CHECK(partial && !partial->complete && partial->frames==3);
    std::uint64_t visitedSamples=0;std::size_t largestBlock=0;std::int64_t middleAudioPts=0;
    std::int64_t firstAudioPts=std::numeric_limits<std::int64_t>::max();bool alignedAudio=false;
    auto audioScan=video::decode_audio_stream(source,metadata->audio_indices[0],[&](const video::AudioStreamInfo& info,const video::AudioChunk& block)->image::Result<bool>{
        CHECK(info.sample_rate==48000 && info.channels==2 && block.samples.size()%2==0);
        firstAudioPts=std::min(firstAudioPts,block.pts);
        // At 400 samples after video zero, the constant input must already be
        // audible. A discarded AAC edit would insert 1024 samples of delay.
        const auto first=static_cast<long double>(block.pts)*info.time_base.numerator*info.sample_rate/info.time_base.denominator;
        const auto at=static_cast<std::int64_t>(std::llround(400-first));
        if(at>=0 && static_cast<std::uint64_t>(at)<block.samples.size()/info.channels)
            alignedAudio=std::abs(block.samples[static_cast<std::size_t>(at)*info.channels])>.1F;
        if(visitedSamples<840000 && visitedSamples+block.samples.size()/2>=840000)middleAudioPts=block.pts;
        visitedSamples+=block.samples.size()/2;largestBlock=std::max(largestBlock,block.samples.size()*sizeof(float));
        return true;
    },std::nullopt,16*1024);
    if(!audioScan)std::cerr<<audioScan.error().message<<'\n';
    CHECK(audioScan && audioScan->complete && audioScan->sample_frames==visitedSamples &&
          visitedSamples>=48000ULL*35 && visitedSamples<=48000ULL*35+4096 && largestBlock<=16*1024 &&
          middleAudioPts>0 && firstAudioPts<=0 && alignedAudio);
    std::int64_t seekAudioPts=std::numeric_limits<std::int64_t>::max();
    auto audioSeek=video::decode_audio_stream(source,1,[&](const video::AudioStreamInfo&,const video::AudioChunk& block)->image::Result<bool>{
        seekAudioPts=block.pts;return false;
    },middleAudioPts,16*1024);
    if(!audioSeek)std::cerr<<audioSeek.error().message<<'\n';
    CHECK(audioSeek && !audioSeek->complete && audioSeek->chunks==1 && seekAudioPts<=middleAudioPts);
    CHECK(!video::decode_audio_stream(source,1,[](const video::AudioStreamInfo&,const video::AudioChunk&)->image::Result<bool>{return true;},std::nullopt,1));
    auto failedInput=source;failedInput.read_at=[](std::uint64_t,std::span<std::uint8_t>)->image::Result<std::size_t>{
        return std::unexpected(image::Error{image::ErrorCode::codec_failure,"Injected source failure"});};
    auto failedInspection=video::inspect_stream(failedInput,inputLimits);
    CHECK(!failedInspection && failedInspection.error().message=="Injected source failure");
    const auto readsBeforeCancel=sourceReads;
    auto canceledScan=video::decode_stream(source,[](std::uint64_t,const video::Frame&)->image::Result<bool>{return true;},inputLimits,[]{return true;});
    CHECK(!canceledScan && canceledScan.error().code==image::ErrorCode::cancelled && sourceReads==readsBeforeCancel);
    bool canceled=false;position=0;streamed.clear();producedLong=0;
    auto stopped=video::encode_sequence_stream(16,16,10,longProducer,sink,std::nullopt,streamingOptions,{},[&]{return canceled=true;});
    CHECK(!stopped && stopped.error().code==image::ErrorCode::cancelled && canceled && producedLong==0);
    position=0;streamed.clear();producedLong=0;
    auto midstream=video::encode_sequence_stream(16,16,100,longProducer,sink,std::nullopt,streamingOptions,{},
        [&]{return producedLong>=10;});
    CHECK(!midstream && midstream.error().code==image::ErrorCode::cancelled && producedLong==10);
    producedLong=0;
    video::StreamOutput failedSink{
        [](std::span<const std::uint8_t>)->image::Result<void>{
            return std::unexpected(image::Error{image::ErrorCode::codec_failure,"Injected sink failure"});},
        [](std::uint64_t)->image::Result<void>{return {};}};
    auto failedWrite=video::encode_sequence_stream(16,16,30,longProducer,failedSink,std::nullopt,streamingOptions);
    CHECK(!failedWrite && failedWrite.error().message=="Injected sink failure");
    auto unsupportedStreaming=streamingOptions;unsupportedStreaming.container=video::Container::avi;
    CHECK(!video::encode_sequence_stream(16,16,10,longProducer,sink,std::nullopt,unsupportedStreaming));
    options.container=video::Container::mov;options.codec=video::Codec::mjpeg;
    auto mov=video::encode(frames,options);CHECK(mov);auto mov_read=video::decode(*mov);CHECK(mov_read && mov_read->frames.size()==3);save("movie.mov",*mov);
    options.container=video::Container::avi;options.codec=video::Codec::mjpeg;
    auto avi=video::encode(frames,options);CHECK(avi);auto avi_read=video::decode(*avi);CHECK(avi_read && avi_read->frames.size()==3);save("movie.avi",*avi);
    options={};options.spatial={spatial::Projection::equirectangular,spatial::StereoLayout::side_by_side};
    image.width=64;image.height=16; // each 32x16 eye is a complete 2:1 panorama
    image.rgba.resize(64*16*4);
    for(std::size_t i=0;i<image.rgba.size();i+=4){image.rgba[i]=47;image.rgba[i+1]=81;image.rgba[i+2]=129;image.rgba[i+3]=255;}
    for(auto& f:frames)f.image=image.view();
    auto vr=video::encode(frames,options);if(!vr)std::cerr<<vr.error().message<<'\n';CHECK(vr);
    save("stereo360.mkv",*vr);
    auto spatial_info=video::inspect(*vr);CHECK(spatial_info && spatial_info->spatial.stereo==spatial::StereoLayout::side_by_side && spatial_info->spatial.projection==spatial::Projection::equirectangular);
    options.container=video::Container::mp4;options.codec=video::Codec::mpeg4;
    auto vr_mp4=video::encode(frames,options);CHECK(vr_mp4);auto vr_mp4_info=video::inspect(*vr_mp4);
    save("stereo360.mp4",*vr_mp4);
    if(!vr_mp4_info)std::cerr<<vr_mp4_info.error().message<<'\n';
    CHECK(vr_mp4_info && vr_mp4_info->spatial.stereo==spatial::StereoLayout::side_by_side && vr_mp4_info->spatial.projection==spatial::Projection::equirectangular);
    options.codec=video::Codec::h264;
    auto vr_h264=video::encode(frames,options);if(!vr_h264)std::cerr<<vr_h264.error().message<<'\n';CHECK(vr_h264);
    auto h264_read=video::decode(*vr_h264);CHECK(h264_read && h264_read->frames.size()==3 && h264_read->info.codec=="h264");
    CHECK(h264_read->info.spatial.stereo==spatial::StereoLayout::side_by_side && h264_read->info.spatial.projection==spatial::Projection::equirectangular);
    save("stereo360-h264.mp4",*vr_h264);
    options.container=video::Container::mov;CHECK(!video::encode(frames,options));options.container=video::Container::mp4;
    video::Limits limit;limit.frames=2;CHECK(!video::decode(*bytes,limit));CHECK(!video::encode(frames,options,limit));
    limit={};limit.decoded_bytes=1024;CHECK(!video::decode(*bytes,limit));
    limit={};limit.output_bytes=32;CHECK(!video::encode(frames,options,limit));
    limit={};limit.input_bytes=1;CHECK(!video::inspect(*bytes,limit));
    limit={};limit.image.dimension=1;CHECK(!video::decode(*bytes,limit));
    frames[1].pts=0;CHECK(!video::encode(frames));frames[1].pts=1;
    frames[0].image.row_stride=std::numeric_limits<std::size_t>::max();CHECK(!video::encode(frames));
    CHECK(!video::decode({}));CHECK(!video::decode(std::vector<std::uint8_t>{1,2,3,4}));
    auto truncated=*bytes;truncated.resize(16);CHECK(!video::decode(truncated));
    std::cout<<"video contracts passed: FFV1, MP4, timestamps, VR metadata, limits and invalid inputs\n";
}
