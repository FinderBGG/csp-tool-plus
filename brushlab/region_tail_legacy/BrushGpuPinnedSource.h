#pragma once
#include "BrushOwnedSource.h"
#include "BrushGpuOwnedBatch.h"
#include <memory>

namespace BrushPinnedSource {
using BrushLabR67Sampling::Load;using BrushOwnedBatch::Range;
// The owner native thread holds one read-only native reader per source tile.
// No reader or host pointer is ever included in the GPU job. The scope must end
// before the native parent releases the source owner. This is a prototype until
// its adapter and every native caller/guard are validated.
class Snapshot {
    struct Pin {
        alignas(16) uint8_t reader[0x140]{};const BrushOwnedSource::Api& api;bool constructed=false;
        explicit Pin(const BrushOwnedSource::Api& a):api(a){}
        ~Pin(){if(constructed)api.destroy(reader);}
    };
    std::vector<std::unique_ptr<Pin>> pins;
    std::vector<Range> spans;
    std::vector<uint32_t> owned;
public:
    const std::vector<uint32_t>& Pixels()const noexcept{return owned;}
    // Transfer only packed pixels. Native reader pins and alias spans stay
    // owned by this Snapshot until the original Region owner destroys it.
    std::vector<uint32_t> TakePixels()noexcept{
        std::vector<uint32_t> pixels;pixels.swap(owned);return pixels;
    }
    size_t PinCount()const noexcept{return pins.size();}
    const std::vector<Range>& Spans()const noexcept{return spans;}
    bool Aliases(Range output)const noexcept{
        for(auto r:spans)if(BrushOwnedBatch::Overlap(r,output))return true;return false;
    }
    // tipFormat: 0 = Gray+Alpha (packed A | G<<8), 1 = Pure-Alpha (packed A),
    //            2 = Full RGBA color stamp (packed A | B<<8 | G<<16 | R<<24).
    bool Read(const BrushOwnedSource::Api& api,void* image,int width,int height,
              BrushOwnedSource::Copy copy,Range alpha={},Range rgb={},bool (*readable)(const void*,size_t)=nullptr,
              uint32_t tipFormat=0){
        if(!pins.empty()||!owned.empty()||tipFormat>2u)return false;
        if(!image||!copy||!api.construct||!api.begin||!api.seek||!api.destroy||
           width<=0||height<=0||width>8192||height>8192||uint64_t(width)*height>BrushOwnedSource::maxPixels)return false;
        Snapshot candidate;candidate.pins.reserve(256);candidate.spans.reserve(256);
        candidate.owned.resize(size_t(width)*height,0);
        // Scratch is private to this Read; every used byte is overwritten by
        // the synchronous copy callback before packing the current tile row.
        std::vector<uint8_t> aa,gg;
        for(int y=0;y<height;){int bandBottom=height;
            for(int x=0;x<width;){
                if(candidate.pins.size()==1024)return false;
                auto pin=std::make_unique<Pin>(api);api.construct(pin->reader,image);pin->constructed=true;
                if(api.begin(pin->reader,0)!=1)return false;
                const int found=api.seek(pin->reader,x,y);auto cache=pin->reader+0x38;
                const int l=Load<int>(cache,0x38),t=Load<int>(cache,0x3c),r=Load<int>(cache,0x40),b=Load<int>(cache,0x44);
                const int64_t w=int64_t(r)-l,h=int64_t(b)-t;
                if(l<0||t<0||l>x||t>y||r<=x||b<=y||r>width||b>height||w>4096||h>4096)return false;
                bandBottom=(std::min)(bandBottom,b);
                const auto* data=Load<const uint8_t*>(cache,0x18);
                if(!data){if(found||Load<void*>(cache,0x20)||Load<void*>(cache,0x28))return false;}
                else {
                    const int ap=Load<int>(cache,0x64),ar=Load<int>(cache,0x68),gp=Load<int>(cache,0x5c),gr=Load<int>(cache,0x60),plane=Load<int>(cache,0x58);
                    if(tipFormat==1u){
                        if(found!=1||ap<=0||ap>16||ar<w*ap||ar>65536)return false;
                        const uint64_t bytes=uint64_t(h)*ar;
                        auto span=BrushOwnedBatch::Span(data,size_t(bytes));
                        if(!span.first||BrushOwnedBatch::Overlap(span,alpha)||BrushOwnedBatch::Overlap(span,rgb))return false;
                        if(readable&&!readable(data,size_t(bytes)))return false;
                        candidate.spans.push_back(span);
                        aa.resize(size_t(r-x-1)*ap+1);
                        for(int yy=y;yy<b;++yy){
                            if(!copy(aa.data(),data+size_t(yy-t)*ar+size_t(x-l)*ap,aa.size()))return false;
                            for(int xx=x;xx<r;++xx)candidate.owned[size_t(yy)*width+xx]=uint32_t(aa[size_t(xx-x)*ap]);
                        }
                    } else {
                        const int minGp=(tipFormat==2u)?3:1;
                        if(found!=1||ap<=0||gp<minGp||ap>16||gp>16||ar<w*ap||gr<w*gp||
                           ar>65536||gr>65536||plane<0||plane>64*1024*1024)return false;
                        auto bytes=(std::max)(uint64_t(h)*ar,uint64_t(plane)+uint64_t(h)*gr);
                        auto span=BrushOwnedBatch::Span(data,size_t(bytes));
                        if(!span.first||BrushOwnedBatch::Overlap(span,alpha)||BrushOwnedBatch::Overlap(span,rgb))return false;
                        if(readable&&!readable(data,size_t(bytes)))return false;
                        candidate.spans.push_back(span);
                        aa.resize(size_t(r-x-1)*ap+1);
                        gg.resize(size_t(r-x-1)*gp+size_t(minGp));
                        for(int yy=y;yy<b;++yy){
                            if(!copy(aa.data(),data+size_t(yy-t)*ar+size_t(x-l)*ap,aa.size())||
                               !copy(gg.data(),data+size_t(plane)+size_t(yy-t)*gr+size_t(x-l)*gp,gg.size()))return false;
                            if(tipFormat==2u){
                                for(int xx=x;xx<r;++xx){
                                    const size_t go=size_t(xx-x)*gp;
                                    candidate.owned[size_t(yy)*width+xx]=
                                        uint32_t(aa[size_t(xx-x)*ap])|
                                        (uint32_t(gg[go+0])<<8)|
                                        (uint32_t(gg[go+1])<<16)|
                                        (uint32_t(gg[go+2])<<24);
                                }
                            } else {
                                for(int xx=x;xx<r;++xx)candidate.owned[size_t(yy)*width+xx]=aa[size_t(xx-x)*ap]|(uint32_t(gg[size_t(xx-x)*gp])<<8);
                            }
                        }
                    }
                }
                candidate.pins.push_back(std::move(pin));x=r;
            }
            if(bandBottom<=y)return false;y=bandBottom;
        }
        // Atomic ownership transfer only after all reads pass. Partial failures
        // unwind pins on this same thread and expose no partial source vector.
        pins.swap(candidate.pins);spans.swap(candidate.spans);owned.swap(candidate.owned);return true;
    }
};
}
