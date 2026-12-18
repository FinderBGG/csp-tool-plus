#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>
#include <stdexcept>
#include "BrushGpuShader.h"

namespace BrushGpuCompute {
using Microsoft::WRL::ComPtr;
#ifndef BRUSHLAB_BRUSH_GPU_COMPUTE_TYPES_DEFINED
#define BRUSHLAB_BRUSH_GPU_COMPUTE_TYPES_DEFINED
struct Pixel {uint32_t alpha,rgb;};
struct Row {
    uint32_t geometry[4]; // packed output offset, count, tip width, tip height
    uint32_t flags[4];    // independent x/y clamp flags
    int32_t origin[4],step[4];
    uint32_t ink[4],colors[4];
    int32_t paper[4];uint32_t affine[4];
    int32_t location[4]; // native destination x/y, not packed-buffer position
};
static_assert(sizeof(Row)==144);
struct Job {
    std::vector<uint32_t> tip,paper;
    std::vector<Row> rows;
    std::vector<Pixel> before,after;
};
#endif
inline void Check(HRESULT hr){if(FAILED(hr))throw hr;}
class Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> shader;
    template<class T> void Input(const std::vector<T>& values,ComPtr<ID3D11Buffer>& buffer,
                                ComPtr<ID3D11ShaderResourceView>& view) {
        if(values.empty()||values.size()>64*1024*1024/sizeof(T))throw E_INVALIDARG;
        D3D11_BUFFER_DESC d{};d.ByteWidth=UINT(values.size()*sizeof(T));d.Usage=D3D11_USAGE_IMMUTABLE;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=sizeof(T);
        D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=values.data();
        Check(device->CreateBuffer(&d,&initial,&buffer));Check(device->CreateShaderResourceView(buffer.Get(),nullptr,&view));
    }
public:
    // Only the background comparison thread owns this independent context.
    // No CSP renderer/D3D objects or UI callbacks are used here.
    explicit Device(unsigned negative=0){
        D3D_FEATURE_LEVEL level{};
        Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
                               D3D11_SDK_VERSION,&device,&level,&context));
        if(level<D3D_FEATURE_LEVEL_11_0)throw E_NOINTERFACE;
        ComPtr<ID3DBlob> code,error;
        const D3D_SHADER_MACRO wrongAlpha[]={{"CSPPLUS_TEST_ALPHA_DIVISOR","1019"},{nullptr,nullptr}};
        const D3D_SHADER_MACRO wrongAffine[]={{"CSPPLUS_TEST_TRUNCATE_AFFINE","1"},{nullptr,nullptr}};
        Check(D3DCompile(shaderText,sizeof(shaderText)-1,"BrushGpuShadow",negative==1?wrongAlpha:negative==2?wrongAffine:nullptr,
                         nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error));
        Check(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
    }
    std::vector<Pixel> Run(const Job& job){
        if(job.rows.empty()||job.rows.size()>4096||job.before.empty()||job.before.size()>1024*1024)throw E_INVALIDARG;
        uint32_t width=0,offset=0;
        for(const auto& row:job.rows){
            if(row.geometry[0]!=offset||!row.geometry[1]||row.geometry[1]>4096||
               uint64_t(offset)+row.geometry[1]>job.before.size()||!row.geometry[2]||!row.geometry[3]||
               uint64_t(row.geometry[2])*row.geometry[3]!=job.tip.size()||
               row.ink[0]>32768||row.ink[1]>32768||row.paper[0]<=0||row.paper[1]<=0||
               uint64_t(row.paper[0])*row.paper[1]!=job.paper.size())throw E_INVALIDARG;
            width=(std::max)(width,row.geometry[1]);offset+=row.geometry[1];
        }
        if(offset!=job.before.size())throw E_INVALIDARG;
        // All resources belong to this call, including failure paths.
        context->ClearState();
        struct Clear {ID3D11DeviceContext* context;~Clear(){context->ClearState();}} clear{context.Get()};
        ComPtr<ID3D11Buffer> tip,paper,rows,out,readback;
        ComPtr<ID3D11ShaderResourceView> tv,pv,rv;ComPtr<ID3D11UnorderedAccessView> ov;
        Input(job.tip,tip,tv);Input(job.paper,paper,pv);Input(job.rows,rows,rv);
        D3D11_BUFFER_DESC d{};d.ByteWidth=UINT(job.before.size()*sizeof(Pixel));d.Usage=D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_UNORDERED_ACCESS;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=sizeof(Pixel);
        D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=job.before.data();Check(device->CreateBuffer(&d,&initial,&out));
        Check(device->CreateUnorderedAccessView(out.Get(),nullptr,&ov));
        d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.StructureByteStride=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Check(device->CreateBuffer(&d,nullptr,&readback));
        context->CSSetShader(shader.Get(),nullptr,0);
        ID3D11ShaderResourceView* inputs[]={tv.Get(),pv.Get(),rv.Get()};context->CSSetShaderResources(0,3,inputs);
        context->CSSetUnorderedAccessViews(0,1,ov.GetAddressOf(),nullptr);
        context->Dispatch((width+63)/64,UINT(job.rows.size()),1);
        context->ClearState();context->CopyResource(readback.Get(),out.Get());context->Flush();
        D3D11_MAPPED_SUBRESOURCE mapped{};const ULONGLONG start=GetTickCount64();
        // Never block the owner UI thread on Map or on GPU completion.
        for(;;){
            const HRESULT hr=context->Map(readback.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING){if(GetTickCount64()-start>2000)throw HRESULT_FROM_WIN32(WAIT_TIMEOUT);Sleep(1);continue;}
            Check(hr);break;
        }
        struct Unmap {ID3D11DeviceContext* context;ID3D11Buffer* buffer;~Unmap(){context->Unmap(buffer,0);}} unmap{context.Get(),readback.Get()};
        std::vector<Pixel> result(job.before.size());std::memcpy(result.data(),mapped.pData,result.size()*sizeof(Pixel));
        Check(device->GetDeviceRemovedReason());return result;
    }
};
}
