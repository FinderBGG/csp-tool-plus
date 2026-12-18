#pragma once
#include <d3d11.h>
#include "NarrowRowProgram.h"
#include "Coverage16.h"
#include "MixedGray24.h"
#include <cstdint>
#include <string_view>

namespace BrushLabSampled {

// One private GPU worker owns the program and the reusable 32-bit output buffer.
class Field {
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> wideShader;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> genericShader;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> genericWideShader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> view;
    size_t capacity=0;

    static bool TransformSource(std::string& source) {
        auto replace=[&](std::string_view previous,std::string_view next) {
            const auto pos=source.find(previous);
            if(pos==source.npos || source.find(previous,pos+previous.size())!=source.npos)return false;
            source.replace(pos,previous.size(),next);
            return true;
        };
        if(!replace("RWStructuredBuffer<uint2> output : register(u0);","RWStructuredBuffer<uint> output : register(u0);") ||
           !replace("Buffer<uint> incoming : register(t3);\n","") ||
           !replace("    uint2 previous=uint2(incoming[2u*index],incoming[2u*index+1u]);","") ||
           !replace("if(!coverage){output[index]=previous;return;}","if(!coverage){output[index]=0u;return;}"))return false;
        constexpr std::string_view tail="    uint prior=previous.x;";
        const auto at=source.find(tail);
        if(at==source.npos || source.find(tail,at+tail.size())!=source.npos)return false;
        source.resize(at);
        source+="    uint mean=gray>=count ? gray/count : 0u;\n"
                "    output[index]=coverage ? (coverage|(mean<<16u)) : 0u;\n}\n";
        return true;
    }
    static Microsoft::WRL::ComPtr<ID3D11ComputeShader> CompileWide(ID3D11Device* device,const std::string& source) {
        Microsoft::WRL::ComPtr<ID3DBlob> code,err;
        if(FAILED(D3DCompile(source.data(),source.size(),"WideSampledField",nullptr,nullptr,
                             "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err)))return {};
        Microsoft::WRL::ComPtr<ID3D11ComputeShader> s;
        if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&s)))return {};
        return s;
    }
public:
    BrushLabCoverage16::Field half;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> mixed24;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> genericMixed24;
    ID3D11ComputeShader* Program(bool fixedPaper=true,uint32_t width=128) const noexcept {
        if(fixedPaper) return width<=128 ? shader.Get() : wideShader.Get();
        return width<=128 ? genericShader.Get() : genericWideShader.Get();
    }
    ID3D11ComputeShader* Mixed24Program(bool fixedPaper=true) const noexcept {
        return fixedPaper ? mixed24.Get() : genericMixed24.Get();
    }
    ID3D11Buffer* Buffer() const noexcept {return buffer.Get();}
    ID3D11UnorderedAccessView* View() const noexcept {return view.Get();}
    void DisableGeneric() noexcept {half.DisableGeneric();genericMixed24.Reset();genericWideShader.Reset();genericShader.Reset();}
    void Disable() noexcept {DisableGeneric();half.Disable();mixed24.Reset();wideShader.Reset();shader.Reset();view.Reset();buffer.Reset();capacity=0;}

    void Prepare(ID3D11Device* device,std::string source) {
        if(!TransformSource(source))return;
        shader=BrushLabNarrowRows::CompileFolded(device,source);
        wideShader=CompileWide(device,source);
        if(shader)try{mixed24=BrushLabMixed24::Compile(device,source);}catch(const std::bad_alloc&){mixed24.Reset();}
        if(shader)try{half.Prepare(device,source);}catch(const std::bad_alloc&){half.Disable();}
    }
    void PrepareGeneric(ID3D11Device* device,std::string source) {
        if(!shader)return;
        if(!TransformSource(source))return;
        genericShader=BrushLabNarrowRows::CompileFolded(device,source);
        genericWideShader=CompileWide(device,source);
        if(genericShader)try{genericMixed24=BrushLabMixed24::Compile(device,source);}catch(const std::bad_alloc&){genericMixed24.Reset();}
        if(genericShader)try{half.PrepareGeneric(device,source);}catch(const std::bad_alloc&){half.DisableGeneric();}
    }

    bool Reserve(ID3D11Device* device,size_t count) {
        if(!shader || !count || count>65536)return false;
        if(count<=capacity)return true;
        size_t next=1;
        while(next<count)next*=2;
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=static_cast<UINT>(next*sizeof(uint32_t));
        d.Usage=D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride=sizeof(uint32_t);
        Microsoft::WRL::ComPtr<ID3D11Buffer> b;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> u;
        if(FAILED(device->CreateBuffer(&d,nullptr,&b)) || FAILED(device->CreateUnorderedAccessView(b.Get(),nullptr,&u))) {
            Disable();
            const auto removed=device->GetDeviceRemovedReason();
            if(FAILED(removed))throw removed;
            return false;
        }
        buffer=std::move(b);view=std::move(u);capacity=next;
        return true;
    }
};
}
