cbuffer RadialBlurUniform : register(b0)
{
    float centerX;
    float centerY;
    float amount;
    int   direction; // 0 = Both, 1 = Outward, 2 = Inward

    int   method;    // 0 = Box, 1 = Smooth (linear triangle weight)
    int   inputOriginX;
    int   inputOriginY;
    int   outOriginX;

    int   outOriginY;
    int   inputW;
    int   inputH;
    int   outW;

    int   outH;
    int   canvasW;
    int   canvasH;
    float invInputW;

    float invInputH;
    float invOutW;
    float invOutH;
    float pad0;
};

Texture2D<float4> origTex       : register(t0);
Texture2D<float4> selectAreaTex : register(t1);
SamplerState      sampler_line  : register(s0);
RWTexture2D<float4> rtTex       : register(u0);

float4 SamplePremulBilinear(float sx, float sy)
{
    const float cx = clamp(sx, 0.0f, float(inputW - 1));
    const float cy = clamp(sy, 0.0f, float(inputH - 1));
    const int x0 = int(floor(cx));
    const int y0 = int(floor(cy));
    const int x1 = min(x0 + 1, inputW - 1);
    const int y1 = min(y0 + 1, inputH - 1);
    const float fx = cx - float(x0);
    const float fy = cy - float(y0);

    const float4 c00 = origTex.Load(int3(x0, y0, 0));
    const float4 c10 = origTex.Load(int3(x1, y0, 0));
    const float4 c01 = origTex.Load(int3(x0, y1, 0));
    const float4 c11 = origTex.Load(int3(x1, y1, 0));

    const float4 p00 = float4(c00.rgb * c00.a, c00.a);
    const float4 p10 = float4(c10.rgb * c10.a, c10.a);
    const float4 p01 = float4(c01.rgb * c01.a, c01.a);
    const float4 p11 = float4(c11.rgb * c11.a, c11.a);

    return lerp(lerp(p00, p10, fx), lerp(p01, p11, fx), fy);
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const int tx = int(DTid.x);
    const int ty = int(DTid.y);
    if (tx >= outW || ty >= outH)
        return;

    const int pxI = outOriginX + tx;
    const int pyI = outOriginY + ty;
    const int2 srcCoord = int2(pxI - inputOriginX, pyI - inputOriginY);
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

    const float px = float(pxI);
    const float py = float(pyI);
    const float dx = px - centerX;
    const float dy = py - centerY;
    const float scale = amount * 0.018f; // Exact CSP RadialBlur.dll scale factor
    const float majorDist = max(abs(dx), abs(dy));
    const float spanPx = majorDist * scale;

    if (spanPx < 0.5f || amount <= 0.0f)
    {
        rtTex[int2(tx, ty)] = origColor;
        return;
    }

    float uStart = 0.0f;
    float uEnd = 0.0f;
    int steps = 1;
    int zeroIdx = 0;
    float maxStepDist = 1.0f;

    if (direction == 0)
    {
        // Both Directions: symmetric [-0.5*scale, +0.5*scale] with exact center tap at u=0
        const int halfSteps = clamp(int(floor(0.5f * spanPx + 0.5f)), 1, 80);
        steps = halfSteps * 2;
        zeroIdx = halfSteps;
        maxStepDist = float(halfSteps);
        uStart = -0.5f * scale;
        uEnd = 0.5f * scale;
    }
    else if (direction == 1)
    {
        // Outward: sample toward center [-scale, 0] so streaks radiate outward
        steps = clamp(int(floor(spanPx + 0.5f)), 1, 160);
        zeroIdx = steps;
        maxStepDist = float(steps);
        uStart = -scale;
        uEnd = 0.0f;
    }
    else
    {
        // Inward: sample away from center [0, +scale] so streaks pull toward center
        steps = clamp(int(floor(spanPx + 0.5f)), 1, 160);
        zeroIdx = 0;
        maxStepDist = float(steps);
        uStart = 0.0f;
        uEnd = scale;
    }

    const float invSteps = 1.0f / float(steps);
    const float du = (uEnd - uStart) * invSteps;

    float4 premulSum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weightSum = 0.0f;

    [loop]
    for (int i = 0; i <= steps; ++i)
    {
        const float u = uStart + du * float(i);
        const float cx = px + u * dx;
        const float cy = py + u * dy;

        // Exclude out-of-canvas samples identically to native CSP RadialBlur.dll
        if (cx < -0.5f || cx >= float(canvasW) - 0.5f ||
            cy < -0.5f || cy >= float(canvasH) - 0.5f)
        {
            continue;
        }

        const float w = (method == 1)
            ? ((maxStepDist + 1.0f) - abs(float(i - zeroIdx)))
            : 1.0f;

        const float sx = cx - float(inputOriginX);
        const float sy = cy - float(inputOriginY);
        premulSum += SamplePremulBilinear(sx, sy) * w;
        weightSum += w;
    }

    const float4 srcPremul = float4(origColor.rgb * origColor.a, origColor.a);
    const float4 blurredPremul = (weightSum > 0.0f) ? (premulSum / weightSum) : srcPremul;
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
