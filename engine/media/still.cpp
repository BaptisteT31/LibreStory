// SPDX-License-Identifier: GPL-3.0-only
#include "engine/media/still.hpp"

#include <windows.h>

#include <propidl.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <fstream>

#include "engine/media/ffmpeg.hpp"

namespace librestory::media {
namespace {

constexpr std::int64_t largestFile = 256ll << 20;

template <class T>
struct Com {
    T* it = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (it) it->Release(); }
    T* operator->() const { return it; }
};

void check(HRESULT result) {
    if (result == E_OUTOFMEMORY || result == WINCODEC_ERR_INSUFFICIENTBUFFER) throw std::bad_alloc();
    if (FAILED(result)) throw Failed{Error::DecodeFailed};
}

// COM for this thread, also if somebody already started it in another way.
struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Apartment() = default;
    Apartment(const Apartment&) = delete;
    Apartment& operator=(const Apartment&) = delete;
    ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

struct Decoder {
    Com<IWICImagingFactory> factory;
    Com<IWICStream> stream;
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    explicit Decoder(std::vector<std::uint8_t>& bytes) {
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, reinterpret_cast<void**>(&factory.it)));
        check(factory->CreateStream(&stream.it));
        check(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size())));
        check(factory->CreateDecoderFromStream(stream.it, nullptr, WICDecodeMetadataCacheOnDemand, &decoder.it));
        check(decoder->GetFrame(0, &frame.it));
    }
};

// What has to be done to a photo that was taken with a turned camera.
WICBitmapTransformOptions turned(IWICBitmapFrameDecode* frame) {
    Com<IWICMetadataQueryReader> reader;
    PROPVARIANT value;
    PropVariantInit(&value);
    WICBitmapTransformOptions result = WICBitmapTransformRotate0;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&reader.it)) && SUCCEEDED(reader->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)) && value.vt == VT_UI2) {
        const auto also = [](WICBitmapTransformOptions a, WICBitmapTransformOptions b) { return static_cast<WICBitmapTransformOptions>(static_cast<int>(a) | static_cast<int>(b)); };
        switch (value.uiVal) {
        case 2: result = WICBitmapTransformFlipHorizontal; break;
        case 3: result = WICBitmapTransformRotate180; break;
        case 4: result = WICBitmapTransformFlipVertical; break;
        case 5: result = also(WICBitmapTransformRotate270, WICBitmapTransformFlipHorizontal); break;
        case 6: result = WICBitmapTransformRotate90; break;
        case 7: result = also(WICBitmapTransformRotate90, WICBitmapTransformFlipHorizontal); break;
        case 8: result = WICBitmapTransformRotate270; break;
        default: break;
        }
    }
    PropVariantClear(&value);
    return result;
}

} // namespace

std::optional<Still> Still::open(const MediaFile& media, const ReadLimits& limits) {
    std::ifstream file;
    if (!media.bytes) file.open(media.path, std::ios::binary);
    const auto read = [&](std::int64_t position, std::uint8_t* data, int size) {
        if (media.bytes) return media.bytes->read(position, data, size);
        file.clear();
        file.seekg(position);
        file.read(reinterpret_cast<char*>(data), size);
        return static_cast<int>(file.gcount());
    };
    static constexpr std::uint8_t png[]{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'}, jpeg[]{0xff, 0xd8, 0xff};
    Still still;
    std::uint8_t head[8]{};
    if (read(0, head, sizeof head) != sizeof head) return std::nullopt;
    if (std::ranges::equal(head, png)) still.format_ = "png";
    else if (std::equal(std::begin(jpeg), std::end(jpeg), head)) still.format_ = "jpeg";
    else return std::nullopt;

    for (std::int64_t at = 0;;) {
        constexpr int part = 1 << 20;
        if (at > largestFile) throw Failed{Error::LimitReached};
        still.bytes_.resize(static_cast<std::size_t>(at + part));
        const int got = read(at, still.bytes_.data() + at, part);
        if (got < 0) throw Failed{Error::DecodeFailed};
        at += got;
        if (got > 0) continue;
        still.bytes_.resize(static_cast<std::size_t>(at));
        still.bytes_.shrink_to_fit();
        break;
    }
    const Apartment apartment;
    const Decoder decoder(still.bytes_);
    UINT width = 0, height = 0;
    check(decoder.frame->GetSize(&width, &height));
    if (width == 0 || height == 0) throw Failed{Error::DecodeFailed};
    if (std::int64_t{width} * height > limits.pixels) throw Failed{Error::LimitReached};
    still.turn_ = static_cast<int>(turned(decoder.frame.it));
    if (still.turn_ & WICBitmapTransformRotate90) std::swap(width, height); // also in 270 degrees
    still.width_ = static_cast<int>(width);
    still.height_ = static_cast<int>(height);
    return still;
}

ImageConverter::View Still::show(int maximumWidth, int maximumHeight) {
    const double scale = std::min({1., static_cast<double>(maximumWidth) / width_, static_cast<double>(maximumHeight) / height_});
    const auto side = [&](int pixels, int most) { return std::clamp(static_cast<int>(std::lround(pixels * scale)), 1, most); };
    const int width = side(width_, maximumWidth), height = side(height_, maximumHeight);
    if (width == shownWidth_ && height == shownHeight_) return {width, height, pixels_.data(), transparent_};
    shownWidth_ = 0;

    const Apartment apartment;
    const Decoder decoder(bytes_);
    Com<IWICFormatConverter> colors;
    Com<IWICBitmap> whole;
    Com<IWICBitmapFlipRotator> turn;
    Com<IWICBitmapScaler> scaler;
    check(decoder.factory->CreateFormatConverter(&colors.it));
    check(colors->Initialize(decoder.frame.it, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
    IWICBitmapSource* last = colors.it;
    if (width != width_ || height != height_) {
        // It weighs the colors by their opacity, so that hidden ones stay hidden.
        const bool sideways = turn_ & WICBitmapTransformRotate90;
        check(decoder.factory->CreateBitmapScaler(&scaler.it));
        check(scaler->Initialize(last, static_cast<UINT>(sideways ? height : width), static_cast<UINT>(sideways ? width : height), WICBitmapInterpolationModeFant));
        last = scaler.it;
    }
    if (turn_ != WICBitmapTransformRotate0) {
        // It asks for the columns one by one, so everything before it has to be ready.
        check(decoder.factory->CreateBitmapFromSource(last, WICBitmapCacheOnLoad, &whole.it));
        check(decoder.factory->CreateBitmapFlipRotator(&turn.it));
        check(turn->Initialize(whole.it, static_cast<WICBitmapTransformOptions>(turn_)));
        last = turn.it;
    }
    pixels_.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    const std::size_t size = pixels_.size() * 4;
    if (size > 0xffffffffu) throw Failed{Error::LimitReached};
    check(last->CopyPixels(nullptr, static_cast<UINT>(width) * 4, static_cast<UINT>(size), reinterpret_cast<BYTE*>(pixels_.data())));
    transparent_ = std::ranges::any_of(pixels_, [](std::uint32_t pixel) { return pixel >> 24 != 255; });
    shownWidth_ = width;
    shownHeight_ = height;
    return {width, height, pixels_.data(), transparent_};
}

} // namespace librestory::media
