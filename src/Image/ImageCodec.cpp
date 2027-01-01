#include <iiVisualCodec/ImageCodec.h>
#include "Jpeg_p.h"
#include "Codec_p.h"
#include <png.h>
#include <zlib.h>
#include <csetjmp>
#include <cstring>
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>

namespace ii::visual::image {
namespace {
auto error(ErrorCode code,std::string message) { return std::unexpected(Error{code,std::move(message)}); }
Result<void> extent(std::uint32_t width,std::uint32_t height,Limits limits) {
    if (!width || !height) return error(ErrorCode::invalid_input,"Empty image dimensions");
    if (width>limits.dimension || height>limits.dimension || width>limits.pixel_bytes/4/height)
        return error(ErrorCode::limit_exceeded,"Image dimensions exceed the pixel budget");
    return {};
}
Result<std::size_t> stride(ImageView image,Limits limits) {
    if (auto ok=extent(image.width,image.height,limits); !ok) return std::unexpected(ok.error());
    if (image.format!=PixelFormat::rgb8 && image.format!=PixelFormat::rgba8)
        return error(ErrorCode::invalid_input,"Unknown pixel format");
    const auto row=std::size_t(image.width)*(image.format==PixelFormat::rgb8?3:4);
    const auto stride=image.row_stride?image.row_stride:row;
    if (stride<row || stride>std::numeric_limits<std::size_t>::max()/image.height ||
        image.pixels.size()<stride*(image.height-1)+row)
        return error(ErrorCode::invalid_input,"Pixel span or row stride is invalid");
    return stride;
}
struct Png final {
    png_image image{};
    Png() { image.version=PNG_IMAGE_VERSION; }
    ~Png() { png_image_free(&image); }
};
Format format(std::span<const std::uint8_t> input) {
    return input.size()>=8 && !png_sig_cmp(input.data(),0,8)?Format::png:Format::jpeg;
}
Result<void> input_check(std::span<const std::uint8_t> input,Limits limits) {
    if (input.size()>limits.input_bytes || input.size()>std::numeric_limits<unsigned long>::max())
        return error(ErrorCode::limit_exceeded,"Encoded input exceeds the byte budget");
    if (input.size()<2 || (format(input)==Format::jpeg && (input[0]!=0xff || input[1]!=0xd8)))
        return error(ErrorCode::unsupported_format,"Expected a PNG or JPEG image");
    return {};
}
}
Result<Info> detail::inspect_basic(std::span<const std::uint8_t> input,Limits limits) {
    if (auto ok=input_check(input,limits); !ok) return std::unexpected(ok.error());
    if (format(input)==Format::png) {
        Png png;
        if (!png_image_begin_read_from_memory(&png.image,input.data(),input.size()))
            return error(ErrorCode::codec_failure,png.image.message);
        if (auto ok=extent(png.image.width,png.image.height,limits); !ok) return std::unexpected(ok.error());
        return Info{Format::png,png.image.width,png.image.height};
    }
    auto jpg=ii_jpeg_decode(input.data(),input.size(),limits.dimension,limits.pixel_bytes,1);
    if (jpg.error[0]) return error(jpg.limit?ErrorCode::limit_exceeded:ErrorCode::codec_failure,jpg.error);
    return Info{Format::jpeg,jpg.width,jpg.height};
}
Result<Image> detail::decode_basic(std::span<const std::uint8_t> input,Limits limits) try {
    if (auto ok=input_check(input,limits); !ok) return std::unexpected(ok.error());
    if (format(input)==Format::png) {
        Png png;
        if (!png_image_begin_read_from_memory(&png.image,input.data(),input.size()))
            return error(ErrorCode::codec_failure,png.image.message);
        if (auto ok=extent(png.image.width,png.image.height,limits); !ok) return std::unexpected(ok.error());
        png.image.format=PNG_FORMAT_RGBA;
        Image image{png.image.width,png.image.height,std::vector<std::uint8_t>(std::size_t(png.image.width)*png.image.height*4)};
        if (!png_image_finish_read(&png.image,nullptr,image.rgba.data(),0,nullptr))
            return error(ErrorCode::codec_failure,png.image.message);
        return image;
    }
    auto jpg=ii_jpeg_decode(input.data(),input.size(),limits.dimension,limits.pixel_bytes,0);
    std::unique_ptr<unsigned char,decltype(&std::free)> data(jpg.bytes,std::free);
    if (jpg.error[0]) return error(jpg.limit?ErrorCode::limit_exceeded:ErrorCode::codec_failure,jpg.error);
    return Image{jpg.width,jpg.height,{data.get(),data.get()+jpg.size}};
} catch (const std::bad_alloc&) { return error(ErrorCode::limit_exceeded,"Image allocation failed"); }
Result<std::vector<std::uint8_t>> encode_png(ImageView image,Limits limits) try {
    auto row=stride(image,limits); if (!row) return std::unexpected(row.error());
    if (*row>std::numeric_limits<png_int_32>::max()) return error(ErrorCode::limit_exceeded,"PNG stride is too large");
    Png png; png.image.width=image.width; png.image.height=image.height;
    png.image.format=image.format==PixelFormat::rgb8?PNG_FORMAT_RGB:PNG_FORMAT_RGBA;
    if (!limits.output_bytes) return error(ErrorCode::limit_exceeded,"PNG output exceeds the byte budget");
    // A null destination also runs deflate. Try writing directly into at
    // most half the checked RGBA footprint, never beyond the caller's cap.
    // On allocation failure the old exact-size path remains available.
    const auto trial=std::min(limits.output_bytes,std::size_t(image.width)*image.height*2);
    std::vector<std::uint8_t> output;
    try { output.resize(trial); } catch (const std::bad_alloc&) {}
    png_alloc_size_t size=output.size();
    const auto write=[&]() {
        return png_image_write_to_memory(&png.image,output.empty()?nullptr:output.data(),&size,0,
            image.pixels.data(),static_cast<png_int_32>(*row),nullptr);
    };
    const bool written=write()!=0;
    if (!written || output.empty()) {
        // libpng reports a larger size only for an insufficient buffer.
        // Discard the partial payload before allocating the exact retry.
        if (size<=output.size()) return error(ErrorCode::codec_failure,png.image.message);
        if (size>limits.output_bytes) return error(ErrorCode::limit_exceeded,"PNG output exceeds the byte budget");
        std::vector<std::uint8_t>{}.swap(output);
        output.resize(size);
        if (!write()) return error(ErrorCode::codec_failure,png.image.message);
    }
    output.resize(size);
    // A flat image can be orders of magnitude smaller than the trial.
    // Release the excess before returning a potentially long-lived PNG.
    if (size<output.capacity()/2) output.shrink_to_fit();
    return detail::encode_metadata(std::move(output),Format::png,image.metadata,limits);
} catch (const std::bad_alloc&) { return error(ErrorCode::limit_exceeded,"PNG allocation failed"); }
namespace {
#if defined(PNG_SETJMP_SUPPORTED) && defined(PNG_WRITE_FILTER_SUPPORTED) && \
    defined(PNG_WRITE_CUSTOMIZE_COMPRESSION_SUPPORTED) && defined(PNG_WRITE_sRGB_SUPPORTED)
// The caller owns both buffers until png_write_end. The libpng callback never
// allocates, throws or retains pointers. A short write abandons this attempt
// before touching the missing bytes; the public API discards the entire trial.
struct PngDestination final {
    std::uint8_t* bytes;
    std::size_t capacity;
    std::size_t written;
};
void PNGCBAPI append_png(png_structp writer,png_bytep bytes,png_size_t length) {
    auto* destination=static_cast<PngDestination*>(png_get_io_ptr(writer));
    if (length>destination->capacity-destination->written) png_error(writer,"PNG trial too small");
    if (length) std::memcpy(destination->bytes+destination->written,bytes,length);
    destination->written+=length;
}
// A failed speculative write is private. The regular encoder supplies the
// final diagnostic, including caller limits, without libpng printing to stderr.
void PNGCBAPI abort_png(png_structp writer,png_const_charp) { png_longjmp(writer,1); }

// Keep setjmp in this leaf. No non-trivial object is created or destroyed
// across a libpng jump. Both handles predate it and the mutable destination
// lives in the caller. A fresh writer is used for each invocation.
bool write_fast_png(PngDestination& destination,ImageView image,std::size_t row) {
    auto* writer=png_create_write_struct(PNG_LIBPNG_VER_STRING,nullptr,abort_png,nullptr);
    if (!writer) return false;
    auto* info=png_create_info_struct(writer);
    if (!info) {
        png_destroy_write_struct(&writer,nullptr);
        return false;
    }
    if (setjmp(png_jmpbuf(writer))) {
        png_destroy_write_struct(&writer,&info);
        return false;
    }
    png_set_write_fn(writer,&destination,append_png,nullptr);
    png_set_IHDR(writer,info,image.width,image.height,8,
        image.format==PixelFormat::rgb8?PNG_COLOR_TYPE_RGB:PNG_COLOR_TYPE_RGBA,
        PNG_INTERLACE_NONE,PNG_COMPRESSION_TYPE_BASE,PNG_FILTER_TYPE_BASE);
    if (!image.metadata || image.metadata->icc_profile.empty())
        png_set_sRGB(writer,info,PNG_sRGB_INTENT_PERCEPTUAL);
    // Paeth predicts smooth gradients without a per-row filter search.
    // RLE avoids deflate's full match search while keeping the pixels intact.
    png_set_filter(writer,PNG_FILTER_TYPE_BASE,PNG_FILTER_PAETH);
    png_set_compression_level(writer,Z_BEST_SPEED);
    png_set_compression_strategy(writer,Z_RLE);
    png_write_info(writer,info);
    for (std::size_t y=0;y<image.height;++y) png_write_row(writer,image.pixels.data()+y*row);
    png_write_end(writer,info);
    png_destroy_write_struct(&writer,&info);
    return true;
}
#endif
}

// A failed or over-budget trial never escapes. Retrying the default path also
// preserves callers whose original compressed frame just fits their byte cap.
Result<std::vector<std::uint8_t>> encode_png_fast(ImageView image,Limits limits) {
#if defined(PNG_SETJMP_SUPPORTED) && defined(PNG_WRITE_FILTER_SUPPORTED) && \
    defined(PNG_WRITE_CUSTOMIZE_COMPRESSION_SUPPORTED) && defined(PNG_WRITE_sRGB_SUPPORTED)
    auto row=stride(image,limits); if (!row) return std::unexpected(row.error());
    if (*row>std::numeric_limits<png_int_32>::max()) return error(ErrorCode::limit_exceeded,"PNG stride is too large");
    if (!limits.output_bytes) return error(ErrorCode::limit_exceeded,"PNG output exceeds the byte budget");
    try {
        std::vector<std::uint8_t> output(std::min(limits.output_bytes,std::size_t(image.width)*image.height*2));
        PngDestination destination{output.data(),output.size(),0};
        if (write_fast_png(destination,image,*row)) {
            output.resize(destination.written);
            if (output.size()<output.capacity()/2) output.shrink_to_fit();
            auto result=detail::encode_metadata(std::move(output),Format::png,image.metadata,limits);
            if (result || result.error().code!=ErrorCode::limit_exceeded) return result;
        }
    } catch (const std::bad_alloc&) {
        // The normal encoder also supports an exact-size allocation.
    }
#endif
    return encode_png(image,limits);
}
Result<std::vector<std::uint8_t>> encode_jpeg(ImageView image,int quality,Limits limits) try {
    auto row=stride(image,limits); if (!row) return std::unexpected(row.error());
    if (image.format!=PixelFormat::rgb8 || quality<1 || quality>100)
        return error(ErrorCode::invalid_input,"JPEG requires RGB pixels and quality in 1..100");
    auto jpg=ii_jpeg_encode(image.pixels.data(),image.width,image.height,*row,quality,limits.output_bytes);
    std::unique_ptr<unsigned char,decltype(&std::free)> data(jpg.bytes,std::free);
    if (jpg.error[0]) return error(jpg.limit?ErrorCode::limit_exceeded:ErrorCode::codec_failure,jpg.error);
    return detail::encode_metadata(std::vector<std::uint8_t>(data.get(),data.get()+jpg.size),Format::jpeg,image.metadata,limits);
} catch (const std::bad_alloc&) { return error(ErrorCode::limit_exceeded,"JPEG allocation failed"); }
}
