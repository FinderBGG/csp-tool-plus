#pragma once
#include "NativeBridge.h"
#include <HostProfileV2.h>
#include <vector>
#include <string>
#include <wincodec.h>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"windowscodecs.lib")

// This adapter draws with CSP's own PWCheckBox painter and PWVImage rasterizer.
// No copied checkbox geometry or replacement tick glyph is supplied here.
namespace NativeSkin {
struct Color { unsigned r,g,b; };
inline unsigned char* base;
inline CspProfileV2::NativeSkinBinding skinBinding{};
inline bool HasBinding() noexcept { return skinBinding.present || CspHost::IsSelected(); }
inline uintptr_t ResolveRva(size_t canonicalRva) noexcept {
    if (skinBinding.present) {
        switch (canonicalRva) {
        case 89523344:   return skinBinding.rvaUiColorTable;
        case 0x33b9db0:  return skinBinding.rvaVImageCreate;
        case 0x33b9900:  return skinBinding.rvaVImageAlloc;
        case 0x1ae1330:  return skinBinding.rvaContextInit;
        case 0x1ae1370:  return skinBinding.rvaContextDestroy;
        case 0x19e2c70:  return skinBinding.rvaContextSetClip;
        case 0x1ae86c0:  return skinBinding.rvaContextAttachImage;
        case 0x1ae3940:  return skinBinding.rvaContextFill;
        case 0x3436e60:  return skinBinding.rvaTileLock;
        case 0x3436ee0:  return skinBinding.rvaTileUnlock;
        case 0x20e6180:  return skinBinding.rvaPwStringInit;
        case 0x20e61b0:  return skinBinding.rvaPwStringDestroy;
        case 0x19eaa90:  return skinBinding.rvaDrawCheckBox;
        case 0x1b5eb40:  return skinBinding.rvaCreateFrame;
        case 0x1b5e0c0:  return skinBinding.rvaFrameDraw;
        case 0x19e66a0:  return skinBinding.rvaGetAtomId;
        case 0x555dd78:  return skinBinding.rvaFrameEventGlobal;
        case 0x19e30f0:  return skinBinding.rvaParamInit;
        case 0x19e31f0:  return skinBinding.rvaParamDestroy;
        case 0x19e33f0:  return skinBinding.rvaParamPack;
        case 0x19e6e00:  return skinBinding.rvaEventInit;
        case 0x19e6e30:  return skinBinding.rvaEventDestroy;
        default:         return 0;
        }
    }
    if (!CspHost::IsSelected()) return 0;
    try { return CspHost::Rva(canonicalRva); } catch (...) { return 0; }
}
template<class T> T N(size_t rva){
    const uintptr_t resolved = ResolveRva(rva);
    return resolved ? reinterpret_cast<T>(base + resolved) : nullptr;
}
inline unsigned char* LockVImageTile(void* tile, int* changed) noexcept {
    if (!base || !tile) return nullptr;
    const uintptr_t rva = skinBinding.present ? skinBinding.rvaTileLock : ResolveRva(0x3436e60);
    return rva ? reinterpret_cast<unsigned char*(*)(void*, int*)>(base + rva)(tile, changed) : nullptr;
}
inline void UnlockVImageTile(void* tile) noexcept {
    if (!base || !tile) return;
    const uintptr_t rva = skinBinding.present ? skinBinding.rvaTileUnlock : ResolveRva(0x3436ee0);
    if (rva) reinterpret_cast<void(*)(void*)>(base + rva)(tile);
}
inline void Release(NativeShared& p){
    if(p.control){auto c=p.control;auto v=*reinterpret_cast<void***>(c);
        if(InterlockedDecrement(reinterpret_cast<LONG*>(static_cast<char*>(c)+8))==0){
            reinterpret_cast<void(*)(void*)>(v[1])(c);
            if(InterlockedDecrement(reinterpret_cast<LONG*>(static_cast<char*>(c)+12))==0)reinterpret_cast<void(*)(void*)>(v[2])(c);
        }
    }p={};
}
inline bool Palette(unsigned index,Color& out){
    if(!base||index>=78)return false;
    const uintptr_t tableRva = ResolveRva(89523344);
    if(!tableRva)return false;
    __try {auto p=*reinterpret_cast<unsigned char**>(base+tableRva);if(!p)return false;
        p=*reinterpret_cast<unsigned char**>(p+8);if(!p)return false;
        memcpy(&out,p+index*sizeof(Color),sizeof(out));return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline Color FromRGB(COLORREF c){return {GetRValue(c)*0x01010101u,GetGValue(c)*0x01010101u,GetBValue(c)*0x01010101u};}
inline COLORREF ToRGB(Color c){return RGB(c.r>>24,c.g>>24,c.b>>24);}
// PWScrollView::OnDraw 0x1a29295..0x1a29570: inset mode uses palette
// 44 as per-channel subtraction, with two exact native role masks.
// It is a theme-relative transform, not a fixed light/dark fill.
inline Color InsetColor(unsigned index,Color color,Color amount){
    unsigned shift;
    if(index<=45 && ((0x200060309440ull>>index)&1))shift=0;
    else if(index<=47 && ((0xc30390014000ull>>index)&1))shift=1;
    else return color;
    auto subtract=[shift](unsigned value,unsigned delta){
        unsigned v=value>>24,d=(delta>>24)>>shift;
        return (v>d?v-d:0)*0x01010101u;
    };
    return {subtract(color.r,amount.r),subtract(color.g,amount.g),subtract(color.b,amount.b)};
}
inline bool InsetPalette(unsigned index,Color& out){
    Color amount;if(!Palette(index,out)||!Palette(44,amount))return false;
    out=InsetColor(index,out,amount);return true;
}
struct Surface {
    alignas(16) unsigned char context[0x140]{};
    NativeShared image{};int w,h;bool constructed=false;
    Surface(int width,int height):w(width),h(height){
        auto createFn=N<void(*)(NativeShared*)>(0x33b9db0);
        auto allocFn=N<void(*)(void*,int,int,int)>(0x33b9900);
        auto initCtx=N<void(*)(void*)>(0x1ae1330);
        auto setClip=N<void(*)(void*,RECT*)>(0x19e2c70);
        auto attachImg=N<void(*)(void*,NativeShared*)>(0x1ae86c0);
        if(!createFn||!allocFn||!initCtx||!setClip||!attachImg)return;
        createFn(&image);
        if(!image.object)return;
        allocFn(image.object,w,h,1);
        initCtx(context);constructed=true;
        RECT clip{0,0,w,h};setClip(context,&clip);
        auto retained=RetainNative(image);attachImg(context,&retained);
    }
    ~Surface(){if(constructed)N<void(*)(void*)>(0x1ae1370)(context);Release(image);}
    void Fill(Color color){unsigned alpha=0xffffffff;N<void(*)(void*,int,int,int,int,const Color*,const unsigned*)>(0x1ae3940)(context,0,0,w,h,&color,&alpha);}
    bool Pixels(std::vector<unsigned>& out){
        if(!image.object||w<1||h<1||w>2048||h>2048)return false;
        auto bytes=static_cast<unsigned char*>(image.object);
        const int columns=*reinterpret_cast<int*>(bytes+0x90),rows=*reinterpret_cast<int*>(bytes+0x94);
        if(columns!=(w+255)/256||rows!=(h+255)/256)return false;
        auto tiles=*reinterpret_cast<unsigned char**>(bytes+0x100);if(!tiles)return false;
        int offset=*reinterpret_cast<int*>(bytes+0xa8),stride=*reinterpret_cast<int*>(bytes+0xb0);
        if(offset<0||offset>262144||stride!=1024)return false;
        out.resize(w*h);
        for(int ty=0;ty<rows;++ty)for(int tx=0;tx<columns;++tx){
            auto tile=tiles+(ty*columns+tx)*0x48;int changed=0;
            auto raw=N<unsigned char*(*)(void*,int*)>(0x3436e60)(tile,&changed);if(!raw)return false;
            for(int y=0;y<256&&ty*256+y<h;++y)for(int x=0;x<256&&tx*256+x<w;++x){
                unsigned pixel;memcpy(&pixel,raw+offset+y*stride+x*4,4);out[(ty*256+y)*w+tx*256+x]=pixel|0xff000000u;
            }
            N<void(*)(void*)>(0x3436ee0)(tile);
        }return true;
    }
};
inline bool CheckboxPixels(int size,bool enabled,bool checked,bool hot,bool pressed,COLORREF background,std::vector<unsigned>& out){
    if(!base||size<8||size>128)return false;
    Color colors[15];const unsigned indices[]={6,16,17,7,21,20,28,32,33,29,34,30,31,35,36};
    for(int i=0;i<15;++i)if(!InsetPalette(indices[i],colors[i]))return false;
    Surface surface(size,size);if(!surface.constructed)return false;surface.Fill(FromRGB(background));
    alignas(16) unsigned char text[0x30]{};N<void(*)(void*)>(0x20e6180)(text);
    RECT rect{0,0,size,size};int64_t scale[4]={0,1,0,1};
    // Argument order comes from PWCheckBox::OnDraw, RVA 0x19ea714..0x19ea828.
    using Paint=void(*)(void*,RECT*,void*,void*,int,int,int,int,void*,int,
        const Color*,const Color*,const Color*,const Color*,const Color*,const Color*,const Color*,const Color*,
        const Color*,const Color*,const Color*,const Color*,const Color*,const Color*,const Color*,int,void*);
    N<Paint>(0x19eaa90)(surface.context,&rect,nullptr,text,1,(enabled?1:0)|(hot?4:0)|(pressed?16:0),checked?1:0,0,nullptr,0,
        colors,colors+1,colors+2,colors+3,colors+4,colors+5,colors+6,colors+7,colors+8,colors+9,colors+10,colors+11,colors+12,colors+13,colors+14,1,scale);
    N<void(*)(void*)>(0x20e61b0)(text);return surface.Pixels(out);
}
inline void Blit(HDC dc,int x,int y,int w,int h,const std::vector<unsigned>& pixels){
    BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=w;bi.bmiHeader.biHeight=-h;
    bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
    SetDIBitsToDevice(dc,x,y,w,h,0,0,0,h,pixels.data(),&bi,DIB_RGB_COLORS);
}
inline bool FramePixels(int width,int height,bool active,std::vector<unsigned>& out){
    if(!base||width<1||height<1||width>2048||height>2048)return false;
    Color palette[78];for(unsigned i=0;i<78;++i)if(!Palette(i,palette[i]))return false;
    Surface surface(width,height);if(!surface.constructed)return false;surface.Fill(palette[6]);
    NativeShared frame{};N<void(*)(NativeShared*,int,int,int)>(0x1b5eb40)(&frame,0,4,4);
    if(!frame.object)return false;
    auto f=static_cast<unsigned char*>(frame.object);RECT rect{0,0,width,height};memcpy(f+0xb0,&rect,sizeof(rect));
    alignas(16) unsigned char param[0x50]{},event[0x40]{};
    const uintptr_t frameEvRva = ResolveRva(0x555dd78);
    if(!frameEvRva)return false;
    unsigned id=N<unsigned(*)(void*)>(0x19e66a0)(base+frameEvRva);
    N<void(*)(void*,unsigned)>(0x19e30f0)(param,id);
    // Borrowed objects outlive the serialized event. Null control blocks prevent
    // CSP from releasing our stack-owned context and immutable palette snapshot.
    *reinterpret_cast<void**>(param+8)=surface.context;
    memcpy(param+0x18,&rect,sizeof(rect));*reinterpret_cast<unsigned*>(param+0x28)=active?1:0;
    Color* table=palette;*reinterpret_cast<void**>(param+0x30)=&table;
    N<void(*)(void*)>(0x19e6e00)(event);N<void(*)(void*,void*)>(0x19e33f0)(param,event);
    N<void(*)(void*,void*)>(0x1b5e0c0)(frame.object,event);
    N<void(*)(void*)>(0x19e6e30)(event);N<void(*)(void*)>(0x19e31f0)(param);Release(frame);
    return surface.Pixels(out);
}

// Read original PWPiece PNG bytes from the installed CSP resource archive.
// The redistributable contains only this reader, never CELSYS image resources.
inline unsigned BE(const unsigned char* p){return (unsigned(p[0])<<24)|(unsigned(p[1])<<16)|(unsigned(p[2])<<8)|p[3];}
inline bool Chunk(const std::vector<unsigned char>& data,size_t start,size_t length,unsigned id,size_t& off,size_t& len){
    if(start>data.size()||length>data.size()-start||length<4)return false;
    unsigned count=BE(data.data()+start);if(count>(length-4)/12)return false;
    for(unsigned i=0;i<count;++i){const auto p=data.data()+start+4+i*12;if(BE(p)!=id)continue;
        off=BE(p+4);len=BE(p+8);return off>=start&&off<=start+length&&len<=start+length-off;
    }return false;
}
inline bool ResourceAtlas(std::vector<unsigned>& pixels,unsigned& width,unsigned& height){
    std::vector<wchar_t> path(32768,L'\0');
    DWORD pathLen=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!pathLen||pathLen>=path.size())return false;
    auto slash=wcsrchr(path.data(),L'\\');if(!slash)return false;slash[1]=0;
    std::wstring file=path.data();file+=L"resource\\other\\87775483-5B8B-42D0-AF50-BA7731354B65";
    HANDLE f=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(f==INVALID_HANDLE_VALUE)return false;
    DWORD size=GetFileSize(f,nullptr),read=0;std::vector<unsigned char> data;
    if(size>0&&size<1024*1024){data.resize(size);ReadFile(f,data.data(),size,&read,nullptr);}CloseHandle(f);if(read!=size||data.empty())return false;
    size_t off=0,len=data.size();for(unsigned id:{1u,3u,6u,1u})if(!Chunk(data,off,len,id,off,len))return false;
    const unsigned char signature[]={137,80,78,71,13,10,26,10};if(len<16||memcmp(data.data()+off+8,signature,8))return false;
    IWICImagingFactory* factory=nullptr;IWICStream* stream=nullptr;IWICBitmapDecoder* decoder=nullptr;IWICBitmapFrameDecode* frame=nullptr;IWICFormatConverter* convert=nullptr;
    HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    HRESULT hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    if(SUCCEEDED(hr))hr=factory->CreateStream(&stream);
    if(SUCCEEDED(hr))hr=stream->InitializeFromMemory(data.data()+off+8,static_cast<DWORD>(len-8));
    if(SUCCEEDED(hr))hr=factory->CreateDecoderFromStream(stream,nullptr,WICDecodeMetadataCacheOnLoad,&decoder);
    if(SUCCEEDED(hr))hr=decoder->GetFrame(0,&frame);
    if(SUCCEEDED(hr))hr=frame->GetSize(&width,&height);
    if(SUCCEEDED(hr)&&(width!=420||height!=320))hr=E_FAIL;
    if(SUCCEEDED(hr))hr=factory->CreateFormatConverter(&convert);
    if(SUCCEEDED(hr))hr=convert->Initialize(frame,GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
    if(SUCCEEDED(hr)){pixels.resize(width*height);hr=convert->CopyPixels(nullptr,width*4,static_cast<UINT>(pixels.size()*4),reinterpret_cast<BYTE*>(pixels.data()));}
    if(convert)convert->Release();if(frame)frame->Release();if(decoder)decoder->Release();if(stream)stream->Release();if(factory)factory->Release();if(SUCCEEDED(init))CoUninitialize();return SUCCEEDED(hr);
}
}
