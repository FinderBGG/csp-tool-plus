// SmoothFilter_Extended Batch 1 Compute Shaders (cs_5_0)
// Covers all 12 Batch-1 CSP filters:
//   Blur, BlurStrong, Smoothing (MLAA), Sharpen, SharpenStrong, UnsharpMask,
//   PerlinNoise, Mosaic, Noise, ChromaticAberration, RetroFilm, NormalMap

cbuffer ExtCB : register(b0)
{
    int   mode;
    int   passIdx;
    int   inOriginX;
    int   inOriginY;

    int   inW;
    int   inH;
    int   selL;
    int   selT;

    int   selR;
    int   selB;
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

    float f8;
    float f9;
    float f10;
    float f11;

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

Texture2D<float4>   srcTex    : register(t0);
Texture2D<float4>   selTex    : register(t1);
Texture2D<float4>   auxTex0   : register(t2);
Texture2D<float4>   auxTex1   : register(t3);

RWTexture2D<float4> outTex    : register(u0);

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

float4 ApplySelectionMask(int2 outPos, float4 origPx, float4 filtPx, bool isBlankSource)
{
    if (alphaLocked != 0)
        filtPx.a = origPx.a;
    if (hasSelection == 0)
        return saturate(filtPx);
    float m = selTex.Load(int3(outPos, 0)).a;
    if (m <= 0.0) return origPx;
    if (m >= 1.0) return saturate(filtPx);
    if (isBlankSource && origPx.a <= 0.0) {
        return saturate(float4(filtPx.rgb, lerp(origPx.a, filtPx.a, m)));
    }
    return saturate(lerp(origPx, filtPx, m));
}

// ============================================================================
// 1. Blur (SharpOff.dll: 3x3 [1,2,1]/4) & BlurStrong (SharpOffStrong.dll: 5x5 [1,2,2,2,1]/8)
// ============================================================================
[numthreads(16, 16, 1)]
void CS_BlurBox(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float3 sumPremul = float3(0.0, 0.0, 0.0);
    float sumA = 0.0;
    float sumW = 0.0;

    if (mode == 0) {
        // Exact 3x3 [1, 2, 1] x [1, 2, 1] / 16 (reads real out-of-canvas halo when present; zero outside offscreen)
        static const float w3[3] = { 1.0, 2.0, 1.0 };
        [unroll]
        for (int dy = -1; dy <= 1; ++dy) {
            float wy = w3[dy + 1];
            [unroll]
            for (int dx = -1; dx <= 1; ++dx) {
                float w = wy * w3[dx + 1];
                float4 s = LoadSrcCanvasZeroOOB(cx + dx, cy + dy);
                sumPremul += s.rgb * (s.a * w);
                sumA += s.a * w;
                sumW += w;
            }
        }
    } else {
        // Exact 5x5 [1, 2, 2, 2, 1] x [1, 2, 2, 2, 1] / 64 (reads real out-of-canvas halo; zero outside offscreen)
        static const float w5[5] = { 1.0, 2.0, 2.0, 2.0, 1.0 };
        [unroll]
        for (int dy = -2; dy <= 2; ++dy) {
            float wy = w5[dy + 2];
            [unroll]
            for (int dx = -2; dx <= 2; ++dx) {
                float w = wy * w5[dx + 2];
                float4 s = LoadSrcCanvasZeroOOB(cx + dx, cy + dy);
                sumPremul += s.rgb * (s.a * w);
                sumA += s.a * w;
                sumW += w;
            }
        }
    }

    float outA = sumA / sumW;
    float3 outRGB = (sumA > 1e-6) ? (sumPremul / sumA) : float3(0.0, 0.0, 0.0);
    // Official SharpOff truncates (int)(val*255); bias by -0.25/255 matches truncation cleanly on UNORM
    float4 filt = float4(outRGB, outA);
    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

// ============================================================================
// 2. Sharpen (Sharp.dll: w=-0.25) & SharpenStrong (SharpStrong.dll: w=-0.80)
// ============================================================================
[numthreads(16, 16, 1)]
void CS_Sharpen(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float w = f0; // -0.25 for Sharpen, -0.80 for SharpenStrong
    float4 nL = LoadSrcCanvasZeroOOB(cx - 1, cy);
    float4 nR = LoadSrcCanvasZeroOOB(cx + 1, cy);
    float4 nU = LoadSrcCanvasZeroOOB(cx, cy - 1);
    float4 nD = LoadSrcCanvasZeroOOB(cx, cy + 1);

    float centerW = 1.0;
    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    if (nL.a > 0.0) { acc += nL * w; centerW -= w; }
    if (nR.a > 0.0) { acc += nR * w; centerW -= w; }
    if (nU.a > 0.0) { acc += nU * w; centerW -= w; }
    if (nD.a > 0.0) { acc += nD * w; centerW -= w; }

    float4 c = (orig.a > 0.0) ? orig : float4(0.0, 0.0, 0.0, 0.0);
    float4 filt = saturate(c * centerW + acc);
    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

// ============================================================================
// 3. UnsharpMask (UnSharpMask.dll: exact separable Gaussian w[i]=floor(65535*exp(-i^2*ln(255)/R^2)))
// ============================================================================
float UsmWeight(int d, float invDenom)
{
    if (d == 0) return 65535.0;
    return floor(65535.0 * exp(-float(d * d) * invDenom));
}

[numthreads(16, 16, 1)]
void CS_UsmBlurH(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int ty = (int)dtid.y;
    // i1 = tempTop (canvas Y of row 0 in temp buffer), i2 = tempH
    if (ox >= outW || ty >= i2) return;

    int cx = selL + ox;
    int cy = i1 + ty;
    int R = i0;
    if (R <= 0) {
        outTex[int2(ox, ty)] = LoadSrcCanvas(cx, cy);
        return;
    }

    float invDenom = f2; // ln(255) / (R*R)
    float3 rgbSum = float3(0.0, 0.0, 0.0);
    float rgbWSum = 0.0;
    float aSum = 0.0;
    float aWSum = 0.0;

    int xMin = max(inOriginX, cx - R);
    int xMax = min(inOriginX + inW - 1, cx + R);
    for (int sx = xMin; sx <= xMax; ++sx) {
        float w = UsmWeight(abs(sx - cx), invDenom);
        float4 s = srcTex.Load(int3(sx - inOriginX, clamp(cy - inOriginY, 0, inH - 1), 0));
        aSum += s.a * w;
        aWSum += w;
        if (s.a > 0.0) {
            rgbSum += s.rgb * w;
            rgbWSum += w;
        }
    }

    float outA = (aWSum > 0.0) ? (aSum / aWSum) : 0.0;
    float3 outRGB = (rgbWSum > 0.0) ? (rgbSum / rgbWSum) : float3(1.0, 1.0, 1.0);
    outTex[int2(ox, ty)] = float4(outRGB, outA);
}

[numthreads(16, 16, 1)]
void CS_UsmBlurV(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    int R = i0;
    float strength = f0;   // 0..255
    float threshold = f1;  // 0..255
    if (R <= 0 || strength <= 0.0) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    float invDenom = f2; // ln(255) / (R*R)
    int tempTop = i1;
    int tempH = i2;

    float3 rgbSum = float3(0.0, 0.0, 0.0);
    float rgbWSum = 0.0;
    float aSum = 0.0;
    float aWSum = 0.0;

    int yMin = max(tempTop, cy - R);
    int yMax = min(tempTop + tempH - 1, cy + R);
    for (int sy = yMin; sy <= yMax; ++sy) {
        float w = UsmWeight(abs(sy - cy), invDenom);
        float4 s = auxTex0.Load(int3(ox, sy - tempTop, 0));
        aSum += s.a * w;
        aWSum += w;
        if (s.a > 0.0) {
            rgbSum += s.rgb * w;
            rgbWSum += w;
        }
    }

    float blurA = (aWSum > 0.0) ? (aSum / aWSum) : 0.0;
    float3 blurRGB = (rgbWSum > 0.0) ? (rgbSum / rgbWSum) : float3(1.0, 1.0, 1.0);

    float4 orig255 = round(orig * 255.0);
    float4 blur255 = floor(float4(blurRGB, blurA) * 255.0 + 1e-3);
    float4 diff = orig255 - blur255;
    float4 mask = step(threshold + 0.5, abs(diff));
    float4 delta = trunc(diff * strength / 100.0);
    float4 out255 = clamp(orig255 + mask * delta, 0.0, 255.0);
    float4 filt = out255 / 255.0;

    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

// ============================================================================
// 4. Smoothing (Smoothing.dll: Reshetov MLAA Morphological Anti-Aliasing)
// ============================================================================
bool MlaaIsEdge(float4 a, float4 b, float rgbThresh)
{
    if (a.a <= 0.0 && b.a <= 0.0) return false;
    float3 drgb = abs(a.rgb - b.rgb) * 255.0;
    float da = abs(a.a - b.a) * 255.0;
    return ((drgb.r + drgb.g + drgb.b) > rgbThresh) || (da > 200.0);
}

float MlaaTrapArea(float d, float L)
{
    // Exact Reshetov MLAA trapezoid area for a step of span length L at distance d from corner
    float halfL = L * 0.5;
    if (d >= halfL) return 0.0;
    float x0 = d;
    float x1 = min(d + 1.0, halfL);
    float h0 = 0.5 * (1.0 - x0 / halfL);
    float h1 = 0.5 * (1.0 - x1 / halfL);
    return 0.5 * (h0 + h1) * (x1 - x0);
}

[numthreads(16, 16, 1)]
void CS_MlaaDetect(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 c = LoadSrcCanvas(cx, cy);
    float4 u = (oy > 0) ? LoadSrcCanvas(cx, cy - 1) : c;
    float4 l = (ox > 0) ? LoadSrcCanvas(cx - 1, cy) : c;

    // r = horizontal edge between (cx, cy-1) and (cx, cy)
    // g = vertical edge between (cx-1, cy) and (cx, cy)
    float eTop  = (oy > 0 && MlaaIsEdge(c, u, 42.0)) ? 1.0 : 0.0;
    float eLeft = (ox > 0 && MlaaIsEdge(c, l, 42.0)) ? 1.0 : 0.0;
    outTex[int2(ox, oy)] = float4(eTop, eLeft, 0.0, 0.0);
}

float4 MlaaBlendColor(float4 basePx, float4 nbrPx, float w)
{
    if (w <= 0.0) return basePx;
    float outA = lerp(basePx.a, nbrPx.a, w);
    float3 outRGB;
    if (basePx.a <= 0.0 && nbrPx.a > 0.0) {
        outRGB = nbrPx.rgb;
    } else if (nbrPx.a <= 0.0 && basePx.a > 0.0) {
        outRGB = basePx.rgb;
    } else {
        outRGB = lerp(basePx.rgb, nbrPx.rgb, w);
    }
    return float4(outRGB, outA);
}

void MlaaEvalHorizSeam(int ox, int yBot, out int spanLen, out int dLeft, out int dRight,
                       out bool cLT, out bool cLB, out bool cRT, out bool cRB)
{
    // Seam lies between row yBot-1 (Top) and yBot (Bot) at column ox
    int yTop = yBot - 1;
    int cyBot = selT + yBot;
    int cyTop = selT + yTop;
    float4 refT = LoadSrcCanvas(selL + ox, cyTop);
    float4 refB = LoadSrcCanvas(selL + ox, cyBot);

    int xL = ox;
    [loop]
    for (int k = 1; k <= 64; ++k) {
        int tx = ox - k;
        if (tx < 0) break;
        if (auxTex0.Load(int3(tx, yBot, 0)).r < 0.5) break;
        float4 sT = LoadSrcCanvas(selL + tx, cyTop);
        float4 sB = LoadSrcCanvas(selL + tx, cyBot);
        if (MlaaIsEdge(sT, refT, 64.0) || MlaaIsEdge(sB, refB, 64.0)) break;
        xL = tx;
    }
    int xR = ox;
    [loop]
    for (int k2 = 1; k2 <= 64; ++k2) {
        int tx = ox + k2;
        if (tx >= outW) break;
        if (auxTex0.Load(int3(tx, yBot, 0)).r < 0.5) break;
        float4 sT = LoadSrcCanvas(selL + tx, cyTop);
        float4 sB = LoadSrcCanvas(selL + tx, cyBot);
        if (MlaaIsEdge(sT, refT, 64.0) || MlaaIsEdge(sB, refB, 64.0)) break;
        xR = tx;
    }

    spanLen = xR - xL + 1;
    dLeft = ox - xL;
    dRight = xR - ox;

    cLT = (xL > 0) && (auxTex0.Load(int3(xL, yTop, 0)).g > 0.5);
    cLB = (xL > 0) && (auxTex0.Load(int3(xL, yBot, 0)).g > 0.5);
    cRT = (xR + 1 < outW) && (auxTex0.Load(int3(xR + 1, yTop, 0)).g > 0.5);
    cRB = (xR + 1 < outW) && (auxTex0.Load(int3(xR + 1, yBot, 0)).g > 0.5);
}

[numthreads(16, 16, 1)]
void CS_MlaaBlendH(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 c = LoadSrcCanvas(cx, cy);
    float4 res = c;

    // 1. Check horizontal seam ABOVE this pixel (between oy-1 and oy -> this pixel is Bot)
    if (oy > 0 && auxTex0.Load(int3(ox, oy, 0)).r > 0.5) {
        int L, dL, dR;
        bool cLT, cLB, cRT, cRB;
        MlaaEvalHorizSeam(ox, oy, L, dL, dR, cLT, cLB, cRT, cRB);
        if (L >= 2) {
            float w = 0.0;
            if (cLB && !cLT) w = max(w, MlaaTrapArea((float)dL, (float)L));
            if (cRB && !cRT) w = max(w, MlaaTrapArea((float)dR, (float)L));
            if (w > 0.0) {
                res = MlaaBlendColor(res, LoadSrcCanvas(cx, cy - 1), w);
            }
        }
    }

    // 2. Check horizontal seam BELOW this pixel (between oy and oy+1 -> this pixel is Top)
    if (oy + 1 < outH && auxTex0.Load(int3(ox, oy + 1, 0)).r > 0.5) {
        int L, dL, dR;
        bool cLT, cLB, cRT, cRB;
        MlaaEvalHorizSeam(ox, oy + 1, L, dL, dR, cLT, cLB, cRT, cRB);
        if (L >= 2) {
            float w = 0.0;
            if (cLT && !cLB) w = max(w, MlaaTrapArea((float)dL, (float)L));
            if (cRT && !cRB) w = max(w, MlaaTrapArea((float)dR, (float)L));
            if (w > 0.0) {
                res = MlaaBlendColor(res, LoadSrcCanvas(cx, cy + 1), w);
            }
        }
    }

    outTex[int2(ox, oy)] = res;
}

void MlaaEvalVertSeam(int xRight, int oy, out int spanLen, out int dTop, out int dBot,
                      out bool cTL, out bool cTR, out bool cBL, out bool cBR)
{
    int xLeft = xRight - 1;
    int cxL = selL + xLeft;
    int cxR = selL + xRight;
    float4 refL = LoadSrcCanvas(cxL, selT + oy);
    float4 refR = LoadSrcCanvas(cxR, selT + oy);

    int yT = oy;
    [loop]
    for (int k = 1; k <= 64; ++k) {
        int ty = oy - k;
        if (ty < 0) break;
        if (auxTex0.Load(int3(xRight, ty, 0)).g < 0.5) break;
        float4 sL = LoadSrcCanvas(cxL, selT + ty);
        float4 sR = LoadSrcCanvas(cxR, selT + ty);
        if (MlaaIsEdge(sL, refL, 64.0) || MlaaIsEdge(sR, refR, 64.0)) break;
        yT = ty;
    }
    int yB = oy;
    [loop]
    for (int k2 = 1; k2 <= 64; ++k2) {
        int ty = oy + k2;
        if (ty >= outH) break;
        if (auxTex0.Load(int3(xRight, ty, 0)).g < 0.5) break;
        float4 sL = LoadSrcCanvas(cxL, selT + ty);
        float4 sR = LoadSrcCanvas(cxR, selT + ty);
        if (MlaaIsEdge(sL, refL, 64.0) || MlaaIsEdge(sR, refR, 64.0)) break;
        yB = ty;
    }

    spanLen = yB - yT + 1;
    dTop = oy - yT;
    dBot = yB - oy;

    cTL = (yT > 0) && (auxTex0.Load(int3(xLeft, yT, 0)).r > 0.5);
    cTR = (yT > 0) && (auxTex0.Load(int3(xRight, yT, 0)).r > 0.5);
    cBL = (yB + 1 < outH) && (auxTex0.Load(int3(xLeft, yB + 1, 0)).r > 0.5);
    cBR = (yB + 1 < outH) && (auxTex0.Load(int3(xRight, yB + 1, 0)).r > 0.5);
}

[numthreads(16, 16, 1)]
void CS_MlaaBlendV(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    float4 res = auxTex1.Load(int3(ox, oy, 0)); // Result from horizontal pass

    // 1. Check vertical seam LEFT of this pixel (between ox-1 and ox -> this pixel is Right)
    if (ox > 0 && auxTex0.Load(int3(ox, oy, 0)).g > 0.5) {
        int L, dT, dB;
        bool cTL, cTR, cBL, cBR;
        MlaaEvalVertSeam(ox, oy, L, dT, dB, cTL, cTR, cBL, cBR);
        if (L >= 2) {
            float w = 0.0;
            if (cTR && !cTL) w = max(w, MlaaTrapArea((float)dT, (float)L));
            if (cBR && !cBL) w = max(w, MlaaTrapArea((float)dB, (float)L));
            if (w > 0.0) {
                res = MlaaBlendColor(res, auxTex1.Load(int3(ox - 1, oy, 0)), w);
            }
        }
    }

    // 2. Check vertical seam RIGHT of this pixel (between ox and ox+1 -> this pixel is Left)
    if (ox + 1 < outW && auxTex0.Load(int3(ox + 1, oy, 0)).g > 0.5) {
        int L, dT, dB;
        bool cTL, cTR, cBL, cBR;
        MlaaEvalVertSeam(ox + 1, oy, L, dT, dB, cTL, cTR, cBL, cBR);
        if (L >= 2) {
            float w = 0.0;
            if (cTL && !cTR) w = max(w, MlaaTrapArea((float)dT, (float)L));
            if (cBL && !cBR) w = max(w, MlaaTrapArea((float)dB, (float)L));
            if (w > 0.0) {
                res = MlaaBlendColor(res, auxTex1.Load(int3(ox + 1, oy, 0)), w);
            }
        }
    }

    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, res, false);
}

// ============================================================================
// 5. PerlinNoise (PerlinNoise.dll: exact Ken Perlin 2002 3D noise at z = 0.5)
// ============================================================================
static const uint kPerlinPerm[256] = {
    151,160,137, 91, 90, 15,131, 13,201, 95, 96, 53,194,233,  7,225,
    140, 36,103, 30, 69,142,  8, 99, 37,240, 21, 10, 23,190,  6,148,
    247,120,234, 75,  0, 26,197, 62, 94,252,219,203,117, 35, 11, 32,
     57,177, 33, 88,237,149, 56, 87,174, 20,125,136,171,168, 68,175,
     74,165, 71,134,139, 48, 27,166, 77,146,158,231, 83,111,229,122,
     60,211,133,230,220,105, 92, 41, 55, 46,245, 40,244,102,143, 54,
     65, 25, 63,161,  1,216, 80, 73,209, 76,132,187,208, 89, 18,169,
    200,196,135,130,116,188,159, 86,164,100,109,198,173,186,  3, 64,
     52,217,226,250,124,123,  5,202, 38,147,118,126,255, 82, 85,212,
    207,206, 59,227, 47, 16, 58, 17,182,189, 28, 42,223,183,170,213,
    119,248,152,  2, 44,154,163, 70,221,153,101,155,167, 43,172,  9,
    129, 22, 39,253, 19, 98,108,110, 79,113,224,232,178,185,112,104,
    218,246, 97,228,251, 34,242,193,238,210,144, 12,191,179,162,241,
     81, 51,145,235,249, 14,239,107, 49,192,214, 31,181,199,106,157,
    184, 84,204,176,115,121, 50, 45,127,  4,150,254,138,236,205, 93,
    222,114, 67, 29, 24, 72,243,141,128,195, 78, 66,215, 61,156,180
};

float PerlinFade(float t)
{
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

float PerlinGrad(uint h, float x, float y, float z)
{
    uint h15 = h & 15u;
    float u = (h15 < 8u) ? x : y;
    float v = (h15 < 4u) ? y : ((h15 == 12u || h15 == 14u) ? x : z);
    return (((h15 & 1u) == 0u) ? u : -u) + (((h15 & 2u) == 0u) ? v : -v);
}

float PerlinNoise3D_Z05(float x, float y)
{
    float fx = floor(x);
    float fy = floor(y);
    uint X = ((uint)(int)fx) & 255u;
    uint Y = ((uint)(int)fy) & 255u;
    // z = 0.5 -> floor(z) = 0, fz = 0.5 -> fade(0.5) = 0.5
    // Notice PerlinNoise.dll 0x11c0 evaluates only the z=0 slice (4 corners with z=0.5)!
    // Look at PerlinNoise.dll.txt lines 153-262: only 4 grads (AA, BA, AB, BB) at Z=0, dz=0.5!
    float dx = x - fx;
    float dy = y - fy;
    float dz = 0.5;
    float u = PerlinFade(dx);
    float v = PerlinFade(dy);

    uint A  = kPerlinPerm[X] + Y;
    uint B  = kPerlinPerm[(X + 1u) & 255u] + Y;
    uint AA = kPerlinPerm[A & 255u];
    uint AB = kPerlinPerm[(A + 1u) & 255u];
    uint BA = kPerlinPerm[B & 255u];
    uint BB = kPerlinPerm[(B + 1u) & 255u];

    float g00 = PerlinGrad(kPerlinPerm[AA & 255u], dx,       dy,       dz);
    float g10 = PerlinGrad(kPerlinPerm[BA & 255u], dx - 1.0, dy,       dz);
    float g01 = PerlinGrad(kPerlinPerm[AB & 255u], dx,       dy - 1.0, dz);
    float g11 = PerlinGrad(kPerlinPerm[BB & 255u], dx - 1.0, dy - 1.0, dz);

    float nx0 = lerp(g00, g10, u);
    float nx1 = lerp(g01, g11, u);
    return lerp(nx0, nx1, v);
}

[numthreads(16, 16, 1)]
void CS_PerlinNoise(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float scale = max(1.0, f0);
    float amp   = f1;
    float atten = f2;
    float offX  = f3;
    float offY  = f4;
    int octaves = clamp(i0, 1, 8);

    float freq = 1.0 / scale;
    float weight = 1.0;
    float sum = 0.0;
    float weightSum = 0.0;
    float px = (float)cx + offX;
    float py = (float)cy + offY;

    [loop]
    for (int o = 0; o < octaves; ++o) {
        sum += PerlinNoise3D_Z05(px * freq, py * freq) * weight;
        weightSum += weight;
        weight *= atten;
        freq *= 2.0;
    }

    float val = (weightSum > 0.0) ? (sum * amp / weightSum) : 0.0;
    float g = saturate(val * 0.5 + 0.5);
    float4 filt = float4(g, g, g, 1.0);
    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, true);
}

// ============================================================================
// 6. Mosaic (Mosaic.dll: O(1) 2-pass separable exact tile average; a==0 -> white RGB; canvas-aligned grid)
// ============================================================================
[numthreads(16, 16, 1)]
void CS_MosaicPassH(uint3 dtid : SV_DispatchThreadID)
{
    int ltx = (int)dtid.x;
    int ry  = (int)dtid.y;
    // i0 = blockSize, i1 = tilesX, i2 = tilesY, i3 = tx0, f0 = ty0, f1 = rowStart, f2 = rowH
    int rowH = (int)f2;
    if (ltx >= i1 || ry >= rowH) return;

    int bs = max(1, i0);
    int tx = i3 + ltx;
    int x0 = tx * bs;
    int x1 = min(canvasW, x0 + bs);
    int cy = (int)f1 + ry;

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    for (int cx = x0; cx < x1; ++cx) {
        float4 s = LoadSrcCanvas(cx, cy);
        float3 c = (s.a > 0.0) ? s.rgb : float3(1.0, 1.0, 1.0);
        sum += float4(c, s.a);
    }
    outTex[int2(ltx, ry)] = sum;
}

[numthreads(16, 16, 1)]
void CS_MosaicPassV(uint3 dtid : SV_DispatchThreadID)
{
    int ltx = (int)dtid.x;
    int lty = (int)dtid.y;
    if (ltx >= i1 || lty >= i2) return;

    int bs = max(1, i0);
    int tx = i3 + ltx;
    int ty = (int)f0 + lty;
    int rowStart = (int)f1;
    int x0 = tx * bs;
    int x1 = min(canvasW, x0 + bs);
    int y0 = ty * bs;
    int y1 = min(canvasH, y0 + bs);
    float cnt = (float)((x1 - x0) * (y1 - y0));

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    for (int cy = y0; cy < y1; ++cy) {
        sum += auxTex0.Load(int3(ltx, cy - rowStart, 0));
    }
    outTex[int2(ltx, lty)] = (cnt > 0.0) ? (sum / cnt) : float4(0.0, 0.0, 0.0, 0.0);
}

[numthreads(16, 16, 1)]
void CS_MosaicApply(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    uint bs = (uint)max(1, i0);
    int cx = selL + ox;
    int cy = selT + oy;
    int ltx = (int)((uint)cx / bs) - i3;
    int lty = (int)((uint)cy / bs) - (int)f0;
    float4 orig = LoadSrcCanvas(cx, cy);
    float4 tile = auxTex1.Load(int3(ltx, lty, 0));
    float4 res = tile;
    if (hasSelection != 0) {
        float m = selTex.Load(int3(ox, oy, 0)).r;
        if (m <= 0.0) res = orig;
    }
    if (alphaLocked != 0) {
        res.a = orig.a;
    }
    outTex[int2(ox, oy)] = res;
}

// ============================================================================
// 7. Noise (TPPAddNoise.dll: exact Irwin-Hall N=3 quasi-Gaussian noise in [-s, +s], sigma = s/3)
// ============================================================================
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
    return ((u1 + u2 + u3) * (2.0 / 3.0)) - 1.0; // range [-1, +1], std = 1/3
}

[numthreads(16, 16, 1)]
void CS_AddNoise(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    float4 filt = orig;

    float s = f0 / 100.0; // strength 0..400 -> 0..4.0
    if (s > 0.0 && orig.a > 0.0) {
        if (i0 == 202) {
            // Grayscale noise (same random delta for R, G, B)
            float d = HashIrwin3Signed((uint)cx, (uint)cy, 0u, u0) * s;
            filt.rgb = saturate(orig.rgb + float3(d, d, d));
        } else {
            // Color noise (independent R, G, B)
            float dr = HashIrwin3Signed((uint)cx, (uint)cy, 0u, u0) * s;
            float dg = HashIrwin3Signed((uint)cx, (uint)cy, 1u, u0) * s;
            float db = HashIrwin3Signed((uint)cx, (uint)cy, 2u, u0) * s;
            filt.rgb = saturate(orig.rgb + float3(dr, dg, db));
        }
    }

    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

// ============================================================================
// 8. ChromaticAberration (TPPChromaticAberration.dll) & RetroFilm (TPPFilmCameraStyle.dll)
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

    float4 top = lerp(p00, p10, tx);
    float4 bot = lerp(p01, p11, tx);
    return lerp(top, bot, ty);
}

float4 EvalChromaticAberration(int cx, int cy, int caType, float strength, float angleRad, float centerX, float centerY, float maxDist)
{
    float4 result = ZeroRgbIfTransp(LoadSrcCanvas(cx, cy));
    if (strength > 0.0) {
        float ox = 0.0;
        float oy = 0.0;
        if (caType == 201) {
            if (maxDist > 1e-6) {
                float dx = (float)cx - centerX;
                float dy = (float)cy - centerY;
                float scale = strength / maxDist;
                ox = dx * scale;
                oy = dy * scale;
            }
        } else {
            ox = strength * cos(angleRad);
            oy = strength * sin(angleRad);
        }

        float4 sR = SampleBilinearUnpremul((float)cx - ox, (float)cy - oy);
        float4 sG = result;
        float4 sB = SampleBilinearUnpremul((float)cx + ox, (float)cy + oy);
        float outA = (sR.a + sG.a + sB.a) * (1.0 / 3.0);
        result = float4(sR.r, sG.g, sB.b, outA);
    }
    return result;
}

[numthreads(16, 16, 1)]
void CS_ChromaticAberration(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    float4 filt = EvalChromaticAberration(cx, cy, i0, f0, f1, f2, f3, f4);
    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

[numthreads(16, 16, 1)]
void CS_RetroFilm(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    // 1. Radial Chromatic Aberration
    float4 filt = EvalChromaticAberration(cx, cy, 201, f0, 0.0, f2, f3, f4);

    // 2. Sepia (W3C sepia at 0.4) for effectType in {702, 705, 706}
    int eff = i0;
    if (eff == 702 || eff == 705 || eff == 706) {
        float r = filt.r, g = filt.g, b = filt.b;
        float3 sep = float3(
            saturate(0.393 * r + 0.769 * g + 0.189 * b),
            saturate(0.349 * r + 0.686 * g + 0.168 * b),
            saturate(0.272 * r + 0.534 * g + 0.131 * b)
        );
        filt.rgb = lerp(filt.rgb, sep, 0.4);
    }

    // 3. Light Leak
    float leak = 0.0;
    if (eff == 703 || eff == 705) {
        // Slant light leak from bottom-right corner of selection
        float minDim = max(1.0, (float)min(outW, outH));
        float distBR = length(float2((float)(selR - cx), (float)(selB - cy)));
        leak = max(0.0, 1.0 - distBR / minDim);
    } else if (eff == 704 || eff == 706) {
        // Horizontal (overall) light leak toward right edge
        leak = saturate(1.0 - (float)(selR - cx) / max(1.0, (float)outW));
    }
    if (leak > 0.0 && filt.a > 0.0) {
        float3 pm = filt.rgb * filt.a;
        pm = min(float3(filt.a, filt.a, filt.a), pm + float3(leak * 0.58, leak * 0.21, 0.0));
        filt.rgb = pm / filt.a;
    }

    // 4. Film Grain Noise (Irwin-Hall N=3)
    float ns = f5 / 100.0;
    if (ns > 0.0 && filt.a > 0.0) {
        float dr = HashIrwin3Signed((uint)cx, (uint)cy, 0u, u0) * ns;
        float dg = HashIrwin3Signed((uint)cx, (uint)cy, 1u, u0) * ns;
        float db = HashIrwin3Signed((uint)cx, (uint)cy, 2u, u0) * ns;
        filt.rgb = saturate(filt.rgb + float3(dr, dg, db));
    }

    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

// ============================================================================
// 9. NormalMap (TPPNormalMap.dll: exact HSL lightness height + 3x3 Scharr + dz=2/sqrt(str))
// ============================================================================
float NormalHeight(int cx, int cy)
{
    float4 c = LoadSrcCanvas(cx, cy);
    // TPPNormalMap runs on premultiplied float RGB: 0.5*(min+max) of premul RGB
    float3 p = c.rgb * c.a;
    float mn = min(min(p.r, p.g), p.b);
    float mx = max(max(p.r, p.g), p.b);
    return 0.5 * (mn + mx);
}

[numthreads(16, 16, 1)]
void CS_NormalMap(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float h00 = NormalHeight(cx - 1, cy - 1);
    float h01 = NormalHeight(cx,     cy - 1);
    float h02 = NormalHeight(cx + 1, cy - 1);
    float h10 = NormalHeight(cx - 1, cy);
    float h12 = NormalHeight(cx + 1, cy);
    float h20 = NormalHeight(cx - 1, cy + 1);
    float h21 = NormalHeight(cx,     cy + 1);
    float h22 = NormalHeight(cx + 1, cy + 1);

    float gx = 3.0 * (h02 - h00) + 10.0 * (h12 - h10) + 3.0 * (h22 - h20);
    float gy = 3.0 * (h20 - h00) + 10.0 * (h21 - h01) + 3.0 * (h22 - h02);

    float dx = -gx;
    float dy = (i0 == 302) ? -gy : gy; // 301 = Y Up, 302 = Y Down
    float dz = 2.0 / sqrt(max(1.0, f0));

    float3 n = normalize(float3(dx, dy, dz)) * 0.5 + 0.5;
    float4 filt = float4(n, orig.a);
    outTex[int2(ox, oy)] = ApplySelectionMask(int2(ox, oy), orig, filt, false);
}

// ============================================================================
// 10. Clean-Room Separable Gaussian Blur (2-pass premultiplied mirror boundary)
//     i0 = kernelRadius (0..255), i1 = tempTopCanvasY, i2 = tempH,
//     f0 = inv2Sigma2 = 0.5 / ((radius / 3.0)^2)
// ============================================================================
int MirrorCoord(int p, int lo, int hi)
{
    int sz = hi - lo + 1;
    if (sz <= 1) return lo;
    int rel = p - lo;
    uint period = (uint)(2 * sz);
    uint m;
    if (rel >= 0) {
        m = ((uint)rel) % period;
    } else {
        uint neg = (uint)(-rel) % period;
        m = (neg == 0u) ? 0u : (period - neg);
    }
    return lo + ((m < (uint)sz) ? (int)m : (int)(period - m - 1u));
}

float4 ApplySelectionMaskPremul(int2 outPos, float4 origPx, float4 filtPx)
{
    float4 res = filtPx;
    if (hasSelection != 0) {
        float m = selTex.Load(int3(outPos, 0)).a;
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

[numthreads(16, 16, 1)]
void CS_GaussBlurH(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int ty = (int)dtid.y;
    if (ox >= outW || ty >= i2) return;

    int cx = selL + ox;
    int cy = i1 + ty;
    int ly = clamp(cy - inOriginY, 0, inH - 1);
    int R = i0;
    if (R <= 0) {
        outTex[int2(ox, ty)] = srcTex.Load(int3(clamp(cx - inOriginX, 0, inW - 1), ly, 0));
        return;
    }

    float inv2Sigma2 = f0;
    int xLo = inOriginX;
    int xHi = inOriginX + inW - 1;
    float3 sumPremul = float3(0.0, 0.0, 0.0);
    float sumA = 0.0;
    float sumW = 0.0;

    [loop]
    for (int d = -R; d <= R; ++d) {
        float w = exp(-float(d * d) * inv2Sigma2);
        int sx = MirrorCoord(cx + d, xLo, xHi);
        float4 s = srcTex.Load(int3(sx - inOriginX, ly, 0));
        sumPremul += s.rgb * (s.a * w);
        sumA += s.a * w;
        sumW += w;
    }

    float outA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
    float3 outRGB = (sumA > 1e-6) ? (sumPremul / sumA) : float3(0.0, 0.0, 0.0);
    outTex[int2(ox, ty)] = float4(outRGB, outA);
}

[numthreads(16, 16, 1)]
void CS_GaussBlurV(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    int R = i0;
    if (R <= 0) {
        outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, orig);
        return;
    }

    float inv2Sigma2 = f0;
    int tempTop = i1;
    int tempH = i2;
    int yLo = inOriginY;
    int yHi = inOriginY + inH - 1;
    float3 sumPremul = float3(0.0, 0.0, 0.0);
    float sumA = 0.0;
    float sumW = 0.0;

    [loop]
    for (int d = -R; d <= R; ++d) {
        float w = exp(-float(d * d) * inv2Sigma2);
        int sy = MirrorCoord(cy + d, yLo, yHi);
        int ty = clamp(sy - tempTop, 0, tempH - 1);
        float4 s = auxTex0.Load(int3(ox, ty, 0));
        sumPremul += s.rgb * (s.a * w);
        sumA += s.a * w;
        sumW += w;
    }

    float outA = (sumW > 0.0) ? (sumA / sumW) : 0.0;
    float3 outRGB = (sumA > 1e-6) ? (sumPremul / sumA) : float3(0.0, 0.0, 0.0);
    outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, float4(outRGB, outA));
}

// ============================================================================
// 11. Clean-Room Directional Motion Blur (premultiplied bilinear sampling)
//     f0 = distancePx (0..100), f1 = dirX (cos), f2 = dirY (-sin),
//     i0 = direction (0=Both, 1=Forward, 2=Backward), i1 = method (0=Box, 1=Smooth)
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

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    float dist = f0;
    if (dist < 1e-4) {
        outTex[int2(ox, oy)] = ApplySelectionMaskPremul(int2(ox, oy), orig, orig);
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
