// SPDX-License-Identifier: GPL-3.0-only
// SDR trial. Limited-range BT.601, one cropped source, nearest pixel centre.
Texture2D<float> luma : register(t0);
Texture2D<float2> chroma : register(t1);
Texture1D<float> curve : register(t2);
RWTexture2D<unorm float4> outputImage : register(u0);

cbuffer Tile : register(b0) {
    uint2 size;
    uint2 origin;
    uint2 extent;
    uint ten;
    uint grade;
};

[numthreads(16,16,1)]
void Tile(uint3 thread : SV_DispatchThreadID) {
    uint2 p=thread.xy;
    if (any(p>=size)) return;
    uint2 s=origin+(2*p+1)*extent/(2*size);
    float scale=ten ? 65535.0/256.0 : 255.0;
    float y=(luma.Load(int3(s,0))*scale-16.0)/219.0;
    float2 c=(chroma.Load(int3(s/2,0))*scale-128.0)/224.0;
    float3 col=saturate(y+float3(1.402*c.y,-0.344136*c.x-0.714136*c.y,1.772*c.x));
    if (grade) {
        uint3 i=(uint3)floor(col*255+0.5);
        col=float3(curve.Load(int2(i.x,0)),curve.Load(int2(i.y,0)),curve.Load(int2(i.z,0)));
    }
    outputImage[p]=float4(col,1);
}
