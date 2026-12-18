#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>
#include <stdexcept>
#include "region_tail_legacy/BrushGpuShader.h"
#include "SharedGpuRequest.h"
#include "ResidentTexture.h"
#include "GpuCapacityPreparation.h"
#include "FixedPaperCoordinates.h"
#include "ZeroBeforeShader.h"
#include "ZeroInput.h"
#include "MappedPixelInput.h"
#include "MappedRowInput.h"
#include "SampleComposite.h"
#include <immintrin.h>
#include <cstddef>
#include <type_traits>

namespace BrushLabSharedDevice {
using Microsoft::WRL::ComPtr;
using Pixel=BrushGpuCompute::Pixel;
using Row=BrushGpuCompute::Row;
using Job=BrushGpuCompute::Job;
using BrushGpuCompute::shaderText;
inline void Check(HRESULT hr){if(FAILED(hr))throw hr;}
// The structured buffer contains the two 32-bit Pixel fields in this order.
inline std::vector<Pixel> CopyMappedPixels(const void* mapped, size_t count) {
    static_assert(std::is_trivially_copyable_v<Pixel> && std::is_standard_layout_v<Pixel> &&
                  sizeof(Pixel)==8 && offsetof(Pixel,alpha)==0 && offsetof(Pixel,rgb)==4);
    if (!count) return {};
    if (reinterpret_cast<std::uintptr_t>(mapped) % alignof(Pixel) == 0) {
        const auto* first=static_cast<const Pixel*>(mapped);
        return std::vector<Pixel>(first,first+count);
    }
    // Preserve byte-copy behavior on storage with less than natural Pixel alignment.
    std::vector<Pixel> result(count);
    std::memcpy(result.data(),mapped,count*sizeof(Pixel));
    return result;
}

class Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11ComputeShader> fixedPaperShader;
    ComPtr<ID3D11ComputeShader> zeroInputShader;
    ComPtr<ID3D11ComputeShader> genericZeroInputShader;
    bool triedZeroInput=false;
    MappedPixelInput mappedPixels;
    BrushLabRowUpload::MappedRowInput mappedRows;
    bool triedMappedPixels=false,sampledReady=false;
    bool triedCompactRows=false,compactRows=false;
    bool coverage16Ready=false,triedCoverage16=false;
    bool mixed24Ready=false,triedMixed24=false;
    bool triedGenericFastPaths=false;
    void DisableMixed24() noexcept {mixed24Ready=false;mappedRows.field.mixed24.Reset();mappedRows.field.genericMixed24.Reset();}
    void DisableCoverage16() noexcept {coverage16Ready=false;mappedRows.field.half.Disable();}
    void DisableSampled() noexcept {sampledReady=false;mappedRows.field.Disable();}
    bool mayPrepareFixedPaper=true;
    struct InputSlot {ComPtr<ID3D11Buffer> buffer;ComPtr<ID3D11ShaderResourceView> view;size_t capacity=0;};
    std::array<InputSlot,BrushLabSharedGpu::ResidentTipCache::Capacity> tipSlots;
    InputSlot paper,rows;
    ComPtr<ID3D11Buffer> output,readback;
    ComPtr<ID3D11UnorderedAccessView> outputView;
    size_t outputCapacity=0;
    BrushLabSharedGpu::ResidentTipCache tipCache;
    BrushLabSharedGpu::ResidentTexture lastPaper{BrushLabSharedGpu::TexturePlane::Paper};
    LARGE_INTEGER frequency{};
    unsigned waitMode=0;
    BrushLabSharedGpu::ReadbackSubmission readbackSubmission;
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
    void Source(const std::shared_ptr<const BrushLabOwned::Resources>& resources,
                InputSlot& slot, BrushLabSharedGpu::ResidentTexture& resident) {
        const bool reused = resident.Bind(resources, slot.capacity,
            [&](const std::vector<uint32_t>& values) { Input(values,slot); });
        if (reused) ++sourceReuses;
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
    uint64_t allocations=0,uploads=0,sourceReuses=0,fixedPaperDispatches=0;
    bool lastFixedPaper=false;
    BrushLabSharedGpu::ReadbackPath lastReadback=BrushLabSharedGpu::ReadbackPath::Unreported;
    BrushLabSharedGpu::PixelTransfer lastTransfer{};
    bool Coverage16Enabled(bool fixedPaper=true,uint32_t width=128) const noexcept {
        return sampledReady && coverage16Ready && mappedRows.field.half.Program(fixedPaper,width)!=nullptr;
    }
    void DisableFieldFormats(uint32_t mask) noexcept {
        if (mask & 1u) DisableCoverage16();
        if (mask & 2u) DisableMixed24();
    }
    void AllowDeferredReadback(bool allowed) noexcept { readbackSubmission.Enable(allowed); }
    const BrushLabSharedGpu::TextureStats& TipStats() const noexcept { return tipCache.Stats(); }
    const BrushLabSharedGpu::TextureStats& PaperStats() const noexcept { return lastPaper.Stats(); }
    // Only the background comparison thread owns this independent context.
    // No CSP renderer/D3D objects or UI callbacks are used here.
    explicit Device(unsigned negative=0,unsigned workerWaitMode=0):waitMode(workerWaitMode){
        mayPrepareFixedPaper=(negative==0);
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
    BrushLabOwnerField::Result ReadOwnerField(const BrushLabOwnerField::Input& geometry,
                                              BrushLabSharedGpu::GpuBatchStages* phases=nullptr) {
        if (!geometry || !geometry->Eligible()) return {};
        return ComputeBatch(BrushLabOwnerField::View(geometry),phases);
    }
    template<class BatchInput> std::vector<Pixel> Run(const BatchInput& job,BrushLabSharedGpu::GpuBatchStages* phases=nullptr,bool allowSampled=true){
        try {
            try {return ComputeBatch(job,phases,allowSampled);}
            catch(const BrushLabCoverage16::BadWord&) {DisableCoverage16();}
            catch(const BrushLabMixed24::BadWord&) {DisableMixed24();}
            // The failed compact field has been unmapped; retry the immutable input through the wide field.
            Check(device->GetDeviceRemovedReason());
            auto result=ComputeBatch(job,phases,allowSampled);
            if(lastTransfer.sampledField)lastTransfer.fieldFormat=BrushLabSharedGpu::FieldFormat::Recovered32;
            return result;
        } catch(const BrushLabSampled::InvalidSampleWord&) {
            // ComputeBatch has already unmapped its result. Retry the immutable private input once.
            DisableSampled();
            Check(device->GetDeviceRemovedReason());
            return ComputeBatch(job,phases,allowSampled);
        }
    }
private:
    template<class BatchInput>
    BrushLabOwned::GpuRowPlan PlanRows(const BatchInput& job) const {
        if constexpr (std::is_same_v<BatchInput,BrushLabSharedGpu::CommandView>) {
            if (job.rowPlan.maxWidth) return job.rowPlan;
        }
        if(job.rows.empty()||job.rows.size()>4096||job.before.empty()||job.before.size()>1024*1024)throw E_INVALIDARG;
        uint32_t offset=0;
        BrushLabOwned::GpuRowPlan plan;
        plan.fixedPaper=(fixedPaperShader.Get()!=nullptr);
        for(const auto& row:job.rows){
            if(row.geometry[0]!=offset||!row.geometry[1]||row.geometry[1]>4096||
               uint64_t(offset)+row.geometry[1]>job.before.size()||!row.geometry[2]||!row.geometry[3]||
               uint64_t(row.geometry[2])*row.geometry[3]!=job.tip.size()||
               row.ink[0]>32768||row.ink[1]>32768||row.paper[0]<=0||row.paper[1]<=0||
               uint64_t(row.paper[0])*row.paper[1]!=job.paper.size()||
               (row.colors[0]&0xff000000u)||(row.colors[1]&0xff000000u))throw E_INVALIDARG;
            plan.Include(row);
            offset+=row.geometry[1];
        }
        if(offset!=job.before.size())throw E_INVALIDARG;
        return plan;
    }
    static ID3D11ShaderResourceView* UploadBefore(const BrushLabOwnerField::View&) noexcept {return nullptr;}
    template<class BatchInput> ID3D11ShaderResourceView* UploadBefore(const BatchInput& job) {
        return mappedPixels.Upload(device.Get(),context.Get(),job.before);
    }
    static std::vector<Pixel> ReadComposite(const void* data,const std::vector<Row>& rows,
        const std::vector<Pixel>& before,BrushLabSharedGpu::SampleGroupCounts* groups,bool shared,
        bool half,bool packed,bool sampled) {
        if (half) {
            try {return BrushLabSampled::VectorComposite<uint16_t>(data,rows,before,groups,shared);}
            catch(const BrushLabSampled::InvalidSampleWord&) {throw BrushLabCoverage16::BadWord{};}
        }
        if (packed) {
            try {return BrushLabSampled::VectorComposite<BrushLabMixed24::Word>(data,rows,before,groups,shared);}
            catch(const BrushLabSampled::InvalidSampleWord&) {throw BrushLabMixed24::BadWord{};}
        }
        return sampled ? BrushLabSampled::VectorComposite(data,rows,before,groups,shared) :
                         CopyMappedPixels(data,before.size());
    }
    static BrushLabOwned::GpuRowPlan PlanRows(const BrushLabOwnerField::View& field) {
        return field.geometry->Plan();
    }
    static size_t PixelCount(const BrushLabOwnerField::View& field) { return field.geometry->Pixels(); }
    template<class BatchInput> static size_t PixelCount(const BatchInput& job) { return job.before.size(); }

    template<class BatchInput>
    auto ComputeBatch(const BatchInput& job,BrushLabSharedGpu::GpuBatchStages* phases,bool allowSampled=true)
        -> std::conditional_t<std::is_same_v<BatchInput,BrushLabOwnerField::View>,
                              BrushLabOwnerField::Result,std::vector<Pixel>> {
        constexpr bool fieldOnly=std::is_same_v<BatchInput,BrushLabOwnerField::View>;
        lastFixedPaper=false;
        const size_t count=PixelCount(job);
        using Stages=BrushLabSharedGpu::GpuBatchStages;
        const auto plan=PlanRows(job);
        const bool fixedPaper=fixedPaperShader.Get()!=nullptr && plan.fixedPaper;
        const auto width=plan.maxWidth;
        // Bounded reusable resources, owned by this one non-native worker.
        const auto tipBinding=tipCache.Bind(job.resources,
            [&](size_t s) noexcept { return tipSlots[s].capacity; },
            [&](size_t s, const std::vector<uint32_t>& values) { Input(values, tipSlots[s]); });
        if (tipBinding.reused) ++sourceReuses;
        Source(job.resources,paper,lastPaper);
        const bool mayMapRows=mappedPixels.Program(fixedPaper)!=nullptr &&
                              mappedRows.Program(fixedPaper)!=nullptr &&
                              mappedRows.CanUpload(job.rows.size());
        if constexpr (fieldOnly) {
            if (!sampledReady || !mayMapRows || !mappedRows.field.Program(fixedPaper,width)) return {};
        } else if(!mayMapRows)Input(job.rows,rows);
        Output(count);
        const auto box=Box(count*sizeof(Pixel));
        auto* activeZeroShader=fixedPaper ? zeroInputShader.Get() : genericZeroInputShader.Get();
        bool zeroInput=false;
        if constexpr (!fieldOnly)
            zeroInput=activeZeroShader!=nullptr && BrushLabZeroInput::EntirelyZero(job.before);
        const bool planned=(fieldOnly || allowSampled) && sampledReady && mayMapRows && plan.fullNormal && !zeroInput &&
            mappedRows.field.Program(fixedPaper,width)!=nullptr && mappedRows.field.Reserve(device.Get(),count);
        auto& coverage16=mappedRows.field.half;
        const bool available16=Coverage16Enabled(fixedPaper,width);
        const bool available24=mixed24Ready && width<=128 && mappedRows.field.Mixed24Program(fixedPaper)!=nullptr;
        const bool mixedGray=planned && (available16 || available24) && !tipBinding.grayless;
        if constexpr (fieldOnly) { if (!planned) return {}; }
        auto* mappedInput=(mappedPixels.Program(fixedPaper)!=nullptr) && !zeroInput && !planned ? UploadBefore(job) : nullptr;
        ID3D11ShaderResourceView* rowTable=nullptr;
        uint32_t rowUploadBytes=0;
        if(mayMapRows) {
            if(planned || mappedInput)rowTable=mappedRows.Upload(device.Get(),context.Get(),job.rows,
                mixedGray && available24 ? uint32_t(count) : 0,compactRows,rowUploadBytes,plan.layout);
            if(rowTable)++uploads;
            else {
                if constexpr (fieldOnly) return {};
                else {
                    if(planned)mappedInput=UploadBefore(job);
                    Input(job.rows,rows);
                }

            }
        }
        const bool sampled=planned && rowTable;
        const bool half=sampled && available16 && !mixedGray && coverage16.Reserve(device.Get(),count);
        const bool packed=sampled && available24 && mixedGray;
        uint32_t inputBytes=0;
        if(mappedInput) {++uploads;inputBytes=box.right;}
        if constexpr (!fieldOnly) {
            if(!zeroInput && !mappedInput && !sampled) {
                context->UpdateSubresource(output.Get(),0,&box,job.before.data(),0,0);
                ++uploads;inputBytes=box.right;
            }
        }
        auto* narrow=rowTable ? mappedRows.NarrowForWidth(width,fixedPaper) : nullptr;
        if(phases) phases->Stamp(Stages::Uploaded);
        {
            // This private context binds resources only for dispatch. Release them before readback.
            struct ClearBoundState {
                ID3D11DeviceContext* context;
                ~ClearBoundState() { context->ClearState(); }
            } clear{context.Get()};
            auto* program=fixedPaper ? fixedPaperShader.Get() : shader.Get();
            if (zeroInput) program=activeZeroShader;
            if (mappedInput) program=rowTable ? mappedRows.Program(fixedPaper) : mappedPixels.Program(fixedPaper);
            if(narrow && !sampled && !zeroInput)program=narrow;
            if(sampled)program=half ? coverage16.Program(fixedPaper,width) : packed ? mappedRows.field.Mixed24Program(fixedPaper) : mappedRows.field.Program(fixedPaper,width);
            context->CSSetShader(program,nullptr,0);
            ID3D11ShaderResourceView* inputs[]={tipSlots[tipBinding.slot].view.Get(),paper.view.Get(),rowTable ? rowTable : rows.view.Get(),mappedInput};
            context->CSSetShaderResources(0,mappedInput ? 4 : 3,inputs);
            auto* target=half ? coverage16.View() : sampled ? mappedRows.field.View() : outputView.Get();
            context->CSSetUnorderedAccessViews(0,1,&target,nullptr);
            const bool singleGroupX=sampled ? (width<=128) : (narrow!=nullptr && !zeroInput && mappedInput!=nullptr);
            context->Dispatch(singleGroupX ? 1u : (width+63)/64,UINT(job.rows.size()),1);
            fixedPaperDispatches+=fixedPaper;
            lastFixedPaper=fixedPaper;
        }
        if(phases) phases->Stamp(Stages::Dispatched);
        const auto readBox=half ? Box(coverage16.Bytes(count)) : packed ? Box(BrushLabMixed24::Bytes(count)) :
                           sampled ? Box(count*sizeof(uint32_t)) : box;
        context->CopySubresourceRegion(readback.Get(),0,0,0,0,half ? coverage16.Buffer() : sampled ? mappedRows.field.Buffer() : output.Get(),0,&readBox);
        using Readback=BrushLabSharedGpu::ReadbackPath;
        bool pendingFlush=readbackSubmission.TryWithoutFlush(waitMode);
        auto path=Readback::Immediate;
        if(pendingFlush) {
            if(!BrushLabSharedGpu::OwnerReadbackDeadline::CanWait(BrushLabSharedGpu::ReadbackSubmission::ImmediateDeadlineThreshold)) {
                pendingFlush=false;
                path=Readback::ImmediateForOwnerDeadline;
            } else if(count>=BrushLabSharedGpu::ReadbackSubmission::ImmediatePixelThreshold) {
                pendingFlush=false;
                path=Readback::Immediate;
            }
        }
        if(!pendingFlush) context->Flush();
        if(phases) phases->Stamp(Stages::CopyIssued);
        D3D11_MAPPED_SUBRESOURCE mapped{};LARGE_INTEGER start{};QueryPerformanceCounter(&start);
        // Never block the owner UI thread on Map or on GPU completion.
        for(;;){
            const HRESULT hr=context->Map(readback.Get(),0,D3D11_MAP_READ,waitMode==1?0:D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING){
                if (!BrushLabSharedGpu::OwnerReadbackDeadline::CanWait(std::chrono::microseconds::zero())) {
                    if (pendingFlush) {
                        context->Flush();
                        pendingFlush=false;
                        path=Readback::FlushAfterGrace;
                    }
                    if (path==Readback::FlushAfterGrace) readbackSubmission.Returned(path);
                    return {};
                }
                LARGE_INTEGER now{};QueryPerformanceCounter(&now);const auto ticks=now.QuadPart-start.QuadPart;
                if(ticks>2*frequency.QuadPart)throw HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                if(pendingFlush && readbackSubmission.GraceElapsed(ticks,frequency.QuadPart)) {
                    context->Flush();
                    pendingFlush=false;
                    path=Readback::FlushAfterGrace;
                }
                if(waitMode==2||ticks<frequency.QuadPart/4000)_mm_pause();else SwitchToThread();continue;
            }
            Check(hr);
            if(pendingFlush) path=Readback::ReadyWithoutFlush;
            break;
        }
        if(phases) phases->Stamp(Stages::Mapped);
        struct Unmap {ID3D11DeviceContext* context;ID3D11Buffer* buffer;~Unmap(){context->Unmap(buffer,0);}} unmap{context.Get(),readback.Get()};
        const bool sharedBlend=sampled && plan.layout==BrushLabRowUpload::Compact::Layout::Shared;
        std::conditional_t<fieldOnly,BrushLabOwnerField::Result,std::vector<Pixel>> result;
        if constexpr (fieldOnly) {
            using FieldFormat=BrushLabOwnerField::Format;
            const auto format=half ? FieldFormat::Coverage16 : packed ? FieldFormat::Mixed24 : FieldFormat::Wide32;
            const auto* data=static_cast<const uint8_t*>(mapped.pData);
            const size_t bytes=count*BrushLabOwnerField::Stride(format);
            result=BrushLabOwnerField::Reply{job.geometry,format,BrushLabOwnerField::WordBufferScope::CopyFrom(data,bytes)};
        } else {
            auto* groups=phases ? &phases->fieldGroups : nullptr;
            result=ReadComposite(mapped.pData,job.rows,job.before,groups,sharedBlend,half,packed,sampled);
        }
        Check(device->GetDeviceRemovedReason());
        readbackSubmission.Returned(path);
        lastReadback=path;
        lastTransfer={true,zeroInput,!sampled && reinterpret_cast<std::uintptr_t>(mapped.pData)%alignof(Pixel)==0,mappedInput!=nullptr,
                      rowTable ? static_cast<uint32_t>(job.rows.size()) : 0u,narrow!=nullptr,sampled,inputBytes,readBox.right};
        lastTransfer.rowUploadBytes=rowUploadBytes;
        lastTransfer.sharedBlend=sharedBlend;
        if(sampled) {
            using Format=BrushLabSharedGpu::FieldFormat;
            lastTransfer.fieldFormat=half ? Format::Coverage16 : packed ? Format::MixedGray24 : mixedGray ? Format::MixedGray32 : Format::Unavailable32;
        }
        return result;
    }

    static Job FormatProbe() {
        Job job;job.tip.resize(72);job.paper.resize(40000);
        for(size_t i=0;i<job.tip.size();++i)job.tip[i]=i%5==0 ? 0xd400u : (i*39u)&255u;
        for(size_t i=0;i<job.paper.size();++i)job.paper[i]=uint32_t(i*117u+i/200u)&255u;
        constexpr unsigned widths[]={3,65,2,128,1,95,7};
        unsigned count=0;
        for(unsigned i=0;i<std::size(widths);++i) {
            Row r{};r.geometry[0]=count;r.geometry[1]=widths[i];r.geometry[2]=8;r.geometry[3]=9;
            r.flags[0]=i%2;r.flags[1]=(i>>1)%2;
            r.origin[0]=-16384;r.origin[1]=int(i)*32768;r.origin[2]=-14900;r.origin[3]=int(i)*32768+4190;
            r.step[0]=1250;r.step[2]=1310;r.step[1]=-8;r.step[3]=13;
            r.ink[0]=32768-i*1500;r.ink[1]=32768;r.ink[3]=1;
            r.colors[0]=0x4356ab;r.colors[1]=0x88cc11;r.colors[2]=i*30;r.colors[3]=i%2;
            r.paper[0]=200;r.paper[1]=200;r.paper[2]=-131;r.paper[3]=73;r.affine[0]=0x80000000u;r.affine[1]=2;
            r.location[0]=int(i)*17-120;r.location[1]=int(i)-230;
            job.rows.push_back(r);count+=widths[i];
        }
        for(unsigned i=0;i<count;++i)job.before.push_back({i%11 ? (i*971u)&65535u:0u,0xa0b77421u^(i*731u)});
        return job;
    }
public:
    bool PrepareCompactRows() {
        if(triedCompactRows || !mappedRows.Program())return compactRows;
        triedCompactRows=true;
        try {
            auto job=FormatProbe();
            const auto& first=job.rows.front();
            for(size_t i=1;i<job.rows.size();++i) {
                auto& r=job.rows[i];
                std::copy_n(first.flags,4,r.flags);
                std::copy_n(first.ink,4,r.ink);
                std::copy_n(first.colors,4,r.colors);
            }
            for(auto& value:job.tip)if(value&255u)value|=0x3700u;
            auto resources=BrushLabOwned::Resources::Copy(1,1,job.tip,job.paper);
            compactRows=true;
            for(uint32_t opacity:{27001u,32768u}) {
                for(auto& r:job.rows)r.ink[1]=opacity;
                auto sample=BrushLabOwned::Command::Copy(resources,job.rows,job.before,{1,1,1,1},0);
                auto expected=BrushLabOwned::Serial(*sample);
                // Exercise the selected device program without modifying other programs' retry state.
                auto actualOutput=ComputeBatch(BrushLabSharedGpu::CommandView(*sample),nullptr);
                if(lastTransfer.rowUploadBytes!=BrushLabRowUpload::Compact::Bytes(job.rows.size()) ||
                   !std::memcmp(expected.data(),job.before.data(),expected.size()*sizeof(Pixel)) ||
                   actualOutput.size()!=expected.size() || std::memcmp(actualOutput.data(),expected.data(),actualOutput.size()*sizeof(Pixel))) {
                    compactRows=false;
                    break;
                }
            }
        } catch(...) {
            compactRows=false;
            Check(device->GetDeviceRemovedReason());
        }
        return compactRows;
    }

    bool PrepareCoverage16() {
        if(triedCoverage16 || !sampledReady || !mappedRows.field.half.Program())return Coverage16Enabled();
        triedCoverage16=true;
        try {
            using namespace BrushLabSharedGpu;
            auto job=FormatProbe();
            const auto count=job.before.size();
            auto capture=[&]{return Command::Copy(Resources::Copy(1,1,job.tip,job.paper),job.rows,job.before,{1,1,1,1},0);};
            auto exact=[&](const Snapshot& input) {
                const auto ref=BrushLabOwned::Serial(*input);
                const auto result=BrushLabSharedGpu::Run(*this,input);
                return ref.size()==result.size() && !std::memcmp(ref.data(),result.data(),ref.size()*sizeof(Pixel));
            };
            const auto input=capture();
            if(!exact(input))throw std::runtime_error("original brush field startup");
            if(!lastTransfer.sampledField || !mappedRows.field.half.Reserve(device.Get(),count))return false;
            const UINT sentinel[]={65535u,65535u,65535u,65535u};
            auto check16=[&] {
                if(!Coverage16Enabled())return false;
                context->ClearUnorderedAccessViewUint(mappedRows.field.half.View(),sentinel);
                return exact(input) && lastTransfer.fieldFormat==FieldFormat::Coverage16 &&
                       lastTransfer.readbackBytes==BrushLabCoverage16::Field::Bytes(count);
            };
            coverage16Ready=true;
            if(check16()) {
                // A changed nontransparent texel requires gray. Switching back must reclassify the original tip.
                job.tip[1]|=0x200u;
                if(exact(capture()) && lastTransfer.fieldFormat==FieldFormat::MixedGray32 &&
                   lastTransfer.readbackBytes==4u*count && check16())return true;
            }
            DisableCoverage16();
            Check(device->GetDeviceRemovedReason());
            if(!exact(input))throw std::runtime_error("brush coverage fallback startup");
        } catch(const std::bad_alloc&) {
            DisableCoverage16();
            Check(device->GetDeviceRemovedReason());
        }
        return false;
    }

    bool PrepareMixed24() {
        if(triedMixed24 || !sampledReady || !mappedRows.field.mixed24)return mixed24Ready;
        triedMixed24=true;
        try {
            using namespace BrushLabSharedGpu;
            auto job=FormatProbe();
            for(unsigned i=0;i<job.tip.size();++i)if(job.tip[i]&255u)job.tip[i]|=((i*73u+17u)&255u)<<8;
            auto sources=Resources::Copy(1,1,job.tip,job.paper);
            const UINT poison[]={0xffffffffu,0xffffffffu,0xffffffffu,0xffffffffu};
            for(unsigned tail=0;tail<4;++tail) {
                if(tail) {++job.rows.back().geometry[1];job.before.push_back({16384,0x7f112233});}
                const auto input=Command::Copy(sources,job.rows,job.before,{1,1,1,1},tail);
                const auto reference=BrushLabOwned::Serial(*input);
                if(!std::memcmp(reference.data(),job.before.data(),reference.size()*sizeof(Pixel)) ||
                   !mappedRows.field.Reserve(device.Get(),job.before.size()))break;
                context->ClearUnorderedAccessViewUint(mappedRows.field.View(),poison);
                mixed24Ready=true;
                const auto result=BrushLabSharedGpu::Run(*this,input);
                if(lastTransfer.fieldFormat!=FieldFormat::MixedGray24 || lastTransfer.readbackBytes!=BrushLabMixed24::Bytes(job.before.size()) ||
                   result.size()!=reference.size() || std::memcmp(result.data(),reference.data(),result.size()*sizeof(Pixel)))break;
                if(tail==3)return true;
            }
        } catch(const std::bad_alloc&) {}
        DisableMixed24();
        Check(device->GetDeviceRemovedReason());
        return false;
    }

    // Check both skipped ink and written ink after leaving dirty pixels in this same output.
    bool PrepareZeroInput() {
        if (triedZeroInput || !fixedPaperShader) return zeroInputShader.Get()!=nullptr;
        triedZeroInput=true;
        ComPtr<ID3DBlob> code,error;
        const auto& source=BrushLabZeroInput::zeroSource;
        if (FAILED(D3DCompile(source.data(),source.size()-1,"BrushGpuZeroInput",nullptr,nullptr,
                              "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error))) return false;
        ComPtr<ID3D11ComputeShader> optional;
        if (FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&optional))) {
            Check(device->GetDeviceRemovedReason());
            return false;
        }
        Job test;
        test.tip={0xffffu};
        test.paper.assign(200*200,0);
        constexpr unsigned width=33;
        test.before.assign(4*width,{16384,0xf38641afu});
        for (unsigned i=0;i<4;++i) {
            Row row{};
            row.geometry[0]=i*width;row.geometry[1]=width;row.geometry[2]=row.geometry[3]=1;
            row.flags[0]=row.flags[1]=1;row.ink[1]=32768;row.ink[3]=1;
            row.paper[0]=row.paper[1]=200;row.affine[0]=0x80000000u;row.affine[1]=2;
            row.colors[0]=0x42719b;row.colors[1]=0xfefdfa;
            test.rows.push_back(row);
        }
        const auto resources=BrushLabOwned::Resources::Copy(1,1,test.tip,test.paper);
        const auto makeInput=[&]{return BrushLabOwned::Command::Copy(resources,test.rows,test.before,{1,1,1,1},0);};
        const auto equal=[](const auto& a,const auto& b) {
            return a.size()==b.size() && !std::memcmp(a.data(),b.data(),a.size()*sizeof(Pixel));
        };
        const auto dirty=BrushLabSharedGpu::Run(*this,makeInput());
        if (!equal(dirty,test.before)) throw std::runtime_error("GPU input priming pixel check");
        std::fill(test.before.begin(),test.before.end(),Pixel{});
        for (unsigned i=1;i<4;++i) test.rows[i].ink[0]=23951;
        test.rows[1].ink[1]=0;
        test.rows[3].ink[2]=1;
        const auto input=makeInput();
        const auto reference=BrushLabOwned::Serial(*input);
        if (reference.front().alpha!=0 || reference.back().alpha==0) return false;
        zeroInputShader=std::move(optional);
        try {
            const auto actual=BrushLabSharedGpu::Run(*this,input);
            if (lastTransfer.known && lastTransfer.zeroInput && equal(actual,reference)) return true;
        } catch (...) {}
        zeroInputShader.Reset();
        const auto fallback=BrushLabSharedGpu::Run(*this,input);
        if (!equal(fallback,reference)) throw std::runtime_error("GPU input fallback pixel check");
        return false;
    }

private:
    // Exercise both 64-pixel halves and rows which end before the second half.
    bool VerifyNarrowRows(const std::vector<Row>& original,
                          const std::shared_ptr<const BrushLabOwned::Resources>& resources) {
        constexpr uint32_t widths[]={1,64,65,96,127,128,3};
        if(original.size()!=std::size(widths))return false;
        auto probeRows=original;
        uint32_t count=0;
        for(size_t i=0;i<probeRows.size();++i) {
            probeRows[i].geometry[0]=count;probeRows[i].geometry[1]=widths[i];count+=widths[i];
        }
        constexpr uint32_t alpha[]={0,1,17319,32768,65535};
        std::vector<Pixel> inputPixels(count);
        for(uint32_t i=0;i<count;++i)inputPixels[i]={alpha[i%5],0xb3000000u|((7919u*i)&0xffffffu)};
        const auto capture=[&] {return BrushLabOwned::Command::Copy(resources,probeRows,inputPixels,{1,1,1,1},0);};
        const auto input=capture();
        const auto expected=BrushLabOwned::Serial(*input);
        const auto equal=[&](const std::vector<Pixel>& actual) {
            return actual.size()==expected.size() && !std::memcmp(actual.data(),expected.data(),actual.size()*sizeof(Pixel));
        };
        // A wider command uses the already checked R183 shader and marks every output word.
        probeRows.back().geometry[1]+=128;
        inputPixels.assign(count+128,{16321,0x5a3165f3u});
        const auto marked=BrushLabSharedGpu::Run(*this,capture());
        const bool primed=!lastTransfer.narrowDispatch && lastTransfer.mappedRowCount==probeRows.size() &&
            marked.size()==inputPixels.size() && std::all_of(marked.begin(),marked.end(),[](Pixel p){return (p.rgb>>24)==0x5a;});
        if(primed) {
            try {
                const auto actual=BrushLabSharedGpu::Run(*this,input);
                if(lastTransfer.narrowDispatch && equal(actual))return true;
            } catch(const std::bad_alloc&) {throw;}
              catch(...) {Check(device->GetDeviceRemovedReason());}
        }
        mappedRows.DisableNarrow();
        Check(device->GetDeviceRemovedReason());
        const auto restored=BrushLabSharedGpu::Run(*this,input);
        return !lastTransfer.narrowDispatch && lastTransfer.mappedRowCount==probeRows.size() && equal(restored);
    }
    void PrepareSampledRows(const std::vector<Row>& original,const std::shared_ptr<const BrushLabOwned::Resources>& resources) {
        if(!mappedRows.field.Program() || !mappedRows.NarrowForWidth(128))return;
        try {
            auto probeRows=original;
            constexpr uint32_t widths[]={1,64,65,96,127,128,3};
            if(probeRows.size()!=std::size(widths))return;
            uint32_t count=0;
            for(size_t i=0;i<probeRows.size();++i) {
                auto& row=probeRows[i];
                row.geometry[0]=count;row.geometry[1]=widths[i];count+=widths[i];
                row.ink[1]=32768;row.ink[2]=0;
            }
            std::vector<Pixel> prior(count);
            constexpr uint32_t alpha[]={0,1,17319,32768,65535};
            for(const auto& row:probeRows)for(unsigned i=0;i<row.geometry[1];++i) {
                const auto at=row.geometry[0]+i;
                const auto rgb=i%3==1 ? row.colors[0] : (7919u*at)&0xffffffu;
                prior[at]={alpha[at%5],((at*61u)<<24)|rgb};
            }
            const auto input=BrushLabOwned::Command::Copy(resources,probeRows,prior,{1,1,1,1},0);
            const auto expected=BrushLabOwned::Serial(*input);
            const auto equal=[&](const std::vector<Pixel>& v) {
                return v.size()==expected.size() && !std::memcmp(v.data(),expected.data(),expected.size()*sizeof(Pixel));
            };
            if(equal(prior) || !mappedRows.field.Reserve(device.Get(),count))return;
            const UINT sentinel[]={0xffffffffu,0xffffffffu,0xffffffffu,0xffffffffu};
            context->ClearUnorderedAccessViewUint(mappedRows.field.View(),sentinel);
            sampledReady=true;
            const auto actual=BrushLabSharedGpu::Run(*this,input);
            if(lastTransfer.sampledField && equal(actual))return;
            if(!lastTransfer.sampledField && equal(actual)) {DisableSampled();return;}
            DisableSampled();
            const auto restored=BrushLabSharedGpu::Run(*this,input);
            if(lastTransfer.sampledField || !equal(restored))
                throw std::runtime_error("GPU sampled-field fallback pixel check");
        } catch(const std::bad_alloc&) {
            DisableSampled();
            Check(device->GetDeviceRemovedReason());
        }
    }
public:
    bool PrepareMappedPixels() {
        if(triedMappedPixels || !fixedPaperShader)return mappedPixels.Program()!=nullptr;
        triedMappedPixels=true;
        try {
            Job sample;
            sample.tip={0x00ffu,0x01ffu,0x02ffu,0xffffu};sample.paper.assign(200*200,0u);
            for(size_t i=0;i<sample.paper.size();++i)sample.paper[i]=uint32_t((17u*i+i/200u)&255u);
            constexpr unsigned width=1025, height=7;
            sample.before.assign(width*height,{123,0xe7413625u});
            for(unsigned i=0;i<height;++i) {
                Row row{};
                row.geometry[0]=i*width;row.geometry[1]=width;row.geometry[2]=4;row.geometry[3]=1;
                row.origin[0]=row.origin[2]=3<<15;
                row.flags[0]=row.flags[1]=1;row.ink[1]=32768;row.ink[3]=1;
                row.colors[0]=0x784519u;row.colors[1]=0x195735u;row.colors[2]=512;
                row.paper[0]=row.paper[1]=200;row.affine[0]=0x80000000u;row.affine[1]=2;
                if(i==2 || i==3) {
                    row.location[0]=i==2 ? -23 : 57;row.location[1]=i==2 ? 13 : -9;
                    row.step[0]=1<<13;row.step[2]=-(1<<13);
                    row.flags[0]=i==3;row.colors[3]=i==3;
                }
                if (i>=5) {
                    // Two taps per origin. Gray sums 2 and 4 with four contributors
                    // exercise both sides of the first-color threshold in one dispatch.
                    row.origin[0]=0;row.origin[2]=(i==5 ? 1 : 2)<<15;
                    row.colors[0]=0;row.colors[1]=0xffffffu;row.colors[2]=0;
                }
                sample.rows.push_back(row);
            }
            const auto resources=BrushLabOwned::Resources::Copy(1,1,sample.tip,sample.paper);
            const auto command=[&]{return BrushLabOwned::Command::Copy(resources,sample.rows,sample.before,{1,1,1,1},0);};
            const auto same=[](const auto& a,const auto& b) {
                return a.size()==b.size() && !std::memcmp(a.data(),b.data(),a.size()*sizeof(Pixel));
            };
            // Poison the reusable output using the original path before checking
            // no coverage, zero opacity, normal blend and maximum-alpha retention.
            if(!same(BrushLabSharedGpu::Run(*this,command()),sample.before))
                throw std::runtime_error("GPU mapped-input priming pixel check");
            constexpr uint32_t alpha[]={0,1,17319,32768,65535};
            for(size_t i=0;i<sample.before.size();++i)
                sample.before[i]={alpha[i%5],0xa9000000u|uint32_t(i*78961u&0xffffffu)};
            for(unsigned i=1;i<height;++i)sample.rows[i].ink[0]=23891;
            sample.rows[1].ink[1]=0;sample.rows[3].ink[2]=1;sample.rows[4].ink[0]=32768;
            sample.before[5*width]=sample.before[6*width]={0,0xa9000000u};
            const auto input=command();
            const auto expected=BrushLabOwned::Serial(*input);
            if(same(sample.before,expected))throw std::runtime_error("Degenerate GPU mapped-input check");
            if(!expected[5*width].alpha || !expected[6*width].alpha ||
               expected[5*width].rgb!=0xa9000000u || expected[6*width].rgb!=0xa9010101u)
                throw std::runtime_error("Invalid GPU first-color reference pixels");
            if(mappedPixels.Prepare(device.Get())) {
                bool pixelsVerified=false;
                try {
                    const auto actual=BrushLabSharedGpu::Run(*this,input);
                    pixelsVerified=lastTransfer.mappedInput && same(actual,expected);
                } catch (...) {}
                if(pixelsVerified) {
                    try {
                        // A missing shader store must not inherit the previous correct result.
                        // The tested input has its own immutable copy of the original pixels.
                        for(auto& pixel:sample.before)pixel.rgb^=0xff000000u;
                        const auto dirty=BrushLabSharedGpu::Run(*this,command());
                        const bool marked=dirty.size()==expected.size() &&
                            std::all_of(dirty.begin(),dirty.end(),[](const auto& pixel){return (pixel.rgb>>24)==0x56u;});
                        if(marked && mappedRows.Prepare(device.Get(),MappedPixelInput::Source())) {
                            const auto actual=BrushLabSharedGpu::Run(*this,input);
                            if(lastTransfer.mappedRowCount==sample.rows.size() && same(actual,expected)) {
                                if(!mappedRows.NarrowForWidth(128))return true;
                                try {
                                    if(VerifyNarrowRows(sample.rows,resources)) {
                                        PrepareSampledRows(sample.rows,resources);
                                        return true;
                                    }
                                }
                                catch(const std::bad_alloc&) {
                                    mappedRows.DisableNarrow();
                                    Check(device->GetDeviceRemovedReason());
                                    return true;
                                }
                            }
                        }
                    } catch (...) {}
                    // Failure of the optional row table still permits the verified pixel shader.
                    mappedRows.Disable();
                    Check(device->GetDeviceRemovedReason());
                    const auto fallback=BrushLabSharedGpu::Run(*this,input);
                    if(!same(fallback,expected))
                        throw std::runtime_error("GPU structured-row fallback pixel check");
                    return mappedPixels.Program()!=nullptr;
                }
            }
            mappedPixels.Disable();
            Check(device->GetDeviceRemovedReason());
            if(!same(BrushLabSharedGpu::Run(*this,input),expected))
                throw std::runtime_error("GPU mapped-input fallback pixel check");
        } catch(const std::bad_alloc&) {
            // Optional scratch allocation failed. The original R175 path is already prepared.
            mappedPixels.Disable();
            Check(device->GetDeviceRemovedReason());
        }
        return false;
    }

    bool PrepareFixedPaper() {
        if (!mayPrepareFixedPaper) return fixedPaperShader.Get()!=nullptr;
        mayPrepareFixedPaper=false;
        ComPtr<ID3DBlob> code,error;
        const auto& source=BrushLabFixedPaper::source;
        if (FAILED(D3DCompile(source.data(),source.size()-1,"BrushGpuFixedPaper",nullptr,nullptr,
                              "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error))) return false;
        if (FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&fixedPaperShader))) {
            Check(device->GetDeviceRemovedReason());
            return false;
        }
        // Validate once on the worker's own device before accepting a live optimized job.
        try {
            Job sample;
            sample.tip={255};
            sample.paper.resize(200*200);
            for (size_t i=0;i<sample.paper.size();++i) sample.paper[i]=uint32_t((i*43+i/200*17)&255);
            sample.before.assign(128,{0,0x8e000000u});
            for (int i=0;i<4;++i) {
                Row row{};
                row.geometry[0]=i*32;row.geometry[1]=32;row.geometry[2]=row.geometry[3]=1;
                row.flags[0]=row.flags[1]=1;row.ink[0]=19915;row.ink[1]=32768;row.ink[3]=1;
                row.colors[0]=0x3071a9;row.colors[1]=0xffffff;row.colors[2]=768;
                row.paper[0]=row.paper[1]=200;row.paper[2]=-7;row.paper[3]=9;
                row.affine[0]=0x80000000u;row.affine[1]=2;
                const int32_t starts[]={-21,0,INT32_MAX-13,INT32_MIN+6};
                row.location[0]=starts[i];row.location[1]=starts[3-i];
                sample.rows.push_back(row);
            }
            auto resource=BrushLabOwned::Resources::Copy(1,1,sample.tip,sample.paper);
            auto command=BrushLabOwned::Command::Copy(std::move(resource),sample.rows,sample.before,{1,1,1,1},0);
            const auto reference=BrushLabOwned::Serial(*command);
            const auto before=fixedPaperDispatches;
            const auto actual=BrushLabSharedGpu::Run(*this,command);
            const bool varied=std::any_of(reference.begin()+1,reference.end(),
                [&](const Pixel& p){ return p.alpha!=reference.front().alpha; });
            if (!varied || fixedPaperDispatches!=before+1 || actual.size()!=reference.size() ||
                std::memcmp(actual.data(),reference.data(),reference.size()*sizeof(Pixel))!=0) fixedPaperShader.Reset();
        } catch (...) { fixedPaperShader.Reset(); }
        Check(device->GetDeviceRemovedReason());
        return fixedPaperShader.Get()!=nullptr;
    }

    // Compile and pixel-verify generic (arbitrary affine paper, paperless, wide-row >128)
    // mapped-pixel, mapped-row, zero-input, and sampled-field (Coverage16/Mixed24/Wide32) shaders.
    bool PrepareGenericFastPaths() {
        if (triedGenericFastPaths) return mappedRows.Program(false)!=nullptr;
        triedGenericFastPaths=true;
        try {
            // 1. Generic ZeroInput shader (covers blank canvas for generic/paperless/partial-opacity/wide)
            const std::string gzero = BrushLabZeroInput::BuildZeroSource(
                std::string_view(BrushGpuCompute::shaderText, sizeof(BrushGpuCompute::shaderText)-1));
            if (!gzero.empty()) {
                ComPtr<ID3DBlob> zcode, zerr;
                if (SUCCEEDED(D3DCompile(gzero.data(), gzero.size(), "BrushGpuGenericZeroInput", nullptr, nullptr,
                                         "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &zcode, &zerr))) {
                    (void)device->CreateComputeShader(zcode->GetBufferPointer(), zcode->GetBufferSize(), nullptr, &genericZeroInputShader);
                }
            }
            // 2. Generic MappedRowInput + Narrow + Field (Coverage16 folded+wide, Mixed24, Wide32 folded+wide)
            if (mappedPixels.Program(false) && !mappedRows.PrepareGeneric(device.Get(), MappedPixelInput::GenericSource())) {
                mappedRows.DisableGeneric();
            }
            // 3. Verify pixel-for-pixel across rotated generic paper, paperless, AND wide row (256px)
            auto checkJob = [&](const Job& sample) -> bool {
                auto res = BrushLabOwned::Resources::Copy(1, 1, sample.tip, sample.paper);
                auto cmd = BrushLabOwned::Command::Copy(res, sample.rows, sample.before, {1, 1, 1, 1}, 0);
                const auto ref = BrushLabOwned::Serial(*cmd);
                const auto act = BrushLabSharedGpu::Run(*this, cmd);
                return act.size()==ref.size() && std::memcmp(act.data(), ref.data(), ref.size()*sizeof(Pixel))==0;
            };
            // Case A: rotated 257x251 generic paper + wide row (256px) + fullNormal (exercises wide Coverage16 & generic)
            {
                Job s;
                s.tip.resize(64);
                for (size_t i=0; i<64; ++i) s.tip[i] = uint32_t((i*37u+11u)&255u);
                s.paper.resize(257*251);
                for (size_t i=0; i<s.paper.size(); ++i) s.paper[i] = uint32_t((i*19u+i/257u)&255u);
                constexpr uint32_t widths[] = {256, 65, 128, 193};
                uint32_t off = 0;
                for (uint32_t i=0; i<4; ++i) {
                    Row r{};
                    r.geometry[0]=off; r.geometry[1]=widths[i]; r.geometry[2]=8; r.geometry[3]=8;
                    r.flags[0]=1; r.flags[1]=1;
                    r.origin[0]=1000; r.origin[1]=int(i)*12000; r.origin[2]=2000; r.origin[3]=int(i)*12000+4000;
                    r.step[0]=1500; r.step[2]=1500;
                    r.ink[0]=24000; r.ink[1]=32768; r.ink[3]=1;
                    r.colors[0]=0x224466u; r.colors[1]=0xdd8833u; r.colors[2]=640; r.colors[3]=i&1;
                    r.paper[0]=257; r.paper[1]=251; r.paper[2]=-13; r.paper[3]=17;
                    r.affine[0]=0x80000000u; r.affine[1]=1; r.affine[2]=0x60000000u; r.affine[3]=0;
                    r.location[0]=-50+int(i)*19; r.location[1]=40+int(i);
                    s.rows.push_back(r); off+=widths[i];
                }
                s.before.resize(off);
                for (size_t i=0; i<off; ++i) s.before[i]={uint32_t((i*521u)%32768u), 0x80000000u|uint32_t((i*1337u)&0xffffffu)};
                if (!checkJob(s)) throw std::runtime_error("generic wide check failed");
                // Also verify blank canvas (zeroInput) & partial opacity (mappedInput+mappedRows)
                std::fill(s.before.begin(), s.before.end(), Pixel{0,0});
                s.rows[0].ink[1]=20000;
                if (!checkJob(s)) throw std::runtime_error("generic zeroInput check failed");
                for (size_t i=0; i<off; ++i) s.before[i]={uint32_t((i*313u)%30000u+1u), uint32_t((i*911u)&0xffffffu)};
                if (!checkJob(s)) throw std::runtime_error("generic mappedInput check failed");
            }
            // Case B: paperless (ink[3]=0) + gray tip (Mixed24 generic) + narrow & wide
            {
                Job s;
                s.tip.resize(64);
                for (size_t i=0; i<64; ++i) s.tip[i] = uint32_t(((i*29u)&255u) | (((i*53u)&255u)<<8));
                s.paper = {0u};
                constexpr uint32_t widths[] = {96, 128};
                uint32_t off = 0;
                for (uint32_t i=0; i<2; ++i) {
                    Row r{};
                    r.geometry[0]=off; r.geometry[1]=widths[i]; r.geometry[2]=8; r.geometry[3]=8;
                    r.flags[0]=1; r.flags[1]=1;
                    r.origin[0]=500; r.origin[1]=int(i)*16000; r.origin[2]=1500; r.origin[3]=int(i)*16000+4000;
                    r.step[0]=1600; r.step[2]=1600;
                    r.ink[0]=28000; r.ink[1]=32768; r.ink[3]=0;
                    r.colors[0]=0x112233u; r.colors[1]=0xffeeddu;
                    r.paper[0]=1; r.paper[1]=1;
                    r.location[0]=10; r.location[1]=20+int(i);
                    s.rows.push_back(r); off+=widths[i];
                }
                s.before.resize(off);
                for (size_t i=0; i<off; ++i) s.before[i]={uint32_t((i*733u)%32768u), uint32_t((i*419u)&0xffffffu)};
                if (!checkJob(s)) throw std::runtime_error("generic paperless check failed");
            }
            return mappedRows.Program(false)!=nullptr;
        } catch (...) {
            genericZeroInputShader.Reset();
            mappedRows.DisableGeneric();
            mappedPixels.DisableGeneric();
            Check(device->GetDeviceRemovedReason());
            return false;
        }
    }
};
}

namespace BrushLabSharedGpu {
class Hardware {
    BrushLabSharedDevice::Device device_;
public:
    // Born and destroyed on the private worker. Validate a textured batch on this
    // exact device before accepting a live job, including the expected buffer capacities.
    Hardware() {
        const auto job = BrushGpuCapacityPreparation::Build<Job>();
        auto sources = Resources::Copy(1,1,job.tip,job.paper);
        auto sample = Command::Copy(std::move(sources),job.rows,job.before,{1,1,1,1},0);
        const auto actual = Run(device_,sample);
        const auto reference = BrushLabOwned::Serial(*sample);
        if (actual.size()!=reference.size() ||
            std::memcmp(actual.data(),reference.data(),reference.size()*sizeof(Pixel))!=0)
            throw std::runtime_error("GPU startup pixel check");
        device_.PrepareFixedPaper();
        device_.PrepareZeroInput();
        device_.PrepareMappedPixels();
        device_.PrepareCoverage16();
        device_.PrepareMixed24();
        device_.PrepareCompactRows();
        device_.PrepareGenericFastPaths();
        VerifyReadbackSubmission(device_,[&] {
            const auto probe=Run(device_,sample);
            return probe.size()==reference.size() &&
                   !std::memcmp(probe.data(),reference.data(),reference.size()*sizeof(Pixel));
        });
    }
    std::vector<Pixel> Calculate(const Snapshot& command) { return Run(device_,command,nullptr,false); }
    void DisableFieldFormats(uint32_t mask) noexcept { device_.DisableFieldFormats(mask); }
    static std::vector<Pixel> Measure(Hardware& hardware,const Snapshot& command,GpuBatchStages& stages) {
        return Run(hardware.device_,command,&stages,false);
    }
    static BrushLabOwnerField::Result ReadField(Hardware& hardware,const BrushLabOwnerField::Input& field,
                                                GpuBatchStages* stages) {
        return hardware.device_.ReadOwnerField(field,stages);
    }
    static TexturePairStats ReadTextures(const Hardware& hardware) noexcept {
        static_assert(std::is_same_v<HRESULT, long>);
        static_assert(DXGI_ERROR_DEVICE_REMOVED == static_cast<long>(0x887A0005L));
        static_assert(DXGI_ERROR_DEVICE_HUNG == static_cast<long>(0x887A0006L));
        static_assert(DXGI_ERROR_DEVICE_RESET == static_cast<long>(0x887A0007L));
        static_assert(DXGI_ERROR_DRIVER_INTERNAL_ERROR == static_cast<long>(0x887A0020L));
        static_assert(HRESULT_FROM_WIN32(WAIT_TIMEOUT) == static_cast<long>(0x80070102L));
        return {hardware.device_.TipStats(), hardware.device_.PaperStats(), hardware.device_.fixedPaperDispatches,
                hardware.device_.lastReadback, hardware.device_.lastTransfer, hardware.device_.lastFixedPaper};
    }
};
}
