// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "decode.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <cstring>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
using Microsoft::WRL::ComPtr;

static void dx(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("D3D error "+std::to_string(hr));
}
struct Device {
    AVBufferRef* ref = nullptr;
    ID3D11Device* gpu;
    ID3D11DeviceContext* ctx;
    ComPtr<ID3D11Query> done;
    Device() = default;
    Device(const Device&)=delete;
    ~Device() { av_buffer_unref(&ref); }
    void open(const char* index) {
        check(av_hwdevice_ctx_create(&ref,AV_HWDEVICE_TYPE_D3D11VA,index,nullptr,0));
        auto* hw = reinterpret_cast<AVHWDeviceContext*>(ref->data);
        auto* d = static_cast<AVD3D11VADeviceContext*>(hw->hwctx);
        gpu = d->device;
        ctx = d->device_context;
        ComPtr<IDXGIDevice> dev;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        dx(gpu->QueryInterface(IID_PPV_ARGS(&dev)));
        dx(dev->GetAdapter(&adapter));
        dx(adapter->GetDesc(&desc));
        printf("adapter=%s vendor=%04x device=%04x\n",index,desc.VendorId,desc.DeviceId);
        D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
        dx(gpu->CreateQuery(&query,&done));
    }
    void wait() const {
        ctx->End(done.Get());
        ctx->Flush();
        auto start=Clock::now();
        HRESULT hr;
        while ((hr=ctx->GetData(done.Get(),nullptr,0,0))==S_FALSE) {
            require(ms(start)<3000,"D3D timeout");
            YieldProcessor();
        }
        dx(hr);
    }
    ComPtr<ID3D11Texture2D> texture(DXGI_FORMAT format, bool staging=false, UINT bind=0) const {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=3840;
        desc.Height=2160;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Format=format;
        desc.BindFlags=bind;
        desc.Usage=staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags=staging ? D3D11_CPU_ACCESS_READ : 0;
        ComPtr<ID3D11Texture2D> t;
        dx(gpu->CreateTexture2D(&desc,nullptr,&t));
        return t;
    }
};
