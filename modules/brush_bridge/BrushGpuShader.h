#pragma once
namespace BrushGpuCompute {
inline constexpr char shaderText[]=R"CSPGPU(
// Owned-data GPU shadow comparator. Native canvas is never written here.
// Per-row coordinates preserve native clipping and independently rounded origins.
struct GpuRow {
    uint4 geometry,flags;
    int4 origin,step;
    uint4 ink,colors;
    int4 paperInfo;
    uint4 paperAffine;
    int4 location;
};
StructuredBuffer<GpuRow> rows : register(t2);
StructuredBuffer<uint> tip : register(t0); // alpha | gray << 8
StructuredBuffer<uint> paper : register(t1);
RWStructuredBuffer<uint2> output : register(u0); // alpha, preserved-high-byte RGB
#ifndef CSPPLUS_TEST_ALPHA_DIVISOR
#define CSPPLUS_TEST_ALPHA_DIVISOR 1020
#endif

uint mixColor(uint a,uint b,uint w) {
    uint3 ca=uint3(a&255,(a>>8)&255,(a>>16)&255);
    uint3 cb=uint3(b&255,(b>>8)&255,(b>>16)&255);
    uint3 c=(ca*(32768-w)+cb*w+16384)>>15;
    return c.x|(c.y<<8)|(c.z<<16);
}
int wrap(int n,int d) { int r=n%d;return r<0?r+d:r; }

// SM5.0 integer-only emulation of modulo-2^64 arithmetic. Retains the low
// coefficient bits that affect negative coordinates and fractional rotations.
uint multiplyHigh(uint a,uint b) {
    uint p0=(a&65535u)*(b&65535u),p1=(a>>16)*(b&65535u);
    uint p2=(a&65535u)*(b>>16),p3=(a>>16)*(b>>16);
    uint middle=(p0>>16)+(p1&65535u)+(p2&65535u);
    return p3+(p1>>16)+(p2>>16)+(middle>>16);
}
uint2 multiplySigned(uint2 a,int b) {
    uint bits=asuint(b);
    return uint2(a.x*bits,multiplyHigh(a.x,bits)+a.y*bits-(b<0?a.x:0u));
}
uint2 addWide(uint2 a,uint2 b) {
    uint lo=a.x+b.x;return uint2(lo,a.y+b.y+(lo<a.x?1u:0u));
}
uint2 subtractWide(uint2 a,uint2 b) {
    return uint2(a.x-b.x,a.y-b.y-(a.x<b.x?1u:0u));
}
int2 paperCoordinate(uint2 pos,int4 paperInfo,uint4 paperAffine) {
    int x=asint(pos.x+asuint(paperInfo.z)),y=asint(pos.y+asuint(paperInfo.w));
    uint2 du=paperAffine.xy,dv=paperAffine.zw;
#ifdef CSPPLUS_TEST_TRUNCATE_AFFINE
    du.x=0;dv.x=0;
#endif
    uint2 u=subtractWide(multiplySigned(du,x),multiplySigned(dv,y));
    uint2 v=addWide(multiplySigned(dv,x),multiplySigned(du,y));
    return int2(wrap(asint(u.y),paperInfo.x),wrap(asint(v.y),paperInfo.y));
}

[numthreads(64,1,1)]
void main(uint3 pos:SV_DispatchThreadID) {
    GpuRow row=rows[pos.y];
    if(pos.x>=row.geometry.y)return;
    uint4 ink=row.ink,colors=row.colors;
    int4 paperInfo=row.paperInfo;
    uint4 paperAffine=row.paperAffine;
    uint sum=0,gray=0,count=0;
    // Unsigned arithmetic models the native signed-32 wrapping coordinates.
    uint4 start=asuint(row.origin);
    [unroll]for(uint j=0;j<4;++j) {
        uint2 base=j<2?start.xy:start.zw;
        uint2 delta=j<2?asuint(row.step.xy):asuint(row.step.zw);
        int2 xy=asint(base+delta*(2*pos.x+(j&1)))>>15;
        if(row.flags.x)xy.x=clamp(xy.x,0,int(row.geometry.z)-1);
        if(row.flags.y)xy.y=clamp(xy.y,0,int(row.geometry.w)-1);
        uint value=0;
        if(xy.x>=0&&xy.y>=0&&xy.x<int(row.geometry.z)&&xy.y<int(row.geometry.w))
            value=tip[xy.y*row.geometry.z+xy.x];
        uint a=value&255;
        if(a){sum+=a;gray+=(value>>8)&255;++count;}
    }
    uint coverage=(sum*ink.x)/CSPPLUS_TEST_ALPHA_DIVISOR;
    if(!coverage)return;
    gray=count?gray/count:0;
    uint color=mixColor(colors.x,colors.y,(gray*257+1)>>1);
    if(ink.w) {
        int2 xy=paperCoordinate(asuint(row.location.xy)+uint2(pos.x,0),paperInfo,paperAffine);
        uint pg=paper[xy.y*paperInfo.x+xy.x];if(colors.w)pg=255-pg;
        uint density=asuint(asint((((pg*257)+1)>>1)*colors.z)>>10);
        int cv=asint(asuint(asint(coverage*(colors.z+1024))>>10)-density);
        coverage=uint(clamp(cv,0,32768));
    }
    uint index=row.geometry.x+pos.x;
    uint2 previous=output[index];uint prior=previous.x;
    uint scaled=min(ink.y*coverage,0x40000000u),alpha=scaled>>15;
    if(!alpha)return;
    if(ink.z){if(alpha<=prior)return;prior=alpha;}
    else if(!prior||alpha==32768)prior=alpha;
    else {
        if(prior<ink.y)prior+=((ink.y-prior)*coverage)>>15;
        if(prior!=alpha)color=mixColor(previous.y,color,scaled/prior);
    }
    output[index]=uint2(prior,(previous.y&0xff000000u)|(color&0xffffffu));
}

)CSPGPU";
}
