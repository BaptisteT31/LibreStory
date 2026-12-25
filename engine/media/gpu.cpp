// SPDX-License-Identifier: GPL-3.0-only
#include "engine/media/gpu.hpp"

#include <array>
#include <cstdint>
#include <utility>

#include "engine/media/tone.hpp"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wshadow"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
#pragma GCC diagnostic pop

namespace librestory::media {
namespace {

using Microsoft::WRL::ComPtr;

// Mirrors the constant buffer of the shader.
struct Constants {
    Rows rows; // from Y, U, V and 1 to red, green and blue
    std::int32_t crop[2], source[2], wanted[2];
    std::int32_t first, stepX, stepY; // where a pixel goes, for the rotation
    float place[2]; // from the center of a group of four pixels to its color, in color samples
    std::int32_t tone;    // 0 for none, 1 for PQ, 2 for HLG, and 4 more for BT.2020 colors
    float bend[3], knee;  // see tone.hpp
    bool operator==(const Constants&) const = default;
};
static_assert(sizeof(Constants) % 16 == 0);

// A triangle filter that covers every source sample, as the CPU scaler does.
constexpr char shader[] = R"(
cbuffer Constants : register(b0) {
    float4 rows[3];
    int2 crop, source;
    int2 wanted;
    int first, stepX, stepY;
    float2 place;
    int tone;
    float3 bend;
    float knee;
};
Texture2D<float> luma : register(t0);
Texture2D<float2> chroma : register(t1);
RWBuffer<uint> pixels : register(u0);

struct Reach { float2 center, scale; int2 low, high; };

Reach reach(float2 at, float2 ratio, float2 place) {
    Reach r;
    r.center = at * ratio - 0.5 - place;
    r.scale = max(ratio, 1);
    r.low = (int2)ceil(r.center - r.scale);
    r.high = (int2)floor(r.center + r.scale);
    return r;
}
float weight(float distance, float scale) { return max(0, 1 - abs(distance) / scale); }

// The same steps as toned() on the CPU, with codes from 0 to 1.
float3 toned(float3 code) {
    float3 light;
    if ((tone & 3) == 1) {
        const float3 p = pow(code, 1 / 78.84375);
        light = 10000 / 203.0 * pow(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p), 1 / 0.1593017578125);
    } else {
        light = code <= 0.5 ? code * code / 3 : (exp((code - 0.55991073) / 0.17883277) + 0.28466892) / 12;
        light *= 1000 / 203.0 * pow(min(dot(light, float3(0.2627, 0.678, 0.0593)), 1), 0.2);
    }
    if (tone & 4)
        light = float3(dot(light, float3(1.660491, -0.587641, -0.07285)), dot(light, float3(-0.12455, 1.1329, -0.008349)),
                       dot(light, float3(-0.018151, -0.100579, 1.11873)));
    const float most = max(light.r, max(light.g, light.b));
    if (most > knee) light *= bend.z * (most + bend.x) / ((most + bend.y) * most);
    light = saturate(light);
    return light <= 0.0031308 ? light * 12.92 : 1.055 * pow(light, 1 / 2.4) - 0.055;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const int2 to = (int2)id.xy;
    if (any(to >= wanted)) return;
    const float2 at = to + 0.5, ratio = (float2)source / wanted;
    int x, y;
    float light = 0, total = 0;
    Reach r = reach(at, ratio, 0);
    [loop] for (y = r.low.y; y <= r.high.y; ++y) {
        const float row = weight(y - r.center.y, r.scale.y);
        [loop] for (x = r.low.x; x <= r.high.x; ++x) {
            const float w = row * weight(x - r.center.x, r.scale.x);
            light += w * luma.Load(int3(crop + clamp(int2(x, y), 0, source - 1), 0));
            total += w;
        }
    }
    light /= total;
    const int2 small = (source + 1) >> 1;
    float2 color = 0;
    total = 0;
    r = reach(at, (float2)small / wanted, place);
    [loop] for (y = r.low.y; y <= r.high.y; ++y) {
        const float row = weight(y - r.center.y, r.scale.y);
        [loop] for (x = r.low.x; x <= r.high.x; ++x) {
            const float w = row * weight(x - r.center.x, r.scale.x);
            color += w * chroma.Load(int3((crop >> 1) + clamp(int2(x, y), 0, small - 1), 0));
            total += w;
        }
    }
    const float4 yuv = float4(light, color / total, 1);
    float3 code = clamp(float3(dot(rows[0], yuv), dot(rows[1], yuv), dot(rows[2], yuv)), 0, 255);
    if (tone) code = toned(code / 255) * 255;
    const uint3 rgb = (uint3)(code + 0.5);
    pixels[first + to.x * stepX + to.y * stepY] = 0xff000000u | rgb.r << 16 | rgb.g << 8 | rgb.b;
}
)";

void check(HRESULT result) {
    if (FAILED(result)) throw Failed{Error::DecodeFailed};
}

// Compiled once for each process. Null if that is not possible here.
ID3DBlob* program() {
    static const ComPtr<ID3DBlob> made = [] {
        ComPtr<ID3DBlob> code, messages;
        const HRESULT done = D3DCompile(shader, sizeof shader - 1, nullptr, nullptr, nullptr, "main", "cs_5_0",
                                        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
        return SUCCEEDED(done) ? code : ComPtr<ID3DBlob>();
    }();
    return made.Get();
}

Constants constantsFor(const AVFrame& frame, const StreamInfo& stream, Size wanted, bool deep) {
    Constants c{};
    c.rows = rowsFor(frame, deep);
    c.crop[0] = static_cast<int>(frame.crop_left);
    c.crop[1] = static_cast<int>(frame.crop_top);
    c.source[0] = frame.width - c.crop[0];
    c.source[1] = frame.height - c.crop[1];
    const int w = wanted.width, h = wanted.height;
    c.wanted[0] = w;
    c.wanted[1] = h;
    const std::array<int, 3> path = stream.rotation == 90    ? std::array{h - 1, h, -1}
                                    : stream.rotation == 180 ? std::array{w * h - 1, -1, -w}
                                    : stream.rotation == 270 ? std::array{(w - 1) * h, -h, 1}
                                                             : std::array{0, 1, w};
    c.first = path[0];
    c.stepX = path[1];
    c.stepY = path[2];
    const ColorPlace place = colorPlaceOf(frame);
    c.place[0] = static_cast<float>((place.x - 128) / 512.0);
    c.place[1] = static_cast<float>((place.y - 128) / 512.0);
    if (const Tone tone = toneOf(frame); tone.kind != Tone::None) {
        c.tone = (tone.kind == Tone::Pq ? 1 : 2) + (tone.wide ? 4 : 0);
        const auto [a, b, scale] = tone::bend();
        c.bend[0] = static_cast<float>(a);
        c.bend[1] = static_cast<float>(b);
        c.bend[2] = static_cast<float>(scale);
        c.knee = static_cast<float>(tone::knee);
    }
    return c;
}

} // namespace

struct GpuConverter::State {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> compute;
    ComPtr<ID3D11Buffer> constants;
    // The surfaces of a decoder cannot be read by a shader, so each is copied.
    ComPtr<ID3D11Texture2D> copy;
    ComPtr<ID3D11ShaderResourceView> luma, chroma;
    D3D11_TEXTURE2D_DESC copied{};
    ComPtr<ID3D11Buffer> output, readable;
    ComPtr<ID3D11UnorderedAccessView> target;
    UINT bytes = 0;
    bool mapped = false;
    bool refused = false;

    ~State() { unmap(); }
    void unmap() {
        if (std::exchange(mapped, false)) context->Unmap(readable.Get(), 0);
    }

    bool start(const AVD3D11VADeviceContext& gpu) {
        if (device.Get() == gpu.device) return true;
        ID3DBlob* const code = program();
        if (!code || gpu.device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return false;
        check(gpu.device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &compute));
        const D3D11_BUFFER_DESC block{sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        check(gpu.device->CreateBuffer(&block, nullptr, &constants));
        context = gpu.device_context;
        device = gpu.device;
        return true;
    }

    bool prepareCopy(const D3D11_TEXTURE2D_DESC& source) {
        if (copy && copied.Width == source.Width && copied.Height == source.Height && copied.Format == source.Format) return true;
        const bool deep = source.Format == DXGI_FORMAT_P010;
        UINT support = 0;
        if (FAILED(device->CheckFormatSupport(source.Format, &support)) || !(support & D3D11_FORMAT_SUPPORT_SHADER_LOAD)) return false;
        copy.Reset();
        const D3D11_TEXTURE2D_DESC wanted{source.Width, source.Height, 1, 1, source.Format, {1, 0}, D3D11_USAGE_DEFAULT,
                                          D3D11_BIND_SHADER_RESOURCE, 0, 0};
        ComPtr<ID3D11Texture2D> made;
        check(device->CreateTexture2D(&wanted, nullptr, &made));
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        view.Format = deep ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
        check(device->CreateShaderResourceView(made.Get(), &view, luma.ReleaseAndGetAddressOf()));
        view.Format = deep ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
        check(device->CreateShaderResourceView(made.Get(), &view, chroma.ReleaseAndGetAddressOf()));
        copy = std::move(made);
        copied = source;
        return true;
    }

    void prepareOutput(Size wanted) {
        const UINT count = static_cast<UINT>(wanted.width) * static_cast<UINT>(wanted.height);
        if (readable && bytes == count * 4) return;
        readable.Reset();
        const D3D11_BUFFER_DESC made{count * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
        check(device->CreateBuffer(&made, nullptr, output.ReleaseAndGetAddressOf()));
        D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R32_UINT;
        view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        view.Buffer.NumElements = count;
        check(device->CreateUnorderedAccessView(output.Get(), &view, target.ReleaseAndGetAddressOf()));
        const D3D11_BUFFER_DESC staging{count * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
        check(device->CreateBuffer(&staging, nullptr, &readable));
        bytes = count * 4;
    }

    const std::uint32_t* run(const AVFrame& frame, const StreamInfo& stream, Size wanted) {
        // FFmpeg never cuts half a color sample here, and the shader does not either.
        if (!frame.hw_frames_ctx || frame.crop_left % 2 || frame.crop_top % 2) return nullptr;
        const auto& frames = *reinterpret_cast<const AVHWFramesContext*>(frame.hw_frames_ctx->data);
        const auto& gpu = *static_cast<const AVD3D11VADeviceContext*>(frames.device_ctx->hwctx);
        auto* const surface = reinterpret_cast<ID3D11Texture2D*>(frame.data[0]);
        D3D11_TEXTURE2D_DESC source{};
        surface->GetDesc(&source);
        if (source.Format != DXGI_FORMAT_NV12 && source.Format != DXGI_FORMAT_P010) return nullptr;
        const struct Lock {
            const AVD3D11VADeviceContext& gpu;
            explicit Lock(const AVD3D11VADeviceContext& g) : gpu(g) { gpu.lock(gpu.lock_ctx); }
            ~Lock() { gpu.unlock(gpu.lock_ctx); }
        } lock(gpu);
        if (!start(gpu) || !prepareCopy(source)) return nullptr;
        unmap();
        prepareOutput(wanted);
        const Constants values = constantsFor(frame, stream, wanted, source.Format == DXGI_FORMAT_P010);
        context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
        const auto slice = static_cast<UINT>(reinterpret_cast<std::intptr_t>(frame.data[1]));
        context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, surface, slice, nullptr);
        ID3D11ShaderResourceView* inputs[] = {luma.Get(), chroma.Get()};
        context->CSSetShader(compute.Get(), nullptr, 0);
        context->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->CSSetShaderResources(0, 2, inputs);
        context->CSSetUnorderedAccessViews(0, 1, target.GetAddressOf(), nullptr);
        context->Dispatch(static_cast<UINT>(wanted.width + 7) / 8, static_cast<UINT>(wanted.height + 7) / 8, 1);
        context->ClearState(); // so that the copy can be written again
        context->CopyResource(readable.Get(), output.Get());
        D3D11_MAPPED_SUBRESOURCE memory{};
        check(context->Map(readable.Get(), 0, D3D11_MAP_READ, 0, &memory));
        mapped = true;
        return static_cast<const std::uint32_t*>(memory.pData);
    }
};

GpuConverter::GpuConverter() : state_(std::make_unique<State>()) {}
GpuConverter::~GpuConverter() = default;

const std::uint32_t* GpuConverter::convert(const AVFrame& frame, const StreamInfo& stream, Size wanted) {
    if (state_->refused) return nullptr;
    const auto* pixels = state_->run(frame, stream, wanted);
    state_->refused = !pixels;
    return pixels;
}

} // namespace librestory::media
