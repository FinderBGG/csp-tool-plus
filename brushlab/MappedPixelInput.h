#pragma once
#include "FixedPaperCoordinates.h"
#include "OwnedBridgeAbi.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace BrushLabSharedDevice {
// The input belongs to this private device. Its two words per pixel have the
// same layout as the immutable CPU command and the normal GPU output.
class MappedPixelInput {
    using Pixel=BrushGpuCompute::Pixel;
    template<class T> using ComPtr=Microsoft::WRL::ComPtr<T>;
    static constexpr size_t Capacity=65536;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11ComputeShader> genericShader;

public:
    static std::string BuildSource(std::string s) {
        const auto replace=[&](const std::string& from,const std::string& to) {
            const auto p=s.find(from);
            if(p==s.npos || s.find(from,p+from.size())!=s.npos)
                throw std::logic_error("Unexpected brush GPU input");
            s.replace(p,from.size(),to);
        };
        replace("uint mixColor(","Buffer<uint> incoming : register(t3);\nuint mixColor(");
        replace("    uint index=row.geometry.x+pos.x;\n    uint2 previous=output[index];uint prior=previous.x;",
                "    uint prior=previous.x;");
        replace("    if(pos.x>=row.geometry.y)return;","    if(pos.x>=row.geometry.y)return;\n"
                "    uint index=row.geometry.x+pos.x;\n"
                "    uint2 previous=uint2(incoming[2u*index],incoming[2u*index+1u]);");
        // With separate input and output, even unchanged pixels need a write.
        replace("if(!coverage)return;","if(!coverage){output[index]=previous;return;}");
        // Resolve source color only after coverage and final opacity can produce ink.
        replace("    gray=count?gray/count:0;\n"
                "    uint color=mixColor(colors.x,colors.y,(gray*257+1)>>1);","");
        replace("if(!alpha)return;",R"HLSL(if(!alpha){output[index]=previous;return;}
    uint color=colors.x & 0x00ffffffu;
    // Positive coverage implies at least one contributing tap. Below count,
    // integer division yields zero and the source color is exactly colors.x.
    [branch] if (gray>=count) {
        uint mean=gray/count;
        color=mixColor(colors.x,colors.y,(mean*257+1)>>1);
    }
)HLSL");
        replace("if(alpha<=prior)return;","if(alpha<=prior){output[index]=previous;return;}");
        return s;
    }
    static std::string Source() {
        return BuildSource(std::string(BrushLabFixedPaper::source.data(),BrushLabFixedPaper::source.size()-1));
    }
    static std::string GenericSource() {
        return BuildSource(std::string(BrushGpuCompute::shaderText,sizeof(BrushGpuCompute::shaderText)-1));
    }
    bool Prepare(ID3D11Device* d) {
        static_assert(sizeof(Pixel)==8 && offsetof(Pixel,alpha)==0 && offsetof(Pixel,rgb)==4);
        std::string source;
        try {source=Source();} catch(const std::logic_error&) {return false;}
        ComPtr<ID3DBlob> code;
        if(FAILED(D3DCompile(source.data(),source.size(),"BrushMappedInput",nullptr,nullptr,
                    "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr)))return false;
        ComPtr<ID3D11ComputeShader> program;
        ComPtr<ID3D11Buffer> input;
        ComPtr<ID3D11ShaderResourceView> inputView;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=UINT(Capacity*sizeof(Pixel));
        desc.Usage=D3D11_USAGE_DYNAMIC;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32_UINT;
        srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        srv.Buffer.NumElements=UINT(Capacity*2);
        if(FAILED(d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&program)) ||
           FAILED(d->CreateBuffer(&desc,nullptr,&input)) ||
           FAILED(d->CreateShaderResourceView(input.Get(),&srv,&inputView)))return false;
        ComPtr<ID3D11ComputeShader> genProgram;
        try {
            std::string gsrc=GenericSource();
            ComPtr<ID3DBlob> gcode;
            if(SUCCEEDED(D3DCompile(gsrc.data(),gsrc.size(),"BrushMappedInputGeneric",nullptr,nullptr,
                        "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&gcode,nullptr))) {
                (void)d->CreateComputeShader(gcode->GetBufferPointer(),gcode->GetBufferSize(),nullptr,&genProgram);
            }
        } catch(...) { genProgram.Reset(); }
        shader=std::move(program);genericShader=std::move(genProgram);buffer=std::move(input);view=std::move(inputView);
        return true;
    }
    void DisableGeneric() noexcept {genericShader.Reset();}
    void Disable() noexcept {genericShader.Reset();shader.Reset();view.Reset();buffer.Reset();}
    ID3D11ComputeShader* Program(bool fixedPaper=true) const noexcept {return fixedPaper ? shader.Get() : genericShader.Get();}
    ID3D11ShaderResourceView* Upload(ID3D11Device* d,ID3D11DeviceContext* ctx,const std::vector<Pixel>& pixels) {
        if(!shader || pixels.empty() || pixels.size()>Capacity)return nullptr;
        D3D11_MAPPED_SUBRESOURCE map{};
        const HRESULT status=ctx->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&map);
        if(SUCCEEDED(status)) {
            if(map.pData)std::memcpy(map.pData,pixels.data(),pixels.size()*sizeof(Pixel));
            ctx->Unmap(buffer.Get(),0);
            if(map.pData)return view.Get();
        }
        // A local resource failure falls back on this batch. A removed device
        // follows the existing worker-failure path, including its publication guard.
        Disable();
        const HRESULT removed=d->GetDeviceRemovedReason();
        if(FAILED(removed))throw removed;
        return nullptr;
    }
};
}
