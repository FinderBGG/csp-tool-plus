#include "TipShape.h"
#include "TipSource.h"
#include "CursorResource.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <array>
#include <random>
using namespace BrushLabTip;
namespace {
unsigned checks=0;void check(bool b){++checks;assert(b);}
std::vector<uint8_t> file(const wchar_t* path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};}
alignas(16) uint8_t plane[256*256]{};int created=0,destroyed=0,seeks=0,begins=0,mode=0;bool locked=false;
template<class T>void set(void* p,size_t o,T v){std::memcpy(static_cast<uint8_t*>(p)+o,&v,sizeof v);}
void* construct(void* reader,void*){++created;set(reader,0x38+0x18,plane);set(reader,0x38+0x40,164);set(reader,0x38+0x44,220);set(reader,0x38+0x64,1);set(reader,0x38+0x68,256);return reader;}
int begin(void*,int access){check(access==0);++begins;if(mode==1)return 0;locked=true;return 1;}
int seek(void* r,int x,int y){check(locked&&x==0&&y==0);++seeks;if(mode==2)return 0;if(mode==3)set(r,0x38+0x64,2);if(mode==4)RaiseException(0xe0940001,0,0,nullptr);return 1;}
void destroy(void*){++destroyed;locked=false;}
bool copy(void* d,const void* s,size_t n){check(locked);if(mode==5)return false;std::memcpy(d,s,n);return true;}
}
int wmain(int argc,wchar_t** argv){
    assert(argc==3);auto tile=file(argv[1]),code=file(argv[2]);check(tile.size()==5*256*256&&!code.empty());
    std::memcpy(plane,tile.data(),sizeof plane);std::vector<uint8_t> alpha(164*220);
    ReaderApi api{construct,begin,seek,destroy};for(mode=0;mode<=5;++mode){
        const int before=destroyed;const bool okay=SafeLockedAlpha(api,plane,164,220,copy,alpha.data());
        check(okay==(mode==0));check(destroyed==before+1&&!locked);
    }
    mode=0;check(SafeLockedAlpha(api,plane,164,220,copy,alpha.data()));
    // Phase 3.1: Multi-tile (384x384) including a sparse empty tile (seek->0, data==nullptr).
    {
        std::vector<uint8_t> t00(256*256,0),t10(128*256,0),t11(128*128,0);
        t00[10*256+20]=255;t10[5*128+100]=255;t11[120*128+120]=255;
        struct Multi{const uint8_t* a,*b,*d;};
        static Multi m{};m={t00.data(),t10.data(),t11.data()};
        auto mConstruct=[](void* r,void*){return r;};
        auto mBegin=[](void*,int){return 1;};
        auto mSeek=[](void* r,int x,int y)->int{
            auto* c=static_cast<uint8_t*>(r)+0x38;
            if(x<256&&y<256){set(c,0x18,m.a);set(c,0x38,0);set(c,0x3c,0);set(c,0x40,256);set(c,0x44,256);set(c,0x64,1);set(c,0x68,256);return 1;}
            if(x>=256&&y<256){set(c,0x18,m.b);set(c,0x38,256);set(c,0x3c,0);set(c,0x40,384);set(c,0x44,256);set(c,0x64,1);set(c,0x68,128);return 1;}
            if(x<256&&y>=256){const uint8_t* nul=nullptr;set(c,0x18,nul);set(c,0x38,0);set(c,0x3c,256);set(c,0x40,256);set(c,0x44,384);set(c,0x64,1);set(c,0x68,256);return 0;}
            set(c,0x18,m.d);set(c,0x38,256);set(c,0x3c,256);set(c,0x40,384);set(c,0x44,384);set(c,0x64,1);set(c,0x68,128);return 1;
        };
        auto mDestroy=[](void*){};
        ReaderApi mApi{mConstruct,mBegin,mSeek,mDestroy};
        std::vector<uint8_t> big(384*384,77);
        check(SafeLockedAlpha(mApi,&m,384,384,[](void* d,const void* s,size_t n){std::memcpy(d,s,n);return true;},big.data()));
        check(big[10*384+20]==255&&big[5*384+356]==255&&big[376*384+376]==255&&big[300*384+100]==0);
        // >256px (up to 1024px) builds a 32-px aligned 1-bpp Monochrome XOR cursor with transparent
        // guard margin (hbmColor=nullptr, double-height hbmMask) and true color inversion (dst ^ 0xFFFFFF).
        Shape bigShape;check(Shape::Make(384,384,192,192,big.data(),big.size(),0x555555,bigShape)&&bigShape.activePixels==3&&bigShape.monochromeXor);
        check(bigShape.width==416&&bigShape.height==416&&bigShape.padX==16&&bigShape.padY==16&&bigShape.hotspotX==208&&bigShape.hotspotY==208);
        auto bigCur=CreateShapeCursor(bigShape);check(bigCur!=nullptr);
        auto bigSample=BrushLabCursorResource::Inspect(bigCur);
        check(bigSample.valid&&bigSample.monochrome&&!bigSample.icon&&bigSample.width==bigShape.width&&bigSample.height==bigShape.height&&bigSample.hotspotX==bigShape.hotspotX&&bigSample.hotspotY==bigShape.hotspotY);
        check(bigSample.changedOnBlack==3&&bigSample.changedOnWhite==3);
        for(uint32_t bg : {0x000000u, 0xffffffu, 0x555555u, 0xff2222u}){
            BrushLabCursorResource::Image gdi;check(BrushLabCursorResource::Draw(bigCur,bigShape.width,bigShape.height,bg,gdi));
            const uint32_t expectedActive=bg^0xffffffu;
            const auto at=[&](unsigned x,unsigned y){return gdi.pixels[size_t(y+bigShape.padY)*bigShape.width+(x+bigShape.padX)]&0xffffffu;};
            check(at(20,10)==expectedActive);
            check(at(21,10)==bg); // strictly 1px single layer: neighbor untouched!
            check(at(256+100,5)==expectedActive);
            check(at(256+120,256+120)==expectedActive);
            check(at(0,0)==bg);
            check((gdi.pixels[0]&0xffffffu)==bg);
        }
        DestroyCursor(bigCur);
    }
    // Uniform 1-bpp Monochrome XOR across ALL dimensions 1..1024, padded & centered into
    // DWORD-aligned (square power-of-2 64/128/256 for <=252px; 32-px multiples for 253..1024px)
    // canvases with transparent guard margins so WDDM/hardware monochrome planes never clip the right edge.
    Shape shape;check(Shape::Make(164,220,82,110,alpha.data(),alpha.size(),0x555555,shape)&&shape.monochromeXor);check(shape.activePixels==1206);
    check(shape.width==256&&shape.height==256&&shape.sourceWidth==164&&shape.sourceHeight==220&&shape.padX==46&&shape.padY==18&&shape.hotspotX==128&&shape.hotspotY==128);
    auto bad=alpha;bad[0]=128;Shape untouched=shape;check(!Shape::Make(164,220,82,110,bad.data(),bad.size(),0x555555,untouched)&&untouched.monoMask==shape.monoMask);
    check(!Shape::Make(1025,220,82,110,alpha.data(),alpha.size(),0x555555,untouched));
    check(!Shape::Make(220,1025,82,110,alpha.data(),alpha.size(),0x555555,untouched));
    check(!Shape::Make(164,220,164,110,alpha.data(),alpha.size(),0x555555,untouched));
    // Verify small/medium/non-square/odd-width/boundary brushes all align cleanly to 32-px multiples
    // (64/128/256 square power-of-2 for <=252px) with rightmost pixel x=tw-1 preserved intact!
    for(auto [tw,th,expectCw,expectCh] : std::array<std::array<unsigned,4>,11>{{
        {1,1,64,64},{13,19,64,64},{25,25,64,64},{60,60,64,64},
        {61,61,128,128},{76,96,128,128},{124,124,128,128},
        {128,168,256,256},{252,252,256,256},{253,253,288,288},{1024,1024,1024,1024}
    }}){
        std::vector<uint8_t> m(size_t(tw)*th,0);
        m[0]=255;m[size_t(th-1)*tw+(tw-1)]=255;
        const uint64_t expectPts=(tw==1&&th==1)?1ULL:2ULL;
        Shape s;check(Shape::Make(tw,th,tw/2,th/2,m.data(),m.size(),0x555555,s)&&s.monochromeXor&&s.activePixels==expectPts);
        check(s.width==expectCw&&s.height==expectCh&&(s.width%32)==0&&(s.height%32)==0);
        check(s.hotspotX==tw/2+s.padX&&s.hotspotY==th/2+s.padY);
        if(tw<=1020)check(s.padX>=2&&(s.width-(s.padX+tw))>=2);
        auto c=CreateShapeCursor(s);check(c!=nullptr);
        auto ins=BrushLabCursorResource::Inspect(c);
        check(ins.valid&&ins.monochrome&&!ins.icon&&ins.width==expectCw&&ins.height==expectCh&&ins.changedOnBlack==expectPts&&ins.changedOnWhite==expectPts);
        DestroyCursor(c);
    }
    void* native=VirtualAlloc(nullptr,code.size(),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);check(native!=nullptr);std::memcpy(native,code.data(),code.size());
    DWORD old=0;check(VirtualProtect(native,code.size(),PAGE_EXECUTE_READ,&old)!=0);FlushInstructionCache(GetCurrentProcess(),native,code.size());
    using Row=void(*)(uint32_t*,const uint8_t*,int,const uint8_t*);auto row=reinterpret_cast<Row>(native);const uint8_t tint[]={0x55,0x55,0x55,0};
    auto cursor=CreateShapeCursor(shape);check(cursor!=nullptr);
    // Verify double-height 1-bpp hbmMask (hbmColor == nullptr): top half AND = all 1s,
    // bottom half XOR = exact 1-px outline centered at (+padX, +padY) with DWORD-aligned stride.
    {
        ICONINFO ii{};check(GetIconInfo(cursor,&ii)!=FALSE&&ii.hbmMask!=nullptr&&ii.hbmColor==nullptr);
        BITMAP mb{};check(GetObjectW(ii.hbmMask,sizeof(mb),&mb)==sizeof(mb)&&mb.bmWidth==int(shape.width)&&mb.bmHeight==int(shape.height*2));
        check((mb.bmWidthBytes%4)==0&&mb.bmWidthBytes==int(shape.width/8));
        std::vector<uint8_t> mbits(size_t(mb.bmWidthBytes)*mb.bmHeight,0x00);
        check(GetBitmapBits(ii.hbmMask,static_cast<LONG>(mbits.size()),mbits.data())==static_cast<LONG>(mbits.size()));
        for(unsigned y=0;y<shape.height;++y)for(unsigned x=0;x<shape.width;++x){
            const bool andBit=(mbits[size_t(y)*mb.bmWidthBytes+size_t(x/8)]&(0x80u>>(x&7)))!=0;
            const bool xorBit=(mbits[size_t(y+shape.height)*mb.bmWidthBytes+size_t(x/8)]&(0x80u>>(x&7)))!=0;
            check(andBit);
            const bool inSrc=(x>=shape.padX&&x<shape.padX+164&&y>=shape.padY&&y<shape.padY+220);
            const bool expectedXor=inSrc&&(alpha[size_t(y-shape.padY)*164+size_t(x-shape.padX)]!=0);
            check(xorBit==expectedXor);
        }
        DeleteObject(ii.hbmMask);
    }
    auto sample=BrushLabCursorResource::Inspect(cursor);
    check(sample.valid&&sample.monochrome&&!sample.icon&&sample.width==shape.width&&sample.height==shape.height&&sample.hotspotX==shape.hotspotX&&sample.hotspotY==shape.hotspotY);
    check(sample.changedOnBlack==1206&&sample.changedOnWhite==1206);
    // All 260 backgrounds: exact 1-px outline pixel set matches native CSP mode-3 machine code
    // with strictly single-layer monochrome XOR inversion (dst RGB ^ 0xFFFFFF on active pixels)
    // and 100% transparent padding margins outside the source rectangle.
    for(unsigned background=0;background<260;++background){
        const uint32_t rgb=background<256?background*0x010101u:std::array<uint32_t,4>{0xff2222,0x123456,0xe1863a,0x903cf0}[background-256];
        BrushLabCursorResource::Image gdi;check(BrushLabCursorResource::Draw(cursor,shape.width,shape.height,rgb,gdi));
        std::vector<uint32_t> nativeOut(alpha.size(),rgb);
        for(unsigned y=0;y<220;++y)row(nativeOut.data()+y*164,alpha.data()+y*164,164,tint);
        for(unsigned y=0;y<shape.height;++y){
            for(unsigned x=0;x<shape.width;++x){
                const bool inSrc=(x>=shape.padX&&x<shape.padX+164&&y>=shape.padY&&y<shape.padY+220);
                uint32_t expectedMono=rgb;
                if(inSrc){
                    const size_t si=size_t(y-shape.padY)*164+size_t(x-shape.padX);
                    const bool nativeChanged=(nativeOut[si]&0xffffffu)!=rgb;
                    check(nativeChanged==(alpha[si]!=0));
                    if(nativeChanged)expectedMono=rgb^0xffffffu;
                }
                check((gdi.pixels[size_t(y)*shape.width+x]&0xffffffu)==expectedMono);
            }
        }
    }
    DestroyCursor(cursor);VirtualFree(native,0,MEM_RELEASE);
    auto warm=CreateShapeCursor(shape);check(warm!=nullptr);DestroyCursor(warm);GdiFlush();
    const auto user=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS),gdi=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(int i=0;i<32;++i){auto c=CreateShapeCursor(shape);check(c!=nullptr);DestroyCursor(c);}
    GdiFlush();check(user==GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)&&gdi==GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS));
    printf("{\"passed\":true,\"checks\":%u,\"native_backgrounds\":260,\"real_mask_pixels\":1206,\"width\":164,\"height\":220,\"reader_created\":%d,\"reader_destroyed\":%d,\"host_access\":false}\n",checks,created,destroyed);
}
