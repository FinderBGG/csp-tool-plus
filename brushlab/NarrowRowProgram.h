#pragma once
#include <d3dcompiler.h>
#include <string>
#include <wrl/client.h>

namespace BrushLabNarrowRows {
using Microsoft::WRL::ComPtr;
inline ComPtr<ID3D11ComputeShader> CompileFolded(ID3D11Device* device,const std::string& source) {
    const std::string entry="[numthreads(64,1,1)]\nvoid main(uint3 pos:SV_DispatchThreadID) {\n";
    const std::string guard="    if(pos.x>=row.geometry.y)return;";
    const size_t begin=source.find(entry);
    const size_t body=source.find(guard);
    if(begin==source.npos || body==source.npos || body<=begin+entry.size() ||
       source.find(entry,begin+1)!=source.npos || source.find(guard,body+1)!=source.npos)
        return {};
    std::string candidate=source.substr(0,begin)+"GpuRow readRow(uint3 pos) {\n";
    candidate+=source.substr(begin+entry.size(),body-begin-entry.size());
    candidate+="    return row;\n}\nvoid shadePixel(GpuRow row, uint3 pos) {\n";
    candidate+=source.substr(body);
    candidate+=R"HLSL(
[numthreads(64,1,1)]
void main(uint3 pos:SV_DispatchThreadID) {
    GpuRow row=readRow(pos);
    shadePixel(row,pos);
    pos.x+=64u;
    shadePixel(row,pos);
}
)HLSL";
    ComPtr<ID3DBlob> code,error;
    HRESULT hr=D3DCompile(candidate.data(),candidate.size(),"FoldedBrushRows",nullptr,nullptr,
                          "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(hr))return {};
    ComPtr<ID3D11ComputeShader> shader;
    hr=device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader);
    if(FAILED(hr))return {};
    return shader;
}
}
