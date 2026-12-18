cbuffer RotationBlurUniform : register(b0)
{
    float centerX;
    float centerY;
    float amountRad;
    int   direction; // 0 = Clockwise, 1 = Counterclockwise, 2 = Both Directions

    float aspect;
    float invAspect;
    float cosTilt;
    float sinTilt;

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
    float pad1;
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

    const float dx = float(pxI) - centerX;
    const float dy = float(pyI) - centerY;

    // Transform into ellipse-aligned frame (matching CSP TPPRotationBlur.dll)
    const float u =  dx * cosTilt + dy * sinTilt;
    const float v = -dx * sinTilt + dy * cosTilt;
    const float vScaled = v * invAspect;
    const float r = length(float2(u, vScaled));

    // Official TPPRotationBlur.dll preserves pixels with elliptical radius < 1.0 untouched
    if (r < 1.0f || amountRad <= 1e-6f)
    {
        rtTex[int2(tx, ty)] = origColor;
        return;
    }

    const float theta0 = atan2(vScaled, u);
    float thetaStart = theta0;
    float thetaEnd = theta0;
    int steps = 1;

    const float arcLenPx = amountRad * r * max(1.0f, aspect);
    if (direction == 0)
    {
        // Clockwise (screen Y down => increasing theta is CW; sample trail [theta0 - amount, theta0])
        thetaStart = theta0 - amountRad;
        thetaEnd = theta0;
        steps = clamp(int(ceil(arcLenPx * 1.5f)), 1, 180);
    }
    else if (direction == 1)
    {
        // Counterclockwise: sample [theta0, theta0 + amount]
        thetaStart = theta0;
        thetaEnd = theta0 + amountRad;
        steps = clamp(int(ceil(arcLenPx * 1.5f)), 1, 180);
    }
    else
    {
        // Both Directions: symmetric [theta0 - 0.5*amount, theta0 + 0.5*amount] with exact center tap
        const float halfArc = 0.5f * amountRad;
        thetaStart = theta0 - halfArc;
        thetaEnd = theta0 + halfArc;
        const int halfSteps = clamp(int(ceil(0.5f * arcLenPx * 1.5f)), 1, 90);
        steps = halfSteps * 2;
    }

    const float dTheta = (thetaEnd - thetaStart) / float(steps);
    float c, s, dc, ds;
    sincos(thetaStart, s, c);
    sincos(dTheta, ds, dc);

    const float rCosT = r * cosTilt;
    const float rSinT = r * sinTilt;
    const float raCosT = (r * aspect) * cosTilt;
    const float raSinT = (r * aspect) * sinTilt;

    float4 premulSum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float sampleCount = 0.0f;

    [loop]
    for (int i = 0; i <= steps; ++i)
    {
        const float cx = centerX + (c * rCosT - s * raSinT);
        const float cy = centerY + (c * rSinT + s * raCosT);

        // Exclude out-of-canvas samples identically to official CSP TPPRotationBlur.dll
        if (cx >= -0.5f && cx < float(canvasW) - 0.5f &&
            cy >= -0.5f && cy < float(canvasH) - 0.5f)
        {
            const float sx = cx - float(inputOriginX);
            const float sy = cy - float(inputOriginY);
            premulSum   += SamplePremulBilinear(sx, sy);
            sampleCount += 1.0f;
        }

        const float nc = c * dc - s * ds;
        const float ns = s * dc + c * ds;
        c = nc;
        s = ns;
    }

    const float4 srcPremul = float4(origColor.rgb * origColor.a, origColor.a);
    const float4 blurredPremul = (sampleCount > 0.0f) ? (premulSum / sampleCount) : srcPremul;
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
