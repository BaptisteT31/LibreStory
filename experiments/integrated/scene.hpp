// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "gpu.hpp"
#include <QQuickPaintedItem>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QtQuick/qsgtexture_platform.h>
#include <QQuickGraphicsDevice>
#include <QPainter>
#include <atomic>

struct Ready {
    int n;
    QImage pixels;
    Surface surface;
    double cost;
};

struct MonitorBase {
    std::atomic<int> painted{-1};
    virtual ~MonitorBase()=default;
    virtual void setImage(const Ready& image)=0;
    virtual void redraw()=0;
};

class Monitor : public QQuickPaintedItem, public MonitorBase {
    QImage current;
    int serial = -1;
public:
    void redraw() override { update(); }
    void setImage(const Ready& image) override {
        current=image.pixels;
        serial=image.n;
        update();
    }
    void paint(QPainter* p) override {
        p->fillRect(boundingRect(),Qt::black);
        if (!current.isNull()) {
            p->setRenderHint(QPainter::SmoothPixmapTransform);
            p->drawImage(boundingRect(),current);
        }
        painted.store(serial);
    }
};

// One lease for the visible scene graph node, independent of the GUI's next image.
struct TextureNode : QSGSimpleTextureNode {
    Surface held;
};

class GpuMonitor : public QQuickItem, public MonitorBase {
    Surface surface;
    int serial=-1;
public:
    GpuMonitor() { setFlag(ItemHasContents,true); }
    void redraw() override { update(); }
    void setImage(const Ready& image) override {
        surface=image.surface;
        serial=image.n;
        update();
    }
    QSGNode* updatePaintNode(QSGNode* old,UpdatePaintNodeData*) override {
        if (!surface) { delete old; return nullptr; }
        auto* node=static_cast<TextureNode*>(old);
        if (!node || node->held!=surface) {
            int w=surface->width;
            auto* wrapped=QNativeInterface::QSGD3D11Texture::fromNative(
                    surface->texture.Get(),window(),QSize(w,w*9/16));
            if (!wrapped) {
                delete old;
                painted.store(-2);
                return nullptr;
            }
            delete old;
            node=new TextureNode;
            node->held=surface;
            node->setTexture(wrapped);
            node->setOwnsTexture(true);
            node->setFiltering(QSGTexture::Linear);
        }
        node->setRect(boundingRect());
        painted.store(serial);
        return node;
    }
};

// DXGI enumeration order can change between the Qt and console executables.
inline LUID adapterId(UINT vendor) {
    ComPtr<IDXGIFactory1> factory;
    dx(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    for (UINT i=0;;++i) {
        ComPtr<IDXGIAdapter1> adapter;
        HRESULT hr=factory->EnumAdapters1(i,&adapter);
        if (hr==DXGI_ERROR_NOT_FOUND) break;
        dx(hr);
        DXGI_ADAPTER_DESC1 desc{};
        dx(adapter->GetDesc1(&desc));
        if (desc.VendorId==vendor && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))
            return desc.AdapterLuid;
    }
    throw std::runtime_error("Requested GPU unavailable");
}

inline void adoptQtDevice(QQuickWindow& window,Device& d,UINT vendor) {
    auto* r=window.rendererInterface();
    require(!d.ref && r->graphicsApi()==QSGRendererInterface::Direct3D11,"Expected fresh D3D11 scene");
    auto* gpu=static_cast<ID3D11Device*>(r->getResource(&window,QSGRendererInterface::DeviceResource));
    require(gpu && !(gpu->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED),"Unsuitable Qt device");
    ComPtr<IDXGIDevice> dev;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    dx(gpu->QueryInterface(IID_PPV_ARGS(&dev)));
    dx(dev->GetAdapter(&adapter));
    dx(adapter->GetDesc(&desc));
    require(desc.VendorId==vendor,"Qt selected a different adapter");
    printf("Qt device vendor=%04x device=%04x flags=%04x\n",desc.VendorId,desc.DeviceId,gpu->GetCreationFlags());
    d.ref=av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!d.ref) throw std::bad_alloc();
    auto* base=reinterpret_cast<AVHWDeviceContext*>(d.ref->data);
    auto* hw=static_cast<AVD3D11VADeviceContext*>(base->hwctx);
    gpu->AddRef();
    hw->device=gpu;
    check(av_hwdevice_ctx_init(d.ref));
    d.gpu=hw->device;
    d.ctx=hw->device_context;
    protectDevice(d);
}
