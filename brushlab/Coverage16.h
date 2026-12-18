#pragma once
#include "NarrowRowProgram.h"
#include <d3d11.h>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace BrushLabCoverage16 {
struct BadWord {};
class Field {
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> wideShader_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> genericShader_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> genericWideShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> view_;
    size_t capacity_=0;
    uint64_t inspectedUpload_=0;
    bool classified_=false,grayless_=false;

    static bool TransformSource(std::string& source) {
        auto replace=[&](std::string_view a,std::string_view b){
            const auto pos=source.find(a);
            if(pos==source.npos || source.find(a,pos+a.size())!=source.npos)return false;
            source.replace(pos,a.size(),b);return true;
        };
        return replace("RWStructuredBuffer<uint> output : register(u0);","RWBuffer<uint> output : register(u0);") &&
               replace("if(a){sum+=a;gray+=(value>>8)&255;++count;}","sum+=a;") &&
               replace("    uint mean=gray>=count ? gray/count : 0u;\n    output[index]=coverage ? (coverage|(mean<<16u)) : 0u;",
                       "    output[index]=coverage;");
    }
    static Microsoft::WRL::ComPtr<ID3D11ComputeShader> CompileWide(ID3D11Device* device,const std::string& source) {
        Microsoft::WRL::ComPtr<ID3DBlob> code,err;
        if(FAILED(D3DCompile(source.data(),source.size(),"WideCoverage16",nullptr,nullptr,
                             "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&err)))return {};
        Microsoft::WRL::ComPtr<ID3D11ComputeShader> s;
        if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&s)))return {};
        return s;
    }
public:
    void DisableGeneric() noexcept {genericShader_.Reset();genericWideShader_.Reset();}
    void Disable() noexcept {DisableGeneric();wideShader_.Reset();shader_.Reset();view_.Reset();buffer_.Reset();capacity_=0;}
    ID3D11ComputeShader* Program(bool fixedPaper=true,uint32_t width=128) const noexcept {
        if(fixedPaper) return width<=128 ? shader_.Get() : wideShader_.Get();
        return width<=128 ? genericShader_.Get() : genericWideShader_.Get();
    }
    ID3D11Buffer* Buffer() const noexcept {return buffer_.Get();}
    ID3D11UnorderedAccessView* View() const noexcept {return view_.Get();}
    static uint32_t Bytes(size_t n) noexcept {return uint32_t((n+1)/2)*4u;}

    void Prepare(ID3D11Device* device,std::string source) {
        UINT features=0;constexpr UINT required=D3D11_FORMAT_SUPPORT_BUFFER|D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW;
        if(FAILED(device->CheckFormatSupport(DXGI_FORMAT_R16_UINT,&features)) || (features&required)!=required)return;
        if(!TransformSource(source))return;
        shader_=BrushLabNarrowRows::CompileFolded(device,source);
        wideShader_=CompileWide(device,source);
    }
    void PrepareGeneric(ID3D11Device* device,std::string source) {
        if(!shader_)return;
        if(!TransformSource(source))return;
        genericShader_=BrushLabNarrowRows::CompileFolded(device,source);
        genericWideShader_=CompileWide(device,source);
    }
    bool Grayless(const std::vector<uint32_t>& tip,uint64_t actualUploads) noexcept {
        // The private resident slot changes only on a successful real upload. Rebinding byte-identical
        // immutable textures keeps this count unchanged. No content identity is inferred from a host pointer.
        if(!classified_ || inspectedUpload_!=actualUploads) {
            grayless_=std::none_of(tip.begin(),tip.end(),[](uint32_t v){return (v&255u) && (v>>8);});
            inspectedUpload_=actualUploads;classified_=true;
        }
        return grayless_;
    }
    bool Reserve(ID3D11Device* device,size_t n) {
        if(!shader_ || !n || n>65536)return false;
        if(n<=capacity_)return true;
        size_t next=2;while(next<n)next*=2;
        D3D11_BUFFER_DESC b{};b.ByteWidth=Bytes(next);b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R16_UINT;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        u.Buffer.NumElements=UINT(next);
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> view;
        if(FAILED(device->CreateBuffer(&b,nullptr,&buffer)) || FAILED(device->CreateUnorderedAccessView(buffer.Get(),&u,&view))) {
            Disable();auto status=device->GetDeviceRemovedReason();if(FAILED(status))throw status;return false;
        }
        buffer_=std::move(buffer);view_=std::move(view);capacity_=next;return true;
    }
};
}
