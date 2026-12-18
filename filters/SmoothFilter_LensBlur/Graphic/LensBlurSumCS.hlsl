cbuffer LensSumUniform : register(b0)
{
    int inputW;
    int inputH;
    int stepX;
    int stepY;
};

Texture2D<float4>   srcTex : register(t0);
RWTexture2D<float4> dstTex : register(u0);

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const int x = int(DTid.x);
    const int y = int(DTid.y);
    if (x >= inputW || y >= inputH)
        return;

    float4 s = srcTex.Load(int3(x, y, 0));
    s += srcTex.Load(int3(x + stepX,     y + stepY,     0));
    s += srcTex.Load(int3(x + stepX * 2, y + stepY * 2, 0));
    s += srcTex.Load(int3(x + stepX * 3, y + stepY * 3, 0));
    dstTex[int2(x, y)] = s;
}
