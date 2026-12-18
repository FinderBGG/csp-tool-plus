cbuffer LensPrepUniform : register(b0)
{
    int   inputW;
    int   inputH;
    float gamma;
    float scaleK;
};

Texture2D<float4>   origTex : register(t0);
RWTexture2D<float4> outL0   : register(u0);

float SafePow(float c, float k, float g)
{
    return (c > 0.0f) ? pow(abs(c * k), g) : 0.0f;
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    const int x = int(DTid.x);
    const int y = int(DTid.y);
    if (x >= inputW || y >= inputH)
        return;

    const float4 src = origTex.Load(int3(x, y, 0));
    const float a = src.a;
    if (a <= 0.0f)
    {
        outL0[int2(x, y)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float3 powered = float3(
        SafePow(src.r, scaleK, gamma),
        SafePow(src.g, scaleK, gamma),
        SafePow(src.b, scaleK, gamma));
    outL0[int2(x, y)] = float4(powered * a, a);
}
