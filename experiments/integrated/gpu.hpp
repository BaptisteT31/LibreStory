// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "device.hpp"
#include "angles.hpp"
#include "plan.hpp"
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <array>

struct GpuImage {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11UnorderedAccessView> target;
    int width;
    explicit GpuImage(Device& device,int w) : width(w) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=w;
        desc.Height=w*9/16;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        dx(device.gpu->CreateTexture2D(&desc,nullptr,&texture));
        dx(device.gpu->CreateShaderResourceView(texture.Get(),nullptr,&view));
        dx(device.gpu->CreateUnorderedAccessView(texture.Get(),nullptr,&target));
    }
};
using Surface=std::shared_ptr<GpuImage>;

// Qt's render node, the UI and the worker retain a lease while using a surface.
// Reuse occurs only after the final external lease has expired.
struct SurfacePool {
    std::vector<Surface> images;
    Surface take(Device& device,int width,size_t limit) {
        for (auto& item:images) if (item.use_count()==1) return item;
        require(images.size()<limit,"Surface budget exhausted");
        return images.emplace_back(std::make_shared<GpuImage>(device,width));
    }
};

inline void protectDevice(Device& d) {
    ComPtr<ID3D11Multithread> mt;
    dx(d.ctx->QueryInterface(IID_PPV_ARGS(&mt)));
    mt->SetMultithreadProtected(TRUE);
    require(mt->GetMultithreadProtected(),"D3D11 multithread protection unavailable");
    require(d.gpu->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_0,"Compute shader 5 required");
}

struct VideoPlane {
    Decoder decoder;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> y,uv;
    DXGI_FORMAT fmt{};
    int copies=0;
    void open(Device& device,bool ten) {
        decoder.open(ten ? "A.mp4" : "B.mp4",device.ref);
        fmt=ten ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
        tex=device.texture(fmt,false,D3D11_BIND_SHADER_RESOURCE);
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MipLevels=1;
        desc.Format=ten ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
        dx(device.gpu->CreateShaderResourceView(tex.Get(),&desc,&y));
        desc.Format=ten ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
        dx(device.gpu->CreateShaderResourceView(tex.Get(),&desc,&uv));
    }
    void read(Device& device,int n) {
        if (n==decoder.last) return;
        auto* frame=decoder.at(n);
        require(frame->format==AV_PIX_FMT_D3D11 && frame->width==3840 &&
                frame->height==2160,"Expected a UHD D3D11VA frame");
        auto* src=reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
        UINT slice=UINT(reinterpret_cast<uintptr_t>(frame->data[1]));
        D3D11_TEXTURE2D_DESC desc{};
        src->GetDesc(&desc);
        require(desc.Format==fmt && desc.MipLevels==1 && slice<desc.ArraySize,"Bad decoder slice");
        // Decoder array slices are not general shader resources. Copy only the
        // visible rectangle while the AVFrame still owns the decoder surface.
        D3D11_BOX box{0,0,0,3840,2160,1};
        device.ctx->CopySubresourceRegion(tex.Get(),0,0,0,0,src,slice,&box);
        ++copies;
    }
};

struct GpuEngine {
    Device& d;
    int width;
    VideoPlane a,b,c;
    ReverseWindow<Surface> reverse;
    SurfacePool small,output;
    ComPtr<ID3D11ComputeShader> mix,reduce;
    ComPtr<ID3D11DeviceContext> deferred;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11ShaderResourceView> lut;
    struct Shot {
        UINT width,height;
        float weight;
        UINT flags,x,y,pad[2];
    };
    static_assert(sizeof(Shot)==32);
    explicit GpuEngine(Device& device,int w) : d(device),width(w) {
        require(w==3840 || w==1920,"Unsupported GPU size");
        a.open(d,true);
        b.open(d,false);
        c.open(d,true);
        dx(d.gpu->CreateDeferredContext(0,&deferred));
        auto shader=[&](const char* entry,ID3D11ComputeShader** out) {
            ComPtr<ID3DBlob> code,errors;
            HRESULT hr=D3DCompileFromFile(L"../../experiments/integrated/mix.hlsl",nullptr,nullptr,entry,
                                     "cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
            if (FAILED(hr) && errors)
                fprintf(stderr,"%s\n",static_cast<char*>(errors->GetBufferPointer()));
            dx(hr);
            dx(d.gpu->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,out));
        };
        shader("Reduce",&reduce);
        shader("Compose",&mix);
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth=sizeof(Shot);
        cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        cb.Usage=D3D11_USAGE_DYNAMIC;
        cb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        dx(d.gpu->CreateBuffer(&cb,nullptr,&constants));
        std::array<unsigned char,256> curve{};
        for (int i=0;i<256;++i) curve[i]=std::lround(255*std::pow(i/255.,0.88));
        D3D11_TEXTURE1D_DESC desc{};
        desc.Width=256;
        desc.ArraySize=desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R8_UNORM;
        desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA bytes{curve.data(),256,0};
        ComPtr<ID3D11Texture1D> tex;
        dx(d.gpu->CreateTexture1D(&desc,&bytes,&tex));
        dx(d.gpu->CreateShaderResourceView(tex.Get(),nullptr,&lut));
    }

    // Submit atomically to the same immediate context Qt uses. Restore graphics
    // state, and rely on device command order rather than a CPU fence per layer.
    void dispatch(ID3D11ComputeShader* shader,const Shot& shot,const Surface& out,
                  const std::array<ID3D11ShaderResourceView*,6>& inputs) {
        D3D11_MAPPED_SUBRESOURCE map{};
        dx(deferred->Map(constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map));
        memcpy(map.pData,&shot,sizeof shot);
        deferred->Unmap(constants.Get(),0);
        deferred->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        deferred->CSSetShader(shader,nullptr,0);
        deferred->CSSetShaderResources(0,UINT(inputs.size()),inputs.data());
        deferred->CSSetUnorderedAccessViews(0,1,out->target.GetAddressOf(),nullptr);
        deferred->Dispatch((out->width+15)/16,(out->width*9/16+15)/16,1);
        ComPtr<ID3D11CommandList> list;
        dx(deferred->FinishCommandList(FALSE,&list));
        d.ctx->ExecuteCommandList(list.Get(),TRUE);
    }

    bool prepared=false;
    // Optional short-sequence cache. Never retain a full-resolution source
    // slice or a scene-composited frame here. The key is valid only for
    // this engine's immutable third source and fixed inset size.
    std::array<Surface,240> tiles{};
    bool tileMode=false;
    size_t tileCount=0;
    Surface tile(int source) {
        c.read(d,source);
        auto image=small.take(d,width/4,tileMode ? tileCount : 16);
        Shot geometry{UINT(width),UINT(width*9/16),0,0,0,0,{}};
        dispatch(reduce.Get(),geometry,image,{c.y.Get(),c.uv.Get(),nullptr,nullptr,nullptr,nullptr});
        return image;
    }
    // The only reversed interval in this immutable test sequence. Hold its
    // reduced tiles for this media/scale generation, not full decoder slices.
    void prepareReverse() {
        reverse.angle(180,true,[&](int source){return tile(source);});
        prepared=true;
    }

    void prepareTiles() {
        require(!prepared && !tileMode && small.images.empty(),"Prepare tiles on a fresh instance");
        std::array<bool,240> used{};
        for (int i=0;i<length;++i) {
            int source=overlayIndex(i);
            if (source>=0) used.at(size_t(source))=true;
        }
        tileCount=std::count(used.begin(),used.end(),true);
        size_t bytes=tileCount*(width/4)*(width*9/64)*4;
        require(bytes<=448u*1024*1024,"Third-layer tile budget exceeded");
        tileMode=true;
        for (size_t i=0;i<used.size();i++) if (used[i]) tiles[i]=tile(int(i));
        printf("prepared_tiles=%zu bytes=%zu\n",tileCount,bytes);
    }

    Surface render(int n,Plan plan,bool third=true,bool cached=true) {
        require(n>=0 && n<length,"Invalid project position");
        UINT flags=(plan.scene(n)%2==0 ? 1u:0u)|(plan.pip ? 2u:0u)|(plan.grade ? 4u:0u);
        Shot shot{UINT(width),UINT(width*9/16),float(plan.weight(n)),flags,
                  UINT(width/32 + (n%15)*width/600),UINT(width*9/16-width*9/64-width/32),{}};
        a.read(d,plan.source(n));
        b.read(d,plan.source(n));
        Surface thumb;
        if (third && tileMode) {
            int source=overlayIndex(n);
            if (source>=0) {
                thumb=tiles.at(size_t(source));
                require(bool(thumb),"Missing third-layer tile");
            }
        } else if (third && prepared && (n<180 || n>=195)) {
            int source=overlayIndex(n);
            if (source>=0) thumb=tile(source);
        } else if (third) {
            thumb=reverse.angle(n,cached,[&](int source){return tile(source);});
        } else if (!prepared) reverse.reset();
        if (thumb) shot.flags|=8;
        auto result=output.take(d,width,30);
        dispatch(mix.Get(),shot,result,{a.y.Get(),a.uv.Get(),b.y.Get(),b.uv.Get(),
                 thumb ? thumb->view.Get() : nullptr,lut.Get()});
        dx(d.gpu->GetDeviceRemovedReason());
        return result;
    }
};
