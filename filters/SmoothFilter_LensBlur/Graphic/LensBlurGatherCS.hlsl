cbuffer LensGatherUniform : register(b0)
{
    int   inputOriginX;
    int   inputOriginY;
    int   outOriginX;
    int   outOriginY;

    int   inputW;
    int   inputH;
    int   outW;
    int   outH;

    int   intRadius;
    int   totalMaskPixels;
    float invGamma;
    float invScaleK;

    uint  off16x16;
    uint  end16x16;
    uint  off16x4;
    uint  end16x4;

    uint  off4x4;
    uint  end4x4;
    uint  off4x1;
    uint  end4x1;

    uint  off1x4;
    uint  end1x4;
    uint  off1x1;
    uint  end1x1;

    float invOutW;
    float invOutH;
    float pad0;
    float pad1;
};

Texture2D<float4>       origTex       : register(t0);
Texture2D<float4>       selectAreaTex : register(t1);
Texture2D<float4>       texL0         : register(t2);
Texture2D<float4>       texR4         : register(t3);
Texture2D<float4>       texB4         : register(t4);
Texture2D<float4>       texH16        : register(t5);
Texture2D<float4>       texB16        : register(t6);
Texture2D<float4>       texC4         : register(t7);
StructuredBuffer<int2>  taps          : register(t8);
SamplerState            sampler_line  : register(s0);
RWTexture2D<float4>     rtTex         : register(u0);

float SafeInvPow(float v, float ig, float isk)
{
    return (v > 0.0f) ? (pow(abs(v), ig) * isk) : 0.0f;
}

void AccumulateBorderBlock(
    Texture2D<float4> levelTex,
    int bx, int by, int bw, int bh,
    inout float4 sum,
    inout int validCount)
{
    if (bx >= 0 && bx + bw <= inputW && by >= 0 && by + bh <= inputH)
    {
        sum += levelTex.Load(int3(bx, by, 0));
        validCount += bw * bh;
        return;
    }
    if (bx + bw <= 0 || bx >= inputW || by + bh <= 0 || by >= inputH)
    {
        return;
    }
    const int x0 = max(0, bx);
    const int y0 = max(0, by);
    const int x1 = min(inputW, bx + bw);
    const int y1 = min(inputH, by + bh);
    [loop]
    for (int iy = y0; iy < y1; ++iy)
    {
        [loop]
        for (int ix = x0; ix < x1; ++ix)
        {
            sum += texL0.Load(int3(ix, iy, 0));
        }
    }
    validCount += (x1 - x0) * (y1 - y0);
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const int tx = int(DTid.x);
    const int ty = int(DTid.y);
    if (tx >= outW || ty >= outH)
        return;

    const int2 srcCoord = int2((outOriginX - inputOriginX) + tx, (outOriginY - inputOriginY) + ty);
    const float4 origColor = origTex.Load(int3(srcCoord, 0));

    const float selectAlpha = selectAreaTex.SampleLevel(
        sampler_line,
        (float2(tx, ty) + float2(0.5f, 0.5f)) * float2(invOutW, invOutH),
        0).z;
    if (selectAlpha <= 0.0f)
    {
        rtTex[int2(tx, ty)] = origColor;
        return;
    }

    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    int validCount = 0;

    const bool interior =
        (srcCoord.x >= intRadius) && (srcCoord.x < inputW - intRadius) &&
        (srcCoord.y >= intRadius) && (srcCoord.y < inputH - intRadius);

    if (interior)
    {
        uint i;
        [loop]
        for (i = off16x16; i < end16x16; ++i)
            sum += texB16.Load(int3(srcCoord + taps[i], 0));
        [loop]
        for (i = off16x4; i < end16x4; ++i)
            sum += texH16.Load(int3(srcCoord + taps[i], 0));
        [loop]
        for (i = off4x4; i < end4x4; ++i)
            sum += texB4.Load(int3(srcCoord + taps[i], 0));
        [loop]
        for (i = off4x1; i < end4x1; ++i)
            sum += texR4.Load(int3(srcCoord + taps[i], 0));
        [loop]
        for (i = off1x4; i < end1x4; ++i)
            sum += texC4.Load(int3(srcCoord + taps[i], 0));
        [loop]
        for (i = off1x1; i < end1x1; ++i)
            sum += texL0.Load(int3(srcCoord + taps[i], 0));
        validCount = totalMaskPixels;
    }
    else
    {
        uint i;
        [loop]
        for (i = off16x16; i < end16x16; ++i)
        {
            const int2 p = srcCoord + taps[i];
            AccumulateBorderBlock(texB16, p.x, p.y, 16, 16, sum, validCount);
        }
        [loop]
        for (i = off16x4; i < end16x4; ++i)
        {
            const int2 p = srcCoord + taps[i];
            AccumulateBorderBlock(texH16, p.x, p.y, 16, 4, sum, validCount);
        }
        [loop]
        for (i = off4x4; i < end4x4; ++i)
        {
            const int2 p = srcCoord + taps[i];
            AccumulateBorderBlock(texB4, p.x, p.y, 4, 4, sum, validCount);
        }
        [loop]
        for (i = off4x1; i < end4x1; ++i)
        {
            const int2 p = srcCoord + taps[i];
            AccumulateBorderBlock(texR4, p.x, p.y, 4, 1, sum, validCount);
        }
        [loop]
        for (i = off1x4; i < end1x4; ++i)
        {
            const int2 p = srcCoord + taps[i];
            AccumulateBorderBlock(texC4, p.x, p.y, 1, 4, sum, validCount);
        }
        [loop]
        for (i = off1x1; i < end1x1; ++i)
        {
            const int2 p = srcCoord + taps[i];
            if (p.x >= 0 && p.x < inputW && p.y >= 0 && p.y < inputH)
            {
                sum += texL0.Load(int3(p, 0));
                validCount += 1;
            }
        }
    }

    float4 blurredPremul = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (validCount > 0 && sum.a > 1e-7f)
    {
        const float outA = saturate(sum.a / float(validCount));
        const float invAlphaSum = 1.0f / sum.a;
        const float3 meanPow = sum.rgb * invAlphaSum;
        const float3 rgb = saturate(float3(
            SafeInvPow(meanPow.r, invGamma, invScaleK),
            SafeInvPow(meanPow.g, invGamma, invScaleK),
            SafeInvPow(meanPow.b, invGamma, invScaleK)));
        blurredPremul = float4(rgb * outA, outA);
    }

    const float4 srcPremul = float4(origColor.rgb * origColor.a, origColor.a);
    const float4 outPremul = lerp(srcPremul, blurredPremul, selectAlpha);

    float4 outColor;
    if (outPremul.a > 1e-6f)
    {
        outColor = float4(saturate(outPremul.rgb / outPremul.a), saturate(outPremul.a));
    }
    else
    {
        outColor = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    rtTex[int2(tx, ty)] = outColor;
}
