// SmoothFilter_NativePasses — Unified D3D11 Compute Shaders (cs_5_0)
// Accelerates CSP/UDM built-in PWRasterFilterPass filters (Quick Filters / Color Filter,
// Filter Gallery / Quick Effects, and built-in Effects) across CSP 5.2.1 & UDM 4.0.5.

cbuffer PassCB : register(b0)
{
    int   inOriginX;
    int   inOriginY;
    int   inW;
    int   inH;

    int   outOriginX;
    int   outOriginY;
    int   outW;
    int   outH;

    int   canvasW;
    int   canvasH;
    int   hasSelection;
    int   alphaLocked;

    float f0;
    float f1;
    float f2;
    float f3;

    float f4;
    float f5;
    float f6;
    float f7;

    int   i0;
    int   i1;
    int   i2;
    int   i3;

    int   i4;
    int   i5;
    int   i6;
    int   i7;

    uint  u0;
    uint  u1;
    uint  u2;
    uint  u3;
};

struct ColorOpGpu
{
    uint   type;      // 1=LUT, 2=HSV, 3=Sepia, 4=CAT
    uint   flags;     // LUT: bit0=grayFirst, bit1=isGrayscaleLayer
    float  strength;  // LUT / Sepia: 0..1
    uint   lutOffset; // index into lutBuf (each LUT block = 1024 uints: R[256], G[256], B[256], Gray[256])

    int4   iParams;   // HSV: x=hueShift, y=satDelta, z=valDelta
    float4 matRow0;   // CAT row 0 (xyz)
    float4 matRow1;   // CAT row 1 (xyz)
    float4 matRow2;   // CAT row 2 (xyz)
};

cbuffer ColorFilterCB : register(b1)
{
    int        cfOpCount;
    int        cfPad0;
    int        cfPad1;
    int        cfPad2;
    ColorOpGpu cfOps[8];
};

Texture2D<float4>       srcTex  : register(t0);
Texture2D<float4>       selTex  : register(t1);
Texture2D<float4>       auxTex0 : register(t2);
Texture2D<float4>       auxTex1 : register(t3);
StructuredBuffer<uint>  lutBuf  : register(t4);

RWTexture2D<float4>     outTex  : register(u0);

// ----------------------------------------------------------------------------
// Shared helpers
// ----------------------------------------------------------------------------
float4 LoadSrcCanvas(int cx, int cy)
{
    int lx = clamp(cx - inOriginX, 0, inW - 1);
    int ly = clamp(cy - inOriginY, 0, inH - 1);
    return srcTex.Load(int3(lx, ly, 0));
}

float4 LoadSrcCanvasZeroOOB(int cx, int cy)
{
    int lx = cx - inOriginX;
    int ly = cy - inOriginY;
    if (lx < 0 || ly < 0 || lx >= inW || ly >= inH) return float4(0.0, 0.0, 0.0, 0.0);
    return srcTex.Load(int3(lx, ly, 0));
}

float4 ApplySelectionMaskPremul(int2 outPos, float4 origPx, float4 filtPx)
{
    float4 res = filtPx;
    if (hasSelection != 0) {
        float m = selTex.Load(int3(outPos, 0)).r;
        if (m <= 0.0) {
            res = origPx;
        } else if (m < 1.0) {
            float oa = origPx.a;
            float fa = filtPx.a;
            float a = lerp(oa, fa, m);
            float3 pm = lerp(origPx.rgb * oa, filtPx.rgb * fa, m);
            res = float4((a > 1e-6) ? saturate(pm / a) : float3(0.0, 0.0, 0.0), a);
        }
    }
    if (alphaLocked != 0) {
        res.a = origPx.a;
    }
    return saturate(res);
}

float4 ApplySelectionMaskStraight(int2 outPos, float4 origPx, float4 filtPx)
{
    float4 res = filtPx;
    if (alphaLocked != 0) {
        res.a = origPx.a;
    }
    if (hasSelection != 0) {
        float m = selTex.Load(int3(outPos, 0)).r;
        if (m <= 0.0) return origPx;
        if (m < 1.0) res = lerp(origPx, res, m);
    }
    return saturate(res);
}

// ============================================================================
// 1. PWColorFilterPass — Exact GPU chain for LUT / HSV / Sepia / CAT
// ============================================================================
void CspRgbToHsvFixed(int r, int g, int b, out int outH, out int outS, out int outV)
{
    int mx = max(r, max(g, b));
    int mn = min(r, min(g, b));
    int delta = mx - mn;
    outV = mx;
    if (mx == 0) {
        outS = 0;
        outH = 0;
        return;
    }
    outS = (int)((uint)(delta << 16) / (uint)mx);
    if (outS == 0 || delta == 0) {
        outH = 0;
        return;
    }
    int h = 0;
    if (mx == r) {
        if (g >= b) {
            h = (int)((uint)((g - b) << 15) / (uint)delta);
        } else {
            h = 0x30000 - (int)((uint)((b - g) << 15) / (uint)delta);
        }
    } else if (mx == g) {
        if (b >= r) {
            h = 0x10000 + (int)((uint)((b - r) << 15) / (uint)delta);
        } else {
            h = 0x10000 - (int)((uint)((r - b) << 15) / (uint)delta);
        }
    } else {
        if (r >= g) {
            h = 0x20000 + (int)((uint)((r - g) << 15) / (uint)delta);
        } else {
            h = 0x20000 - (int)((uint)((g - r) << 15) / (uint)delta);
        }
    }
    if (h < 0) h += 0x30000;
    if (h >= 0x30000) h -= 0x30000;
    outH = h;
}

void CspHsvToRgbFixed(int h, int s, int v, out int outR, out int outG, out int outB)
{
    uint uh = (uint)h;
    uint sector = uh >> 15;
    uint fracH = uh & 0x7FFFu;
    uint us = (uint)clamp(s, 0, 0x10000);
    uint uv = (uint)clamp(v, 0, 255);

    uint p = ((0x10000u - us) * uv) >> 16;
    uint q = ((0x10000u - ((us * fracH) >> 15)) * uv) >> 16;
    uint t = ((0x10000u - ((us * (0x8000u - fracH)) >> 15)) * uv) >> 16;

    if (sector == 0u)      { outR = (int)uv; outG = (int)t;  outB = (int)p; }
    else if (sector == 1u) { outR = (int)q;  outG = (int)uv; outB = (int)p; }
    else if (sector == 2u) { outR = (int)p;  outG = (int)uv; outB = (int)t; }
    else if (sector == 3u) { outR = (int)p;  outG = (int)q;  outB = (int)uv; }
    else if (sector == 4u) { outR = (int)t;  outG = (int)p;  outB = (int)uv; }
    else                   { outR = (int)uv; outG = (int)p;  outB = (int)q; }
}

int3 EvalCspHsvOp(int3 rgb, int hueShift, int satDelta, int valDelta)
{
    int h, s, v;
    CspRgbToHsvFixed(rgb.r, rgb.g, rgb.b, h, s, v);

    if (hueShift != 0) {
        h += hueShift;
        if (h >= 0x30000) h -= 0x30000;
        if (h < 0) h += 0x30000;
    }

    if (valDelta > 0) {
        int dv = (int)((uint)((255 - v) * valDelta) >> 15);
        v = min(255, v + dv);
        int ds = (int)((uint)(s * valDelta) >> 15);
        s = max(0, s - ds);
    } else if (valDelta < 0) {
        int dv = (int)((uint)(-(v * valDelta)) >> 15);
        v = max(0, v - dv);
    }

    if (satDelta != 0 && s > 0 && v > 0) {
        if (satDelta > 0) {
            int ds = (int)((uint)((0x10000 - s) * satDelta) >> 15);
            int dv = (int)((uint)(ds * v) >> 16);
            int vOld = v;
            v += dv;
            if (v > 255) {
                v = 255;
                if (dv > 0) ds = (int)((uint)(ds * (255 - vOld)) / (uint)dv);
            }
            s = min(0x10000, s + ds);
        } else {
            int ds = (int)((uint)(-(s * satDelta)) >> 15);
            int sNew = max(0, s - ds);
            int dv = (int)((uint)((s - sNew) * v) >> 17);
            s = sNew;
            v = max(0, v - dv);
        }
    }

    int r, g, b;
    CspHsvToRgbFixed(h, s, v, r, g, b);
    return int3(clamp(r, 0, 255), clamp(g, 0, 255), clamp(b, 0, 255));
}

float SrgbToLinear(float c)
{
    return (c <= 0.04045) ? (c / 12.92) : pow(max(0.0, (c + 0.055) / 1.055), 2.4);
}

float LinearToSrgb(float c)
{
    return (c <= 0.0031308) ? (c * 12.92) : (1.055 * pow(max(0.0, c), 1.0 / 2.4) - 0.055);
}

int LerpByteTrunc(int origV, int newV, int alpha255)
{
    if (alpha255 >= 255) return newV;
    if (alpha255 <= 0)   return origV;
    int diff = newV - origV;
    int scaled = (diff * alpha255) / 255;
    return clamp(origV + scaled, 0, 255);
}

[numthreads(16, 16, 1)]
void CS_ColorFilter(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    if (orig.a <= 0.0) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    int sel255 = 255;
    if (hasSelection != 0) {
        sel255 = (int)round(selTex.Load(int3(ox, oy, 0)).r * 255.0);
        if (sel255 <= 0) {
            outTex[int2(ox, oy)] = orig;
            return;
        }
    }

    int3 rgb = int3(
        clamp((int)round(orig.r * 255.0), 0, 255),
        clamp((int)round(orig.g * 255.0), 0, 255),
        clamp((int)round(orig.b * 255.0), 0, 255)
    );

    [loop]
    for (int k = 0; k < cfOpCount; ++k) {
        ColorOpGpu op = cfOps[k];
        int3 beforeOp = rgb;

        if (op.type == 1u) {
            // PWLookupTableColorFilter
            int3 src = rgb;
            if ((op.flags & 1u) != 0u) {
                float lum = (0.298912 * (float)rgb.r + 0.586611 * (float)rgb.g + 0.114478 * (float)rgb.b) / 255.0;
                int lv = clamp((int)(saturate(lum) * 255.0), 0, 255);
                src = int3(lv, lv, lv);
            }
            uint baseOff = op.lutOffset;
            int3 mapped;
            if ((op.flags & 2u) != 0u) {
                int gv = (int)lutBuf[baseOff + 768u + (uint)src.r];
                mapped = int3(gv, gv, gv);
            } else {
                mapped.r = (int)lutBuf[baseOff + 0u   + (uint)src.r];
                mapped.g = (int)lutBuf[baseOff + 256u + (uint)src.g];
                mapped.b = (int)lutBuf[baseOff + 512u + (uint)src.b];
            }
            // Selection blend (per-op in native)
            int3 selBlended = int3(
                LerpByteTrunc(src.r, mapped.r, sel255),
                LerpByteTrunc(src.g, mapped.g, sel255),
                LerpByteTrunc(src.b, mapped.b, sel255)
            );
            // Strength blend (0..1)
            if (op.strength < 1.0) {
                int s255 = clamp((int)(op.strength * 255.0), 0, 255);
                rgb = int3(
                    LerpByteTrunc(beforeOp.r, selBlended.r, s255),
                    LerpByteTrunc(beforeOp.g, selBlended.g, s255),
                    LerpByteTrunc(beforeOp.b, selBlended.b, s255)
                );
            } else {
                rgb = selBlended;
            }
        } else if (op.type == 2u) {
            // PWHSVColorFilter
            int3 mapped = EvalCspHsvOp(rgb, op.iParams.x, op.iParams.y, op.iParams.z);
            rgb = int3(
                LerpByteTrunc(beforeOp.r, mapped.r, sel255),
                LerpByteTrunc(beforeOp.g, mapped.g, sel255),
                LerpByteTrunc(beforeOp.b, mapped.b, sel255)
            );
        } else if (op.type == 3u) {
            // PWSepiaColorFilter
            float inv = 1.0 - saturate(op.strength);
            float fr = (float)rgb.r;
            float fg = (float)rgb.g;
            float fb = (float)rgb.b;
            float nr = clamp((0.393 + 0.607 * inv) * fr + (0.769 - 0.769 * inv) * fg + (0.189 - 0.189 * inv) * fb, 0.0, 255.0);
            float ng = clamp((0.349 - 0.349 * inv) * fr + (0.686 + 0.314 * inv) * fg + (0.168 - 0.168 * inv) * fb, 0.0, 255.0);
            float nb = clamp((0.272 - 0.272 * inv) * fr + (0.534 - 0.534 * inv) * fg + (0.131 + 0.869 * inv) * fb, 0.0, 255.0);
            int3 mapped = int3((int)round(nr), (int)round(ng), (int)round(nb));
            rgb = int3(
                LerpByteTrunc(beforeOp.r, mapped.r, sel255),
                LerpByteTrunc(beforeOp.g, mapped.g, sel255),
                LerpByteTrunc(beforeOp.b, mapped.b, sel255)
            );
        } else if (op.type == 4u) {
            // PWChromaticAdaptationTransformColorFilter
            float3 srgb = float3((float)rgb.r, (float)rgb.g, (float)rgb.b) * (1.0 / 255.0);
            float3 lin = float3(SrgbToLinear(srgb.r), SrgbToLinear(srgb.g), SrgbToLinear(srgb.b));
            float3 xyz = float3(
                0.4124 * lin.r + 0.3576 * lin.g + 0.1805 * lin.b,
                0.2126 * lin.r + 0.7152 * lin.g + 0.0722 * lin.b,
                0.0193 * lin.r + 0.1192 * lin.g + 0.9505 * lin.b
            );
            float3 xyz2 = float3(
                dot(op.matRow0.xyz, xyz),
                dot(op.matRow1.xyz, xyz),
                dot(op.matRow2.xyz, xyz)
            );
            float3 lin2 = float3(
                 3.240970 * xyz2.x - 1.537383 * xyz2.y - 0.498611 * xyz2.z,
                -0.969244 * xyz2.x + 1.875968 * xyz2.y + 0.041555 * xyz2.z,
                 0.055630 * xyz2.x - 0.203977 * xyz2.y + 1.056972 * xyz2.z
            );
            float3 outSrgb = float3(
                LinearToSrgb(lin2.r),
                LinearToSrgb(lin2.g),
                LinearToSrgb(lin2.b)
            );
            float selF = (float)sel255 * (1.0 / 255.0);
            if (selF < 1.0) {
                outSrgb = lerp(srgb, outSrgb, selF);
            }
            outSrgb = saturate(outSrgb);
            rgb = int3(
                clamp((int)(outSrgb.r * 255.0 + 0.50000001), 0, 255),
                clamp((int)(outSrgb.g * 255.0 + 0.50000001), 0, 255),
                clamp((int)(outSrgb.b * 255.0 + 0.50000001), 0, 255)
            );
        }
    }

    outTex[int2(ox, oy)] = float4((float3)rgb * (1.0 / 255.0), orig.a);
}

// ============================================================================
// 2. PWGaussianBlurFilterPass & PWUnsharpMaskFilterPass (Separable Premul Gauss)
//    i0 = intRadius (1..256), i1 = isUnsharp (0=Gauss, 1=Unsharp),
//    i2 = tempTopCanvasY, i3 = tempH,
//    f0 = invDenom (ln(255)/(R*R)), f1 = unsharpStrength, f2 = unsharpThreshold
// ============================================================================
[numthreads(16, 16, 1)]
void CS_GaussH(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int ty = (int)dtid.y;
    if (ox >= outW || ty >= i3) return;

    int cx = outOriginX + ox;
    int cy = i2 + ty;
    int R = i0;
    float invDenom = f0;

    float3 sumPremul = float3(0.0, 0.0, 0.0);
    float sumA = 0.0;
    float sumW = 0.0;
    float3 sumRgbOnly = float3(0.0, 0.0, 0.0);
    float sumRgbW = 0.0;

    int xMin = cx - R;
    int xMax = cx + R;
    [loop]
    for (int sx = xMin; sx <= xMax; ++sx) {
        float d = (float)(sx - cx);
        float w = exp(-(d * d) * invDenom);
        float4 s = LoadSrcCanvas(sx, cy);
        if (i1 != 0) {
            // UnsharpMask Gaussian weights opaque RGB independently of alpha
            sumA += s.a * w;
            sumW += w;
            if (s.a > 0.0) {
                sumRgbOnly += s.rgb * w;
                sumRgbW += w;
            }
        } else {
            sumPremul += s.rgb * (s.a * w);
            sumA += s.a * w;
            sumW += w;
        }
    }

    if (i1 != 0) {
        float outA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
        float3 outRgb = (sumRgbW > 0.0) ? (sumRgbOnly / sumRgbW) : float3(1.0, 1.0, 1.0);
        outTex[int2(ox, ty)] = float4(outRgb, outA);
    } else {
        float outA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
        float3 outRgb = (sumA > 1e-6) ? (sumPremul / sumA) : float3(0.0, 0.0, 0.0);
        outTex[int2(ox, ty)] = float4(outRgb, outA);
    }
}

[numthreads(16, 16, 1)]
void CS_GaussV(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    int R = i0;
    if (R <= 0) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    float invDenom = f0;
    int tempTop = i2;
    int tempH = i3;

    float3 sumPremul = float3(0.0, 0.0, 0.0);
    float sumA = 0.0;
    float sumW = 0.0;
    float3 sumRgbOnly = float3(0.0, 0.0, 0.0);
    float sumRgbW = 0.0;

    int yMin = max(tempTop, cy - R);
    int yMax = min(tempTop + tempH - 1, cy + R);
    [loop]
    for (int sy = yMin; sy <= yMax; ++sy) {
        float d = (float)(sy - cy);
        float w = exp(-(d * d) * invDenom);
        float4 s = auxTex0.Load(int3(ox, sy - tempTop, 0));
        if (i1 != 0) {
            sumA += s.a * w;
            sumW += w;
            if (s.a > 0.0) {
                sumRgbOnly += s.rgb * w;
                sumRgbW += w;
            }
        } else {
            sumPremul += s.rgb * (s.a * w);
            sumA += s.a * w;
            sumW += w;
        }
    }

    float4 filt;
    if (i1 != 0) {
        float blurA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
        float3 blurRgb = (sumRgbW > 0.0) ? (sumRgbOnly / sumRgbW) : float3(1.0, 1.0, 1.0);
        float4 orig255 = round(orig * 255.0);
        float4 blur255 = floor(float4(blurRgb, blurA) * 255.0 + 1e-3);
        float4 diff = orig255 - blur255;
        float4 mask = step(f2 + 0.5, abs(diff));
        float4 delta = trunc(diff * f1 / 100.0);
        float4 out255 = clamp(orig255 + mask * delta, 0.0, 255.0);
        filt = out255 / 255.0;
        outTex[int2(ox, oy)] = ApplySelectionMaskStraight(int2(ox, oy), orig, filt);
    } else {
        float outA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
        float3 outRgb = (sumA > 1e-6) ? (sumPremul / sumA) : float3(0.0, 0.0, 0.0);
        filt = float4(outRgb, outA);
        outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
    }
}

// ============================================================================
// 3. PWLateralBlurFilterPass (Motion Blur)
//    f0 = distancePx, f1 = dirX (cos), f2 = dirY (sin),
//    i0 = dirMode (0=Both, 1=Forward, 2=Backward), i1 = algoMode (0=Box, 1=Smooth)
// ============================================================================
float4 SamplePremulBilinearCanvas(float fx, float fy)
{
    float lx = clamp(fx - (float)inOriginX, 0.0, (float)(inW - 1));
    float ly = clamp(fy - (float)inOriginY, 0.0, (float)(inH - 1));
    int x0 = (int)floor(lx);
    int y0 = (int)floor(ly);
    int x1 = min(x0 + 1, inW - 1);
    int y1 = min(y0 + 1, inH - 1);
    float tx = lx - (float)x0;
    float ty = ly - (float)y0;

    float4 c00 = srcTex.Load(int3(x0, y0, 0));
    float4 c10 = srcTex.Load(int3(x1, y0, 0));
    float4 c01 = srcTex.Load(int3(x0, y1, 0));
    float4 c11 = srcTex.Load(int3(x1, y1, 0));

    float4 p00 = float4(c00.rgb * c00.a, c00.a);
    float4 p10 = float4(c10.rgb * c10.a, c10.a);
    float4 p01 = float4(c01.rgb * c01.a, c01.a);
    float4 p11 = float4(c11.rgb * c11.a, c11.a);
    return lerp(lerp(p00, p10, tx), lerp(p01, p11, tx), ty);
}

[numthreads(16, 16, 1)]
void CS_MotionBlur(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float dist = f0;
    if (dist < 0.5) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    float tStart = 0.0;
    float tEnd = 0.0;
    int steps = 1;
    int zeroIdx = 0;
    float maxStep = 1.0;

    if (i0 == 0) {
        int halfS = clamp((int)round(dist * 0.5), 1, 128);
        steps = halfS * 2;
        zeroIdx = halfS;
        maxStep = (float)halfS;
        tStart = -dist * 0.5;
        tEnd   =  dist * 0.5;
    } else if (i0 == 1) {
        steps = clamp((int)round(dist), 1, 256);
        zeroIdx = 0;
        maxStep = (float)steps;
        tStart = 0.0;
        tEnd   = dist;
    } else {
        steps = clamp((int)round(dist), 1, 256);
        zeroIdx = steps;
        maxStep = (float)steps;
        tStart = -dist;
        tEnd   = 0.0;
    }

    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    float invSteps = 1.0 / (float)steps;

    [loop]
    for (int s = 0; s <= steps; ++s) {
        float t = lerp(tStart, tEnd, (float)s * invSteps);
        float w = 1.0;
        if (i1 != 0) {
            float dNorm = abs((float)(s - zeroIdx)) / maxStep;
            w = max(0.05, 1.0 - dNorm);
        }
        acc += SamplePremulBilinearCanvas((float)cx + f1 * t, (float)cy + f2 * t) * w;
        wSum += w;
    }

    float4 premul = (wSum > 0.0) ? (acc / wSum) : float4(0.0, 0.0, 0.0, 0.0);
    float4 filt = (premul.a > 1e-6) ? float4(premul.rgb / premul.a, premul.a) : float4(0.0, 0.0, 0.0, 0.0);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 4. PWRadialBlurFilterPass (Exact CSP scale = amount * 0.018)
//    f0 = centerX, f1 = centerY, f2 = amount,
//    i0 = dirMode (0=Both, 1=Outward, 2=Inward), i1 = algoMode (0=Box, 1=Smooth)
// ============================================================================
[numthreads(16, 16, 1)]
void CS_RadialBlur(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float dx = (float)cx - f0;
    float dy = (float)cy - f1;
    float scale = f2 * 0.018;
    float spanPx = max(abs(dx), abs(dy)) * scale;
    if (spanPx < 0.5 || f2 <= 0.0) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    float uStart = 0.0, uEnd = 0.0;
    int steps = 1, zeroIdx = 0;
    float maxStep = 1.0;

    if (i0 == 0) {
        int halfS = clamp((int)floor(0.5 * spanPx + 0.5), 1, 80);
        steps = halfS * 2;
        zeroIdx = halfS;
        maxStep = (float)halfS;
        uStart = -0.5 * scale;
        uEnd   =  0.5 * scale;
    } else if (i0 == 1) {
        steps = clamp((int)floor(spanPx + 0.5), 1, 160);
        zeroIdx = steps;
        maxStep = (float)steps;
        uStart = -scale;
        uEnd   = 0.0;
    } else {
        steps = clamp((int)floor(spanPx + 0.5), 1, 160);
        zeroIdx = 0;
        maxStep = (float)steps;
        uStart = 0.0;
        uEnd   = scale;
    }

    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    float invSteps = 1.0 / (float)steps;

    [loop]
    for (int s = 0; s <= steps; ++s) {
        float u = lerp(uStart, uEnd, (float)s * invSteps);
        float w = 1.0;
        if (i1 != 0) {
            float dNorm = abs((float)(s - zeroIdx)) / maxStep;
            w = max(0.05, 1.0 - dNorm);
        }
        acc += SamplePremulBilinearCanvas((float)cx + dx * u, (float)cy + dy * u) * w;
        wSum += w;
    }

    float4 premul = (wSum > 0.0) ? (acc / wSum) : float4(0.0, 0.0, 0.0, 0.0);
    float4 filt = (premul.a > 1e-6) ? float4(premul.rgb / premul.a, premul.a) : float4(0.0, 0.0, 0.0, 0.0);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 5. PWLensBlurFilterPass (Polygonal Iris Bokeh with Highlight Gamma)
//    f0 = radius, f1 = gamma, f2 = invGamma, f3 = bladeAngleRad,
//    i0 = sides (0/<=2=circle, 3..8=polygon), i1 = edgeMode (0=clamp, 1=zero)
// ============================================================================
bool InsideIris(float x, float y, float R, int sides, float rotRad)
{
    float d2 = x * x + y * y;
    if (d2 > R * R) return false;
    if (sides < 3) return true;
    float a = atan2(y, x) - rotRad;
    float sector = 6.28318530718 / (float)sides;
    float halfSec = sector * 0.5;
    float rel = abs(fmod(abs(a), sector) - halfSec);
    // Incircle radius = R * cos(pi / sides)
    float maxR = (R * cos(halfSec)) / max(0.05, cos(rel));
    return sqrt(d2) <= maxR + 0.25;
}

[numthreads(16, 16, 1)]
void CS_LensBlurPrep(uint3 dtid : SV_DispatchThreadID)
{
    int ix = (int)dtid.x;
    int iy = (int)dtid.y;
    if (ix >= inW || iy >= inH) return;

    float4 c = srcTex.Load(int3(ix, iy, 0));
    float g = max(0.2, f1);
    float3 boosted = pow(max(c.rgb, float3(0.0, 0.0, 0.0)), g) * c.a;
    outTex[int2(ix, iy)] = float4(boosted, c.a);
}

[numthreads(16, 16, 1)]
void CS_LensBlurGather(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float R = f0;
    if (R < 0.5) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    int intR = clamp((int)ceil(R), 1, 100);
    // Adaptive integer stride keeps gather <= ~19x19 taps even at R=100 for 60 FPS live preview
    int step = max(1, (intR + 9) / 10);

    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    float count = 0.0;

    [loop]
    for (int dy = -intR; dy <= intR; dy += step) {
        [loop]
        for (int dx = -intR; dx <= intR; dx += step) {
            if (!InsideIris((float)dx, (float)dy, R, i0, f3)) continue;
            int sx = cx + dx - inOriginX;
            int sy = cy + dy - inOriginY;
            float4 s;
            if (sx < 0 || sy < 0 || sx >= inW || sy >= inH) {
                if (i1 != 0) {
                    s = float4(0.0, 0.0, 0.0, 0.0);
                } else {
                    s = auxTex0.Load(int3(clamp(sx, 0, inW - 1), clamp(sy, 0, inH - 1), 0));
                }
            } else {
                s = auxTex0.Load(int3(sx, sy, 0));
            }
            acc += s;
            count += 1.0;
        }
    }

    float4 filt = orig;
    if (count > 0.0) {
        float outA = acc.a / count;
        if (acc.a > 1e-6) {
            float3 linRgb = acc.rgb / acc.a;
            float3 outRgb = pow(max(linRgb, float3(0.0, 0.0, 0.0)), f2);
            filt = float4(saturate(outRgb), saturate(outA));
        } else {
            filt = float4(0.0, 0.0, 0.0, 0.0);
        }
    }
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 6. PWChromaticAberrationFilterPass & PWFilmCameraStyleFilterPass & PWNoiseFilterPass
// ============================================================================
float4 ZeroRgbIfTransp(float4 p)
{
    return (p.a > 0.0) ? p : float4(0.0, 0.0, 0.0, 0.0);
}

float4 SampleBilinearUnpremul(float fx, float fy)
{
    float lx = fx - (float)inOriginX;
    float ly = fy - (float)inOriginY;
    int x0 = (int)floor(lx);
    int y0 = (int)floor(ly);
    float tx = lx - (float)x0;
    float ty = ly - (float)y0;

    int cx0 = clamp(x0,     0, inW - 1);
    int cx1 = clamp(x0 + 1, 0, inW - 1);
    int cy0 = clamp(y0,     0, inH - 1);
    int cy1 = clamp(y0 + 1, 0, inH - 1);

    float4 p00 = ZeroRgbIfTransp(srcTex.Load(int3(cx0, cy0, 0)));
    float4 p10 = ZeroRgbIfTransp(srcTex.Load(int3(cx1, cy0, 0)));
    float4 p01 = ZeroRgbIfTransp(srcTex.Load(int3(cx0, cy1, 0)));
    float4 p11 = ZeroRgbIfTransp(srcTex.Load(int3(cx1, cy1, 0)));

    return lerp(lerp(p00, p10, tx), lerp(p01, p11, tx), ty);
}

float4 EvalChromaticAberration(int cx, int cy, int caMode, float strength, float angleRad, float centerX, float centerY, float maxDist)
{
    float4 result = ZeroRgbIfTransp(LoadSrcCanvas(cx, cy));
    if (strength > 0.0) {
        float ox = 0.0, oy = 0.0;
        if (caMode == 0) {
            if (maxDist > 1e-6) {
                float scale = strength / maxDist;
                ox = ((float)cx - centerX) * scale;
                oy = ((float)cy - centerY) * scale;
            }
        } else {
            ox = strength * cos(angleRad);
            oy = strength * sin(angleRad);
        }
        float4 sR = SampleBilinearUnpremul((float)cx - ox, (float)cy - oy);
        float4 sG = result;
        float4 sB = SampleBilinearUnpremul((float)cx + ox, (float)cy + oy);
        result = float4(sR.r, sG.g, sB.b, (sR.a + sG.a + sB.a) * (1.0 / 3.0));
    }
    return result;
}

float HashUniform01(uint x, uint y, uint ch, uint seed)
{
    uint h = x * 374761393u + y * 668265263u + ch * 2147483647u + seed * 1274126177u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return (float)(h & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float HashIrwin3Signed(uint x, uint y, uint ch, uint seed)
{
    float u1 = HashUniform01(x, y, ch, seed);
    float u2 = HashUniform01(x, y, ch + 17u, seed ^ 0x9E3779B9u);
    float u3 = HashUniform01(x, y, ch + 53u, seed ^ 0x85EBCA6Bu);
    return ((u1 + u2 + u3) * (2.0 / 3.0)) - 1.0;
}

[numthreads(16, 16, 1)]
void CS_ChromaticAberration(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    float4 filt = EvalChromaticAberration(cx, cy, i0, f0, f1, f2, f3, f4);
    outTex[int2(ox, oy)] = ApplySelectionMaskStraight(int2(ox, oy), orig, filt);
}

[numthreads(16, 16, 1)]
void CS_RetroFilm(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    // f0=chromAbIntensity, f1=sepiaAmt(0..1), f2=centerX, f3=centerY, f4=maxDist, f5=noiseStrength(0..1), f6=overallIntensity(0..1)
    // i0=mode (0=Retro/All, 1=SepiaOnly, 2=SlantLeak, 3=HorizLeak, 4=Sepia+SlantLeak, 5=Sepia+HorizLeak)
    float4 filt = EvalChromaticAberration(cx, cy, 0, f0, 0.0, f2, f3, f4);

    if (f1 > 0.0) {
        float r = filt.r, g = filt.g, b = filt.b;
        float3 sep = float3(
            saturate(0.393 * r + 0.769 * g + 0.189 * b),
            saturate(0.349 * r + 0.686 * g + 0.168 * b),
            saturate(0.272 * r + 0.534 * g + 0.131 * b)
        );
        filt.rgb = lerp(filt.rgb, sep, saturate(f1));
    }

    float leak = 0.0;
    int eff = i0;
    if (eff == 2 || eff == 4) {
        float minDim = max(1.0, (float)min(outW, outH));
        float distBR = length(float2((float)(outOriginX + outW - cx), (float)(outOriginY + outH - cy)));
        leak = max(0.0, 1.0 - distBR / minDim);
    } else if (eff == 3 || eff == 5) {
        leak = saturate(1.0 - (float)(outOriginX + outW - cx) / max(1.0, (float)outW));
    }
    if (leak > 0.0 && filt.a > 0.0) {
        float3 pm = filt.rgb * filt.a;
        pm = min(float3(filt.a, filt.a, filt.a), pm + float3(leak * 0.58, leak * 0.21, 0.0));
        filt.rgb = pm / filt.a;
    }

    if (f5 > 0.0 && filt.a > 0.0) {
        float dr = HashIrwin3Signed((uint)cx, (uint)cy, 0u, u0) * f5;
        float dg = HashIrwin3Signed((uint)cx, (uint)cy, 1u, u0) * f5;
        float db = HashIrwin3Signed((uint)cx, (uint)cy, 2u, u0) * f5;
        filt.rgb = saturate(filt.rgb + float3(dr, dg, db));
    }

    if (f6 < 1.0) {
        filt = lerp(orig, filt, saturate(f6));
    }
    outTex[int2(ox, oy)] = ApplySelectionMaskStraight(int2(ox, oy), orig, filt);
}

[numthreads(16, 16, 1)]
void CS_Noise(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    float4 filt = orig;

    if (f0 > 0.0 && orig.a > 0.0) {
        if (i0 != 0) {
            float d = HashIrwin3Signed((uint)cx, (uint)cy, 0u, u0) * f0;
            filt.rgb = saturate(orig.rgb + float3(d, d, d));
        } else {
            float dr = HashIrwin3Signed((uint)cx, (uint)cy, 0u, u0) * f0;
            float dg = HashIrwin3Signed((uint)cx, (uint)cy, 1u, u0) * f0;
            float db = HashIrwin3Signed((uint)cx, (uint)cy, 2u, u0) * f0;
            filt.rgb = saturate(orig.rgb + float3(dr, dg, db));
        }
    }
    outTex[int2(ox, oy)] = ApplySelectionMaskStraight(int2(ox, oy), orig, filt);
}

// ============================================================================
// 7. PWFlowBasedAbstractionFilterPass (Artistic: Kyprianidis 2008 GPU pipeline)
// ============================================================================
float LumaOnWhite(float4 c)
{
    float3 rgb = lerp(float3(1.0, 1.0, 1.0), c.rgb, c.a);
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

[numthreads(16, 16, 1)]
void CS_ArtTensor(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;

    float3 cTL = LoadSrcCanvas(cx - 1, cy - 1).rgb;
    float3 cTC = LoadSrcCanvas(cx,     cy - 1).rgb;
    float3 cTR = LoadSrcCanvas(cx + 1, cy - 1).rgb;
    float3 cML = LoadSrcCanvas(cx - 1, cy).rgb;
    float3 cMR = LoadSrcCanvas(cx + 1, cy).rgb;
    float3 cBL = LoadSrcCanvas(cx - 1, cy + 1).rgb;
    float3 cBC = LoadSrcCanvas(cx,     cy + 1).rgb;
    float3 cBR = LoadSrcCanvas(cx + 1, cy + 1).rgb;

    float3 gx = (3.0 * (cTR - cTL) + 10.0 * (cMR - cML) + 3.0 * (cBR - cBL)) * (1.0 / 32.0);
    float3 gy = (3.0 * (cBL - cTL) + 10.0 * (cBC - cTC) + 3.0 * (cBR - cTR)) * (1.0 / 32.0);
    outTex[int2(ox, oy)] = float4(dot(gx, gx), dot(gx, gy), dot(gy, gy), 1.0);
}

[numthreads(16, 16, 1)]
void CS_ArtBlurH(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    float sigma = max(0.5, f0);
    int R = clamp((int)ceil(sigma * 2.5), 1, 14);
    float inv2s2 = 0.5 / (sigma * sigma);

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    [loop]
    for (int dx = -R; dx <= R; ++dx) {
        int sx = clamp(ox + dx, 0, outW - 1);
        float w = exp(-(float)(dx * dx) * inv2s2);
        sum += auxTex0.Load(int3(sx, oy, 0)) * w;
        wSum += w;
    }
    outTex[int2(ox, oy)] = (wSum > 0.0) ? (sum / wSum) : float4(0.0, 0.0, 0.0, 0.0);
}

[numthreads(16, 16, 1)]
void CS_ArtBlurV(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    float sigma = max(0.5, f0);
    int R = clamp((int)ceil(sigma * 2.5), 1, 14);
    float inv2s2 = 0.5 / (sigma * sigma);

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    [loop]
    for (int dy = -R; dy <= R; ++dy) {
        int sy = clamp(oy + dy, 0, outH - 1);
        float w = exp(-(float)(dy * dy) * inv2s2);
        sum += auxTex0.Load(int3(ox, sy, 0)) * w;
        wSum += w;
    }
    float4 t = (wSum > 0.0) ? (sum / wSum) : float4(0.0, 0.0, 0.0, 0.0);
    float E = t.x, F = t.y, G = t.z;
    float diff = E - G;
    float disc = sqrt(max(0.0, diff * diff + 4.0 * F * F));
    float lambda1 = 0.5 * (E + G + disc);
    float2 v = (E >= G) ? float2(lambda1 - G, F) : float2(F, lambda1 - E);
    float len = length(v);
    float2 norm = (len > 1e-7) ? (v / len) : float2(0.0, 1.0);
    float2 tang = float2(-norm.y, norm.x);
    outTex[int2(ox, oy)] = float4(tang.x, tang.y, norm.x, norm.y);
}

[numthreads(16, 16, 1)]
void CS_ArtBilateral(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    float4 etf = auxTex0.Load(int3(ox, oy, 0));
    float2 dir = (i2 == 0) ? etf.zw : etf.xy;
    float sigmaD = max(0.5, f0);
    float sigmaR = max(0.015, f1);
    int R = clamp((int)ceil(sigmaD * 2.0), 1, 14);
    float inv2d2 = 0.5 / (sigmaD * sigmaD);
    float inv2r2 = 0.5 / (sigmaR * sigmaR);

    float4 center = (i2 == 0) ? LoadSrcCanvas(outOriginX + ox, outOriginY + oy) : auxTex1.Load(int3(ox, oy, 0));
    float3 sumRgb = center.rgb;
    float wSum = 1.0;

    [loop]
    for (int k = 1; k <= R; ++k) {
        float fk = (float)k;
        float wd = exp(-(fk * fk) * inv2d2);
        int2 p1 = clamp(int2(round((float)ox + dir.x * fk), round((float)oy + dir.y * fk)), int2(0, 0), int2(outW - 1, outH - 1));
        int2 p2 = clamp(int2(round((float)ox - dir.x * fk), round((float)oy - dir.y * fk)), int2(0, 0), int2(outW - 1, outH - 1));
        float4 c1 = (i2 == 0) ? LoadSrcCanvas(outOriginX + p1.x, outOriginY + p1.y) : auxTex1.Load(int3(p1, 0));
        float4 c2 = (i2 == 0) ? LoadSrcCanvas(outOriginX + p2.x, outOriginY + p2.y) : auxTex1.Load(int3(p2, 0));
        float3 d1 = c1.rgb - center.rgb;
        float3 d2 = c2.rgb - center.rgb;
        float w1 = wd * exp(-dot(d1, d1) * inv2r2) * ((c1.a > 0.0) ? 1.0 : 0.0);
        float w2 = wd * exp(-dot(d2, d2) * inv2r2) * ((c2.a > 0.0) ? 1.0 : 0.0);
        sumRgb += c1.rgb * w1 + c2.rgb * w2;
        wSum += w1 + w2;
    }
    outTex[int2(ox, oy)] = float4(sumRgb / wSum, center.a);
}

[numthreads(16, 16, 1)]
void CS_ArtFDoGPerp(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    float4 etf = auxTex0.Load(int3(ox, oy, 0));
    float2 norm = etf.zw;
    float sigmaE = max(0.5, f2);
    float sigmaR = sigmaE * 1.6;
    int R = clamp((int)ceil(sigmaR * 2.5), 1, 16);
    float inv2e2 = 0.5 / (sigmaE * sigmaE);
    float inv2r2 = 0.5 / (sigmaR * sigmaR);

    float cL = LumaOnWhite(LoadSrcCanvas(outOriginX + ox, outOriginY + oy));
    float sumE = cL, sumR = cL, wSumE = 1.0, wSumR = 1.0;

    [loop]
    for (int k = 1; k <= R; ++k) {
        float fk = (float)k;
        float we = exp(-(fk * fk) * inv2e2);
        float wr = exp(-(fk * fk) * inv2r2);
        int2 p1 = int2(round((float)(outOriginX + ox) + norm.x * fk), round((float)(outOriginY + oy) + norm.y * fk));
        int2 p2 = int2(round((float)(outOriginX + ox) - norm.x * fk), round((float)(outOriginY + oy) - norm.y * fk));
        float l1 = LumaOnWhite(LoadSrcCanvas(p1.x, p1.y));
        float l2 = LumaOnWhite(LoadSrcCanvas(p2.x, p2.y));
        sumE += (l1 + l2) * we; wSumE += 2.0 * we;
        sumR += (l1 + l2) * wr; wSumR += 2.0 * wr;
    }
    outTex[int2(ox, oy)] = float4((sumE / wSumE) - 0.99 * (sumR / wSumR), 0.0, 0.0, 0.0);
}

[numthreads(16, 16, 1)]
void CS_ArtFDoGTang(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    float sigmaM = max(0.5, f3);
    int steps = clamp((int)ceil(sigmaM * 2.2), 1, 14);
    float inv2m2 = 0.5 / (sigmaM * sigmaM);

    float sum = auxTex1.Load(int3(ox, oy, 0)).r;
    float wSum = 1.0;
    float2 pf = float2((float)ox, (float)oy);
    float2 pb = pf;
    float2 df = auxTex0.Load(int3(ox, oy, 0)).xy;
    float2 db = -df;

    [loop]
    for (int k = 1; k <= steps; ++k) {
        float w = exp(-(float)(k * k) * inv2m2);
        pf += df;
        int2 ipf = clamp((int2)round(pf), int2(0, 0), int2(outW - 1, outH - 1));
        float2 tf = auxTex0.Load(int3(ipf, 0)).xy;
        if (dot(tf, df) < 0.0) tf = -tf;
        df = tf;
        sum += auxTex1.Load(int3(ipf, 0)).r * w;

        pb += db;
        int2 ipb = clamp((int2)round(pb), int2(0, 0), int2(outW - 1, outH - 1));
        float2 tb = auxTex0.Load(int3(ipb, 0)).xy;
        if (dot(tb, db) < 0.0) tb = -tb;
        db = tb;
        sum += auxTex1.Load(int3(ipb, 0)).r * w;
        wSum += 2.0 * w;
    }

    float H = sum / wSum;
    float thresh = -0.025 + f4 * 0.024;
    float phi = lerp(120.0, 16.0, f5);
    float lineAlpha = (H < thresh) ? saturate(1.0 - exp(phi * (H - thresh))) : 0.0;
    outTex[int2(ox, oy)] = float4(lineAlpha, H, 0.0, 0.0);
}

[numthreads(16, 16, 1)]
void CS_ArtComposite(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    int procMode = i0;
    float lineOp = saturate(f6);
    float numColors = max(2.0, (float)i1);
    float lineA = (procMode != 1) ? (auxTex1.Load(int3(ox, oy, 0)).r * lineOp) : 0.0;

    if (procMode == 2) {
        float4 filt = float4(0.0, 0.0, 0.0, saturate(lineA * orig.a));
        outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
        return;
    }

    float4 smoothC = auxTex0.Load(int3(ox, oy, 0));
    float luma = dot(smoothC.rgb, float3(0.299, 0.587, 0.114));
    float bins = numColors - 1.0;
    float qNear = floor(luma * bins + 0.5) / bins;
    float delta = luma - qNear;
    float sharpness = 6.0 + bins * 0.6;
    float qLuma = saturate(qNear + (0.5 / bins) * tanh(delta * sharpness * bins));
    float scale = (luma > 1e-4) ? (qLuma / luma) : 1.0;
    float3 qRgb = saturate(smoothC.rgb * scale);
    float3 finalRgb = (procMode == 0) ? (qRgb * (1.0 - lineA)) : qRgb;
    float4 filt = float4(saturate(finalRgb), orig.a);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// PHASE 2: Remaining 5 Built-In PWRasterFilterPass Compute Shaders
// ============================================================================

// ============================================================================
// 8. PWDrawingExtractionFilterPass (提取线条绘制 — Exact CSP Color-Divide 0x34d2760)
//    Runs after CS_GaussH (auxTex0 holds H-blurred RGBA at tempTop=i2, tempH=i3).
//    i0 = intRadius, f0 = invDenom (ln(255)/(R*R))
// ============================================================================
int CspColorDivideByte(int origV, int blurV)
{
    if (origV <= 0) return 0;
    if (blurV <= 0) return 255;
    int v = (origV * 255 + (blurV >> 1)) / blurV;
    return min(255, v);
}

[numthreads(16, 16, 1)]
void CS_DrawExtract(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    if (orig.a <= 0.0) {
        outTex[int2(ox, oy)] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    int R = i0;
    float3 blurRgb = orig.rgb;
    if (R > 0) {
        float invDenom = f0;
        int tempTop = i2;
        int tempH = i3;
        float3 sumRgb = float3(0.0, 0.0, 0.0);
        float sumW = 0.0;
        int yMin = max(tempTop, cy - R);
        int yMax = min(tempTop + tempH - 1, cy + R);
        [loop]
        for (int sy = yMin; sy <= yMax; ++sy) {
            float d = (float)(sy - cy);
            float w = exp(-(d * d) * invDenom);
            float4 s = auxTex0.Load(int3(ox, sy - tempTop, 0));
            if (s.a > 0.0) {
                sumRgb += s.rgb * w;
                sumW += w;
            }
        }
        blurRgb = (sumW > 0.0) ? (sumRgb / sumW) : float3(1.0, 1.0, 1.0);
    }

    int oR = clamp((int)round(orig.r * 255.0), 0, 255);
    int oG = clamp((int)round(orig.g * 255.0), 0, 255);
    int oB = clamp((int)round(orig.b * 255.0), 0, 255);
    int bR = clamp((int)floor(blurRgb.r * 255.0 + 1e-3), 0, 255);
    int bG = clamp((int)floor(blurRgb.g * 255.0 + 1e-3), 0, 255);
    int bB = clamp((int)floor(blurRgb.b * 255.0 + 1e-3), 0, 255);

    int dR = CspColorDivideByte(oR, bR);
    int dG = CspColorDivideByte(oG, bG);
    int dB = CspColorDivideByte(oB, bB);

    float lum = saturate((0.298912 * (float)dR + 0.586611 * (float)dG + 0.114478 * (float)dB) / 255.0);
    float outA = saturate((1.0 - lum) * orig.a);
    float4 filt = float4(0.0, 0.0, 0.0, outA);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 9. PWCrystalizeFilterPass (水晶 — Voronoi Facet Tessellation)
//    f0 = cellSize (>=2.0), f1 = jitter (0..1), i0 = seedX, i1 = seedY
// ============================================================================
float2 VoronoiSiteOffset(int gx, int gy, float jitter, uint seed)
{
    float rx = HashUniform01((uint)(gx + 32768), (uint)(gy + 32768), 11u, seed);
    float ry = HashUniform01((uint)(gx + 32768), (uint)(gy + 32768), 37u, seed);
    float base = 0.5 * (1.0 - jitter);
    return float2(base + jitter * rx, base + jitter * ry);
}

[numthreads(16, 16, 1)]
void CS_Crystalize(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float cellSz = max(2.0, f0);
    float jitter = saturate(f1);
    float2 p = float2((float)(cx - i0), (float)(cy - i1)) / cellSz;
    int2 baseCell = (int2)floor(p);

    float bestD2 = 1e20;
    float2 bestSite = p;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            int2 c = baseCell + int2(dx, dy);
            float2 site = (float2)c + VoronoiSiteOffset(c.x, c.y, jitter, u0);
            float2 diff = site - p;
            float d2 = dot(diff, diff);
            if (d2 < bestD2) {
                bestD2 = d2;
                bestSite = site;
            }
        }
    }

    float2 samplePos = bestSite * cellSz + float2((float)i0, (float)i1);
    int sx = (int)round(samplePos.x);
    int sy = (int)round(samplePos.y);
    // 5-tap micro-average around Voronoi site center for rich facet color
    float rTap = max(1.0, cellSz * 0.22);
    int ir = (int)round(rTap);
    float4 s0 = LoadSrcCanvas(sx, sy);
    float4 s1 = LoadSrcCanvas(sx - ir, sy);
    float4 s2 = LoadSrcCanvas(sx + ir, sy);
    float4 s3 = LoadSrcCanvas(sx, sy - ir);
    float4 s4 = LoadSrcCanvas(sx, sy + ir);

    float4 pm =
        float4(s0.rgb * s0.a, s0.a) * 2.0 +
        float4(s1.rgb * s1.a, s1.a) +
        float4(s2.rgb * s2.a, s2.a) +
        float4(s3.rgb * s3.a, s3.a) +
        float4(s4.rgb * s4.a, s4.a);
    pm *= (1.0 / 6.0);
    float4 filt = (pm.a > 1e-6) ? float4(pm.rgb / pm.a, pm.a) : float4(0.0, 0.0, 0.0, 0.0);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 10. PWDropShadowFilterPass (投影阴影)
//     i1 == 0: Pass 1 (Shift source alpha by (f1, f2) + Horizontal Gauss Blur -> aux0)
//     i1 == 1: Pass 2 (Vertical Gauss Blur on aux0.a + Tint (f3,f4,f5) * opacity f6 + Composite orig OVER shadow)
//     i0 = intRadius, i2 = tempTopCanvasY, i3 = tempH, f0 = invDenom
// ============================================================================
[numthreads(16, 16, 1)]
void CS_DropShadow(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;

    if (i1 == 0) {
        if (ox >= outW || oy >= i3) return;
        int cx = outOriginX + ox;
        int cy = i2 + oy;
        int R = i0;
        int offX = (int)round(f1);
        int offY = (int)round(f2);
        if (R <= 0) {
            float a = LoadSrcCanvasZeroOOB(cx - offX, cy - offY).a;
            outTex[int2(ox, oy)] = float4(0.0, 0.0, 0.0, a);
            return;
        }
        float invDenom = f0;
        float sumA = 0.0;
        float sumW = 0.0;
        [loop]
        for (int dx = -R; dx <= R; ++dx) {
            float w = exp(-(float)(dx * dx) * invDenom);
            sumA += LoadSrcCanvasZeroOOB(cx + dx - offX, cy - offY).a * w;
            sumW += w;
        }
        outTex[int2(ox, oy)] = float4(0.0, 0.0, 0.0, (sumW > 0.0) ? (sumA / sumW) : 0.0);
        return;
    }

    if (ox >= outW || oy >= outH) return;
    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    int R = i0;
    int tempTop = i2;
    int tempH = i3;
    float shadowA = 0.0;
    if (R <= 0) {
        shadowA = auxTex0.Load(int3(ox, clamp(cy - tempTop, 0, tempH - 1), 0)).a;
    } else {
        float invDenom = f0;
        float sumA = 0.0;
        float sumW = 0.0;
        int yMin = max(tempTop, cy - R);
        int yMax = min(tempTop + tempH - 1, cy + R);
        [loop]
        for (int sy = yMin; sy <= yMax; ++sy) {
            float d = (float)(sy - cy);
            float w = exp(-(d * d) * invDenom);
            sumA += auxTex0.Load(int3(ox, sy - tempTop, 0)).a * w;
            sumW += w;
        }
        shadowA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
    }
    shadowA = saturate(shadowA * f6);

    float3 shadowRgb = float3(f3, f4, f5);
    // Source-Over premultiplied composite: orig OVER shadow
    float outA = orig.a + shadowA * (1.0 - orig.a);
    float3 outPremul = orig.rgb * orig.a + shadowRgb * shadowA * (1.0 - orig.a);
    float4 filt = (outA > 1e-6) ? float4(saturate(outPremul / outA), saturate(outA)) : float4(0.0, 0.0, 0.0, 0.0);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 11. PWGlowEffectFilterPass (发光效果)
//     i1 == 0 (CS_GlowBright): Extract bright-pass into aux1 (inW x inH)
//     i1 == 1 (CS_GlowBright): Horizontal Gauss Blur aux1 -> aux0 (outW x tempH)
//     CS_GlowComposite: Vertical Gauss Blur aux0 + Screen blend over orig -> outTex
//     i0 = intRadius, i2 = tempTopCanvasY, i3 = tempH,
//     f0 = invDenom, f1 = threshold (0..1), f2 = brightnessGain
// ============================================================================
[numthreads(16, 16, 1)]
void CS_GlowBright(uint3 dtid : SV_DispatchThreadID)
{
    int x = (int)dtid.x;
    int y = (int)dtid.y;

    if (i1 == 0) {
        if (x >= inW || y >= inH) return;
        float4 c = srcTex.Load(int3(x, y, 0));
        float3 pm = c.rgb * c.a;
        float thresh = saturate(f1);
        float invSpan = 1.0 / max(0.02, 1.0 - thresh);
        float3 bright = saturate((pm - thresh) * invSpan) * f2;
        outTex[int2(x, y)] = float4(bright, c.a);
        return;
    }

    if (x >= outW || y >= i3) return;
    int cx = outOriginX + x;
    int cy = i2 + y;
    int R = i0;
    if (R <= 0) {
        int lx = clamp(cx - inOriginX, 0, inW - 1);
        int ly = clamp(cy - inOriginY, 0, inH - 1);
        outTex[int2(x, y)] = auxTex1.Load(int3(lx, ly, 0));
        return;
    }
    float invDenom = f0;
    float3 sum = float3(0.0, 0.0, 0.0);
    float sumW = 0.0;
    [loop]
    for (int dx = -R; dx <= R; ++dx) {
        float w = exp(-(float)(dx * dx) * invDenom);
        int lx = clamp((cx + dx) - inOriginX, 0, inW - 1);
        int ly = clamp(cy - inOriginY, 0, inH - 1);
        sum += auxTex1.Load(int3(lx, ly, 0)).rgb * w;
        sumW += w;
    }
    outTex[int2(x, y)] = float4((sumW > 0.0) ? (sum / sumW) : float3(0.0, 0.0, 0.0), 1.0);
}

[numthreads(16, 16, 1)]
void CS_GlowComposite(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    int R = i0;
    int tempTop = i2;
    int tempH = i3;
    float3 glow = float3(0.0, 0.0, 0.0);
    if (R <= 0) {
        glow = auxTex0.Load(int3(ox, clamp(cy - tempTop, 0, tempH - 1), 0)).rgb;
    } else {
        float invDenom = f0;
        float sumW = 0.0;
        int yMin = max(tempTop, cy - R);
        int yMax = min(tempTop + tempH - 1, cy + R);
        [loop]
        for (int sy = yMin; sy <= yMax; ++sy) {
            float d = (float)(sy - cy);
            float w = exp(-(d * d) * invDenom);
            glow += auxTex0.Load(int3(ox, sy - tempTop, 0)).rgb * w;
            sumW += w;
        }
        if (sumW > 0.0) glow /= sumW;
    }

    // Screen blend glow over orig; allow subtle luminous halo alpha if not alphaLocked
    float glowLum = max(glow.r, max(glow.g, glow.b));
    float3 origPm = orig.rgb * orig.a;
    float3 blendedPm = 1.0 - (1.0 - saturate(origPm)) * (1.0 - saturate(glow));
    float outA = saturate(max(orig.a, glowLum));
    float3 outRgb = (outA > 1e-6) ? saturate(blendedPm / outA) : float3(0.0, 0.0, 0.0);
    float4 filt = float4(outRgb, outA);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, filt);
}

// ============================================================================
// 12. PWInflateFilterPass (浮雕 — Jump-Flood Euclidean Distance Transform + Spherical Dome Blinn-Phong)
//     CS_InflateHeight: i1 == 0 -> JFA Init (alpha==0 boundary seeds); i1 > 0 -> JFA jump step = i1
//     CS_InflateShade:  Computes smooth spherical dome heightfield from EDT + Blinn-Phong lighting
//       f0 = radius, f1 = heightScale, f2 = ambient, f3 = lightIntensity, f4 = specularStrength,
//       f5 = lightDir.x, f6 = lightDir.y, f7 = lightDir.z
// ============================================================================
[numthreads(16, 16, 1)]
void CS_InflateHeight(uint3 dtid : SV_DispatchThreadID)
{
    int ix = (int)dtid.x;
    int iy = (int)dtid.y;
    if (ix >= inW || iy >= inH) return;

    if (i1 == 0) {
        // Seed every transparent (or border-adjacent) pixel with its own coords
        float a = srcTex.Load(int3(ix, iy, 0)).a;
        bool isSeed = (a < 0.5) || (ix == 0) || (iy == 0) || (ix == inW - 1) || (iy == inH - 1);
        outTex[int2(ix, iy)] = isSeed ? float4((float)ix, (float)iy, 0.0, 1.0) : float4(-1e6, -1e6, 1e12, 0.0);
        return;
    }

    int step = i1;
    float2 bestSeed = auxTex0.Load(int3(ix, iy, 0)).xy;
    float bestD2 = (bestSeed.x > -1e5) ? dot(bestSeed - float2((float)ix, (float)iy), bestSeed - float2((float)ix, (float)iy)) : 1e18;

    [unroll]
    for (int dy = -1; dy <= 1; ++dy) {
        [unroll]
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int sx = clamp(ix + dx * step, 0, inW - 1);
            int sy = clamp(iy + dy * step, 0, inH - 1);
            float2 cand = auxTex0.Load(int3(sx, sy, 0)).xy;
            if (cand.x > -1e5) {
                float2 diff = cand - float2((float)ix, (float)iy);
                float d2 = dot(diff, diff);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestSeed = cand;
                }
            }
        }
    }
    outTex[int2(ix, iy)] = float4(bestSeed.x, bestSeed.y, sqrt(min(bestD2, 1e12)), 1.0);
}

float SampleInflateHeight(int lx, int ly, float R, float heightScale)
{
    int cx = clamp(lx, 0, inW - 1);
    int cy = clamp(ly, 0, inH - 1);
    float dist = auxTex0.Load(int3(cx, cy, 0)).z;
    float d = min(dist, R);
    float rem = R - d;
    return sqrt(max(0.0, R * R - rem * rem)) * heightScale;
}

[numthreads(16, 16, 1)]
void CS_InflateShade(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = outOriginX + ox;
    int cy = outOriginY + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    if (orig.a <= 0.0) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    int lx = cx - inOriginX;
    int ly = cy - inOriginY;
    float R = max(1.0, f0);
    float hScale = max(0.05, f1);

    float hL = SampleInflateHeight(lx - 1, ly, R, hScale);
    float hR = SampleInflateHeight(lx + 1, ly, R, hScale);
    float hU = SampleInflateHeight(lx, ly - 1, R, hScale);
    float hD = SampleInflateHeight(lx, ly + 1, R, hScale);

    float3 N = normalize(float3(-(hR - hL) * 0.5, -(hD - hU) * 0.5, 1.0));
    float3 L = normalize(float3(f5, f6, abs(f7) > 1e-4 ? abs(f7) : 0.7));
    float3 V = float3(0.0, 0.0, 1.0);
    float3 H = normalize(L + V);

    float ndotl = max(0.0, dot(N, L));
    float ndoth = max(0.0, dot(N, H));
    float amb = saturate(f2);
    float diff = ndotl * max(0.0, f3);
    float spec = pow(ndoth, 24.0) * max(0.0, f4) * 0.45;

    float3 shaded = saturate(orig.rgb * (amb + (1.0 - amb) * diff) + float3(spec, spec, spec));
    float4 filt = float4(shaded, orig.a);
    outTex[int2(ox, oy)] = ApplySelectionMaskStraight(int2(ox, oy), orig, filt);
}
