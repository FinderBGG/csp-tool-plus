// SmoothFilter_Extended — Batch 2 Artistic Compute Shaders (cs_5_0)
// Implements:
//   - PencilDrawing (PencilArtFilter.dll: GPU outline + directional graphite hatching on transparent bg)
//   - Artistic (FlowBasedAbstraction.dll: Kyprianidis 2008 GPU Structure Tensor + ETF + Bilateral + FDoG + Quantization)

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

Texture2D<float4> srcTex      : register(t0);
Texture2D<float4> selTex      : register(t1);
Texture2D<float4> auxTex0     : register(t2);
Texture2D<float4> auxTex1     : register(t3);
Texture2D<uint>   auxUIntTex  : register(t4);
RWTexture2D<float4> outTex    : register(u0);
RWTexture2D<uint>   auxUIntUav: register(u1);

float4 LoadSrcCanvas(int cx, int cy)
{
    int lx = clamp(cx - inOriginX, 0, inW - 1);
    int ly = clamp(cy - inOriginY, 0, inH - 1);
    return srcTex.Load(int3(lx, ly, 0));
}

float LumaOnWhite(float4 c)
{
    float3 rgb = lerp(float3(1.0, 1.0, 1.0), c.rgb, c.a);
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

float4 ApplySelectionMaskArt(int2 outPos, float4 orig, float4 filt)
{
    float4 res = filt;
    if (hasSelection != 0) {
        float m = selTex.Load(int3(outPos, 0)).r;
        if (m <= 0.0) {
            res = orig;
        } else if (m < 1.0) {
            float oa = orig.a;
            float fa = filt.a;
            float a = lerp(oa, fa, m);
            float3 pm = lerp(orig.rgb * oa, filt.rgb * fa, m);
            res = float4((a > 1e-6) ? saturate(pm / a) : float3(0.0, 0.0, 0.0), a);
        }
    }
    if (alphaLocked != 0) {
        res.a = orig.a;
    }
    return res;
}

// ============================================================================
// 1. PencilDrawing (PencilArtFilter.dll)
//    i0=showOutline, i1=showHatching, i2=hatchSize(1..10), i3=hatchRoughness(1..5),
//    i4=hatchAngle(0..180), i5=grayscale
// ============================================================================
float Hash21(int2 p)
{
    uint h = (uint)p.x * 374761393u + (uint)p.y * 668265263u + 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return (float)(h & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float ValueNoise2D(float2 p)
{
    int2 i = (int2)floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash21(i + int2(0, 0));
    float b = Hash21(i + int2(1, 0));
    float c = Hash21(i + int2(0, 1));
    float d = Hash21(i + int2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

[numthreads(16, 16, 1)]
void CS_PencilEdge(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;

    float lTL = LumaOnWhite(LoadSrcCanvas(cx - 1, cy - 1));
    float lTC = LumaOnWhite(LoadSrcCanvas(cx,     cy - 1));
    float lTR = LumaOnWhite(LoadSrcCanvas(cx + 1, cy - 1));
    float lML = LumaOnWhite(LoadSrcCanvas(cx - 1, cy));
    float lMC = LumaOnWhite(LoadSrcCanvas(cx,     cy));
    float lMR = LumaOnWhite(LoadSrcCanvas(cx + 1, cy));
    float lBL = LumaOnWhite(LoadSrcCanvas(cx - 1, cy + 1));
    float lBC = LumaOnWhite(LoadSrcCanvas(cx,     cy + 1));
    float lBR = LumaOnWhite(LoadSrcCanvas(cx + 1, cy + 1));

    float gx = (lTR + 2.0 * lMR + lBR) - (lTL + 2.0 * lML + lBL);
    float gy = (lBL + 2.0 * lBC + lBR) - (lTL + 2.0 * lTC + lTR);
    float mag = sqrt(gx * gx + gy * gy) * 0.25;

    // Also include local 5x5 average for smooth shading tone
    float blurLuma = (lTL + lTC + lTR + lML + 2.0 * lMC + lMR + lBL + lBC + lBR) * 0.1;

    // Paper-grain modulated graphite contour strength
    float grain = 0.72 + 0.56 * ValueNoise2D(float2((float)cx * 0.45, (float)cy * 0.45));
    float edgeA = saturate((mag - 0.015) * 3.8 * grain);

    outTex[int2(ox, oy)] = float4(lMC, edgeA, blurLuma, mag);
}

[numthreads(16, 16, 1)]
void CS_PencilHatch(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);
    if (orig.a <= 0.0) {
        outTex[int2(ox, oy)] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    float4 edgeInfo = auxTex0.Load(int3(ox, oy, 0));
    float luma = edgeInfo.r;
    float edgeA = edgeInfo.g;
    float smoothLuma = edgeInfo.b;

    bool showOutline = (i0 != 0);
    bool showHatch   = (i1 != 0);
    float sizeParam  = max(1.0, (float)i2);       // 1..10
    float roughParam = clamp((float)i3, 1.0, 5.0); // 1..5
    float angleRad   = f0;                        // hatchAngle in radians
    bool isGray      = (i5 != 0);

    float3 hatchRgb = float3(0.0, 0.0, 0.0);
    float hatchA = 0.0;

    if (showHatch) {
        float ca = cos(angleRad);
        float sa = sin(angleRad);
        float2 p = float2((float)cx, (float)cy);
        float u =  p.x * ca + p.y * sa; // along pencil stroke
        float v = -p.x * sa + p.y * ca; // perpendicular to pencil stroke

        float period = 1.6 + sizeParam * 1.15;
        float alongScale = 1.0 / (10.0 + sizeParam * 3.5);
        float roughAmp = 0.25 + (roughParam - 1.0) * 0.22;

        // Subtle organic wobble along stroke
        float wobble = (ValueNoise2D(float2(u * alongScale, v * 0.12)) - 0.5) * period * roughAmp;
        float vMod = (v + wobble) / period;
        float strokeBand = abs(frac(vMod) * 2.0 - 1.0); // 0 at stroke center, 1 at gap

        // Per-stroke pressure & graphite tooth grain
        float strokeId = floor(vMod);
        float strokePress = 0.55 + 0.45 * ValueNoise2D(float2(u * alongScale * 1.8, strokeId * 3.7));
        float paperTooth = ValueNoise2D(float2(p.x * (0.35 + roughParam * 0.08), p.y * (0.35 + roughParam * 0.08)));

        float darkness = saturate(1.0 - smoothLuma * 0.92);
        // Primary hatching strokes appear in midtones & shadows
        float widthThresh = saturate(darkness * 1.15 * strokePress);
        float primary = smoothstep(widthThresh + 0.18, max(0.0, widthThresh - 0.12), strokeBand);
        primary *= saturate(0.55 + 0.65 * paperTooth);

        // Secondary slightly angled cross-hatching in deep shadows
        float u2 =  p.x * cos(angleRad + 0.35) + p.y * sin(angleRad + 0.35);
        float v2 = -p.x * sin(angleRad + 0.35) + p.y * cos(angleRad + 0.35);
        float band2 = abs(frac(v2 / (period * 1.15)) * 2.0 - 1.0);
        float deepDark = saturate((darkness - 0.45) * 1.9);
        float secondary = smoothstep(deepDark + 0.15, max(0.0, deepDark - 0.12), band2) * deepDark;

        // In color mode, colored pencil strokes cover bright saturated colors too
        float chroma = max(orig.r, max(orig.g, orig.b)) - min(orig.r, min(orig.g, orig.b));
        float colorBoost = isGray ? 0.0 : (chroma * 0.55);
        float baseCoverage = saturate(max(primary, secondary) * (0.28 + 0.72 * max(darkness, colorBoost)));

        // Subtle continuous graphite shading body under strokes
        float body = saturate((darkness * 0.85 + colorBoost * 0.5) * (0.35 + 0.65 * paperTooth));
        hatchA = saturate(max(baseCoverage, body * 0.78)) * orig.a;

        if (isGray) {
            hatchRgb = float3(0.08, 0.08, 0.08);
        } else {
            hatchRgb = saturate(orig.rgb * (0.94 + 0.06 * paperTooth));
        }
    }

    float outLineA = showOutline ? (edgeA * orig.a) : 0.0;
    float3 outLineRgb = float3(0.0, 0.0, 0.0);

    // Composite black outline OVER hatching on transparent background
    float finalA = outLineA + hatchA * (1.0 - outLineA);
    float3 finalRgb = float3(0.0, 0.0, 0.0);
    if (finalA > 1e-6) {
        finalRgb = (outLineRgb * outLineA + hatchRgb * hatchA * (1.0 - outLineA)) / finalA;
    }

    float4 filt = float4(saturate(finalRgb), saturate(finalA));
    outTex[int2(ox, oy)] = ApplySelectionMaskArt(int2(ox, oy), orig, filt);
}

// ============================================================================
// 2. Artistic — Exact GPU implementation of native FlowBasedAbstraction.dll
//    Pipeline:
//      Stage 1: 3x3 2D Gaussian pre-blur (r=1, sigma=0.5) on RGB + Alpha (0..255)
//      Stage 2: Gray-on-white + 3x3 Sobel + Rotate90 + global max-mag normalization
//               + 3x separable Kang 2007 ETF (r=5, H then V)
//      Stage 3 (mode != 2): 5x iterative Flow Bilateral (Tangent streamline -> 4-axis Normal)
//                           with exact 256-entry piecewise-linear range LUT over [0..196608]
//      Stage 4 (mode != 1): 3x iterative FDoG (4-axis Normal DoG -> Tangent streamline ->
//                           linear threshold -> binary feedback blend onto origGray)
//      Stage 5: 2D Gaussian AA on binary line map (r=1..3) + Hard RGB quantization
//               (var < 64 achromatic luma snap) + Mode 0/1/2 composite + selection/alphaLock
// ============================================================================

void ArtMirrorCoord(int p, int n, out int mp, out bool flipped)
{
    flipped = false;
    if (n <= 1) { mp = 0; return; }
    if (p >= 0 && p < n) { mp = p; return; }
    [loop]
    for (int iter = 0; iter < 8; ++iter) {
        if (p < 0) {
            p = -1 - p;
            flipped = !flipped;
        } else if (p >= n) {
            p = 2 * n - 1 - p;
            flipped = !flipped;
        } else {
            break;
        }
    }
    mp = clamp(p, 0, n - 1);
}

int ArtMirrorIdx(int p, int n)
{
    int mp;
    bool flipped;
    ArtMirrorCoord(p, n, mp, flipped);
    return mp;
}

float4 ArtLoadEtfMirrored(int x, int y, int w, int h)
{
    int mx, my;
    bool fx, fy;
    ArtMirrorCoord(x, w, mx, fx);
    ArtMirrorCoord(y, h, my, fy);
    float4 v = auxTex0.Load(int3(mx, my, 0));
    // Mirroring across X boundary flips gx -> -gx => tang=(-gy,gx) becomes (+tx, -ty)
    if (fx) v.y = -v.y;
    // Mirroring across Y boundary flips gy -> -gy => tang=(-gy,gx) becomes (-tx, +ty)
    if (fy) v.x = -v.x;
    return v;
}

float4 ArtLoadSrcMirrored255(int cx, int cy)
{
    int mx = ArtMirrorIdx(cx, canvasW);
    int my = ArtMirrorIdx(cy, canvasH);
    int lx = clamp(mx - inOriginX, 0, inW - 1);
    int ly = clamp(my - inOriginY, 0, inH - 1);
    return srcTex.Load(int3(lx, ly, 0)) * 255.0;
}

float ArtGrayFromBlur(int wx, int wy, int workW, int workH)
{
    float4 c = auxTex0.Load(int3(ArtMirrorIdx(wx, workW), ArtMirrorIdx(wy, workH), 0));
    float luma = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    return 255.0 - (255.0 - luma) * (c.a * (1.0 / 255.0));
}

float ArtBilatRangeLut(float distSq, float inv2SigmaR2)
{
    // Native 0x9010 / 0x9120: 256-entry piecewise-linear LUT over [0, 196608.0]
    const float kScale = 255.0 / 196608.0;
    const float kStep  = 196608.0 / 255.0;
    float idxF = clamp(distSq * kScale, 0.0, 254.9999);
    float i0 = floor(idxF);
    float frac = idxF - i0;
    float w0 = exp(-i0 * kStep * inv2SigmaR2);
    float w1 = exp(-(i0 + 1.0) * kStep * inv2SigmaR2);
    return lerp(w0, w1, frac);
}

groupshared uint gArtMaxMagBits;

// CS_ArtTensor:
//   passIdx == 0: 3x3 PreBlur (r=1, sigma=0.5) -> outTex = blurRGBA [0..255]
//   passIdx == 1: Gray-on-white + 3x3 Sobel + Rotate90 + atomic global max(mag)
//                 auxTex0 = blurRGBA, outTex = (tang.x, tang.y, rawMag, origGray), auxUIntUav[0,0] = maxMagBits
[numthreads(16, 16, 1)]
void CS_ArtTensor(uint3 dtid : SV_DispatchThreadID, uint gidx : SV_GroupIndex)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    int workL = i4;
    int workT = i5;
    int workW = i6;
    int workH = i7;

    if (passIdx == 0) {
        if (wx < workW && wy < workH) {
            int cx = workL + wx;
            int cy = workT + wy;

            // Exact normalized 3x3 2D Gaussian (r=1, sigma=0.5)
            const float w0 = 1.0;
            const float w1 = 0.1353352832366127;  // exp(-2)
            const float w2 = 0.01831563888873418; // exp(-4)
            const float invSum = 1.0 / (w0 + 4.0 * w1 + 4.0 * w2);

            float4 sum =
                ArtLoadSrcMirrored255(cx - 1, cy - 1) * w2 +
                ArtLoadSrcMirrored255(cx,     cy - 1) * w1 +
                ArtLoadSrcMirrored255(cx + 1, cy - 1) * w2 +
                ArtLoadSrcMirrored255(cx - 1, cy)     * w1 +
                ArtLoadSrcMirrored255(cx,     cy)     * w0 +
                ArtLoadSrcMirrored255(cx + 1, cy)     * w1 +
                ArtLoadSrcMirrored255(cx - 1, cy + 1) * w2 +
                ArtLoadSrcMirrored255(cx,     cy + 1) * w1 +
                ArtLoadSrcMirrored255(cx + 1, cy + 1) * w2;

            outTex[int2(wx, wy)] = sum * invSum;
        }
    } else {
        // passIdx == 1: Sobel + Rotate90 + threadgroup/global maxMag reduction
        if (gidx == 0) {
            gArtMaxMagBits = 0u;
        }
        GroupMemoryBarrierWithGroupSync();

        if (wx < workW && wy < workH) {
            float gTL = ArtGrayFromBlur(wx - 1, wy - 1, workW, workH);
            float gTC = ArtGrayFromBlur(wx,     wy - 1, workW, workH);
            float gTR = ArtGrayFromBlur(wx + 1, wy - 1, workW, workH);
            float gML = ArtGrayFromBlur(wx - 1, wy,     workW, workH);
            float gMC = ArtGrayFromBlur(wx,     wy,     workW, workH);
            float gMR = ArtGrayFromBlur(wx + 1, wy,     workW, workH);
            float gBL = ArtGrayFromBlur(wx - 1, wy + 1, workW, workH);
            float gBC = ArtGrayFromBlur(wx,     wy + 1, workW, workH);
            float gBR = ArtGrayFromBlur(wx + 1, wy + 1, workW, workH);

            float gx = (gTR - gTL) + 2.0 * (gMR - gML) + (gBR - gBL);
            float gy = (gBL - gTL) + 2.0 * (gBC - gTC) + (gBR - gTR);
            float magSq = gx * gx + gy * gy;
            float mag = 0.0;
            float2 tang = float2(0.0, 0.0);
            if (magSq > 0.0) {
                mag = sqrt(magSq);
                float invMag = 1.0 / mag;
                float2 grad = float2(gx * invMag, gy * invMag);
                // Rotate90 (0x9ab0): (-gy, gx)
                tang = float2(-grad.y, grad.x);
            }
            outTex[int2(wx, wy)] = float4(tang.x, tang.y, mag, gMC);
            InterlockedMax(gArtMaxMagBits, asuint(mag));
        }

        GroupMemoryBarrierWithGroupSync();
        if (gidx == 0) {
            InterlockedMax(auxUIntUav[uint2(0, 0)], gArtMaxMagBits);
        }
    }
}

// CS_ArtBlurH: Horizontal 1D Kang 2007 ETF pass (r = 5, 0x9f01)
//   passIdx == 0 normalizes mag using global maxMag in auxUIntTex[0,0]; passIdx > 0 uses normalized mag.
//   auxTex0 = (tang.x, tang.y, mag, origGray) -> outTex = (tangNew.x, tangNew.y, normMag, origGray)
[numthreads(16, 16, 1)]
void CS_ArtBlurH(uint3 dtid : SV_DispatchThreadID)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    int workW = i6;
    int workH = i7;
    if (wx >= workW || wy >= workH) return;

    float maxMag = (passIdx == 0) ? asfloat(auxUIntTex.Load(int3(0, 0, 0))) : 1.0;
    float invMax = (maxMag > 0.0) ? (1.0 / maxMag) : 0.0;

    float4 center = auxTex0.Load(int3(wx, wy, 0));
    float2 tp = center.xy;
    float magP = (passIdx == 0) ? ((maxMag > 0.0) ? (center.z * invMax) : 1.0) : center.z;

    float2 sum = float2(0.0, 0.0);
    [unroll]
    for (int dx = -5; dx <= 5; ++dx) {
        float4 q = ArtLoadEtfMirrored(wx + dx, wy, workW, workH);
        float magQ = (passIdx == 0) ? ((maxMag > 0.0) ? (q.z * invMax) : 1.0) : q.z;
        float wm = 0.5 * (1.0 + 0.75 * (magQ - magP));
        float wd = dot(tp, q.xy);
        sum += (wm * wd) * q.xy;
    }

    float lenSq = dot(sum, sum);
    float2 tOut = (lenSq > 0.0) ? (sum / sqrt(lenSq)) : float2(0.0, 0.0);
    outTex[int2(wx, wy)] = float4(tOut.x, tOut.y, magP, center.w);
}

// CS_ArtBlurV: Vertical 1D Kang 2007 ETF pass (r = 5, 0xa39b)
[numthreads(16, 16, 1)]
void CS_ArtBlurV(uint3 dtid : SV_DispatchThreadID)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    int workW = i6;
    int workH = i7;
    if (wx >= workW || wy >= workH) return;

    float4 center = auxTex0.Load(int3(wx, wy, 0));
    float2 tp = center.xy;
    float magP = center.z;

    float2 sum = float2(0.0, 0.0);
    [unroll]
    for (int dy = -5; dy <= 5; ++dy) {
        float4 q = ArtLoadEtfMirrored(wx, wy + dy, workW, workH);
        float wm = 0.5 * (1.0 + 0.75 * (q.z - magP));
        float wd = dot(tp, q.xy);
        sum += (wm * wd) * q.xy;
    }

    float lenSq = dot(sum, sum);
    float2 tOut = (lenSq > 0.0) ? (sum / sqrt(lenSq)) : float2(0.0, 0.0);
    outTex[int2(wx, wy)] = float4(tOut.x, tOut.y, magP, center.w);
}

// CS_ArtBilateral: Flow-guided separable bilateral (0xc9d0 Tangent, 0xc260 Normal)
//   auxTex0 = ETF (tang.xy, normMag, origGray), auxTex1 = current color RGB [0..255]
//   passIdx == 0: Tangent streamline pass (rTang=i0, inv2sd2=f0, inv2sr2=f1)
//   passIdx == 1: 4-axis quantized Normal pass (rNorm=i1, rNormDiag=i2, inv2sd2=f2, inv2sr2=f3)
[numthreads(16, 16, 1)]
void CS_ArtBilateral(uint3 dtid : SV_DispatchThreadID)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    int workW = i6;
    int workH = i7;
    if (wx >= workW || wy >= workH) return;

    float3 c0 = auxTex1.Load(int3(wx, wy, 0)).rgb;

    if (passIdx == 0) {
        // Tangent streamline bilateral (0xca89 + 0xfbc0/0xfae0)
        int rTang = i0;
        float inv2sd2 = f0;
        float inv2sr2 = f1;

        float3 sumRgb = c0; // k=0: wd=1.0, wr=1.0
        float wSum = 1.0;

        float2 pf = float2((float)wx, (float)wy);
        float2 pb = pf;
        int2 ipf = int2(wx, wy);
        int2 ipb = int2(wx, wy);
        float2 prevF = float2(0.0, 0.0);
        float2 prevB = float2(0.0, 0.0);

        [loop]
        for (int k = 1; k <= rTang; ++k) {
            float wd = exp(-(float)(k * k) * inv2sd2);

            // Forward step (0xfbc0)
            float2 tf = ArtLoadEtfMirrored(ipf.x, ipf.y, workW, workH).xy;
            if (dot(tf, prevF) < 0.0) tf = -tf;
            pf += tf;
            prevF = tf;
            ipf = int2((int)floor(pf.x + 0.5), (int)floor(pf.y + 0.5));
            {
                float3 cf = auxTex1.Load(int3(ArtMirrorIdx(ipf.x, workW), ArtMirrorIdx(ipf.y, workH), 0)).rgb;
                float3 df = c0 - cf;
                float wf = wd * ArtBilatRangeLut(dot(df, df), inv2sr2);
                sumRgb += cf * wf;
                wSum += wf;
            }

            // Backward step (0xfae0)
            float2 tb = ArtLoadEtfMirrored(ipb.x, ipb.y, workW, workH).xy;
            if (dot(tb, prevB) < 0.0) tb = -tb;
            pb -= tb;
            prevB = tb;
            ipb = int2((int)floor(pb.x + 0.5), (int)floor(pb.y + 0.5));
            {
                float3 cb = auxTex1.Load(int3(ArtMirrorIdx(ipb.x, workW), ArtMirrorIdx(ipb.y, workH), 0)).rgb;
                float3 db = c0 - cb;
                float wb = wd * ArtBilatRangeLut(dot(db, db), inv2sr2);
                sumRgb += cb * wb;
                wSum += wb;
            }
        }

        outTex[int2(wx, wy)] = float4(sumRgb / wSum, 255.0);
        return;
    }

    // Normal 4-axis quantized bilateral (0xc330)
    float2 tang = auxTex0.Load(int3(wx, wy, 0)).xy;
    float2 norm = float2(-tang.y, tang.x);
    if (norm.x == 0.0 && norm.y == 0.0) {
        outTex[int2(wx, wy)] = float4(c0, 255.0);
        return;
    }

    const float kCos225 = 0.9238795325;
    int2 stepDir;
    int R;
    float distMult;
    if (abs(norm.y) > kCos225) {
        stepDir = int2(0, 1);
        R = i1;
        distMult = 1.0;
    } else if (abs(norm.x) > kCos225) {
        stepDir = int2(1, 0);
        R = i1;
        distMult = 1.0;
    } else {
        stepDir = (norm.x * norm.y >= 0.0) ? int2(1, 1) : int2(-1, 1);
        R = i2;
        distMult = 2.0;
    }

    float inv2sd2 = f2;
    float inv2sr2 = f3;
    float3 sumRgb = float3(0.0, 0.0, 0.0);
    float wSum = 0.0;

    [loop]
    for (int k = -R; k <= R; ++k) {
        int sx = ArtMirrorIdx(wx + stepDir.x * k, workW);
        int sy = ArtMirrorIdx(wy + stepDir.y * k, workH);
        float3 ck = auxTex1.Load(int3(sx, sy, 0)).rgb;
        float3 d = c0 - ck;
        float wd = exp(-(float)(k * k) * distMult * inv2sd2);
        float w = wd * ArtBilatRangeLut(dot(d, d), inv2sr2);
        sumRgb += ck * w;
        wSum += w;
    }

    outTex[int2(wx, wy)] = float4((wSum > 0.0) ? (sumRgb / wSum) : c0, 255.0);
}

// CS_ArtFDoGPerp: 1D DoG along 4-axis quantized normal (0xe3f0 + inline feedback 0xd960)
//   auxTex0 = ETF+origGray (tang.xy, normMag, origGray), auxTex1 = prev binary lineMap (when passIdx > 0)
[numthreads(16, 16, 1)]
void CS_ArtFDoGPerp(uint3 dtid : SV_DispatchThreadID)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    int workW = i6;
    int workH = i7;
    if (wx >= workW || wy >= workH) return;

    float2 tang = auxTex0.Load(int3(wx, wy, 0)).xy;
    float2 norm = float2(-tang.y, tang.x);
    if (norm.x == 0.0 && norm.y == 0.0) {
        outTex[int2(wx, wy)] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    const float kCos225 = 0.9238795325;
    int2 stepDir;
    int R;
    float inv2e2, inv2r2, invSumE, invSumR;
    if (abs(norm.x) >= kCos225) {
        stepDir = int2(1, 0);
        R = i0;
        inv2e2 = f0; inv2r2 = f1;
        invSumE = f4; invSumR = f5;
    } else if (abs(norm.y) >= kCos225) {
        stepDir = int2(0, 1);
        R = i0;
        inv2e2 = f0; inv2r2 = f1;
        invSumE = f4; invSumR = f5;
    } else {
        stepDir = (norm.x * norm.y >= 0.0) ? int2(1, 1) : int2(1, -1);
        R = i1;
        inv2e2 = f0 * 2.0; inv2r2 = f1 * 2.0;
        invSumE = f6; invSumR = f7;
    }

    float dogSum = 0.0;
    [loop]
    for (int k = -R; k <= R; ++k) {
        int sx = ArtMirrorIdx(wx + stepDir.x * k, workW);
        int sy = ArtMirrorIdx(wy + stepDir.y * k, workH);
        float g = auxTex0.Load(int3(sx, sy, 0)).w;
        if (passIdx > 0) {
            // Native 0xd960 -> 0xd620 with opacity=1.0: binary lineMap (0 or 255) stamps black onto origGray
            float lm = auxTex1.Load(int3(sx, sy, 0)).r;
            g *= lm * (1.0 / 255.0);
        }
        float kk = (float)(k * k);
        float we = exp(-kk * inv2e2) * invSumE;
        float wr = exp(-kk * inv2r2) * invSumR;
        dogSum += g * (we - 0.99 * wr);
    }

    outTex[int2(wx, wy)] = float4(dogSum, 0.0, 0.0, 0.0);
}

// CS_ArtFDoGTang: 1D Gaussian along tangent streamline + exact binary threshold (0xec50 + 0xef40/0xef77)
//   auxTex0 = ETF+origGray, auxTex1 = FDoGPerp (dogBuf) -> outTex = binary lineMap (0.0 line or 255.0 bg)
[numthreads(16, 16, 1)]
void CS_ArtFDoGTang(uint3 dtid : SV_DispatchThreadID)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    int workW = i6;
    int workH = i7;
    if (wx >= workW || wy >= workH) return;

    int rM = i2;
    float inv2m2 = f2;
    float tau = f3;

    float sum = auxTex1.Load(int3(wx, wy, 0)).r;
    float wSum = 1.0;

    float2 pf = float2((float)wx, (float)wy);
    float2 pb = pf;
    int2 ipf = int2(wx, wy);
    int2 ipb = int2(wx, wy);
    float2 prevF = float2(0.0, 0.0);
    float2 prevB = float2(0.0, 0.0);

    [loop]
    for (int k = 1; k <= rM; ++k) {
        float w = exp(-(float)(k * k) * inv2m2);

        // Forward step (0xfbc0)
        float2 tf = ArtLoadEtfMirrored(ipf.x, ipf.y, workW, workH).xy;
        if (dot(tf, prevF) < 0.0) tf = -tf;
        pf += tf;
        prevF = tf;
        ipf = int2((int)floor(pf.x + 0.5), (int)floor(pf.y + 0.5));
        sum += auxTex1.Load(int3(ArtMirrorIdx(ipf.x, workW), ArtMirrorIdx(ipf.y, workH), 0)).r * w;
        wSum += w;

        // Backward step (0xfae0)
        float2 tb = ArtLoadEtfMirrored(ipb.x, ipb.y, workW, workH).xy;
        if (dot(tb, prevB) < 0.0) tb = -tb;
        pb -= tb;
        prevB = tb;
        ipb = int2((int)floor(pb.x + 0.5), (int)floor(pb.y + 0.5));
        sum += auxTex1.Load(int3(ArtMirrorIdx(ipb.x, workW), ArtMirrorIdx(ipb.y, workH), 0)).r * w;
        wSum += w;
    }

    float v = sum / wSum;
    // Exact native binary threshold (0xef77)
    float lineVal = 255.0;
    if (v < 0.0) {
        float t = 1.0 + clamp(v * 0.75, -1.0, 1.0);
        if (t < tau) {
            lineVal = 0.0;
        }
    }
    outTex[int2(wx, wy)] = float4(lineVal, 0.0, 0.0, 0.0);
}

// CS_ArtComposite: 2D Gaussian AA (r=1..3) + Hard RGB quantization (var < 64 achromatic snap) + Mode 0/1/2 composite
//   auxTex0 = bilatColor [0..255] (mode 0/1) OR blurRGBA [0..255] (mode 2)
//   auxTex1 = binary FDoG lineMap (0 or 255) (mode 0/2)
[numthreads(16, 16, 1)]
void CS_ArtComposite(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    int procMode  = i0; // 0 = Color & Lines, 1 = Color only, 2 = Lines only
    int numColors = i1;
    int rAA       = i2;
    int workL     = i4;
    int workT     = i5;
    int workW     = i6;
    int workH     = i7;

    int wx = ox + (selL - workL);
    int wy = oy + (selT - workT);

    float inv2aa2 = f0;
    float lineOp  = saturate(f6);

    float blurredLine = 255.0;
    if (procMode != 1) {
        float lSum = 0.0;
        float wSum = 0.0;
        [loop]
        for (int dy = -rAA; dy <= rAA; ++dy) {
            int sy = ArtMirrorIdx(wy + dy, workH);
            [loop]
            for (int dx = -rAA; dx <= rAA; ++dx) {
                int sx = ArtMirrorIdx(wx + dx, workW);
                float w = exp(-(float)(dx * dx + dy * dy) * inv2aa2);
                lSum += auxTex1.Load(int3(sx, sy, 0)).r * w;
                wSum += w;
            }
        }
        blurredLine = (wSum > 0.0) ? (lSum / wSum) : 255.0;
    }

    if (procMode == 2) {
        // Lines only (0xda70 -> 0xd000 -> 0xd03f): RGB=(0,0,0), A=(255-blurredLine)*(blurAlpha/255)*lineOp
        float blurA = auxTex0.Load(int3(wx, wy, 0)).a;
        float outA255 = (255.0 - blurredLine) * (blurA * (1.0 / 255.0)) * lineOp;
        float4 filt = float4(0.0, 0.0, 0.0, clamp(outA255, 0.0, 255.0) * (1.0 / 255.0));
        float4 res = ApplySelectionMaskArt(int2(ox, oy), orig, filt);
        // Match native cvttsd2si truncation to uint8 (0x73f0 / 0x846b)
        outTex[int2(ox, oy)] = floor(clamp(res * 255.0 + 1e-4, 0.0, 255.0)) * (1.0 / 255.0);
        return;
    }

    // Mode 0 & Mode 1: Exact native Hard Color Quantization (0xf7bb)
    float3 c = auxTex0.Load(int3(wx, wy, 0)).rgb;
    float meanC = (c.r + c.g + c.b) * (1.0 / 3.0);
    float varC  = (c.r * c.r + c.g * c.g + c.b * c.b) * (1.0 / 3.0) - meanC * meanC;
    float bins  = (float)(numColors - 1);
    float scale = bins * (1.0 / 255.0);
    float invScale = 255.0 / bins;

    float3 qRgb;
    if (varC < 64.0) {
        float luma = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
        float q = floor(luma * scale + 0.5) * invScale;
        qRgb = float3(q, q, q);
    } else {
        qRgb = floor(c * scale + 0.5) * invScale;
    }

    if (procMode == 0) {
        // Composite black lines over quantized color (0xd9b0 -> 0xd2d0 -> 0xd348)
        float lineA = clamp((1.0 - blurredLine * (1.0 / 255.0)) * lineOp, 0.0, 1.0);
        qRgb = qRgb * (1.0 - lineA);
    }

    float4 filt = float4(clamp(qRgb, 0.0, 255.0) * (1.0 / 255.0), orig.a);
    float4 res = ApplySelectionMaskArt(int2(ox, oy), orig, filt);
    // Match native cvttsd2si truncation to uint8 (0x7680 / 0x846b)
    outTex[int2(ox, oy)] = floor(clamp(res * 255.0 + 1e-4, 0.0, 255.0)) * (1.0 / 255.0);
}
