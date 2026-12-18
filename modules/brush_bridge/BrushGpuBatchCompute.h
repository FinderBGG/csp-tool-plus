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
#include "BrushGpuCompute.h"
#include <immintrin.h>

namespace BrushGpuReuse {
using Microsoft::WRL::ComPtr;
using Pixel=BrushGpuCompute::Pixel;
using Row=BrushGpuCompute::Row;
using Job=BrushGpuCompute::Job;
using BrushGpuCompute::shaderText;
inline void Check(HRESULT hr){if(FAILED(hr))throw hr;}
class Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> shader;
    struct InputSlot {ComPtr<ID3D11Buffer> buffer;ComPtr<ID3D11ShaderResourceView> view;size_t capacity=0;};
    InputSlot tip,paper,rows;
    ComPtr<ID3D11Buffer> output,readback;
    ComPtr<ID3D11UnorderedAccessView> outputView;
    size_t outputCapacity=0;
    std::vector<uint32_t> lastTip,lastPaper;
    LARGE_INTEGER frequency{};
    unsigned waitMode=0;
    static size_t Capacity(size_t count){size_t n=1;while(n<count)n*=2;return n;}
    static D3D11_BOX Box(size_t bytes){return {0,0,0,UINT(bytes),1,1};}
    template<class T> void Input(const std::vector<T>& values,InputSlot& slot) {
        if(values.empty()||values.size()>64*1024*1024/sizeof(T))throw E_INVALIDARG;
        if(slot.capacity<values.size()){
            const size_t capacity=Capacity(values.size());
            if(capacity>64*1024*1024/sizeof(T))throw E_INVALIDARG;
            D3D11_BUFFER_DESC d{};d.ByteWidth=UINT(capacity*sizeof(T));d.Usage=D3D11_USAGE_DEFAULT;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=sizeof(T);
            ComPtr<ID3D11Buffer> buffer;ComPtr<ID3D11ShaderResourceView> view;
            Check(device->CreateBuffer(&d,nullptr,&buffer));Check(device->CreateShaderResourceView(buffer.Get(),nullptr,&view));
            slot.buffer=std::move(buffer);slot.view=std::move(view);slot.capacity=capacity;++allocations;
        }
        const auto box=Box(values.size()*sizeof(T));
        context->UpdateSubresource(slot.buffer.Get(),0,&box,values.data(),0,0);++uploads;
    }
    void Source(const std::vector<uint32_t>& values,InputSlot& slot,std::vector<uint32_t>& prior){
        // Exact owned byte equality, never native pointer/handle equality.
        // No CSP image or tile memory is retained here.
        if(values==prior&&slot.capacity>=values.size()&&!values.empty()){++sourceReuses;return;}
        Input(values,slot);prior=values;
    }
    void Output(size_t count){
        if(count<=outputCapacity)return;
        const size_t capacity=Capacity(count);
        D3D11_BUFFER_DESC d{};d.ByteWidth=UINT(capacity*sizeof(Pixel));d.Usage=D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_UNORDERED_ACCESS;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=sizeof(Pixel);
        ComPtr<ID3D11Buffer> out,read;ComPtr<ID3D11UnorderedAccessView> view;
        Check(device->CreateBuffer(&d,nullptr,&out));Check(device->CreateUnorderedAccessView(out.Get(),nullptr,&view));
        d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.StructureByteStride=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Check(device->CreateBuffer(&d,nullptr,&read));
        output=std::move(out);readback=std::move(read);outputView=std::move(view);outputCapacity=capacity;++allocations;
    }
public:
    uint64_t allocations=0,uploads=0,sourceReuses=0;
    // Only the background comparison thread owns this independent context.
    // No CSP renderer/D3D objects or UI callbacks are used here.
    explicit Device(unsigned negative=0,unsigned workerWaitMode=0):waitMode(workerWaitMode){
        if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0)throw E_FAIL;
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
        // Bounded reusable resources, owned by this one non-native worker.
        context->ClearState();
        struct Clear {ID3D11DeviceContext* context;~Clear(){context->ClearState();}} clear{context.Get()};
        Source(job.tip,tip,lastTip);Source(job.paper,paper,lastPaper);Input(job.rows,rows);Output(job.before.size());
        const auto box=Box(job.before.size()*sizeof(Pixel));
        context->UpdateSubresource(output.Get(),0,&box,job.before.data(),0,0);++uploads;
        context->CSSetShader(shader.Get(),nullptr,0);
        ID3D11ShaderResourceView* inputs[]={tip.view.Get(),paper.view.Get(),rows.view.Get()};context->CSSetShaderResources(0,3,inputs);
        context->CSSetUnorderedAccessViews(0,1,outputView.GetAddressOf(),nullptr);
        context->Dispatch((width+63)/64,UINT(job.rows.size()),1);
        context->ClearState();context->CopySubresourceRegion(readback.Get(),0,0,0,0,output.Get(),0,&box);context->Flush();
        D3D11_MAPPED_SUBRESOURCE mapped{};LARGE_INTEGER start{};QueryPerformanceCounter(&start);
        // Never block the owner UI thread on Map or on GPU completion.
        for(;;){
            const HRESULT hr=context->Map(readback.Get(),0,D3D11_MAP_READ,waitMode==1?0:D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING){
                LARGE_INTEGER now{};QueryPerformanceCounter(&now);const auto ticks=now.QuadPart-start.QuadPart;
                if(ticks>2*frequency.QuadPart)throw HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                if(waitMode==2||ticks<frequency.QuadPart/4000)_mm_pause();else SwitchToThread();continue;
            }
            Check(hr);break;
        }
        struct Unmap {ID3D11DeviceContext* context;ID3D11Buffer* buffer;~Unmap(){context->Unmap(buffer,0);}} unmap{context.Get(),readback.Get()};
        std::vector<Pixel> result(job.before.size());std::memcpy(result.data(),mapped.pData,result.size()*sizeof(Pixel));
        Check(device->GetDeviceRemovedReason());return result;
    }
};
}
