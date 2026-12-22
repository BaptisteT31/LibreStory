// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "gpu.hpp"

namespace reference {
using RGB=std::array<double,3>;
template<class T>
RGB sample(const AVFrame* image,int x,int y,int width) {
    // Use floating point centre coordinates and the original planar planes.
    int u=int((x+.5)*3840/width),v=int((y+.5)*3840/width);
    auto channel=[&](int p,int i,int j) {
        auto* data=image->data[p]+j*image->linesize[p];
        return reinterpret_cast<const T*>(data)[i]/(sizeof(T)==2?4.:1.);
    };
    double luma=(channel(0,u,v)-16)/219;
    double cb=(channel(1,u/2,v/2)-128)/224;
    double cr=(channel(2,u/2,v/2)-128)/224;
    RGB result{luma+1.402*cr,luma-.344136*cb-.714136*cr,luma+1.772*cb};
    for (auto& f:result) f=std::clamp(f,0.,1.);
    return result;
}

struct Oracle {
    Decoder a,b,c;
    std::array<int,256> curve{};
    Oracle() {
        a.open("A.mp4");
        b.open("B.mp4");
        c.open("A.mp4");
        for (int i=0;i<256;++i) curve[i]=std::lround(255*std::pow(i/255.,.88));
    }

    int compare(const D3D11_MAPPED_SUBRESOURCE& mapped,int w,int n,Plan edit,bool third) {
        auto* main=a.at(edit.source(n));
        auto* alt=b.at(edit.source(n));
        auto* independent=third && overlayIndex(n)>=0 ? c.at(overlayIndex(n)) : nullptr;
        require(main->format==AV_PIX_FMT_YUV420P10LE && alt->format==AV_PIX_FMT_YUV420P,
                "Unexpected oracle formats");
        const int h=w*9/16,iw=w/4,ih=h/4,edge=w/32,rx=w-iw-edge;
        const int bx=edge+(n%15)*w/600,by=h-ih-edge;
        double dissolve=edit.weight(n);
        int maximum=0;
        int64_t different=0;
        int failX=-1,failY=-1;
        for (int y=0;y<h;y++) {
            auto* row=static_cast<uint8_t*>(mapped.pData)+mapped.RowPitch*y;
            for (int x=0;x<w;x++) {
                RGB col{};
                int ix=x-rx,iy=y-edge;
                if (edit.pip && ix>=-3 && ix<iw+3 && iy>=-3 && iy<ih+3) {
                    if (ix<0 || iy<0 || ix>=iw || iy>=ih) col={244./255,244./255,239./255};
                    else if (edit.scene(n)%2) col=sample<uint16_t>(main,ix,iy,iw);
                    else col=sample<uint8_t>(alt,ix,iy,iw);
                } else {
                    auto one=sample<uint16_t>(main,x,y,w);
                    auto two=sample<uint8_t>(alt,x,y,w);
                    for (int k=0;k<3;k++) col[k]=one[k]*(1-dissolve)+two[k]*dissolve;
                }
                if (edit.grade) for (auto& channel:col)
                    channel=curve[std::lround(channel*255)]/255.;
                if (independent && x>=bx && x<bx+iw && y>=by && y<by+ih) {
                    auto thumb=sample<uint16_t>(independent,x-bx,y-by,iw);
                    for (int k=0;k<3;k++) col[k]=col[k]*.18+std::lround(thumb[k]*255)/255.*.82;
                }
                require(row[4*x+3]==255,"Nonopaque output");
                for (int k=0;k<3;k++) {
                    int error=std::abs(int(std::lround(255*col[k]))-row[x*4+k]);
                    different+=error!=0;
                    if (error>maximum) { maximum=error; failX=x; failY=y; }
                }
            }
        }
        printf("frame=%d max=%d location=%d,%d differing_channels=%lld\n",n,maximum,failX,failY,(long long)different);
        fflush(stdout);
        return maximum;
    }
};
}

inline void verify(GpuEngine& engine,Plan plan) {
    reference::Oracle oracle;
    auto& d=engine.d;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=engine.width;
    desc.Height=desc.Width*9/16;
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    dx(d.gpu->CreateTexture2D(&desc,nullptr,&staging));
    int maxError=0;
    for (int n : {0,45,52,75,179,180,187,194,195,255,345,359}) {
        Plan state=plan;
        state.pip=n!=345;
        state.grade=n!=359;
        bool third=n!=52;
        auto image=engine.render(n,state,third);
        d.ctx->CopyResource(staging.Get(),image->texture.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        dx(d.ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
        try {
            maxError=std::max(maxError,oracle.compare(map,engine.width,n,state,third));
        } catch(...) {
            d.ctx->Unmap(staging.Get(),0);
            throw;
        }
        d.ctx->Unmap(staging.Get(),0);
        require(maxError<=2,"Composition error over two 8-bit codes");
    }
    printf("validated=12 width=%d max_error=%d\n",engine.width,maxError);
}
