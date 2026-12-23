// SPDX-License-Identifier: GPL-3.0-only
#include <algorithm>
#include <cstring>
#include <thread>

#include "engine/media/gpu.hpp"
#include "engine/media/media.hpp"

namespace librestory {

namespace media {

Size fit(Size picture, const StreamInfo& stream, Size box) {
    if (stream.rotation % 180) std::swap(box.width, box.height);
    // Wide pixels are stretched, tall ones squeezed, so no line is ever lost.
    const double aspect = static_cast<double>(stream.pixelAspect.num()) / static_cast<double>(stream.pixelAspect.den());
    const double width = picture.width * aspect, height = picture.height;
    const double scale = std::min({1.0, box.width / width, box.height / height});
    return {std::clamp(static_cast<int>(width * scale + 0.5), 1, box.width),
            std::clamp(static_cast<int>(height * scale + 0.5), 1, box.height)};
}

int matrixOf(const AVFrame& frame) {
    // Without a declared matrix, HD is BT.709 and smaller pictures are BT.601.
    return frame.colorspace != AVCOL_SPC_UNSPECIFIED ? frame.colorspace
           : frame.height >= 720                     ? AVCOL_SPC_BT709
                                                     : AVCOL_SPC_SMPTE170M;
}

ColorPlace colorPlaceOf(const AVFrame& frame) {
    ColorPlace place;
    if (av_chroma_location_enum_to_pos(&place.x, &place.y, frame.chroma_location) < 0) return {};
    return place;
}

} // namespace media

using namespace media;

namespace {

Image rotated(Image image, int degrees) {
    if (degrees == 0) return image;
    const bool turned = degrees != 180;
    Image out{turned ? image.height : image.width, turned ? image.width : image.height, {}};
    out.pixels.resize(image.pixels.size());
    std::size_t at = 0;
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x) {
            const int fromX = degrees == 90 ? y : degrees == 180 ? image.width - 1 - x : image.width - 1 - y;
            const int fromY = degrees == 90 ? image.height - 1 - x : degrees == 180 ? image.height - 1 - y : x;
            out.pixels[at++] = image.pixels[static_cast<std::size_t>(fromY) * static_cast<std::size_t>(image.width) +
                                            static_cast<std::size_t>(fromX)];
        }
    return out;
}

struct Conversion {
    int width, height, format, outWidth, outHeight, matrix;
    bool full;
    ColorPlace place;
    bool operator==(const Conversion&) const = default;
};

} // namespace

struct ImageConverter::State {
    struct Free {
        void operator()(SwsContext* context) const { sws_free_context(&context); }
    };
    std::unique_ptr<SwsContext, Free> scaler;
    Image image; // the last result, unless the target already has its layout
    Frame target; // reused, because new memory costs more than the conversion
    Conversion current{};

    // Null if FFmpeg cannot convert the format.
    SwsContext* prepared(const Conversion& wanted) {
        if (scaler && current == wanted) return scaler.get();
        scaler.reset(sws_alloc_context());
        if (!scaler) throw std::bad_alloc();
        scaler->threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        scaler->flags = SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT;
        scaler->src_w = wanted.width;
        scaler->src_h = wanted.height;
        scaler->src_format = wanted.format;
        scaler->dst_w = wanted.outWidth;
        scaler->dst_h = wanted.outHeight;
        scaler->dst_format = AV_PIX_FMT_BGRA;
        const auto* format = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(wanted.format));
        if (format && format->log2_chroma_w == 1) scaler->src_h_chr_pos = wanted.place.x;
        if (format && format->log2_chroma_h == 1) scaler->src_v_chr_pos = wanted.place.y;
        if (sws_init_context(scaler.get(), nullptr, nullptr) < 0) {
            scaler.reset();
            return nullptr;
        }
        // Pictures that are already RGB have no matrix, and refuse one.
        (void)sws_setColorspaceDetails(scaler.get(), sws_getCoefficients(wanted.matrix), wanted.full,
                                       sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
        current = wanted;
        return scaler.get();
    }
};

ImageConverter::ImageConverter() : state_(std::make_unique<State>()) {}
ImageConverter::ImageConverter(ImageConverter&&) noexcept = default;
ImageConverter& ImageConverter::operator=(ImageConverter&&) noexcept = default;
ImageConverter::~ImageConverter() = default;

Result<Image> toImage(const Picture& picture, const StreamInfo& stream, int maximumWidth, int maximumHeight) {
    return ImageConverter()(picture, stream, maximumWidth, maximumHeight);
}

Result<Image> ImageConverter::operator()(const Picture& picture, const StreamInfo& stream, int maximumWidth, int maximumHeight) {
    const auto seen = view(picture, stream, maximumWidth, maximumHeight);
    if (!seen) return seen.error();
    const auto count = static_cast<std::size_t>(seen->width) * static_cast<std::size_t>(seen->height);
    return Image{seen->width, seen->height, {seen->pixels, seen->pixels + count}};
}

Result<ImageConverter::View> ImageConverter::view(const Picture& picture, const StreamInfo& stream, int maximumWidth, int maximumHeight) {
    if (!picture.owner || maximumWidth <= 0 || maximumHeight <= 0) return Error::InvalidArgument;
    const auto& frame = *static_cast<const AVFrame*>(picture.owner.get());
    const auto format = static_cast<AVPixelFormat>(frame.format);
    const Size size = fit({picture.width, picture.height}, stream, {maximumWidth, maximumHeight});
    SwsContext* const scaler = state_->prepared({frame.width, frame.height, format, size.width, size.height, matrixOf(frame),
                                         frame.color_range == AVCOL_RANGE_JPEG, colorPlaceOf(frame)});
    if (!scaler) return Error::UnsupportedMedia;
    Frame& target = state_->target;
    if (!target || target->width != size.width || target->height != size.height) {
        target.reset(av_frame_alloc());
        if (!target) throw std::bad_alloc();
        target->width = size.width;
        target->height = size.height;
        target->format = AV_PIX_FMT_BGRA;
        if (av_frame_get_buffer(target.get(), 0) < 0) throw std::bad_alloc();
    }
    if (sws_scale_frame(scaler, target.get(), &frame) < 0) return Error::DecodeFailed;
    if (stream.rotation == 0 && target->linesize[0] == size.width * 4)
        return View{size.width, size.height, reinterpret_cast<const std::uint32_t*>(target->data[0])};
    Image image{size.width, size.height, std::move(state_->image.pixels)};
    const auto width = static_cast<std::size_t>(size.width);
    image.pixels.resize(width * static_cast<std::size_t>(size.height));
    for (int y = 0; y < size.height; ++y)
        std::memcpy(image.pixels.data() + static_cast<std::size_t>(y) * width,
                    target->data[0] + static_cast<std::ptrdiff_t>(y) * target->linesize[0], width * 4);
    state_->image = rotated(std::move(image), stream.rotation);
    return View{state_->image.width, state_->image.height, state_->image.pixels.data()};
}

} // namespace librestory
