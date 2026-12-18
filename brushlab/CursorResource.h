#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace BrushLabCursorResource {
struct Image {unsigned width=0,height=0;std::vector<uint32_t> pixels;};
struct Sample {
    bool valid=false,monochrome=false,icon=false,transparentOnBoth=false;
    unsigned width=0,height=0,hotspotX=0,hotspotY=0;
    uint64_t changedOnBlack=0,changedOnWhite=0;
    DWORD error=0;Image black,white;
};
inline bool Draw(HICON owned,unsigned width,unsigned height,uint32_t background,Image& out) {
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=static_cast<LONG>(width);
    info.bmiHeader.biHeight=-static_cast<LONG>(height);info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    HDC dc=CreateCompatibleDC(nullptr);if(!dc)return false;
    void* bits=nullptr;HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!bitmap||!bits){if(bitmap)DeleteObject(bitmap);DeleteDC(dc);return false;}
    const auto previous=SelectObject(dc,bitmap);
    if(!previous||previous==HGDI_ERROR){DeleteObject(bitmap);DeleteDC(dc);return false;}
    const auto n=size_t(width)*height;std::fill_n(static_cast<uint32_t*>(bits),n,background);
    const bool ok=DrawIconEx(dc,0,0,owned,static_cast<int>(width),static_cast<int>(height),0,nullptr,DI_NORMAL)!=FALSE;
    // GDI batches must finish before reading DIB memory from the CPU.
    GdiFlush();
    try{if(ok){out.width=width;out.height=height;out.pixels.assign(static_cast<uint32_t*>(bits),static_cast<uint32_t*>(bits)+n);}}
    catch(...){SelectObject(dc,previous);DeleteObject(bitmap);DeleteDC(dc);throw;}
    SelectObject(dc,previous);DeleteObject(bitmap);DeleteDC(dc);return ok;
}
inline Sample Inspect(HICON owned) {
    Sample s{};ICONINFO info{};
    if(!owned||!GetIconInfo(owned,&info)){s.error=GetLastError();return s;}
    BITMAP color{},mask{};
    const bool hasMask=info.hbmMask&&GetObjectW(info.hbmMask,sizeof(mask),&mask)==sizeof(mask);
    const bool hasColor=info.hbmColor&&GetObjectW(info.hbmColor,sizeof(color),&color)==sizeof(color);
    s.icon=info.fIcon!=FALSE;s.monochrome=!info.hbmColor;s.hotspotX=info.xHotspot;s.hotspotY=info.yHotspot;
    bool dimensions=hasMask&&mask.bmWidth>0&&mask.bmHeight>0;
    if(s.monochrome){dimensions=dimensions&&!(mask.bmHeight&1);s.width=static_cast<unsigned>(mask.bmWidth);s.height=static_cast<unsigned>(mask.bmHeight/2);}
    else {dimensions=dimensions&&hasColor&&color.bmWidth==mask.bmWidth&&color.bmHeight==mask.bmHeight;s.width=static_cast<unsigned>(color.bmWidth);s.height=static_cast<unsigned>(color.bmHeight);}
    if(info.hbmColor)DeleteObject(info.hbmColor);if(info.hbmMask)DeleteObject(info.hbmMask);
    if(!dimensions||!s.width||!s.height||s.width>2048||s.height>2048||s.hotspotX>=s.width||s.hotspotY>=s.height){s.error=ERROR_NOT_SUPPORTED;return s;}
    if(!Draw(owned,s.width,s.height,0,s.black)||!Draw(owned,s.width,s.height,0x00ffffff,s.white)){s.error=GetLastError();return s;}
    for(auto pixel:s.black.pixels)if(pixel&0x00ffffff)++s.changedOnBlack;
    for(auto pixel:s.white.pixels)if((pixel&0x00ffffff)!=0x00ffffff)++s.changedOnWhite;
    s.transparentOnBoth=!s.changedOnBlack&&!s.changedOnWhite;s.valid=true;return s;
}
inline bool SaveBmp(const wchar_t* path,const Image& image)noexcept{
    if(!image.width||!image.height||image.pixels.size()!=size_t(image.width)*image.height)return false;
    FILE* f=nullptr;if(_wfopen_s(&f,path,L"wbx")||!f)return false;
    BITMAPFILEHEADER file{};BITMAPINFOHEADER header{};
    file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(header);file.bfSize=file.bfOffBits+static_cast<DWORD>(image.pixels.size()*4);
    header.biSize=sizeof(header);header.biWidth=static_cast<LONG>(image.width);header.biHeight=-static_cast<LONG>(image.height);
    header.biPlanes=1;header.biBitCount=32;header.biCompression=BI_RGB;
    bool ok=fwrite(&file,sizeof(file),1,f)==1&&fwrite(&header,sizeof(header),1,f)==1&&fwrite(image.pixels.data(),4,image.pixels.size(),f)==image.pixels.size();
    ok=ok&&!ferror(f);return fclose(f)==0&&ok;
}
}
