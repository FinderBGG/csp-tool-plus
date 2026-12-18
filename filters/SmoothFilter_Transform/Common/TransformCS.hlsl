// Unified GPU Compute Shader for all 10 CSP Transform (变换) filters.
// Uses exact 2x2 premultiplied bilinear interpolation & native selection compositing.

cbuffer TransformUniform : register(b0)
{
    int kind;
    int normMode;
    int modeA;
    int modeB;

    int inputOriginX;
    int inputOriginY;
    int outOriginX;
    int outOriginY;

    int inputW;
    int inputH;
    int outW;
    int outH;

    int selL;
    int selT;
    int selR;
    int selB;

    int boxL;
    int boxT;
    int boxR;
    int boxB;

    int clipToBox;
    int oobMode;
    int waveCount;
    int useLut;

    float centerX;
    float centerY;
    float halfL;
    float halfR;

    float halfT;
    float halfB;
    float midX;
    float midY;

    float boxHalfW;
    float boxHalfH;
    float lutMaxR;
    float lutInvMaxR;

    float f0;
    float f1;
    float f2;
    float f3;

    float f4;
    float f5;
    float f6;
    float f7;

    float4 waveTable[20];
};

Texture2D<float4> srcTex : register(t0);
Texture2D<float4> selTex : register(t1);
Texture1D<float>  lutTex : register(t2);
SamplerState      lutSampler : register(s0);
RWTexture2D<float4> dstTex : register(u0);

static const float PI = 3.14159265358979323846f;
static const float TWO_PI = 6.28318530717958647692f;
static const float HALF_PI = 1.57079632679489661923f;

float4 LoadSrcPixel(int cx, int cy)
{
    int lx = clamp(cx - inputOriginX, 0, inputW - 1);
    int ly = clamp(cy - inputOriginY, 0, inputH - 1);
    return srcTex.Load(int3(lx, ly, 0));
}

// Exact premultiplied 2x2 bilinear sample matching CSP native (GeometricDistortionFishEye/Panorama)
float4 SampleSrcBilinear(float sx, float sy)
{
    // Clamp to selection/input sampling bounds
    float minX = (float)inputOriginX;
    float minY = (float)inputOriginY;
    float maxX = (float)(inputOriginX + inputW - 1);
    float maxY = (float)(inputOriginY + inputH - 1);

    float csx = clamp(sx, minX, maxX);
    float csy = clamp(sy, minY, maxY);

    int x0 = (int)floor(csx);
    int y0 = (int)floor(csy);
    int x1 = min(x0 + 1, inputOriginX + inputW - 1);
    int y1 = min(y0 + 1, inputOriginY + inputH - 1);
    float fx = csx - (float)x0;
    float fy = csy - (float)y0;

    float4 c00 = LoadSrcPixel(x0, y0);
    float4 c10 = LoadSrcPixel(x1, y0);
    float4 c01 = LoadSrcPixel(x0, y1);
    float4 c11 = LoadSrcPixel(x1, y1);

    float a0 = lerp(c00.a, c10.a, fx);
    float a1 = lerp(c01.a, c11.a, fx);
    float a  = lerp(a0, a1, fy);

    if (a * 255.0f < 0.5f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    if (a * 255.0f >= 254.5f)
    {
        float3 r0 = lerp(c00.rgb, c10.rgb, fx);
        float3 r1 = lerp(c01.rgb, c11.rgb, fx);
        return float4(saturate(lerp(r0, r1, fy)), 1.0f);
    }

    float3 p0 = lerp(c00.rgb * c00.a, c10.rgb * c10.a, fx);
    float3 p1 = lerp(c01.rgb * c01.a, c11.rgb * c11.a, fx);
    float3 rgb = lerp(p0, p1, fy) / a;
    return float4(saturate(rgb), saturate(a));
}

float SampleLut(float rNorm)
{
    float u = saturate(rNorm * lutInvMaxR);
    // Map [0, 1] to texel centers [0.5/4096, 4095.5/4096]
    float tc = (u * 4095.0f + 0.5f) / 4096.0f;
    return lutTex.SampleLevel(lutSampler, tc, 0.0f);
}

void PixelToNorm(float px, float py, out float u, out float v)
{
    if (normMode == 1)
    {
        u = (px <= centerX) ? ((px - centerX) / halfL) : ((px - centerX) / halfR);
        v = (py <= centerY) ? ((py - centerY) / halfT) : ((py - centerY) / halfB);
        u = clamp(u, -1.0f, 1.0f);
        v = clamp(v, -1.0f, 1.0f);
    }
    else
    {
        u = (boxHalfW > 0.0f) ? ((px - midX) / boxHalfW) : 0.0f;
        v = (boxHalfH > 0.0f) ? ((py - midY) / boxHalfH) : 0.0f;
    }
}

void NormToPixel(float su, float sv, out float sx, out float sy)
{
    if (normMode == 1)
    {
        sx = (su <= 0.0f) ? (centerX + su * halfL) : (centerX + su * halfR);
        sy = (sv <= 0.0f) ? (centerY + sv * halfT) : (centerY + sv * halfB);
        sx = clamp(sx, (float)selL, (float)(selR - 1));
        sy = clamp(sy, (float)selT, (float)(selB - 1));
    }
    else
    {
        sx = midX + su * boxHalfW;
        sy = midY + sv * boxHalfH;
        sx = clamp(sx, (float)boxL, (float)(boxR - 1));
        sy = clamp(sy, (float)boxT, (float)(boxB - 1));
    }
}

float EvalTriangleWave(float phase01)
{
    float p = frac(phase01);
    if (p <= 0.25f)      return p * 4.0f;
    else if (p <= 0.75f) return 2.0f - p * 4.0f;
    else                 return p * 4.0f - 4.0f;
}

float EvalRectWave(float phase01)
{
    float p = frac(phase01);
    // Matches Waveform.dll 0x230b: (0..0.25] -> +1, (0.25..0.5] -> -1, (0.5..0.75] -> +1? Wait:
    // 0..0x4000 (+1), 0x4001..0x8000 (-1), 0x8001..0xc000 (+1), 0xc001..0xffff (-1)
    // Wait: let's match exact branches from Waveform.dll:
    // cmp 0x4000; jbe +1; cmp 0x8000; jbe -1; cmp 0xc000; jbe +1; else -1!
    if (p <= 0.25f)      return 1.0f;
    else if (p <= 0.50f) return -1.0f;
    else if (p <= 0.75f) return 1.0f;
    else                 return -1.0f;
}

[numthreads(16, 16, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    int ox = (int)tid.x;
    int oy = (int)tid.y;
    if (ox >= outW || oy >= outH)
        return;

    int px = outOriginX + ox;
    int py = outOriginY + oy;
    float4 orig = LoadSrcPixel(px, py);

    uint selW, selH;
    selTex.GetDimensions(selW, selH);
    float mask = 1.0f;
    if (selW > 1 || selH > 1)
    {
        float4 ms = selTex.Load(int3(ox, oy, 0));
        mask = ms.a;
        if (mask <= 0.0f)
        {
            dstTex[tid.xy] = orig;
            return;
        }
    }

    if (clipToBox != 0)
    {
        if (boxHalfW <= 0.5f || boxHalfH <= 0.5f ||
            px < boxL || px >= boxR || py < boxT || py >= boxB)
        {
            dstTex[tid.xy] = orig;
            return;
        }
    }

    float u, v;
    PixelToNorm((float)px, (float)py, u, v);

    float su = u;
    float sv = v;
    bool valid = true;
    bool useOriginal = false;

    if (kind == 0) // FishEyeCorrect (失真修正)
    {
        float u1 = u * f0;
        float v1 = v * f0;
        float r = sqrt(u1 * u1 + v1 * v1);
        if (r < 1e-6f)
        {
            su = u1;
            sv = v1;
        }
        else if (r > lutMaxR || lutMaxR <= 1e-6f)
        {
            valid = false;
        }
        else
        {
            float rs = SampleLut(r);
            float sc = rs / r;
            su = u1 * sc;
            sv = v1 * sc;
            if (su < -1.0f || su > 1.0f || sv < -1.0f || sv > 1.0f)
                valid = false;
        }
    }
    else if (kind == 1) // Panorama (全景转换)
    {
        float u1 = u * f0;
        float v1 = v * f0;
        if (f1 < 0.01f)
        {
            su = u1;
            sv = v1;
            if (su < -1.0f || su > 1.0f || sv < -1.0f || sv > 1.0f)
                valid = false;
        }
        else
        {
            float c = f4;
            float s = f5;
            float ru = (u1 * c + v1 * s) * f3;
            float rv = (v1 * c - u1 * s) * f3;
            if (ru <= -HALF_PI || ru >= HALF_PI || rv <= -HALF_PI || rv >= HALF_PI)
            {
                valid = false;
            }
            else
            {
                float tu = tan(ru) * f2;
                float tv = tan(rv) * f2 / cos(ru);
                su = tu * c - tv * s;
                sv = tu * s + tv * c;
                if (su < -1.0f || su > 1.0f || sv < -1.0f || sv > 1.0f)
                    valid = false;
            }
        }
    }
    else if (kind == 2) // FishEyeLens (鱼眼镜头)
    {
        float r = sqrt(u * u + v * v);
        if (r < 1e-6f)
        {
            su = 0.0f;
            sv = 0.0f;
        }
        else
        {
            float ang = r * f1;
            if (ang >= 1.5f)
            {
                valid = false;
                useOriginal = false;
            }
            else
            {
                float rs = tan(ang) * f2;
                float sc = rs / r;
                su = u * sc;
                sv = v * sc;
                if (su < -1.0f || su > 1.0f || sv < -1.0f || sv > 1.0f)
                {
                    valid = false;
                    useOriginal = false;
                }
            }
        }
    }
    else if (kind == 3) // Pinch (拉伸)
    {
        float r = sqrt(u * u + v * v);
        if (r > 1e-6f && r < 1.0f)
        {
            float sc = pow(r, f0 - 1.0f);
            su = clamp(u * sc, -1.0f, 1.0f);
            sv = clamp(v * sc, -1.0f, 1.0f);
        }
    }
    else if (kind == 4) // PolarCoord (极坐标转换)
    {
        if (modeA == 0) // Rectangular -> Polar
        {
            // Native PolarCd.dll 0x1350: angle = (0xc000 - atan2_16(u, v)) & 0xffff; r = min(1, 2*hypot)
            float th = atan2(v, u); // [-PI, PI]
            float a01 = frac(0.75f - th / TWO_PI);
            su = a01 * 2.0f - 1.0f;
            float r = sqrt(u * u + v * v);
            sv = min(1.0f, r * 2.0f - 1.0f);
        }
        else if (modeA == 1) // Polar -> Rectangular
        {
            float ang = (0.25f - 0.5f * u) * TWO_PI;
            float rad = (v + 1.0f) * 0.5f;
            su = rad * cos(ang);
            sv = rad * sin(ang);
        }
        else // Spherize (映射到球面)
        {
            float r = sqrt(u * u + v * v);
            if (r >= 1.0f)
            {
                valid = false;
                useOriginal = true;
            }
            else if (r > 1e-6f)
            {
                float rad = 1.0f - r;
                su = rad * (u / r);
                sv = rad * (v / r);
            }
            else
            {
                su = 1.0f;
                sv = 0.0f;
            }
        }
    }
    else if (kind == 5) // SimpleWave (波)
    {
        float c = f0;
        float s = f1;
        float amp = f2;
        float nw = f3;
        float ru = u * c + v * s;
        float rv = -u * s + v * c;
        float phase = frac((rv * 0.5f + 1.0f) * nw);
        float shift = amp * sin(phase * TWO_PI);
        float ru2 = ru + shift;
        su = ru2 * c - rv * s;
        sv = ru2 * s + rv * c;
        if (su < -1.0f || su > 1.0f || sv < -1.0f || sv > 1.0f)
            valid = false;
    }
    else if (kind == 6) // CurvedSurface (曲面投影)
    {
        if (modeA == 0) // Sphere
        {
            float r = sqrt(u * u + v * v);
            if (r > 1e-6f && r < 1.0f)
            {
                float rs = SampleLut(r);
                float sc = rs / r;
                su = clamp(u * sc, -1.0f, 1.0f);
                sv = clamp(v * sc, -1.0f, 1.0f);
            }
        }
        else // Cylinder
        {
            float c = f0;
            float s = f1;
            float ru = u * c + v * s;
            float rv = -u * s + v * c;
            float aru = abs(ru);
            if (aru > 1e-6f && aru < 1.0f)
            {
                float rs = SampleLut(aru);
                ru = (ru >= 0.0f) ? rs : -rs;
            }
            su = clamp(ru * c - rv * s, -1.0f, 1.0f);
            sv = clamp(ru * s + rv * c, -1.0f, 1.0f);
        }
    }
    else if (kind == 7) // Twirl (漩涡)
    {
        float r = sqrt(u * u + v * v);
        if (r < 1.0f)
        {
            float theta = pow(max(0.0f, 1.0f - r), f1) * f0;
            float c = cos(theta);
            float s = sin(theta);
            su = u * c + v * s;
            sv = -u * s + v * c;
            if (su < -1.0f || su > 1.0f || sv < -1.0f || sv > 1.0f)
            {
                valid = false;
                useOriginal = true;
            }
        }
        else
        {
            valid = false;
            useOriginal = true;
        }
    }
    else if (kind == 8) // Wave (波形)
    {
        float tX = (u + 1.0f) * 0.5f; // [0, 1]
        float tY = (v + 1.0f) * 0.5f; // [0, 1]
        float dx = 0.0f;
        float dy = 0.0f;
        for (int i = 0; i < waveCount; ++i)
        {
            float wl = waveTable[i].x;
            float amp = waveTable[i].y;
            float pxPhase = (tY + f2) * f0 / wl;
            float pyPhase = (tX + f3) * f1 / wl;
            float wx = 0.0f;
            float wy = 0.0f;
            if (modeA == 0) // Sine
            {
                wx = sin(pxPhase * TWO_PI);
                wy = sin(pyPhase * TWO_PI);
            }
            else if (modeA == 1) // Triangle
            {
                wx = EvalTriangleWave(pxPhase);
                wy = EvalTriangleWave(pyPhase);
            }
            else // Rectangular
            {
                wx = EvalRectWave((tY + f6 + f2) * f0 / wl);
                wy = EvalRectWave((tX + f6 + f3) * f1 / wl);
            }
            dx += wx * amp * f0;
            dy += wy * amp * f1;
        }
        // Apply horizontal/vertical ratio (0..1)
        su = u + dx * f4 * 2.0f;
        sv = v + dy * f5 * 2.0f;
        if (modeB == 0) // Wrap around (倒带)
        {
            su = frac((su + 1.0f) * 0.5f) * 2.0f - 1.0f;
            sv = frac((sv + 1.0f) * 0.5f) * 2.0f - 1.0f;
        }
        else // Repeat edge pixels (反复填充边缘颜色)
        {
            su = clamp(su, -1.0f, 1.0f);
            sv = clamp(sv, -1.0f, 1.0f);
        }
    }
    else if (kind == 9) // Ripple (锯齿)
    {
        float r = sqrt(u * u + v * v);
        if (r < 1.0f)
        {
            float env = sin(r * PI);
            float osc = sin(frac(r * f1) * TWO_PI);
            float theta = -env * f0 * osc;
            float c = cos(theta);
            float s = sin(theta);
            su = u * c - v * s;
            sv = u * s + v * c;
            su = clamp(su, -1.0f, 1.0f);
            sv = clamp(sv, -1.0f, 1.0f);
        }
        else
        {
            valid = false;
            useOriginal = true;
        }
    }

    float4 warped;
    if (!valid)
    {
        warped = useOriginal ? orig : float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    else
    {
        float sx, sy;
        NormToPixel(su, sv, sx, sy);
        if (kind == 0 || kind == 1)
        {
            // FishEyeCorrect & Panorama use box coordinates that can extend outside canvas when no selection;
            // out-of-canvas source coords sample transparent!
            if (sx < (float)inputOriginX - 0.5f || sx > (float)(inputOriginX + inputW - 1) + 0.5f ||
                sy < (float)inputOriginY - 0.5f || sy > (float)(inputOriginY + inputH - 1) + 0.5f)
            {
                warped = float4(0.0f, 0.0f, 0.0f, 0.0f);
            }
            else
            {
                warped = SampleSrcBilinear(sx, sy);
            }
        }
        else
        {
            warped = SampleSrcBilinear(sx, sy);
        }
    }

    // Composite with feathered selection mask (premultiplied alpha blend matching CSP)
    if (mask >= 0.999f)
    {
        dstTex[tid.xy] = warped;
    }
    else
    {
        float outA = lerp(orig.a, warped.a, mask);
        if (outA * 255.0f < 0.5f)
        {
            dstTex[tid.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        else
        {
            float3 premul = lerp(orig.rgb * orig.a, warped.rgb * warped.a, mask);
            dstTex[tid.xy] = float4(saturate(premul / outA), saturate(outA));
        }
    }
}
