#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

class Texture {
public:
    enum _format {
        R8G8B8A8,
        B8G8R8A8,
        Alpha8,
        RGBA32F,
        R32UInt
    };

    Texture(_format format = B8G8R8A8, unsigned int sizeW = 0, unsigned int sizeH = 0, void* pixData = nullptr);
    virtual ~Texture() {
        pThis.Reset();
        pSRW.Reset();
    }

    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    virtual void Reset() { pThis.Reset(); pSRW.Reset(); sizeW = sizeH = 0; }
    virtual bool Resize(unsigned int newWidth, unsigned int newHeight, void* pixdata, unsigned int rowBytes = 0);

    unsigned int GetSizeW() const { return sizeW; }
    unsigned int GetSizeH() const { return sizeH; }
    _format GetFormat() const { return format; }

    ID3D11ShaderResourceView* GetTex() const { return pSRW.Get(); }
    bool CopyTo(Texture& destination);
    bool BelongsTo(ID3D11Device* device) const {
        Microsoft::WRL::ComPtr<ID3D11Device> owner;
        if (!pThis) return false;
        pThis->GetDevice(&owner);
        return owner.Get() == device;
    }

protected:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pThis;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pSRW;
    _format format = _format::B8G8R8A8;
    unsigned int sizeW = 0;
    unsigned int sizeH = 0;
};

class RenderTexture : public Texture {
public:
    explicit RenderTexture(_format fmt = B8G8R8A8) : Texture(fmt) {}
    void Reset() override { pRt.Reset(); pCopyBuff.Reset(); Texture::Reset(); }
    virtual ~RenderTexture() {
        pRt.Reset();
        pCopyBuff.Reset();
    }

    bool Resize(unsigned int newWidth, unsigned int newHeight);
    bool EnsureSize(unsigned int newWidth, unsigned int newHeight) {
        if (pThis && pSRW && pRt && sizeW == newWidth && sizeH == newHeight) return true;
        return Resize(newWidth, newHeight);
    }
    ID3D11UnorderedAccessView* GetRT() const { return pRt.Get(); }

    bool CopyToMem(uint8_t* membuf, bool long_term, unsigned int rowBytes = 0);
    bool CopyRectToMem(uint8_t*, bool, unsigned, unsigned, unsigned, unsigned, unsigned);

protected:
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> pRt;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pCopyBuff;
};
