cbuffer LensUpsampleUniform : register(b0)
{
    int   outW;
    int   outH;
    int   srcOffsetX;
    int   srcOffsetY;

    float invOutW;
    float invOutH;
    float uvScaleX;
    float uvScaleY;

    float uvBiasX;
    float uvBiasY;
    float pad0;
    float pad1;
};

Texture2D<float4>   origTex       : register(t0);
Texture2D<float4>   selectAreaTex : register(t1);
Texture2D<float4>   previewTex    : register(t2);
SamplerState        sampler_line  : register(s0);
RWTexture2D<float4> rtTex         : register(u0);

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const int tx = int(DTid.x);
    const int ty = int(DTid.y);
    if (tx >= outW || ty >= outH)
        return;

    const float4 origColor = origTex.Load(int3(srcOffsetX + tx, srcOffsetY + ty, 0));
    const float selectAlpha = selectAreaTex.SampleLevel(
        sampler_line,
        (float2(tx, ty) + float2(0.5f, 0.5f)) * float2(invOutW, invOutH),
        0).z;

    if (selectAlpha <= 0.0f)
    {
        rtTex[int2(tx, ty)] = origColor;
        return;
    }

    const float2 puv = float2(
        (float(tx) + 0.5f) * uvScaleX + uvBiasX,
        (float(ty) + 0.5f) * uvScaleY + uvBiasY);
    const float4 blurredColor = previewTex.SampleLevel(sampler_line, puv, 0);

    const float4 srcPremul = float4(origColor.rgb * origColor.a, origColor.a);
    const float4 blurPremul = float4(blurredColor.rgb * blurredColor.a, blurredColor.a);
    const float4 outPremul = lerp(srcPremul, blurPremul, selectAlpha);

    float4 outColor = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (outPremul.a > 1e-7f)
    {
        outColor = float4(saturate(outPremul.rgb / outPremul.a), saturate(outPremul.a));
    }
    rtTex[int2(tx, ty)] = outColor;
}
