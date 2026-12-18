// Paired in-process row tests. A private delegate switches its active tile,
// moves its cursor and sometimes exposes bitmap bytes that also receive RGB.
#define main OriginalLookupTest
#include "lookup-tests.cpp"
#undef main
#include "OldLookup.h"
#include <algorithm>

namespace {
using BrushSampling::Load;
using BrushSampling::Store;
enum class Route { Wide, Alternating, Unavailable, Outside, Reverse, Unequal };
struct Trial {
    Fixture& f;
    Route route;
    bool reverse, alias;
    unsigned calls=0;
    std::vector<std::array<uint32_t,12>> events;

    uint8_t* tile() const { return f.source.data()+1024*(calls%2); }
    void setTile(int left,int width,bool empty,bool unequal) {
        auto* cache=f.reader.data()+0x38;
        Store<uint8_t*>(cache,0x18,empty?nullptr:tile());
        Store<int>(cache,0x38,left);Store<int>(cache,0x3c,0);
        Store<int>(cache,0x40,left+width);Store<int>(cache,0x44,2);
        Store<int>(cache,0x64,2);Store<int>(cache,0x5c,2);
        Store<int>(cache,0x68,132);Store<int>(cache,0x60,unequal?136:132);
        Store<int>(cache,0x58,1);
    }
    void setup(int first,int color) {
        f.Wire();
        auto* c=f.ctx.data();
        auto* cache=f.reader.data()+0x38;
        int x=reverse?200:37;
        int step=reverse?-16384:16384;
        for(int b:{0x20c,0x21c}){
            Store<int>(c,b,x*32768+8192);
            Store<int>(c,b+4,b==0x20c?0:32768);
            Store<int>(c,b+8,step);Store<int>(c,b+12,0);
        }
        Store<int>(c,0x230,0);Store<int>(c,0x234,0);
        Store<int>(c,0x1e8,1);Store<uint32_t>(c,0x1e0,32768);
        Store<uint32_t>(c,0x24c,61);Store<uint32_t>(c,0x250,12);Store<uint32_t>(c,0x254,199);
        Store<uint32_t>(c,0x25c,color?224:61);Store<uint32_t>(c,0x260,color?156:12);Store<uint32_t>(c,0x264,color?11:199);
        Store<uint8_t*>(cache,0x20,tile());Store<uint8_t*>(cache,0x28,tile()+1);
        if(alias) Store<uint8_t*>(f.cr.data(),0x60,f.source.data()+24);
        // Both the initial refusal and the number of pixels left vary.
        int left=reverse?x-first:x+first-32;
        setTile(left,32,first==0,route==Route::Unequal);
    }
    uint32_t offset(uint8_t* p) const {
        if(!p)return UINT32_MAX;
        const auto delta=reinterpret_cast<uintptr_t>(p)-reinterpret_cast<uintptr_t>(f.source.data());
        Check(delta<f.source.size(),"published pointer outside the fixture");
        return uint32_t(delta);
    }
    void sample(uint32_t& coverage,uint32_t& gray) {
        auto* c=f.ctx.data();auto* cache=f.reader.data()+0x38;
        events.push_back({coverage,gray,Load<uint32_t>(c,0x20c),Load<uint32_t>(c,0x21c),
            Load<uint32_t>(c,0x210),Load<uint32_t>(c,0x220),Load<uint32_t>(cache,8),Load<uint32_t>(cache,12),
            offset(Load<uint8_t*>(cache,0x20)),offset(Load<uint8_t*>(cache,0x28)),
            Load<uint32_t>(f.source.data(),24),Load<uint32_t>(f.rgb.data(),0)});
        ++calls;
        if(route==Route::Reverse && (calls%3)==1) reverse=!reverse;
        const int step=reverse?-16384:16384;
        for(int b:{0x20c,0x21c}){
            Store<uint32_t>(c,b,Load<uint32_t>(c,b)+uint32_t(2*step));
            Store<int>(c,b+8,step);
        }
        const int x=Load<int>(c,0x20c)>>15;
        const int width=route==Route::Alternating && calls%2?7:39;
        const int left=route==Route::Outside?x+84:(reverse?x-width+2:x-1);
        setTile(left,width,route==Route::Unavailable,route==Route::Unequal && calls%2);
        Store<uint8_t*>(cache,0x20,tile()+4);Store<uint8_t*>(cache,0x28,tile()+5);
        coverage=(calls*3701u)%32769u;gray=calls%3?((calls*61u)%256u):992u;
    }
};
static Trial* current;
static void delegate(void* c,uint32_t* coverage,uint32_t* gray) {
    Check(current->f.ctx.data()==c,"unexpected fixture");
    current->sample(*coverage,*gray);
}
static void warm() {
    const BrushRow::ColorPair fresh(BrushRow::PackColor(61,12,199),BrushRow::PackColor(224,156,11));
    const BrushRowOld::ColorPair old(fresh.first,fresh.second);
    for(unsigned i=0;i<3;++i){
        BrushLabLookup::Local().Acquire(fresh,512);LookupOld::Local().Acquire(old,512);
    }
}
}

int main(){try{
    warm();
    unsigned cases=0,delegates=0,differentGroups=0,wideRecovery=0,aliasRecovery=0;
    uint64_t pixels=0;
    for(int length:{1,15,16,17,31,32,33,48,63,80,113})
    for(int first:{0,1,7,15})
    for(Route route:{Route::Wide,Route::Alternating,Route::Unavailable,Route::Outside,Route::Reverse,Route::Unequal})
    for(bool reverse:{false,true})for(bool alias:{false,true})for(int color:{0,1}){
        Fixture a(length),b=a;
        Trial old{a,route,reverse,alias},now{b,route,reverse,alias};
        old.setup(first,color);now.setup(first,color);
        BrushRowOld::Stats sa{};BrushRow::Stats sb{};
        current=&old;
        Check(LookupOld::Try(a.ctx.data(),0,length-1,0,delegate,sa)==BrushRowOld::Refusal::None,"old declined row");
        current=&now;
        Check(BrushLabLookup::Try(b.ctx.data(),0,length-1,0,delegate,sb)==BrushRow::Refusal::None,"new declined row");
        Check(old.events==now.events && old.calls==sa.nativeSample && sa.nativeSample==sb.nativeSample,"delegate state differs");
        Check(sa.resident==sb.resident && sb.resident+sb.nativeSample==unsigned(length),"sample lost or added");
        // Normalize every address in the tile cache, including a null tile.
        for(unsigned off:{0x50u,0x58u,0x60u}){
            Store<uint64_t>(a.reader.data(),off,old.offset(Load<uint8_t*>(a.reader.data(),off)));
            Store<uint64_t>(b.reader.data(),off,now.offset(Load<uint8_t*>(b.reader.data(),off)));
        }
        for(unsigned off:{0x38u,0xb8u,0x148u,0x150u}){
            Store<uint64_t>(a.ctx.data(),off,0);Store<uint64_t>(b.ctx.data(),off,0);
        }
        Check(a.ctx==b.ctx && a.reader==b.reader,"final cursor or tile state differs");
        Check(a.source==b.source && a.alpha==b.alpha && a.rgb==b.rgb && a.paper==b.paper,"pixel or alias differs");
        if(sb.batched!=sa.batched)++differentGroups;
        if(route==Route::Wide && sb.batched>sa.batched)++wideRecovery;
        if(alias && sb.batched>sa.batched)++aliasRecovery;
        delegates+=old.calls;pixels+=length;++cases;
    }
    Check(wideRecovery && aliasRecovery && delegates,"no recovery case exercised");
    std::cout<<"{\"passed\":true,\"cases\":"<<cases<<",\"pixels\":"<<pixels<<",\"delegations\":"<<delegates
             <<",\"different_groups\":"<<differentGroups<<",\"wide_recovery\":"<<wideRecovery<<",\"alias_recovery\":"<<aliasRecovery<<"}";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what();return 1;}}
