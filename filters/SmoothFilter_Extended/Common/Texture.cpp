#include "pch.h"
#include "Texture.h"
#include "D3D11Graphic.h"
#include <cstring>
#include <limits>

using Microsoft::WRL::ComPtr;

static DXGI_FORMAT NativeFormat(Texture::_format f) {
    switch (f) {
    case Texture::R8G8B8A8: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case Texture::B8G8R8A8: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case Texture::Alpha8:   return DXGI_FORMAT_A8_UNORM;
    case Texture::RGBA32F:  return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case Texture::R32UInt:  return DXGI_FORMAT_R32_UINT;
    default:                return DXGI_FORMAT_UNKNOWN;
    }
}

static unsigned PixelBytes(Texture::_format f) {
    switch (f) {
    case Texture::Alpha8:  return 1u;
    case Texture::RGBA32F: return 16u;
    default:               return 4u;
    }
}

static bool Dimensions(unsigned w, unsigned h, Texture::_format f) {
    const uint64_t bytes = uint64_t(w) * uint64_t(h) * uint64_t(PixelBytes(f));
    const uint64_t limit = (f == Texture::RGBA32F) ? (1024ULL * 1024ULL * 1024ULL) : (512ULL * 1024ULL * 1024ULL);
    return w && h && w <= 16384 && h <= 16384 && bytes <= limit;
}

static void Unbind(ID3D11DeviceContext* c) {
    ID3D11ShaderResourceView* views[8]{};
    ID3D11UnorderedAccessView* targets[4]{};
    c->CSSetShaderResources(0, 8, views);
    c->CSSetUnorderedAccessViews(0, 4, targets, nullptr);
}

Texture::Texture(_format f, unsigned w, unsigned h, void* pixels) : format(f) {
    if (w && h && pixels) Resize(w, h, pixels);
}

bool Texture::Resize(unsigned w, unsigned h, void* pixels, unsigned stride) {
    Reset();
    auto device = D3D11Graphic::GetDevice();
    unsigned pixelBytes = PixelBytes(format);
    if (!device || !Dimensions(w, h, format) || !pixels || NativeFormat(format) == DXGI_FORMAT_UNKNOWN) return false;
    if (!stride) stride = w * pixelBytes;
    if (stride < w * pixelBytes || uint64_t(stride) * h > SIZE_MAX) return false;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = NativeFormat(format);
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{};
    initial.pSysMem = pixels;
    initial.SysMemPitch = stride;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(device->CreateTexture2D(&d, &initial, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view))) {
        return false;
    }
    pThis = texture;
    pSRW = view;
    sizeW = w;
    sizeH = h;
    return true;
}

bool RenderTexture::Resize(unsigned w, unsigned h) {
    Reset();
    auto device = D3D11Graphic::GetDevice();
    const DXGI_FORMAT dxgiFormat = NativeFormat(format);
    if (!device || !Dimensions(w, h, format) || dxgiFormat == DXGI_FORMAT_UNKNOWN) return false;
    UINT support = 0;
    if (FAILED(device->CheckFormatSupport(dxgiFormat, &support)) ||
        !(support & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW)) {
        return false;
    }
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = dxgiFormat;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11UnorderedAccessView> target;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)) ||
        FAILED(device->CreateUnorderedAccessView(texture.Get(), nullptr, &target))) {
        return false;
    }
    pThis = texture;
    pSRW = view;
    pRt = target;
    sizeW = w;
    sizeH = h;
    return true;
}

bool Texture::CopyTo(Texture& destination) {
    auto device = D3D11Graphic::GetDevice();
    auto context = D3D11Graphic::GetContext();
    if (!device || !context || !BelongsTo(device) || !destination.BelongsTo(device) || pThis.Get() == destination.pThis.Get()) {
        return false;
    }
    D3D11_TEXTURE2D_DESC a{}, b{};
    pThis->GetDesc(&a);
    destination.pThis->GetDesc(&b);
    if (a.Width != b.Width || a.Height != b.Height || a.Format != b.Format ||
        a.MipLevels != b.MipLevels || a.ArraySize != b.ArraySize ||
        a.SampleDesc.Count != b.SampleDesc.Count || a.SampleDesc.Quality != b.SampleDesc.Quality) {
        return false;
    }
    Unbind(context);
    context->CopyResource(destination.pThis.Get(), pThis.Get());
    return SUCCEEDED(device->GetDeviceRemovedReason());
}

bool RenderTexture::CopyToMem(uint8_t* output, bool keep, unsigned stride) {
    return CopyRectToMem(output, keep, stride, 0, 0, sizeW, sizeH);
}

bool RenderTexture::CopyRectToMem(uint8_t* output, bool keep, unsigned stride, unsigned x, unsigned y, unsigned width, unsigned height) {
    auto device = D3D11Graphic::GetDevice();
    auto context = D3D11Graphic::GetContext();
    const DXGI_FORMAT dxgiFormat = NativeFormat(format);
    const unsigned pixelBytes = PixelBytes(format);
    if (!device || !context || !BelongsTo(device) || dxgiFormat == DXGI_FORMAT_UNKNOWN ||
        !output || !width || !height || x > sizeW || y > sizeH || width > sizeW - x || height > sizeH - y) {
        return false;
    }
    const uint64_t rowBytes64 = uint64_t(width) * pixelBytes;
    if (rowBytes64 > UINT_MAX) return false;
    const unsigned rowBytes = static_cast<unsigned>(rowBytes64);
    if (!stride) stride = rowBytes;
    if (stride < rowBytes || uint64_t(stride) * height > SIZE_MAX || FAILED(device->GetDeviceRemovedReason())) return false;
    if (pCopyBuff) {
        ComPtr<ID3D11Device> cachedOwner;
        pCopyBuff->GetDevice(&cachedOwner);
        D3D11_TEXTURE2D_DESC cached{};
        pCopyBuff->GetDesc(&cached);
        if (cachedOwner.Get() != device || cached.Format != dxgiFormat || cached.Width != width || cached.Height != height) {
            pCopyBuff.Reset();
        }
    }
    if (!pCopyBuff) {
        D3D11_TEXTURE2D_DESC d{};
        pThis->GetDesc(&d);
        d.Width = width;
        d.Height = height;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.BindFlags = 0;
        d.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &pCopyBuff))) return false;
    }
    Unbind(context);
    D3D11_BOX box{ x, y, 0, x + width, y + height, 1 };
    context->CopySubresourceRegion(pCopyBuff.Get(), 0, 0, 0, 0, pThis.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context->Map(pCopyBuff.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    bool valid = map.pData && map.RowPitch >= rowBytes;
    if (valid) {
        for (unsigned row = 0; row < height; ++row) {
            std::memcpy(output + size_t(row) * stride, static_cast<uint8_t*>(map.pData) + size_t(row) * map.RowPitch, rowBytes);
        }
    }
    context->Unmap(pCopyBuff.Get(), 0);
    if (!keep) pCopyBuff.Reset();
    return valid && SUCCEEDED(device->GetDeviceRemovedReason());
}
