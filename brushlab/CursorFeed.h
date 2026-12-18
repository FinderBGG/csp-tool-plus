#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <stdexcept>
#include <limits>

namespace BrushLabInput {
struct CursorPosition {
    uint64_t session=0,context=0,sequence=0,observedQpc=0;
    int32_t x=0,y=0;bool visible=false;
};
// All payload fields are atomic: unlike a seqlock over plain structs, concurrent
// reads are defined by C++. Seq-cst order makes the two-version test explicit.
// Single producer; at most three reader attempts, never waiting for a writer.
class CursorFeed {
public:
    bool BindWriter(uint64_t thread)noexcept{
        if(!thread)return false;uint64_t expected=0;
        return writer_.compare_exchange_strong(expected,thread)||expected==thread;
    }
    bool Publish(const CursorPosition& p,uint64_t thread)noexcept{
        if(!thread||writer_.load()!=thread)return false;
        ++version_;session_=p.session;context_=p.context;sequence_=p.sequence;time_=p.observedQpc;
        x_=p.visible?p.x:0;y_=p.visible?p.y:0;visible_=p.visible;++version_;return true;
    }
    bool Read(CursorPosition& p)const noexcept{
        for(unsigned retry=0;retry<3;++retry){
            const auto first=version_.load();if(!first||(first&1))continue;
            CursorPosition next{session_.load(),context_.load(),sequence_.load(),time_.load(),x_.load(),y_.load(),visible_.load()};
            if(version_.load()==first){p=next;return true;}
        }return false;
    }
private:
    std::atomic<uint64_t> writer_{0},version_{0},session_{0},context_{0},sequence_{0},time_{0};
    std::atomic<int32_t> x_{0},y_{0};std::atomic<bool> visible_{false};
};

// Owns a supplied premultiplied BGRA image, never an HCURSOR/reader/native pointer.
// A native provider must independently prove that it supplies the true outline.
// XOR/AND cursors are NOT represented by this format and must not be admitted.
struct CursorFrame {
    uint64_t session=0,context=0,generation=0;
    uint32_t width=0,height=0,hotspotX=0,hotspotY=0;
    std::vector<uint32_t> pixels;
    static std::shared_ptr<const CursorFrame> Copy(uint64_t session,uint64_t context,uint64_t generation,
        uint32_t width,uint32_t height,uint32_t hotspotX,uint32_t hotspotY,const uint32_t* source,size_t count){
        if(!session||!context||!generation||!width||!height||width>2048||height>2048||
            hotspotX>=width||hotspotY>=height||size_t(width)*height!=count||!source)
            throw std::invalid_argument("unsupported cursor frame");
        auto frame=std::make_shared<CursorFrame>();
        frame->session=session;frame->context=context;frame->generation=generation;
        frame->width=width;frame->height=height;frame->hotspotX=hotspotX;frame->hotspotY=hotspotY;
        frame->pixels.assign(source,source+count);
        for(auto p:frame->pixels){const auto a=p>>24;
            if((p&255)>a||((p>>8)&255)>a||((p>>16)&255)>a)throw std::invalid_argument("not premultiplied BGRA");}
        return frame;
    }
};
struct Presentation {
    CursorPosition position{};std::shared_ptr<const CursorFrame> frame;
    int32_t left=0,top=0;
};
inline bool PreparePresentation(const CursorFeed& feed,std::shared_ptr<const CursorFrame> frame,
    uint64_t expectedSession,uint64_t expectedContext,uint64_t expectedGeneration,
    uint64_t now,uint64_t maximumAge,Presentation& out)noexcept{
    CursorPosition p{};
    if(!expectedSession||!expectedContext||!expectedGeneration||!frame||!feed.Read(p)||!p.visible||p.session!=expectedSession||p.context!=expectedContext||
        frame->session!=expectedSession||frame->context!=expectedContext||frame->generation!=expectedGeneration||
        p.observedQpc>now||now-p.observedQpc>maximumAge)return false;
    const auto left=int64_t(p.x)-frame->hotspotX,top=int64_t(p.y)-frame->hotspotY;
    if(left<INT32_MIN||left>INT32_MAX||top<INT32_MIN||top>INT32_MAX)return false;
    out={p,std::move(frame),static_cast<int32_t>(left),static_cast<int32_t>(top)};return true;
}
}
