// SmoothFilter_Extended — Batch 2 Correction Compute Shaders (cs_5_0)
// Implements:
//   - AdjustLineWidth (LineWidth.dll: exact Thicken + Narrow + keep1px 4-dir skeleton thinning)
//   - RemoveDust (Dust.dll: GPU 4-connected CCL with pointer jumping + atomic bbox + all 4 modes)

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

Texture2D<float4> srcTex  : register(t0);
Texture2D<float4> selTex  : register(t1);
Texture2D<float4> auxTex0 : register(t2);
Texture2D<float4> auxTex1 : register(t3);

// For Dust CCL / BBox passes, integer SRVs/UAVs are bound cleanly on separate slots:
Texture2D<uint>              labelTexIn  : register(t2);
StructuredBuffer<uint4>      bboxBufIn   : register(t3);

RWTexture2D<float4>          outTex      : register(u0);
RWTexture2D<uint>            labelTexOut : register(u0);
RWStructuredBuffer<uint4>    bboxBufOut  : register(u0);

float4 LoadSrcCanvas(int cx, int cy)
{
    int lx = clamp(cx - inOriginX, 0, inW - 1);
    int ly = clamp(cy - inOriginY, 0, inH - 1);
    return srcTex.Load(int3(lx, ly, 0));
}

bool IsInCanvas(int cx, int cy)
{
    return (cx >= 0 && cx < canvasW && cy >= 0 && cy < canvasH);
}

bool IsSelectedBinary(int ox, int oy)
{
    if (hasSelection == 0) return true;
    return selTex.Load(int3(ox, oy, 0)).r > 0.0;
}

// ============================================================================
// 1. AdjustLineWidth (LineWidth.dll: Thicken + Narrow without keep1px)
// ============================================================================
[numthreads(16, 16, 1)]
void CS_LineWidth(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    if (!IsSelectedBinary(ox, oy)) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    int R = clamp(i1, 1, 10);
    if (i0 == 0) {
        // Mode 0: Thicken (exact square [-R..+R] max alpha + nearest non-transparent RGB)
        float maxA = orig.a;
        int bestD2 = (2 * R + 1) * (2 * R + 1) + 1;
        float3 bestRgb = orig.rgb;
        bool foundRgb = (orig.a > 0.0);

        [loop]
        for (int dy = -R; dy <= R; ++dy) {
            int sy = cy + dy;
            if (sy < 0 || sy >= canvasH) continue;
            [loop]
            for (int dx = -R; dx <= R; ++dx) {
                int sx = cx + dx;
                if (sx < 0 || sx >= canvasW) continue;
                float4 s = LoadSrcCanvas(sx, sy);
                if (s.a > maxA) maxA = s.a;
                if (!foundRgb && s.a > 0.0) {
                    int d2 = dx * dx + dy * dy;
                    if (d2 < bestD2) {
                        bestD2 = d2;
                        bestRgb = s.rgb;
                    }
                }
            }
        }
        float3 outRgb = (orig.a > 0.0) ? orig.rgb : ((maxA > 0.0) ? bestRgb : orig.rgb);
        float outA = (alphaLocked != 0) ? orig.a : maxA;
        outTex[int2(ox, oy)] = float4(outRgb, outA);
    } else {
        // Mode 1: Narrow (keep1px == 0: exact square [-R..+R] min alpha; matches LineWidth.dll 0x2170
        // which only erodes from pixels strictly inside [0..canvasW-1, 0..canvasH-1], so out-of-canvas
        // borders never truncate strokes touching the canvas edge)
        float minA = orig.a;
        [loop]
        for (int dy = -R; dy <= R; ++dy) {
            int sy = cy + dy;
            if (sy < 0 || sy >= canvasH) continue;
            [loop]
            for (int dx = -R; dx <= R; ++dx) {
                int sx = cx + dx;
                if (sx < 0 || sx >= canvasW) continue;
                float sa = LoadSrcCanvas(sx, sy).a;
                if (sa < minA) minA = sa;
            }
        }
        float outA = (alphaLocked != 0) ? orig.a : minA;
        outTex[int2(ox, oy)] = float4(orig.rgb, outA);
    }
}

// ============================================================================
// 2. AdjustLineWidth Narrow + keep1px (exact 4-direction topology-preserving thinning)
//    passIdx == -1: init padded work buffer (r = alpha byte [0..255], g = locked 0/1)
//    passIdx == 0..3: directional thinning pass (0=E, 1=N, 2=W, 3=S)
//    passIdx == 4: composite final thinned alpha back to outTex
// ============================================================================
bool IsSkeletonPoint(float c, float n0, float n1, float n2, float n3,
                     float n4, float n5, float n6, float n7)
{
    bool b0 = (n0 >= c); // E
    bool b1 = (n1 >= c); // NE
    bool b2 = (n2 >= c); // N
    bool b3 = (n3 >= c); // NW
    bool b4 = (n4 >= c); // W
    bool b5 = (n5 >= c); // SW
    bool b6 = (n6 >= c); // S
    bool b7 = (n7 >= c); // SE

    bool top3   = b1 || b2 || b3;
    bool bot3   = b5 || b6 || b7;
    bool left3  = b3 || b4 || b5;
    bool right3 = b7 || b0 || b1;

    bool arcNE_SW = b1 || b2 || b3 || b4 || b5;
    bool arcNW_SE = b3 || b4 || b5 || b6 || b7;
    bool arcSW_NE = b5 || b6 || b7 || b0 || b1;
    bool arcSE_NW = b7 || b0 || b1 || b2 || b3;

    if (top3 && bot3 && !b0 && !b4) return true;
    if (left3 && right3 && !b2 && !b6) return true;
    if (arcNE_SW && b7 && !b6 && !b0) return true;
    if (arcNW_SE && b1 && !b0 && !b2) return true;
    if (arcSW_NE && b3 && !b2 && !b4) return true;
    if (arcSE_NW && b5 && !b4 && !b6) return true;

    int cnt = (b0 ? 1 : 0) + (b1 ? 1 : 0) + (b2 ? 1 : 0) + (b3 ? 1 : 0) +
              (b4 ? 1 : 0) + (b5 ? 1 : 0) + (b6 ? 1 : 0) + (b7 ? 1 : 0);
    return (cnt <= 1);
}

[numthreads(16, 16, 1)]
void CS_LineWidthThin(uint3 dtid : SV_DispatchThreadID)
{
    int wx = (int)dtid.x;
    int wy = (int)dtid.y;
    // i1 = pad, i2 = workW, i3 = workH, i4 = workOriginX, i5 = workOriginY
    if (passIdx == 4) {
        if (wx >= outW || wy >= outH) return;
        int cx = selL + wx;
        int cy = selT + wy;
        float4 orig = LoadSrcCanvas(cx, cy);
        if (!IsSelectedBinary(wx, wy) || alphaLocked != 0) {
            outTex[int2(wx, wy)] = orig;
            return;
        }
        float aByte = auxTex0.Load(int3(cx - i4, cy - i5, 0)).r;
        outTex[int2(wx, wy)] = float4(orig.rgb, saturate(aByte * (1.0 / 255.0)));
        return;
    }

    int workW = i2;
    int workH = i3;
    if (wx >= workW || wy >= workH) return;

    if (passIdx < 0) {
        int cx = i4 + wx;
        int cy = i5 + wy;
        // Official LineWidth.dll fills outside canvas with 255 in keep1px buffer
        float aByte = IsInCanvas(cx, cy) ? floor(LoadSrcCanvas(cx, cy).a * 255.0 + 0.5) : 255.0;
        outTex[int2(wx, wy)] = float4(aByte, 0.0, 0.0, 0.0);
        return;
    }

    float4 cur = auxTex0.Load(int3(wx, wy, 0));
    float c = cur.r;
    float locked = cur.g;

    if (wx <= 0 || wy <= 0 || wx >= workW - 1 || wy >= workH - 1 || c <= 0.0 || locked > 0.5) {
        outTex[int2(wx, wy)] = cur;
        return;
    }

    float nE  = auxTex0.Load(int3(wx + 1, wy,     0)).r;
    float nNE = auxTex0.Load(int3(wx + 1, wy - 1, 0)).r;
    float nN  = auxTex0.Load(int3(wx,     wy - 1, 0)).r;
    float nNW = auxTex0.Load(int3(wx - 1, wy - 1, 0)).r;
    float nW  = auxTex0.Load(int3(wx - 1, wy,     0)).r;
    float nSW = auxTex0.Load(int3(wx - 1, wy + 1, 0)).r;
    float nS  = auxTex0.Load(int3(wx,     wy + 1, 0)).r;
    float nSE = auxTex0.Load(int3(wx + 1, wy + 1, 0)).r;

    float nb = nE;
    if (passIdx == 1) nb = nN;
    else if (passIdx == 2) nb = nW;
    else if (passIdx == 3) nb = nS;

    if (nb < c) {
        if (IsSkeletonPoint(c, nE, nNE, nN, nNW, nW, nSW, nS, nSE)) {
            locked = 1.0;
        } else {
            c = nb;
        }
    }

    outTex[int2(wx, wy)] = float4(c, locked, 0.0, 0.0);
}

// ============================================================================
// 3. RemoveDust (Dust.dll: GPU 4-connected CCL + pointer jumping + atomic bbox + 4 modes)
//    mode (i0):
//      0 = Remove opaque specks (mask: a > 0 -> clear to 0,0,0,0)
//      1 = Remove specks on white bg (mask: r<255 || g<255 || b<255 || a<255 -> fill 255,255,255,255)
//      2 = Fill transparent gaps with surrounding color (mask: a < 255 -> surround color)
//      3 = Fill transparent gaps with drawColor (mask: a < 255 -> drawColorRGBA)
//    i1 = dustSize (1..50)
// ============================================================================
bool DustPredicate(float4 px, int dustMode)
{
    if (dustMode == 0) {
        return px.a > 0.0;
    } else if (dustMode == 1) {
        int r = (int)floor(px.r * 255.0 + 0.5);
        int g = (int)floor(px.g * 255.0 + 0.5);
        int b = (int)floor(px.b * 255.0 + 0.5);
        int a = (int)floor(px.a * 255.0 + 0.5);
        return (r < 255 || g < 255 || b < 255 || a < 255);
    } else {
        int a = (int)floor(px.a * 255.0 + 0.5);
        return (a < 255);
    }
}

[numthreads(16, 16, 1)]
void CS_DustMask(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    if (!DustPredicate(orig, i0)) {
        labelTexOut[int2(ox, oy)] = 0xFFFFFFFFu;
        return;
    }

    // Pixels outside selection OR touching the canvas/selection border get sentinel label 0
    // so any component touching border or outside selection is excluded (matching Dust.dll 0x23A0)!
    bool isBorder = (ox == 0 || oy == 0 || ox == outW - 1 || oy == outH - 1);
    bool outsideSel = !IsSelectedBinary(ox, oy);
    if (isBorder || outsideSel) {
        labelTexOut[int2(ox, oy)] = 0u;
        return;
    }

    uint lbl = (uint)(oy * outW + ox) + 1u;
    labelTexOut[int2(ox, oy)] = lbl;
}

uint JumpLabel(uint lbl)
{
    if (lbl == 0u || lbl == 0xFFFFFFFFu) return lbl;
    uint idx = lbl - 1u;
    uint w = (uint)outW;
    uint py = idx / w;
    uint px = idx - py * w;
    uint parent = labelTexIn.Load(int3((int)px, (int)py, 0));
    return (parent < lbl) ? parent : lbl;
}

[numthreads(16, 16, 1)]
void CS_DustCclStep(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    uint lbl = labelTexIn.Load(int3(ox, oy, 0));
    if (lbl == 0xFFFFFFFFu || lbl == 0u) {
        labelTexOut[int2(ox, oy)] = lbl;
        return;
    }

    uint m = lbl;
    if (ox > 0)        m = min(m, labelTexIn.Load(int3(ox - 1, oy, 0)));
    if (ox + 1 < outW) m = min(m, labelTexIn.Load(int3(ox + 1, oy, 0)));
    if (oy > 0)        m = min(m, labelTexIn.Load(int3(ox, oy - 1, 0)));
    if (oy + 1 < outH) m = min(m, labelTexIn.Load(int3(ox, oy + 1, 0)));

    // Two pointer-jumping hops per pass -> O(log D) convergence even for winding components!
    m = JumpLabel(m);
    m = JumpLabel(m);

    labelTexOut[int2(ox, oy)] = m;
}

[numthreads(16, 16, 1)]
void CS_DustBBoxAccum(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    uint lbl = labelTexIn.Load(int3(ox, oy, 0));
    if (lbl == 0u || lbl == 0xFFFFFFFFu) return;

    // Buffer cleared to 0; store (outW - ox, outH - oy, ox + 1, oy + 1) via InterlockedMax!
    uint invX = (uint)(outW - ox);
    uint invY = (uint)(outH - oy);
    uint maxX = (uint)(ox + 1);
    uint maxY = (uint)(oy + 1);

    uint dummy;
    InterlockedMax(bboxBufOut[lbl].x, invX, dummy);
    InterlockedMax(bboxBufOut[lbl].y, invY, dummy);
    InterlockedMax(bboxBufOut[lbl].z, maxX, dummy);
    InterlockedMax(bboxBufOut[lbl].w, maxY, dummy);
}

[numthreads(16, 16, 1)]
void CS_DustApply(uint3 dtid : SV_DispatchThreadID)
{
    int ox = (int)dtid.x;
    int oy = (int)dtid.y;
    if (ox >= outW || oy >= outH) return;

    int cx = selL + ox;
    int cy = selT + oy;
    float4 orig = LoadSrcCanvas(cx, cy);

    uint lbl = labelTexIn.Load(int3(ox, oy, 0));
    if (lbl == 0u || lbl == 0xFFFFFFFFu) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    uint4 bb = bboxBufIn[lbl];
    // minX = outW - bb.x, maxX_excl = bb.z => width = bb.z + bb.x - outW
    int bw = (int)bb.z + (int)bb.x - outW;
    int bh = (int)bb.w + (int)bb.y - outH;
    int maxSz = max(1, i1);

    if (bw <= 0 || bh <= 0 || bw > maxSz || bh > maxSz) {
        outTex[int2(ox, oy)] = orig;
        return;
    }

    float4 filt = orig;
    if (i0 == 0) {
        // Erase opaque speck
        filt = float4(0.0, 0.0, 0.0, 0.0);
    } else if (i0 == 1) {
        // Fill speck on white background with opaque white
        filt = float4(1.0, 1.0, 1.0, 1.0);
    } else if (i0 == 3) {
        // Fill transparent gap with drawColor (packed RGBA in u1)
        float r = (float)( u1        & 0xFFu) * (1.0 / 255.0);
        float g = (float)((u1 >>  8) & 0xFFu) * (1.0 / 255.0);
        float b = (float)((u1 >> 16) & 0xFFu) * (1.0 / 255.0);
        filt = float4(r, g, b, 1.0);
    } else {
        // Mode 2: Fill transparent gap with surrounding opaque color
        // Cast 8 rays outward from (ox, oy) to the hole boundary and inverse-distance average the boundary pixels
        static const int2 kDirs[8] = {
            int2( 1,  0), int2(-1,  0), int2( 0,  1), int2( 0, -1),
            int2( 1,  1), int2(-1,  1), int2( 1, -1), int2(-1, -1)
        };
        float3 sumRgb = float3(0.0, 0.0, 0.0);
        float sumW = 0.0;
        int maxSteps = min(maxSz + 2, 54);
        [unroll]
        for (int d = 0; d < 8; ++d) {
            float stepLen = (d < 4) ? 1.0 : 1.41421356;
            [loop]
            for (int step = 1; step <= maxSteps; ++step) {
                int sx = cx + kDirs[d].x * step;
                int sy = cy + kDirs[d].y * step;
                if (!IsInCanvas(sx, sy)) break;
                float4 s = LoadSrcCanvas(sx, sy);
                if (s.a >= 0.996) {
                    float w = 1.0 / ((float)step * stepLen);
                    sumRgb += s.rgb * w;
                    sumW += w;
                    break;
                }
            }
        }
        if (sumW > 0.0) {
            filt = float4(sumRgb / sumW, 1.0);
        } else {
            filt = float4(orig.rgb, 1.0);
        }
    }

    if (alphaLocked != 0) {
        filt.a = orig.a;
    }
    outTex[int2(ox, oy)] = filt;
}
