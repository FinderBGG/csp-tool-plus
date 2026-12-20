cbuffer LensDownsampleUniform : register(b0)
{
    int srcW;
    int srcH;
    int dstW;
    int dstH;
    int scale;
    int pad0;
    int pad1;
    int pad2;
};

Texture2D<float4>   srcTex : register(t0);
RWTexture2D<float4> dstTex : register(u0);

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const int dx = int(DTid.x);
    const int dy = int(DTid.y);
    if (dx >= dstW || dy >= dstH)
        return;

    const int x0 = dx * scale;
    const int y0 = dy * scale;
    const int x1 = min(srcW, x0 + scale);
    const int y1 = min(srcH, y0 + scale);

    float4 premulSum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float count = 0.0f;
    [loop]
    for (int sy = y0; sy < y1; ++sy)
    {
        [loop]
        for (int sx = x0; sx < x1; ++sx)
        {
            const float4 c = srcTex.Load(int3(sx, sy, 0));
            premulSum.rgb += c.rgb * c.a;
            premulSum.a += c.a;
            count += 1.0f;
        }
    }

    float4 outColor = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (count > 0.0f && premulSum.a > 1e-7f)
    {
        outColor.a = saturate(premulSum.a / count);
        outColor.rgb = saturate(premulSum.rgb / premulSum.a);
    }
    dstTex[int2(dx, dy)] = outColor;
}
