#pragma once
#include <iiVisualCodec/Spatial.h>
#include <array>
#include <functional>
#include <optional>
#include <span>

namespace ii::visual::video {
using image::Result;
struct Rational final { int numerator = 1, denominator = 30; };
enum class Container { matroska, mp4, mov, avi };
enum class Codec { ffv1, mpeg4, mjpeg, h264, hevc, vp9, av1 };
struct Limits final {
    image::Limits image;
    std::size_t input_bytes = 512 * 1024 * 1024;
    std::size_t output_bytes = 512 * 1024 * 1024;
    std::size_t decoded_bytes = 512 * 1024 * 1024;
    std::size_t frames = 4096;
    std::size_t packets = 1000000;
};
struct FrameView final {
    image::ImageView image;
    std::int64_t pts = 0;
    std::int64_t duration = 1;
};
struct Frame final {
    image::Image image;
    std::int64_t pts = 0, duration = 0;
};
struct Info final {
    std::uint32_t width = 0, height = 0;
    Rational time_base, frame_rate;
    std::int64_t duration = 0; // time_base units, 0 when unknown
    std::string codec;
    spatial::Metadata spatial;
};
// Source presentation metadata. Decoded frames retain the coded orientation;
// applications decide how to apply the transform and handle source audio.
struct DisplayInfo final {
    Info video;
    // 0/1 means unspecified; otherwise this is the exact positive sample ratio.
    Rational sample_aspect_ratio{0, 1};
    // ISO/IEC 14496-12 3x3 matrix, native-endian fixed-point components.
    bool has_display_matrix = false;
    std::array<std::int32_t, 9> display_matrix{};
    // Counterclockwise degrees from the matrix; zero when no matrix is present.
    double rotation_degrees = 0;
    // Verbatim stream tag, retained separately rather than guessing its semantics.
    std::string rotation_tag, container, pixel_format;
    std::uint32_t audio_stream_count = 0;
};
struct Video final { Info info; std::vector<Frame> frames; };
struct TimedVideo final {
    Video video;
    // True when this API had to synthesize at least one missing FFmpeg timestamp.
    bool used_fallback_timestamps = false;
    // True when a decoded frame has a malformed display matrix or one that
    // differs from the stream matrix (identity when the stream has none).
    bool frame_display_matrix_differs = false;
};
// Bounded audio decoding retains each decoded block's original stream PTS.
// Samples are detached, interleaved float32 values with no resampling, device
// access or filesystem access. The caller owns synchronization and mixing.
struct AudioLimits final {
    std::size_t input_bytes=512*1024*1024,decoded_bytes=512*1024*1024;
    std::size_t sample_frames=64*1024*1024,chunks=1000000,packets=1000000;
};
struct AudioChunk final {
    std::int64_t pts=0;
    std::vector<float> samples;
};
struct Audio final {
    std::uint32_t sample_rate=0,channels=0;
    Rational time_base;
    std::string codec;
    std::vector<AudioChunk> chunks;
};
// Metadata and counters for caller-driven PCM delivery. Sample-frame counts
// are per channel; timestamps use the source stream time base. A callback can
// stop early, in which case complete is false. No block outlives its callback.
struct AudioStreamInfo final {
    std::uint32_t sample_rate=0,channels=0;
    Rational time_base;
    std::string codec;
};
struct StreamAudioSummary final {
    AudioStreamInfo info;
    std::uint64_t sample_frames=0,chunks=0;
    bool complete=false;
};
using StreamAudioVisitor=std::function<Result<bool>(const AudioStreamInfo&,const AudioChunk&)>;
// Borrowed interleaved PCM for a synchronous encode. The caller owns the
// samples until the call returns; no device or filesystem access is performed.
// One or two channels, finite float samples and a positive sample rate and
// bitrate are required. Audio starts at timeline time zero.
struct AudioView final {
    std::span<const float> samples;
    std::uint32_t sample_rate=0,channels=0;
    std::int64_t bit_rate=192000;
};
struct EncodeOptions final {
    Container container = Container::matroska;
    Codec codec = Codec::ffv1;
    Rational time_base;
    std::int64_t bit_rate = 8000000;
    spatial::Metadata spatial;
};
struct BackendInfo final { std::string version, license, configuration; };
// Counts all demuxed streams without retaining their payload. The caller must
// decide whether unsupported streams can be preserved before transforming.
struct StreamInventory final {
    std::uint32_t video=0,audio=0,subtitle=0,attachment=0,data=0,other=0;
};

// An immutable, caller-owned random-access byte source. The callback reads up
// to the supplied span from the absolute offset, returning a positive byte
// count until length is reached. It executes synchronously and is never
// retained; callers manage the source's lifetime, identity and concurrency.
// The codec never opens paths, URLs or nested resources through this interface.
struct StreamInput final {
    std::uint64_t length=0;
    std::function<Result<std::size_t>(std::uint64_t,std::span<std::uint8_t>)> read_at;
};
// Inspection and sequential scanning report the same source metadata. A scan
// can stop at the visitor's request; only a complete scan determines the full
// frame count. Each frame has an explicit presentation timestamp in the
// returned video's time base; missing or non-increasing timestamps fail.
struct StreamVideoSummary final {
    DisplayInfo display;
    StreamInventory streams;
    // Actual container indices, suitable for decode_audio_stream; these are
    // not audio ordinals and remain valid only for this source.
    std::vector<std::uint32_t> video_indices,audio_indices;
    std::uint64_t frames=0;
    bool complete=false,frame_display_matrix_differs=false;
};
// The visitor borrows one decoded frame only until it returns. Return false to
// stop early. Neither frames nor callbacks are retained by the codec.
using StreamFrameVisitor=std::function<Result<bool>(std::uint64_t,const Frame&)>;
// A time-based lookup owns only the selected frame. next_pts identifies the
// following presentation when known; end_of_stream distinguishes the last
// frame from a partial scan, including for containers without a duration.
struct TimedStreamFrame final {
    Frame frame;
    std::optional<std::int64_t> next_pts;
    bool end_of_stream=false,frame_display_matrix_differs=false;
};

[[nodiscard]] BackendInfo backend_info();
// Reads through an injected source without retaining the compressed file.
// The ordinary total input/frame/packet budgets do not apply; per-frame pixel
// and working-memory limits, signed 64-bit media offsets, and backend limits do.
[[nodiscard]] Result<StreamVideoSummary> inspect_stream(const StreamInput&,Limits = {},
    const std::function<bool()>& cancelled = {});
[[nodiscard]] Result<StreamVideoSummary> decode_stream(const StreamInput&,const StreamFrameVisitor&,
    Limits = {},const std::function<bool()>& cancelled = {});
// Resolve an exact PTS obtained from a successful scan. The decoder seeks to a
// preceding keyframe and decodes forward; an absent PTS or unseekable input is
// an error, never a nearby substitute. This synchronous call owns no I/O source.
[[nodiscard]] Result<Frame> decode_frame_at_pts(const StreamInput&,std::int64_t pts,
    Limits = {},const std::function<bool()>& cancelled = {});
// Seek to the preceding keyframe and return the last presentation at or before
// pts plus the following timestamp, if any. A request before the first frame,
// an unseekable input or malformed timestamps fails rather than guessing.
// Source and callback ownership and per-frame budgets match decode_frame_at_pts.
[[nodiscard]] Result<TimedStreamFrame> decode_frame_covering_pts(const StreamInput&,std::int64_t pts,
    Limits = {},const std::function<bool()>& cancelled = {});
// Decode one audio stream from an injected byte source into borrowed PCM
// blocks. Optional start_pts seeks backward in the audio time base, so the
// first returned block may start earlier and must be cropped by the caller.
// A block-working-memory bound applies; file, packet and total sample counts
// have no fixed budget. Cancellation is cooperative between packets/blocks.
[[nodiscard]] Result<StreamAudioSummary> decode_audio_stream(const StreamInput&,std::uint32_t stream_index,
    const StreamAudioVisitor&,std::optional<std::int64_t> start_pts = std::nullopt,
    std::size_t max_block_bytes = 512*1024*1024,const std::function<bool()>& cancelled = {});
// All I/O is bounded memory. External files, URLs and nested playlist access
// are disabled; source audio/subtitle streams are not returned by this API.
[[nodiscard]] Result<Info> inspect(std::span<const std::uint8_t>, Limits = {});
[[nodiscard]] Result<DisplayInfo> inspect_display(std::span<const std::uint8_t>, Limits = {});
[[nodiscard]] Result<StreamInventory> inspect_streams(std::span<const std::uint8_t>, Limits = {});
[[nodiscard]] Result<Video> decode(std::span<const std::uint8_t>, Limits = {});
// Cancellation is cooperative between bounded probing, packets, and frames;
// it does not interrupt an individual backend call. No partial video is returned.
[[nodiscard]] Result<TimedVideo> decode_with_timing(std::span<const std::uint8_t>, Limits = {},
                                                   const std::function<bool()>& cancelled = {});
// stream_index is the actual container stream index, not its audio ordinal.
// Unknown timestamps, changing formats, non-finite samples and unsupported
// layouts fail without returning partial output. Cancellation is cooperative
// between demux packets and decoded blocks; backend calls are not interruptible.
[[nodiscard]] Result<Audio> decode_audio(std::span<const std::uint8_t>,std::uint32_t stream_index,
                                        AudioLimits = {},const std::function<bool()>& cancelled = {});
[[nodiscard]] Result<std::vector<std::uint8_t>> encode(std::span<const FrameView>,
                                                    EncodeOptions = {}, Limits = {});
// Encodes AAC together with the supplied video in one bounded memory result.
// A missing encoder, unsupported container, malformed samples or exceeded
// budgets fails without returning partial output. Input buffers are borrowed
// only for this call; callers serialize access to their own mutable data.
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_with_audio(std::span<const FrameView>,AudioView,
                                                    EncodeOptions = {}, Limits = {}, AudioLimits = {});
// Produces one tightly packed RGBA frame at a time, in increasing zero-based
// order. The callback is synchronous and the caller retains its captured
// state. At most the first and current frame are retained by this API; audio
// and the bounded encoded output remain in memory. Timestamps are 0,1,... in
// options.time_base. A callback error or invalid frame fails the whole result.
using FrameProducer = std::function<Result<image::Image>(std::size_t)>;
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_sequence(std::uint32_t width,std::uint32_t height,
    std::size_t frame_count,const FrameProducer&,std::optional<AudioView> = std::nullopt,
    EncodeOptions = {},Limits = {},AudioLimits = {});

// A caller-owned, initially empty seekable output. Callbacks execute only on
// the encoder thread and must preserve their target until the call returns.
// An error may leave partial bytes in the target; the caller must discard or
// atomically publish it. No file or network authority is acquired here.
struct StreamOutput final {
    std::function<Result<void>(std::span<const std::uint8_t>)> write;
    std::function<Result<void>(std::uint64_t absolute_offset)> seek;
};
// Supplies interleaved finite PCM on demand. The callback fills the complete
// caller-owned span for the requested starting sample frame; no samples or
// callback references survive the synchronous encoding call.
struct StreamAudio final {
    std::uint32_t sample_rate=0,channels=0;
    std::uint64_t sample_frames=0;
    std::int64_t bit_rate=192000;
    std::function<Result<void>(std::uint64_t,std::span<float>)> produce;
};
// Encodes fragmented MP4 into an injected seekable sink with working memory
// independent of duration: one produced frame and one audio block are requested
// at a time. Other containers are rejected by this streaming entry point.
// There is no fixed frame, sample or output-byte ceiling; representational,
// image-working-set, codec, sink and cancellation errors remain explicit.
// Input callbacks are synchronous, ordered and never retained. The optional
// cancellation callback is consulted between frames, blocks and finalization.
[[nodiscard]] Result<void> encode_sequence_stream(std::uint32_t width,std::uint32_t height,
    std::size_t frame_count,const FrameProducer&,const StreamOutput&,
    std::optional<StreamAudio> = std::nullopt,EncodeOptions = {},
    Limits = {},const std::function<bool()>& cancelled = {});
}
