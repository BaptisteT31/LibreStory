// SPDX-License-Identifier: GPL-3.0-only
// SDR trial. Limited-range BT.601, nearest sampling at the pixel centre.
Texture2D<float> ay : register(t0);
Texture2D<float2> auv : register(t1);
Texture2D<float> by : register(t2);
Texture2D<float2> buv : register(t3);
Texture2D<float4> inset : register(t4);
Texture1D<float> curve : register(t5);
RWTexture2D<unorm float4> outputImage : register(u0);

cbuffer Shot : register(b0) {
    uint width;
    uint height;
    float blendB;
    uint flags; // 1 = A is primary, 2 = inset, 4 = LUT, 8 = independent layer
    uint2 origin;
    uint2 unused;
};

float3 rgb(float y, float2 uv, float scale) {
    float base=(y*scale-16.0)/219.0;
    float2 c=(uv*scale-128.0)/224.0;
    return saturate(base+float3(1.402*c.y,-0.344136*c.x-0.714136*c.y,1.772*c.x));
}
float3 sampleA(uint2 p) {
    return rgb(ay.Load(int3(p,0)),auv.Load(int3(p/2,0)),65535.0/256.0);
}
float3 sampleB(uint2 p) {
    return rgb(by.Load(int3(p,0)),buv.Load(int3(p/2,0)),255.0);
}
uint2 mapPixel(uint2 p, uint w) {
    return (2*p+1)*1920/w;
}

[numthreads(16,16,1)]
void Reduce(uint3 thread : SV_DispatchThreadID) {
    uint2 p=thread.xy;
    if (p.x>=width/4 || p.y>=height/4) return;
    outputImage[p]=float4(sampleA(mapPixel(p,width/4)),1);
}

[numthreads(16,16,1)]
void Compose(uint3 thread : SV_DispatchThreadID) {
    uint2 p=thread.xy;
    if (p.x>=width || p.y>=height) return;
    uint2 extent=uint2(width,height)/4;
    uint2 pos=uint2(width-extent.x-width/32,width/32);
    uint2 uv=mapPixel(p,width);
    float3 col;
    if ((flags&2) && all(p>=pos-3) && all(p<pos+extent+3)) {
        if (all(p>=pos) && all(p<pos+extent)) {
            uint2 s=mapPixel(p-pos,extent.x);
            col=(flags&1) ? sampleB(s) : sampleA(s);
        } else {
            col=float3(244,244,239)/255.0;
        }
    } else {
        [branch] if (blendB==0) col=sampleA(uv);
        else if (blendB==1) col=sampleB(uv);
        else col=lerp(sampleA(uv),sampleB(uv),blendB);
    }
    if (flags&4) {
        uint3 c=(uint3)floor(col*255+0.5);
        col=float3(curve.Load(int2(c.x,0)),curve.Load(int2(c.y,0)),curve.Load(int2(c.z,0)));
    }
    if ((flags&8) && all(p>=origin) && all(p<origin+extent))
        col=lerp(col,inset.Load(int3(p-origin,0)).rgb,0.82);
    outputImage[p]=float4(col,1);
}
