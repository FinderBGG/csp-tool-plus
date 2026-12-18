#pragma once
#include "MappedPixelInput.h"
#include "CapturedFieldRows.h"
#include "NarrowRowProgram.h"
#include "SampledField.h"
#include <cstddef>
#include <type_traits>

namespace BrushLabRowUpload {
using Row=BrushGpuCompute::Row;
template<class T> using ComPtr=Microsoft::WRL::ComPtr<T>;

class MappedRowInput {
    static constexpr unsigned Capacity=256;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11ComputeShader> shader,narrow;
    ComPtr<ID3D11ComputeShader> genericShader,genericNarrow;

    static void PatchRowLoad(std::string& source) {
        const auto replace=[&](std::string_view old,std::string_view next) {
            const auto i=source.find(old);
            if(i==source.npos || source.find(old,i+old.size())!=source.npos)
                throw std::runtime_error("unrecognized row shader");
            source.replace(i,old.size(),next);
        };
        replace("StructuredBuffer<GpuRow> rows : register(t2);",Compact::ShaderRows);
        replace("GpuRow row=rows[pos.y];","GpuRow row=loadMappedRow(pos.y);");
    }
public:
    BrushLabSampled::Field field;
    bool Prepare(ID3D11Device* device,std::string source) {
        static_assert(std::is_trivially_copyable_v<Row> && std::is_standard_layout_v<Row> && sizeof(Row)==144);
        static_assert(offsetof(Row,geometry)==0 && offsetof(Row,flags)==16 && offsetof(Row,origin)==32 &&
                      offsetof(Row,step)==48 && offsetof(Row,ink)==64 && offsetof(Row,colors)==80 &&
                      offsetof(Row,paper)==96 && offsetof(Row,affine)==112 && offsetof(Row,location)==128);
        PatchRowLoad(source);
        ComPtr<ID3DBlob> code;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=Capacity*sizeof(Row);
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.Usage=D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=DXGI_FORMAT_R32G32B32A32_UINT;
        srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        srv.Buffer.NumElements=Capacity*9;
        ComPtr<ID3D11ComputeShader> candidate;
        ComPtr<ID3D11Buffer> table;
        ComPtr<ID3D11ShaderResourceView> tableView;
        if(FAILED(D3DCompile(source.data(),source.size(),"MappedBrushRows",nullptr,nullptr,"main","cs_5_0",
                             D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr)) ||
           FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&candidate)) ||
           FAILED(device->CreateBuffer(&desc,nullptr,&table)) ||
           FAILED(device->CreateShaderResourceView(table.Get(),&srv,&tableView)))return false;
        shader=std::move(candidate);buffer=std::move(table);view=std::move(tableView);
        try {narrow=BrushLabNarrowRows::CompileFolded(device,source);}
        catch(const std::bad_alloc&) {narrow.Reset();}
        if(narrow) {
            try {field.Prepare(device,source);}
            catch(const std::bad_alloc&) {field.Disable();}
        }
        return true;
    }
    bool PrepareGeneric(ID3D11Device* device,std::string source) {
        if(!view || !shader)return false;
        try {
            PatchRowLoad(source);
            ComPtr<ID3DBlob> code;
            ComPtr<ID3D11ComputeShader> candidate;
            if(FAILED(D3DCompile(source.data(),source.size(),"MappedBrushRowsGeneric",nullptr,nullptr,"main","cs_5_0",
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr)) ||
               FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&candidate)))
                return false;
            genericShader=std::move(candidate);
            try {genericNarrow=BrushLabNarrowRows::CompileFolded(device,source);}
            catch(const std::bad_alloc&) {genericNarrow.Reset();}
            if(genericNarrow && field.Program(true,128)) {
                try {field.PrepareGeneric(device,source);}
                catch(const std::bad_alloc&) {field.DisableGeneric();}
            }
            return true;
        } catch(...) {
            DisableGeneric();
            return false;
        }
    }
    ID3D11ComputeShader* NarrowForWidth(unsigned width,bool fixedPaper=true) const noexcept {
        if(!width || width>128)return nullptr;
        return fixedPaper ? narrow.Get() : genericNarrow.Get();
    }
    void DisableGeneric() noexcept {field.DisableGeneric();genericNarrow.Reset();genericShader.Reset();}
    void DisableNarrow() noexcept {field.Disable();narrow.Reset();genericNarrow.Reset();}
    bool CanUpload(size_t count) const noexcept {return view && count && count<=Capacity;}
    void Disable() noexcept {DisableGeneric();DisableNarrow();view.Reset();buffer.Reset();shader.Reset();}
    ID3D11ComputeShader* Program(bool fixedPaper=true) const noexcept {return fixedPaper ? shader.Get() : genericShader.Get();}
private:
    static uint32_t WriteTable(void* dest,const std::vector<Row>& rows,uint32_t mixedPixels,
                               bool compactEnabled,Compact::Layout layout) noexcept {
        if (compactEnabled && Compact::CanPack(rows,layout)) {
            Compact::Write(dest,rows,mixedPixels);
            return Compact::Bytes(rows.size());
        }
        return Compact::WriteFull(dest,rows,mixedPixels);
    }
    static uint32_t WriteTable(void* dest,const CapturedFieldRows& rows,uint32_t mixedPixels,
                               bool compactEnabled,Compact::Layout) noexcept {
        return rows.WriteMapped(dest,mixedPixels,compactEnabled);
    }
public:
    template<class Rows>
    ID3D11ShaderResourceView* Upload(ID3D11Device* device,ID3D11DeviceContext* context,const Rows& rows,
                                     uint32_t mixedPixels,bool compactEnabled,uint32_t& bytes,
                                     Compact::Layout layout=Compact::Layout::Unchecked) {
        bytes=0;
        if(!CanUpload(rows.size()) || rows.front().geometry[0]!=0)return nullptr;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(SUCCEEDED(context->Map(buffer.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped))) {
            if(mapped.pData) bytes=WriteTable(mapped.pData,rows,mixedPixels,compactEnabled,layout);
            context->Unmap(buffer.Get(),0);
            if(mapped.pData)return view.Get();
        }
        Disable();
        const HRESULT removed=device->GetDeviceRemovedReason();
        if(FAILED(removed))throw removed;
        return nullptr;
    }
};
}
