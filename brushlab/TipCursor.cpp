#include "TipCursor.h"
#include "GpuBrushOutlineBus.h"
#include "BrushHostAddressProfile.h"
#include "InputTrace.h"
#include "TipShape.h"
#include "TipSource.h"
#include "TipProfile.h"
#include "BrushGpuReaderProfile.h"
#include "BrushHostProfileV2.h"
#include "CursorResource.h"
#include "WindowScope.h"
#include <MinHook.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cwchar>
#include <cstdio>

namespace BrushLabTip {namespace {
using Draw=void(*)(void*,void*,void*,int,void*);
using Generate=void(*)(void*,void*);
using Blit=void(*)(void*,int,int,int,int,void*,int,int,int,int,void*,int);
using InvalidateView=void(*)(void*,const void*);
Draw originalDraw=nullptr;Generate originalGenerate=nullptr;Blit originalBlit=nullptr;InvalidateView originalInvalidateView=nullptr;
uintptr_t base=0;ReaderApi api{};std::atomic<bool> enabled{false};DWORD owner=0;HWND root=nullptr,panel=nullptr;
bool installed=false,installFault=false,ready=false,regenerating=false,nativeOutlineOnCanvas=true;HCURSOR owned=nullptr,blankCopy=nullptr,blankNative=nullptr,logicalPrevious=nullptr;
std::array<HCURSOR,4> acceptedBlanks{};size_t acceptedBlankWrite=0;
std::array<HCURSOR,8> rejectedBlanks{};size_t rejectedBlankWrite=0;
struct ShapeCacheEntry {
    unsigned w=0,h=0;
    uint64_t hashA=0,hashB=0;
    HCURSOR cursor=nullptr;
    uint64_t lastUse=0;
};
std::array<ShapeCacheEntry,8> shapeCache{};
uint64_t shapeCacheClock=0;
void* boundObject=nullptr;void* boundImage=nullptr;void* boundView=nullptr;uint64_t generation=0,boundGeneration=0;
bool hoverPairValid=false,hoverPairOk=false;POINT hoverPairPos{};int64_t hoverPairQpc=0,qpcFreq=0;
std::array<int64_t,8> recentBuildQpcs{};
size_t recentBuildWrite=0;
uint64_t lastGpuSpriteId=0,lastGpuSpriteGen=0;
void* lastGpuSpriteImage=nullptr;
unsigned lastGpuSpriteW=0,lastGpuSpriteH=0;
uint64_t lastGpuVectorId=0,lastGpuVectorGen=0;
void* lastGpuVectorImage=nullptr;
unsigned lastGpuVectorW=0,lastGpuVectorH=0;
void* lastCutoffTipImage=nullptr;
unsigned lastCutoffTipW=0,lastCutoffTipH=0;
uint64_t lastCutoffGeoId=0;
bool cutoffBypassActive=false;
unsigned CountRecentBuildsIn250Ms(int64_t nowQpc)noexcept{
    if(qpcFreq<=0)return 0u;
    const int64_t window=qpcFreq/4; // 250 ms
    unsigned cnt=0u;
    for(int64_t t:recentBuildQpcs){
        if(t>0&&nowQpc>=t&&(nowQpc-t)<=window)++cnt;
    }
    return cnt;
}
void RecordDynamicBuildStamp(int64_t nowQpc)noexcept{
    recentBuildQpcs[recentBuildWrite++&7u]=nowQpc;
}
Status counters{};wchar_t output[1300]{};unsigned logLines=0;
struct AtomicTelemetry {
    std::atomic<bool> ready{false};
    std::atomic<uint64_t> replaced{0},builds{0},cacheHits{0},fallbacks{0},boundaryDeferrals{0},hoverSkipped{0};
    std::atomic<unsigned> width{0},height{0},observedDiameterPx{0};
} atomicTelemetry;
void PublishTelemetry()noexcept{
    atomicTelemetry.ready.store(ready,std::memory_order_relaxed);
    atomicTelemetry.replaced.store(counters.replaced,std::memory_order_relaxed);
    atomicTelemetry.builds.store(counters.builds,std::memory_order_relaxed);
    atomicTelemetry.cacheHits.store(counters.cacheHits,std::memory_order_relaxed);
    atomicTelemetry.fallbacks.store(counters.fallbacks,std::memory_order_relaxed);
    atomicTelemetry.boundaryDeferrals.store(counters.boundaryDeferrals,std::memory_order_relaxed);
    atomicTelemetry.hoverSkipped.store(counters.hoverInvalidationsSkipped,std::memory_order_relaxed);
    atomicTelemetry.width.store(counters.width,std::memory_order_relaxed);
    atomicTelemetry.height.store(counters.height,std::memory_order_relaxed);
}
void ClearRejectedBlanks()noexcept{rejectedBlanks.fill(nullptr);rejectedBlankWrite=0;}
bool IsVerifiedBlank(HCURSOR h)noexcept{
    if(!h)return false;
    if(h==blankNative)return true;
    for(HCURSOR c:acceptedBlanks)if(c==h)return true;
    return false;
}
void HashAlpha128(unsigned w,unsigned h,const uint8_t* data,size_t n,uint64_t& outA,uint64_t& outB)noexcept{
    uint64_t a=14695981039346656037ULL^(uint64_t(w)<<32)^uint64_t(h);
    uint64_t b=0x9e3779b97f4a7c15ULL^(uint64_t(h)<<32)^uint64_t(w)^uint64_t(n);
    for(size_t i=0;i<n;++i){
        const uint64_t v=data[i];
        a=(a^v)*1099511628211ULL;
        b=(b^(v+0x9e3779b97f4a7c15ULL+(b<<6)+(b>>2)))*0xbf58476d1ce4e5b9ULL;
    }
    outA=a;outB=b;
}
ShapeCacheEntry* FindShapeCache(unsigned w,unsigned h,uint64_t hashA,uint64_t hashB)noexcept{
    for(auto& e:shapeCache){
        if(e.cursor&&e.w==w&&e.h==h&&e.hashA==hashA&&e.hashB==hashB){
            e.lastUse=++shapeCacheClock;
            return &e;
        }
    }
    return nullptr;
}
bool InShapeCache(HCURSOR c)noexcept{
    if(!c)return false;
    for(const auto& e:shapeCache)if(e.cursor==c)return true;
    return false;
}
void InsertShapeCache(unsigned w,unsigned h,uint64_t hashA,uint64_t hashB,HCURSOR cursor)noexcept{
    if(!cursor)return;
    ShapeCacheEntry* victim=nullptr;
    for(auto& e:shapeCache){
        if(!e.cursor){victim=&e;break;}
        if(e.cursor==owned)continue;
        if(!victim||e.lastUse<victim->lastUse)victim=&e;
    }
    if(!victim)return;
    if(victim->cursor&&victim->cursor!=owned)DestroyCursor(victim->cursor);
    *victim={w,h,hashA,hashB,cursor,++shapeCacheClock};
}
unsigned rejection=0,frameReason=0;int lastBlitW=0,lastBlitH=0;HCURSOR rejectedCursor=nullptr;
struct CanvasEvidence {unsigned reason=0;POINT position{},origin{};RECT client{};HWND foreground=nullptr,foregroundRoot=nullptr,hit=nullptr;DWORD hitThread=0,hitPid=0;int awareness=-1;};
CanvasEvidence canvasEvidence{};unsigned loggedCanvasReason=~0u,loggedRejectionBits=0,loggedFrameReason=0;
thread_local void* drawing=nullptr;thread_local void* drawingDc=nullptr;thread_local unsigned nested=0;thread_local bool replacedInScope=false,tempFallbackInScope=false;
struct LastError {DWORD value=GetLastError();~LastError(){SetLastError(value);}};
bool Read(void* d,const void* s,size_t n)noexcept{if(!d||!s)return false;__try{std::memcpy(d,s,n);return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
template<class T>bool Field(const void* p,size_t offset,T& value)noexcept{return Read(&value,static_cast<const uint8_t*>(p)+offset,sizeof value);}
// Owner-thread cumulative wall timing. Nested categories overlap; do not sum.
struct Cost {uint64_t calls=0,ticks=0,maximum=0;};
Cost costs[8]{};uint64_t hostDuplicateSkips=0,classCursorRestores=0,classCursorHandled=0;
struct CostScope {unsigned index;LARGE_INTEGER begin{};
    explicit CostScope(unsigned i):index(i){if(enabled.load(std::memory_order_relaxed)){LastError saved;QueryPerformanceCounter(&begin);}}
    ~CostScope(){if(!begin.QuadPart)return;LastError saved;LARGE_INTEGER end{};QueryPerformanceCounter(&end);auto n=uint64_t(end.QuadPart-begin.QuadPart);auto& c=costs[index];++c.calls;c.ticks+=n;if(n>c.maximum)c.maximum=n;}
};
void LogCosts()noexcept{
    if(!output[0]||logLines>=128)return;++logLines;wchar_t path[1500]{};swprintf_s(path,L"%s\\tip-%lu.jsonl",output,GetCurrentProcessId());FILE* f=nullptr;if(_wfopen_s(&f,path,L"ab")||!f)return;
    LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);
    fprintf(f,"{\"event\":\"costs\",\"qpc_frequency\":%lld,\"inclusive_wall_ticks\":true,\"host_duplicate_skips\":%llu,\"hover_invalidations_skipped\":%llu,\"categories\":{",freq.QuadPart,hostDuplicateSkips,counters.hoverInvalidationsSkipped);
    constexpr const char* names[]={"canvas","window_hit","frame","build","replacement","host_set","select","host_original"};
    for(unsigned i=0;i<8;++i)fprintf(f,"%s\"%s\":{\"calls\":%llu,\"ticks\":%llu,\"max_ticks\":%llu}",i?",":"",names[i],costs[i].calls,costs[i].ticks,costs[i].maximum);
    fprintf(f,"},\"class_cursor_restores\":%llu,\"class_cursor_handled_before_default\":%llu}\n",classCursorRestores,classCursorHandled);fclose(f);
}
void Log(const char* event)noexcept{
    if(!output[0]||logLines>=128)return;++logLines;wchar_t path[1500]{};
    swprintf_s(path,L"%s\\tip-%lu.jsonl",output,GetCurrentProcessId());FILE* f=nullptr;if(_wfopen_s(&f,path,L"ab")||!f)return;
    LARGE_INTEGER q{};QueryPerformanceCounter(&q);
    fprintf(f,"{\"event\":\"%s\",\"pid\":%lu,\"owner_thread\":%lu,\"qpc\":%lld,\"enabled\":%s,\"ready\":%s,\"scopes\":%llu,\"blits\":%llu,\"replaced\":%llu,\"fallbacks\":%llu,\"boundary_deferrals\":%llu,\"builds\":%llu,\"cache_hits\":%llu,\"invalidations\":%llu,\"failures\":%llu,\"hover_invalidations_skipped\":%llu,\"width\":%u,\"height\":%u,\"reject_bits\":%u,\"frame_reason\":%u,\"blit_dim\":[%d,%d],\"rejected_cursor\":\"%llu\",\"canvas_reason\":%u,\"pointer\":[%ld,%ld],\"origin\":[%ld,%ld],\"client\":[%ld,%ld,%ld,%ld],\"root\":\"%llu\",\"foreground\":\"%llu\",\"foreground_root\":\"%llu\",\"hit\":\"%llu\",\"hit_thread\":%lu,\"hit_pid\":%lu,\"dpi_awareness\":%d,\"input_replayed\":false,\"native_brush_consumer_changed\":false}\n",event,GetCurrentProcessId(),owner,q.QuadPart,enabled.load()?"true":"false",ready?"true":"false",counters.scopes,counters.blits,counters.replaced,counters.fallbacks,counters.boundaryDeferrals,counters.builds,counters.cacheHits,counters.invalidations,counters.failures,counters.hoverInvalidationsSkipped,counters.width,counters.height,rejection,frameReason,lastBlitW,lastBlitH,reinterpret_cast<uint64_t>(rejectedCursor),canvasEvidence.reason,canvasEvidence.position.x,canvasEvidence.position.y,canvasEvidence.origin.x,canvasEvidence.origin.y,canvasEvidence.client.left,canvasEvidence.client.top,canvasEvidence.client.right,canvasEvidence.client.bottom,reinterpret_cast<uint64_t>(root),reinterpret_cast<uint64_t>(canvasEvidence.foreground),reinterpret_cast<uint64_t>(canvasEvidence.foregroundRoot),reinterpret_cast<uint64_t>(canvasEvidence.hit),canvasEvidence.hitThread,canvasEvidence.hitPid,canvasEvidence.awareness);fclose(f);
}
bool Owner()noexcept{return owner&&GetCurrentThreadId()==owner;}
bool ModifiersHeld()noexcept{
    return (GetAsyncKeyState(VK_CONTROL)&0x8000)||(GetAsyncKeyState(VK_MENU)&0x8000)||(GetAsyncKeyState(VK_SHIFT)&0x8000);
}
bool Canvas(unsigned=0,unsigned=0)noexcept{
    CostScope timing(0);
    canvasEvidence={};auto& e=canvasEvidence;e.awareness=GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext());
    auto reject=[&](unsigned reason){e.reason=reason;return false;};
    if(!Owner()||!root||!IsWindow(root))return reject(1);POINT p{};if(!GetCursorPos(&p))return reject(2);e.position=p;
    DWORD pid=0;HWND foreground=GetForegroundWindow();e.foreground=foreground;GetWindowThreadProcessId(foreground,&pid);e.foregroundRoot=BrushLabInput::RootOwner(foreground);
    if(pid!=GetCurrentProcessId()||e.foregroundRoot!=root)return reject(3);
    if(ModifiersHeld())return reject(10);
    HWND hit=nullptr;{CostScope timingHit(1);hit=WindowFromPoint(p);if(hit==root)hit=BrushLabInput::CanvasDescendant(root,p,owner);}
    e.hit=hit;if(!hit||hit==panel||IsChild(panel,hit))return reject(4);
    e.hitThread=GetWindowThreadProcessId(hit,&pid);e.hitPid=pid;if(e.hitThread!=owner||pid!=GetCurrentProcessId())return reject(5);
    wchar_t name[128]{};if(!GetClassNameW(hit,name,_countof(name)))return reject(6);
    RECT client{};POINT origin{};if(!GetClientRect(hit,&client)||!ClientToScreen(hit,&origin))return reject(7);e.client=client;e.origin=origin;
    // Phase 3.1: Require only the pointer hotspot inside canvas client rect
    // (eliminates the width/2 edge deadzone flicker while panels/toolbars still
    // immediately fail hit/class checks and revert to system arrow).
    if(p.x<origin.x||p.y<origin.y||p.x>=int64_t(origin.x)+client.right||p.y>=int64_t(origin.y)+client.bottom)return reject(8);
    if(!BrushLabInput::IsCanvasWindowMatch(hit,root,name))return reject(9);
    if(ModifiersHeld())return reject(10);return true;
}
void Restore()noexcept{if(owned&&GetCursor()==owned&&blankCopy)SetCursor(blankCopy);}
void Fallback()noexcept{ready=false;regenerating=false;cutoffBypassActive=false;hoverPairValid=false;BrushLabOutlineBus::ClearOutline();Restore();PublishTelemetry();}
void Invalidate()noexcept{ready=false;regenerating=false;cutoffBypassActive=false;hoverPairValid=false;BrushLabOutlineBus::ClearOutline();Restore();++generation;++counters.invalidations;PublishTelemetry();}
bool AcceptBlank(HCURSOR cursor){
    if(!cursor)return false;
    if(cursor==owned||cursor==blankCopy)return true;
    if(IsVerifiedBlank(cursor)&&blankCopy){blankNative=cursor;return true;}
    for(HCURSOR r:rejectedBlanks)if(r==cursor)return false;
    auto copy=static_cast<HCURSOR>(CopyIcon(cursor));if(!copy)return false;
    const auto inspected=BrushLabCursorResource::Inspect(copy);
    if(!inspected.valid||!inspected.transparentOnBoth){
        DestroyCursor(copy);
        rejectedBlanks[rejectedBlankWrite++&7u]=cursor;
        return false;
    }
    ClearRejectedBlanks();
    acceptedBlanks[acceptedBlankWrite++&3u]=cursor;
    auto old=blankCopy;blankCopy=copy;blankNative=cursor;logicalPrevious=cursor;
    if(old){if(GetCursor()==old)SetCursor(copy);DestroyCursor(old);}return true;
}
bool IsUdmTipLayout() noexcept {
    const auto fam=BrushLabProfileV2::Active().hostFamily;
    return fam==CspProfileV2::HostFamily::UdmPro||fam==CspProfileV2::HostFamily::UdmEx;
}
bool Frame(void* self,void* image,void* dc,int w,int h,int sx,int sy,int sw,int sh,void* tint,int mode,unsigned maxDim=MaxCursorDimension,unsigned* outReason=nullptr)noexcept{
    uintptr_t type=0,dcType=0,imageType=0;void* expected=nullptr;
    CostScope timing(2);uint32_t color[3]{};int a0=0,backend=0,dirty=0;int dimensions[2]{};uint32_t format=0;
    const auto& tip=BrushLabProfileV2::Active().tip;
    const bool udm=IsUdmTipLayout();
    const size_t a0Off=udm?0x98u:0xa0u,dirtyOff=udm?0x1b8u:0x1c8u,backendOff=udm?0x1bcu:0x1d0u;
    unsigned r=0;
    if(!self||mode!=3)r|=1u;
    if(w<=0||h<=0||static_cast<unsigned>(w)>maxDim||static_cast<unsigned>(h)>maxDim)r|=2u;
    if(sx!=0||sy!=0||w!=sw||h!=sh)r|=4u;
    if(!r){
        if(!Field(self,0,type)||type!=base+tip.SelfVtable||!Field(self,0x50,expected)||expected!=image)r|=8u;
        if(!Field(self,a0Off,a0)||a0!=0)r|=16u;
        if(!Field(self,backendOff,backend)||backend!=0)r|=32u;
        if(!Field(self,dirtyOff,dirty)||dirty!=0)r|=64u;
        if(!Field(dc,0,dcType)||dcType!=base+tip.DcVtable||!Field(image,0,imageType)||imageType!=base+tip.ImageVtable)r|=128u;
        if(!Read(dimensions,static_cast<const uint8_t*>(image)+0x60,sizeof dimensions)||dimensions[0]!=w||dimensions[1]!=h||!Field(image,0x98,format)||format!=33)r|=256u;
        if(!Read(color,tint,sizeof color)||color[0]!=0x55555555||color[1]!=0x55555555||color[2]!=0x55555555)r|=512u;
    }
    if(outReason)*outReason=r;
    return r==0u;
}
bool Build(void* self,void* image,void* view,unsigned w,unsigned h){
    CostScope timing(3);
    const uint64_t genBefore=generation;
    std::vector<uint8_t> alpha(size_t(w)*h);if(!SafeLockedAlpha(api,image,w,h,Read,alpha.data()))return false;
    if(!enabled.load(std::memory_order_relaxed)||!Owner()||drawing!=self||generation!=genBefore)return false;
    uint64_t hashA=0,hashB=0;
    HashAlpha128(w,h,alpha.data(),alpha.size(),hashA,hashB);
    if(auto* cached=FindShapeCache(w,h,hashA,hashB)){
        HCURSOR old=owned;
        owned=cached->cursor;boundObject=self;boundImage=image;boundView=view;boundGeneration=generation;
        counters.width=w;counters.height=h;++counters.builds;++counters.cacheHits;ready=true;regenerating=false;
        {CostScope selectTiming(6);SetCursor(owned);}
        if(old&&old!=owned&&!InShapeCache(old))DestroyCursor(old);
        return true;
    }
    Shape shape;if(!Shape::Make(w,h,w/2,h/2,alpha.data(),alpha.size(),0x555555,shape))return false;
    auto created=CreateShapeCursor(shape);if(!created)return false;
    LARGE_INTEGER buildQpc{};QueryPerformanceCounter(&buildQpc);RecordDynamicBuildStamp(buildQpc.QuadPart);
    if(!enabled.load(std::memory_order_relaxed)||!Owner()||drawing!=self||generation!=genBefore){DestroyCursor(created);return false;}
    auto old=owned;owned=created;boundObject=self;boundImage=image;boundView=view;boundGeneration=generation;
    InsertShapeCache(w,h,hashA,hashB,created);
    counters.width=w;counters.height=h;++counters.builds;ready=true;regenerating=false;
    // Select before retiring any uncached old owned resource; no selected handle is freed.
    {CostScope selectTiming(6);SetCursor(owned);}if(old&&old!=owned&&!InShapeCache(old))DestroyCursor(old);return true;
}
bool TryReplace(void* dc,int x,int y,int w,int h,void* image,int sx,int sy,int sw,int sh,void* tint,int mode)noexcept{
    if(!drawing||nested!=1||!enabled.load(std::memory_order_relaxed)||!Owner())return false;++counters.blits;
    // Fast zero-overhead handoff during modifier-key drags (e.g., Ctrl+Alt+drag brush resize,
    // Alt eyedropper, Shift straight-line): avoid SEH reads, WindowFromPoint, CreateIconIndirect,
    // vector re-extraction, or repeated ClearOutline/Log churn so modifier resize stays 100% smooth!
    if(ModifiersHeld()){
        canvasEvidence={};canvasEvidence.reason=10u;rejection=2u;
        if(ready||regenerating||cutoffBypassActive||!nativeOutlineOnCanvas){
            Fallback();
        }else{
            BrushLabOutlineBus::ClearOutline();
        }
        tempFallbackInScope=true;
        ++counters.boundaryDeferrals;
        PublishTelemetry();
        return false;
    }
    CostScope timing(4);POINT nativePosition{};
    const uint64_t genBefore=generation;void* const drawSelf=drawing;void* const drawDc=drawingDc;
    // Phase 9B + 18: DirectComposition GPU vector outline ONLY above CSP's 2500px (0x9c4) cutoff!
    // <=1024px uses 1:1 pixel-exact HCURSOR (+ 8-slot shapeCache + hover invalidation skip);
    // 1025..2500px lets CSP's 1:1 exact native blit draw with zero distortion or circle fallback.
    LARGE_INTEGER nowQpc{};QueryPerformanceCounter(&nowQpc);
    const unsigned uw = (w > 0) ? static_cast<unsigned>(w) : 0u;
    const unsigned uh = (h > 0) ? static_cast<unsigned>(h) : 0u;
    const unsigned recentBuilds = CountRecentBuildsIn250Ms(nowQpc.QuadPart);
    const bool useGpuOutline = BrushLabOutlineBus::ShouldUseGpuOutline(
        uw, uh, BrushLabOutlineBus::IsConsumerEnabled(), recentBuilds, MaxGpuOutlineDimension);
    const bool oversized1024 = (uw > MaxCursorDimension || uh > MaxCursorDimension);
    if (useGpuOutline) {
        const unsigned ovRej = (dc!=drawDc?1u:0u)|(!Canvas(uw,uh)?2u:0u)|
            (!Frame(drawSelf,image,dc,w,h,sx,sy,sw,sh,tint,mode,MaxGpuOutlineDimension)?4u:0u)|
            (!Field(drawSelf,0x18,nativePosition)||int64_t(nativePosition.x)-x!=w/2||int64_t(nativePosition.y)-y!=h/2?8u:0u);
        if (!enabled.load(std::memory_order_relaxed)||!Owner()||drawing!=drawSelf||drawingDc!=drawDc||nested!=1||generation!=genBefore) {
            return false;
        }
        if (ovRej == 0u && canvasEvidence.hit && AcceptBlank(GetCursor())) {
            uint64_t spriteId = 0u;
            uint64_t vectorGeoId = 0u;
            if (lastGpuVectorId != 0u && lastGpuVectorImage == image &&
                lastGpuVectorW == uw && lastGpuVectorH == uh && lastGpuVectorGen == generation &&
                BrushLabOutlineBus::HasOutlineVector(lastGpuVectorId)) {
                vectorGeoId = lastGpuVectorId;
            } else if (uw <= 4096u && uh <= 4096u) {
                try {
                    const unsigned maxDim = (uw > uh) ? uw : uh;
                    unsigned dstW = uw, dstH = uh;
                    if (maxDim > BrushLabOutlineBus::kGpuOutlineMaxVectorDim) {
                        dstW = static_cast<unsigned>((uint64_t(uw) * BrushLabOutlineBus::kGpuOutlineMaxVectorDim + maxDim - 1u) / maxDim);
                        dstH = static_cast<unsigned>((uint64_t(uh) * BrushLabOutlineBus::kGpuOutlineMaxVectorDim + maxDim - 1u) / maxDim);
                        dstW = std::clamp(dstW, 1u, BrushLabOutlineBus::kGpuOutlineMaxVectorDim);
                        dstH = std::clamp(dstH, 1u, BrushLabOutlineBus::kGpuOutlineMaxVectorDim);
                    }
                    std::vector<uint8_t> smallAlpha(size_t(dstW) * size_t(dstH));
                    if (SafeLockedAlphaDownsampled(api, image, uw, uh, dstW, dstH, Read, smallAlpha.data()) &&
                        enabled.load(std::memory_order_relaxed) && Owner() && drawing == drawSelf && generation == genBefore) {
                        uint64_t hA = 0u, hB = 0u;
                        HashAlpha128(dstW, dstH, smallAlpha.data(), smallAlpha.size(), hA, hB);
                        const uint64_t candId = (hA ^ (hB * 0x9e3779b97f4a7c15ULL)) ? (hA ^ (hB * 0x9e3779b97f4a7c15ULL)) : 1ULL;
                        if (!BrushLabOutlineBus::HasOutlineVector(candId)) {
                            BrushLabOutlineBus::OutlineVectorData vec{};
                            if (BrushLabOutlineBus::BuildOutlineVectorFromAlpha(dstW, dstH, smallAlpha.data(), smallAlpha.size(), candId, vec)) {
                                BrushLabOutlineBus::PublishOutlineVector(vec);
                            }
                        }
                        if (BrushLabOutlineBus::HasOutlineVector(candId)) {
                            lastGpuVectorId = candId;
                            lastGpuVectorImage = image;
                            lastGpuVectorW = uw;
                            lastGpuVectorH = uh;
                            lastGpuVectorGen = generation;
                            vectorGeoId = candId;
                        }
                    }
                } catch (...) {}
            }
            // Never publish an empty geometry/sprite that would flash a fallback circle!
            if (vectorGeoId != 0u || spriteId != 0u) {
                const float cx = float(canvasEvidence.position.x - canvasEvidence.origin.x);
                const float cy = float(canvasEvidence.position.y - canvasEvidence.origin.y);
                cutoffBypassActive = false;
                BrushLabOutlineBus::PublishOutline(
                    canvasEvidence.hit, cx, cy, float(w) * 0.5f, float(h) * 0.5f, true, 0.0f, spriteId, false, vectorGeoId, false);
                if (BrushLabOutlineBus::IsConsumerReady(canvasEvidence.hit)) {
                    if (blankCopy && GetCursor() != blankCopy) { CostScope selectTiming(6); SetCursor(blankCopy); }
                    ready = false; regenerating = false; nativeOutlineOnCanvas = false; hoverPairValid = false;
                    counters.width = uw; counters.height = uh;
                    ++counters.replaced;
                    BrushLabOutlineBus::RecordOversizedReplacement();
                    PublishTelemetry();
                    replacedInScope = true; BrushLabInputTrace::TipDisplayReplaced();
                    return true;
                }
                tempFallbackInScope = true;
                return false;
            }
        }
        BrushLabOutlineBus::ClearOutline();
        if (oversized1024) {
            if (ready || regenerating || cutoffBypassActive) Fallback();
            tempFallbackInScope = true;
            return false;
        }
    }
    // 1025..2500px: cleanly pass through to CSP's native 1:1 exact outline without invalidation/log churn.
    if (oversized1024) {
        if (ready || regenerating || cutoffBypassActive) Fallback();
        else BrushLabOutlineBus::ClearOutline();
        tempFallbackInScope = true;
        ++counters.boundaryDeferrals;
        PublishTelemetry();
        return false;
    }
    // Validate the exact hotspot against the native destination; never infer
    // an offset from the asynchronous current system pointer position.
    lastBlitW=w;lastBlitH=h;frameReason=0;
    rejection=(dc!=drawDc?1u:0u)|(!Canvas(static_cast<unsigned>(w),static_cast<unsigned>(h))?2u:0u)|
        (!Frame(drawSelf,image,dc,w,h,sx,sy,sw,sh,tint,mode,MaxCursorDimension,&frameReason)?4u:0u)|
        (!Field(drawSelf,0x18,nativePosition)||int64_t(nativePosition.x)-x!=w/2||int64_t(nativePosition.y)-y!=h/2?8u:0u);
    // Reentrancy guard: WindowFromPoint inside Canvas() can pump WM_NCHITTEST.
    if(!enabled.load(std::memory_order_relaxed)||!Owner()||drawing!=drawSelf||drawingDc!=drawDc||nested!=1||generation!=genBefore){
        return false;
    }
    if(rejection){
        const bool intentionalBoundary=(rejection==2u)&&
            (canvasEvidence.reason==4||canvasEvidence.reason==8||canvasEvidence.reason==9||canvasEvidence.reason==10);
        if(rejection==2u){Fallback();tempFallbackInScope=true;}else Invalidate();
        if(intentionalBoundary)++counters.boundaryDeferrals;
        else ++counters.fallbacks;
        PublishTelemetry();
        if(!intentionalBoundary&&(counters.fallbacks<=3||((rejection&~loggedRejectionBits)!=0)||((rejection&2)&&loggedCanvasReason!=canvasEvidence.reason)||((rejection&4)&&((frameReason&~loggedFrameReason)!=0)))){loggedRejectionBits|=rejection;loggedCanvasReason=canvasEvidence.reason;loggedFrameReason|=frameReason;Log("frame_rejected");}
        return false;
    }
    try{
        rejectedCursor=GetCursor();if(!AcceptBlank(rejectedCursor)){rejection=16;Fallback();tempFallbackInScope=true;++counters.fallbacks;PublishTelemetry();if(counters.fallbacks<=3)Log("cursor_rejected");return false;}
        void* currentView=nullptr;Field(drawSelf,0x40,currentView);
        const bool cacheValid=owned&&boundObject==drawSelf&&boundImage==image&&boundGeneration==generation&&counters.width==static_cast<unsigned>(w)&&counters.height==static_cast<unsigned>(h);
        if(!cacheValid){
            if(!Build(drawSelf,image,currentView,static_cast<unsigned>(w),static_cast<unsigned>(h))){Invalidate();++counters.failures;return false;}
        }
        // Build already selects its new resource. A stable selected owned
        // cursor also needs no second selection; native resets still restore it.
        else {boundView=currentView;ready=true;regenerating=false;if(rejectedCursor!=owned){CostScope selectTiming(6);SetCursor(owned);}}
        BrushLabOutlineBus::ClearOutline();
        nativeOutlineOnCanvas=false;hoverPairValid=false;++counters.replaced;PublishTelemetry();replacedInScope=true;BrushLabInputTrace::TipDisplayReplaced();return true;
    }catch(...){Invalidate();++counters.failures;return false;}
}
// Phase 18: Bypass CSP/UDM's hardcoded 2500px (0x9c4) outline kill switch!
// When zoom * brushSize > 2500px, CSP sets drawOutlineFlag = 0 (self + base + 0x88) and
// skips rasterizing self+0x50, yet still populates TipOutlineData (vectorPoly at base+0x70
// or source tipImg at base+0x18 + exact 2x3 screen affine matrix at base+0x28).
bool TryPublishCutoffOutline(void* self) noexcept {
    if (!self || !enabled.load(std::memory_order_relaxed) || !Owner() ||
        !BrushLabOutlineBus::IsConsumerEnabled() || ModifiersHeld()) {
        return false;
    }
    const auto& tip = BrushLabProfileV2::Active().tip;
    uintptr_t type = 0;
    if (!Field(self, 0, type) || type != base + tip.SelfVtable) return false;
    const bool udm = IsUdmTipLayout();
    const size_t a0Off = udm ? 0x98u : 0xa0u;
    const size_t backendOff = udm ? 0x1bcu : 0x1d0u;
    const size_t tipBase = udm ? 0x118u : 0x128u;
    const size_t tipImgOff = tipBase + 0x18u;
    const size_t matOff = tipBase + 0x28u;
    const size_t hasPolyOff = tipBase + 0x68u;
    const size_t polyVecOff = tipBase + 0x70u;
    const size_t drawFlagOff = tipBase + 0x88u;

    int a0 = 0, backend = 0, drawFlag = 1;
    if (!Field(self, a0Off, a0) || a0 != 0 ||
        !Field(self, backendOff, backend) || backend != 0 ||
        !Field(self, drawFlagOff, drawFlag) || drawFlag != 0) {
        return false;
    }
    if (!Canvas() || !canvasEvidence.hit) return false;
    const float cx = float(canvasEvidence.position.x - canvasEvidence.origin.x);
    const float cy = float(canvasEvidence.position.y - canvasEvidence.origin.y);

    // Case A: CSP already computed the unclamped screen-space vector polygon before hitting 0x9c4!
    int hasPoly = 0;
    if (Field(self, hasPolyOff, hasPoly) && hasPoly != 0) {
        const double* polyPtrs[2]{};
        if (Read(polyPtrs, static_cast<const uint8_t*>(self) + polyVecOff, sizeof(polyPtrs)) &&
            polyPtrs[0] != nullptr && polyPtrs[1] > polyPtrs[0]) {
            const uintptr_t byteLen = reinterpret_cast<uintptr_t>(polyPtrs[1]) - reinterpret_cast<uintptr_t>(polyPtrs[0]);
            if (byteLen >= 64u && (byteLen % 16u) == 0u) {
                const size_t vCount = byteLen / 16u;
                if (vCount >= 4u && vCount <= 8192u) {
                    try {
                        std::vector<double> xy(vCount * 2u);
                        if (Read(xy.data(), polyPtrs[0], byteLen)) {
                            uint64_t hA = 0u, hB = 0u;
                            HashAlpha128(static_cast<unsigned>(vCount), 2u,
                                         reinterpret_cast<const uint8_t*>(xy.data()), byteLen, hA, hB);
                            const uint64_t geoId = (hA ^ (hB * 0x9e3779b97f4a7c15ULL)) ? (hA ^ (hB * 0x9e3779b97f4a7c15ULL)) : 2ULL;
                            BrushLabOutlineBus::OutlineVectorData vec{};
                            float spanW = 0.0f, spanH = 0.0f;
                            if (BrushLabOutlineBus::BuildOutlineVectorFromScreenPoly(xy.data(), vCount, geoId, vec, spanW, spanH)) {
                                const float maxSpan = (spanW > spanH) ? spanW : spanH;
                                if (maxSpan > 2400.0f && maxSpan <= float(MaxGpuOutlineDimension)) {
                                    if (!BrushLabOutlineBus::HasOutlineVector(geoId)) {
                                        BrushLabOutlineBus::PublishOutlineVector(vec);
                                    }
                                    BrushLabOutlineBus::PublishOutline(
                                        canvasEvidence.hit, cx, cy, spanW * 0.5f, spanH * 0.5f,
                                        true, 0.0f, 0u, false, geoId, true);
                                    if (AcceptBlank(GetCursor()) && blankCopy && GetCursor() != blankCopy) {
                                        CostScope selectTiming(6);
                                        SetCursor(blankCopy);
                                    }
                                    const unsigned uw = static_cast<unsigned>(std::lround(spanW));
                                    const unsigned uh = static_cast<unsigned>(std::lround(spanH));
                                    atomicTelemetry.observedDiameterPx.store((uw > uh) ? uw : uh, std::memory_order_relaxed);
                                    counters.width = uw; counters.height = uh;
                                    ++counters.replaced;
                                    ready = false; regenerating = false; cutoffBypassActive = true;
                                    nativeOutlineOnCanvas = false; hoverPairValid = false;
                                    BrushLabOutlineBus::RecordCutoffBypassReplacement();
                                    PublishTelemetry();
                                    return true;
                                }
                            }
                        }
                    } catch (...) {}
                }
            }
        }
    }

    // Case B: Custom image tip (self + tipBase + 0x18) + exact 2x3 screen affine matrix (base + 0x28)!
    void* tipImg = nullptr;
    if (Field(self, tipImgOff, tipImg) && tipImg != nullptr) {
        uintptr_t imgType = 0;
        int dims[2]{};
        double mat[6]{};
        if (Field(tipImg, 0, imgType) && imgType == base + tip.ImageVtable &&
            Read(dims, static_cast<const uint8_t*>(tipImg) + 0x60, sizeof(dims)) &&
            dims[0] >= 1 && dims[0] <= 4096 && dims[1] >= 1 && dims[1] <= 4096 &&
            Read(mat, static_cast<const uint8_t*>(self) + matOff, sizeof(mat))) {
            bool allFinite = true;
            for (double v : mat) if (!std::isfinite(v)) { allFinite = false; break; }
            if (allFinite) {
                const double m11 = double(dims[0]) * mat[0];
                const double m12 = double(dims[0]) * mat[3];
                const double m21 = double(dims[1]) * mat[1];
                const double m22 = double(dims[1]) * mat[4];
                const double scrW = std::fabs(m11) + std::fabs(m21);
                const double scrH = std::fabs(m12) + std::fabs(m22);
                const double maxSpan = (scrW > scrH) ? scrW : scrH;
                if (maxSpan > 2400.0 && maxSpan <= double(MaxGpuOutlineDimension)) {
                    uint64_t geoId = 0u;
                    const unsigned tw = static_cast<unsigned>(dims[0]);
                    const unsigned th = static_cast<unsigned>(dims[1]);
                    if (lastCutoffGeoId != 0u && lastCutoffTipImage == tipImg &&
                        lastCutoffTipW == tw && lastCutoffTipH == th &&
                        BrushLabOutlineBus::HasOutlineVector(lastCutoffGeoId)) {
                        geoId = lastCutoffGeoId;
                    } else {
                        try {
                            const unsigned tMax = (tw > th) ? tw : th;
                            unsigned dstW = tw, dstH = th;
                            if (tMax > BrushLabOutlineBus::kGpuOutlineMaxVectorDim) {
                                dstW = static_cast<unsigned>((uint64_t(tw) * BrushLabOutlineBus::kGpuOutlineMaxVectorDim + tMax - 1u) / tMax);
                                dstH = static_cast<unsigned>((uint64_t(th) * BrushLabOutlineBus::kGpuOutlineMaxVectorDim + tMax - 1u) / tMax);
                                dstW = std::clamp(dstW, 1u, BrushLabOutlineBus::kGpuOutlineMaxVectorDim);
                                dstH = std::clamp(dstH, 1u, BrushLabOutlineBus::kGpuOutlineMaxVectorDim);
                            }
                            std::vector<uint8_t> smallAlpha(size_t(dstW) * size_t(dstH));
                            if (SafeLockedAlphaDownsampled(api, tipImg, tw, th, dstW, dstH, Read, smallAlpha.data())) {
                                uint64_t hA = 0u, hB = 0u;
                                HashAlpha128(dstW, dstH, smallAlpha.data(), smallAlpha.size(), hA, hB);
                                const uint64_t candId = (hA ^ (hB * 0x9e3779b97f4a7c15ULL)) ? (hA ^ (hB * 0x9e3779b97f4a7c15ULL)) : 3ULL;
                                if (!BrushLabOutlineBus::HasOutlineVector(candId)) {
                                    BrushLabOutlineBus::OutlineVectorData vec{};
                                    if (BrushLabOutlineBus::BuildOutlineVectorFromAlpha(dstW, dstH, smallAlpha.data(), smallAlpha.size(), candId, vec)) {
                                        BrushLabOutlineBus::PublishOutlineVector(vec);
                                    }
                                }
                                if (BrushLabOutlineBus::HasOutlineVector(candId)) {
                                    lastCutoffTipImage = tipImg;
                                    lastCutoffTipW = tw;
                                    lastCutoffTipH = th;
                                    lastCutoffGeoId = candId;
                                    geoId = candId;
                                }
                            }
                        } catch (...) {}
                    }
                    if (geoId == 0u) {
                        // Never flash a synthetic circle when real tip geometry extraction fails!
                        return false;
                    }
                    BrushLabOutlineBus::PublishAffineOutline(
                        canvasEvidence.hit, cx, cy, float(scrW * 0.5), float(scrH * 0.5),
                        float(m11), float(m12), float(m21), float(m22), geoId, true);
                    if (AcceptBlank(GetCursor()) && blankCopy && GetCursor() != blankCopy) {
                        CostScope selectTiming(6);
                        SetCursor(blankCopy);
                    }
                    const unsigned uw = static_cast<unsigned>(std::lround(scrW));
                    const unsigned uh = static_cast<unsigned>(std::lround(scrH));
                    atomicTelemetry.observedDiameterPx.store((uw > uh) ? uw : uh, std::memory_order_relaxed);
                    counters.width = uw; counters.height = uh;
                    ++counters.replaced;
                    ready = false; regenerating = false; cutoffBypassActive = true;
                    nativeOutlineOnCanvas = false; hoverPairValid = false;
                    BrushLabOutlineBus::RecordCutoffBypassReplacement();
                    PublishTelemetry();
                    return true;
                }
            }
        }
    }
    return false;
}
void BlitCore(uintptr_t caller,void* dc,int x,int y,int w,int h,void* image,int sx,int sy,int sw,int sh,void* tint,int mode){
    const DWORD error=GetLastError();
    const auto blitCaller=BrushLabProfileV2::Active().tip.BlitCallerReturn;
    if(caller==base+blitCaller&&w>0&&h>0&&static_cast<unsigned>(w)<=MaxGpuOutlineDimension&&static_cast<unsigned>(h)<=MaxGpuOutlineDimension){
        const unsigned diam=(w>h)?static_cast<unsigned>(w):static_cast<unsigned>(h);
        atomicTelemetry.observedDiameterPx.store(diam,std::memory_order_relaxed);
    }
    if(caller==base+blitCaller&&TryReplace(dc,x,y,w,h,image,sx,sy,sw,sh,tint,mode)){SetLastError(error);return;}
    if(caller==base+blitCaller&&Owner()){nativeOutlineOnCanvas=true;hoverPairValid=false;}
    SetLastError(error);originalBlit(dc,x,y,w,h,image,sx,sy,sw,sh,tint,mode);
}
__declspec(noinline) void HookBlit(void* dc,int x,int y,int w,int h,void* image,int sx,int sy,int sw,int sh,void* tint,int mode){
    BlitCore(reinterpret_cast<uintptr_t>(_ReturnAddress()),dc,x,y,w,h,image,sx,sy,sw,sh,tint,mode);
}
// Keep the complete original draw call, its reader lifetimes, shared owners and
// last-drawn rectangle bookkeeping. Only the exact nested bitmap blit is replaced.
void DrawCore(uintptr_t caller,void* self,void* context,void* transform,int flag,void* bounds){
    const DWORD error=GetLastError();
    if(!enabled.load(std::memory_order_relaxed)||!Owner()){SetLastError(error);originalDraw(self,context,transform,flag,bounds);return;}
    if(nested){nativeOutlineOnCanvas=true;Invalidate();++nested;SetLastError(error);__try{originalDraw(self,context,transform,flag,bounds);}__finally{--nested;}return;}
    if(caller!=base+BrushLabProfileV2::Active().tip.DrawCallerReturn){nativeOutlineOnCanvas=true;Invalidate();SetLastError(error);originalDraw(self,context,transform,flag,bounds);return;}
    void* dc=nullptr;if(!Field(context,8,dc)){nativeOutlineOnCanvas=true;Invalidate();SetLastError(error);originalDraw(self,context,transform,flag,bounds);return;}
    ++nested;++counters.scopes;drawing=self;drawingDc=dc;replacedInScope=false;tempFallbackInScope=false;SetLastError(error);
    __try {originalDraw(self,context,transform,flag,bounds);}
    __finally {
        const DWORD nativeError=GetLastError();
        if(!AbnormalTermination()&&!replacedInScope&&!tempFallbackInScope){
            if(ModifiersHeld()){
                if(ready||regenerating||cutoffBypassActive)Fallback();
                else BrushLabOutlineBus::ClearOutline();
                tempFallbackInScope=true;
            }else if(TryPublishCutoffOutline(self)){
                replacedInScope=true;
            }
        }
        if(AbnormalTermination()||(!replacedInScope&&!tempFallbackInScope)){
            nativeOutlineOnCanvas=true;
            Invalidate();
        }
        drawing=nullptr;drawingDc=nullptr;--nested;SetLastError(nativeError);
    }
}
__declspec(noinline) void HookDraw(void* self,void* context,void* transform,int flag,void* bounds){
    DrawCore(reinterpret_cast<uintptr_t>(_ReturnAddress()),self,context,transform,flag,bounds);
}
__declspec(noinline) void HookGenerate(void* self,void* view){
    const DWORD error=GetLastError();
    const bool track=enabled.load(std::memory_order_relaxed)&&Owner();
    const bool udm=IsUdmTipLayout();
    const size_t a0Off=udm?0x98u:0xa0u,dirtyOff=udm?0x1b8u:0x1c8u,backendOff=udm?0x1bcu:0x1d0u;
    const size_t drawFlagOff=(udm?0x118u:0x128u)+0x88u;
    if(track){
        int a0=0,backend=0,dirty=0;
        const bool nonReplaceable=(!Field(self,a0Off,a0)||a0!=0||!Field(self,backendOff,backend)||backend!=0);
        if(nonReplaceable){
            if(ready||regenerating||cutoffBypassActive||boundObject==self)Invalidate();
        }else if(Field(self,dirtyOff,dirty)&&(dirty||boundObject!=self)){
            // Phase 3.1 + Tier 3.7: Mark generation stale without restoring blankCopy yet
            // and keep regenerating=true so SetForHost/WM_SETCURSOR preserve the current
            // owned cursor across the 1-frame zoom/size gap until HookDraw swaps cleanly.
            regenerating=(owned!=nullptr&&!nativeOutlineOnCanvas&&!ModifiersHeld());
            ready=false;hoverPairValid=false;++generation;++counters.invalidations;PublishTelemetry();
        }
    }
    SetLastError(error);originalGenerate(self,view);
    if(track){
        const DWORD postError=GetLastError();
        if(ModifiersHeld()){
            if(cutoffBypassActive){
                cutoffBypassActive=false;
                BrushLabOutlineBus::ClearOutline();
            }
            SetLastError(postError);
            return;
        }
        int drawFlag=1;
        if(Field(self,drawFlagOff,drawFlag)&&drawFlag==0){
            if(!TryPublishCutoffOutline(self)&&cutoffBypassActive){
                Invalidate();
            }
        }else if(cutoffBypassActive){
            cutoffBypassActive=false;
            BrushLabOutlineBus::ClearOutline();
        }
        if(regenerating&&!cutoffBypassActive){
            void* img=nullptr;
            if(!Field(self,0x50,img)||img==nullptr)Invalidate();
        }
        SetLastError(postError);
    }
}
bool BoundCursorSteady(void* view)noexcept{
    if(!ready||nativeOutlineOnCanvas||!owned||!boundObject||!boundImage||!boundView||view!=boundView)return false;
    if(GetCursor()!=owned)return false;
    uintptr_t type=0;void* img=nullptr;int a0=0,backend=0,dirty=0;
    const bool udm=IsUdmTipLayout();
    const size_t a0Off=udm?0x98u:0xa0u,dirtyOff=udm?0x1b8u:0x1c8u,backendOff=udm?0x1bcu:0x1d0u;
    return Field(boundObject,0,type)&&type==base+BrushLabProfileV2::Active().tip.SelfVtable&&
        Field(boundObject,0x50,img)&&img==boundImage&&
        Field(boundObject,a0Off,a0)&&a0==0&&
        Field(boundObject,backendOff,backend)&&backend==0&&Field(boundObject,dirtyOff,dirty)&&dirty==0;
}
void InvalidateViewCore(uintptr_t caller,void* view,const void* rect){
    const DWORD error=GetLastError();
    const auto& tip=BrushLabProfileV2::Active().tip;
    const bool isOldRect=(caller==base+tip.ReturnOldRect);
    const bool isNewRect=(caller==base+tip.ReturnNewRect);
    if((isOldRect||isNewRect)&&enabled.load(std::memory_order_relaxed)&&Owner()&&nested==0){
        if(BoundCursorSteady(view)){
            bool onCanvas=false;
            LARGE_INTEGER nowQpc{};QueryPerformanceCounter(&nowQpc);
            POINT nowPos{};
            const bool pairFresh=isNewRect&&hoverPairValid&&qpcFreq>0&&(nowQpc.QuadPart-hoverPairQpc)<(qpcFreq/250);
            if(pairFresh&&!ModifiersHeld()&&GetCursorPos(&nowPos)&&nowPos.x==hoverPairPos.x&&nowPos.y==hoverPairPos.y){
                onCanvas=hoverPairOk;
                hoverPairValid=false;
            }else{
                onCanvas=Canvas();
                if(isOldRect){hoverPairValid=true;hoverPairPos=canvasEvidence.position;hoverPairOk=onCanvas;hoverPairQpc=nowQpc.QuadPart;}
                else hoverPairValid=false;
            }
            if(onCanvas&&enabled.load(std::memory_order_relaxed)&&Owner()&&BoundCursorSteady(view)){
                ++counters.hoverInvalidationsSkipped;
                atomicTelemetry.hoverSkipped.store(counters.hoverInvalidationsSkipped,std::memory_order_relaxed);
                SetLastError(error);
                return;
            }
            if(!onCanvas&&ready)Fallback();
        }else{
            hoverPairValid=false;
            // If switching to an overlay/colored/rotating/empty brush (a0!=0, backend!=0, or img==null)
            // where Tip.Draw may be skipped completely by DrawCallerFunc, immediately release the stale
            // owned cursor so SetForHost/WM_SETCURSOR cannot pin the previous brush outline on screen.
            if((ready||regenerating)&&boundObject){
                const bool udm=IsUdmTipLayout();
                const size_t a0Off=udm?0x98u:0xa0u,backendOff=udm?0x1bcu:0x1d0u;
                void* img=nullptr;int a0=0,backend=0;
                if(!Field(boundObject,a0Off,a0)||a0!=0||!Field(boundObject,backendOff,backend)||backend!=0||
                   !Field(boundObject,0x50,img)||img==nullptr){
                    Invalidate();
                }
            }
        }
    }
    SetLastError(error);
    originalInvalidateView(view,rect);
}
__declspec(noinline) void HookInvalidateView(void* view,const void* rect){
    InvalidateViewCore(reinterpret_cast<uintptr_t>(_ReturnAddress()),view,rect);
}
template<class Guards>bool GuardsMatch(uintptr_t b,const Guards& guards){
    for(const auto& g:guards){std::vector<uint8_t> bytes(g.size);if(!Read(bytes.data(),reinterpret_cast<const void*>(b+g.rva),g.size)||std::memcmp(bytes.data(),g.bytes,g.size))return false;}return true;
}
}
bool Install(uintptr_t b)noexcept{
    if(installed)return base==b;LastError error;if(installFault)return false;
    try{
        if(!b||!BrushLabProfileV2::EnsureInitialized(b))return false;
        const auto& prof=BrushLabProfileV2::Active();
        if(prof.source==CspProfileV2::ProfileSource::Builtin){
            if(!GuardsMatch(b,TipProfile::guards)||!GuardsMatch(b,BrushGpuReaderProfile::guards))return false;
        }else{
            if(!BrushLabProfileV2::VerifyTipGuards(b))return false;
        }
        uintptr_t drawSlot=0;if(!Read(&drawSlot,reinterpret_cast<void*>(b+prof.tip.DcVtable+0x260),8)||drawSlot!=b+prof.tip.Blit)return false;
        void* targets[]={reinterpret_cast<void*>(b+prof.tip.Draw),reinterpret_cast<void*>(b+prof.tip.Generate),reinterpret_cast<void*>(b+prof.tip.Blit),reinterpret_cast<void*>(b+prof.tip.InvalidateView)};
        void* hooks[]={reinterpret_cast<void*>(&HookDraw),reinterpret_cast<void*>(&HookGenerate),reinterpret_cast<void*>(&HookBlit),reinterpret_cast<void*>(&HookInvalidateView)};
        void* originals[4]{};unsigned made=0;bool queued=true;
        for(;made<4;++made)if(MH_CreateHook(targets[made],hooks[made],&originals[made])!=MH_OK)break;
        if(made==4)for(unsigned i=0;i<4;++i)if(MH_QueueEnableHook(targets[i])!=MH_OK){queued=false;break;}
        if(made!=4||!queued){
            // None of these hooks were enabled yet; safe to remove.
            for(unsigned i=0;i<made;++i)if(MH_RemoveHook(targets[i])!=MH_OK)installFault=true;
            return false;
        }
        base=b;originalDraw=reinterpret_cast<Draw>(originals[0]);originalGenerate=reinterpret_cast<Generate>(originals[1]);originalBlit=reinterpret_cast<Blit>(originals[2]);originalInvalidateView=reinterpret_cast<InvalidateView>(originals[3]);
        if(MH_ApplyQueued()!=MH_OK){
            // Apply may have enabled a prefix; disable only and NEVER free a live trampoline.
            installFault=true;
            for(unsigned i=0;i<4;++i)MH_DisableHook(targets[i]);
            return false;
        }
        LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);qpcFreq=freq.QuadPart;
        api={reinterpret_cast<decltype(api.construct)>(b+prof.vram.ReaderConstruct),reinterpret_cast<decltype(api.begin)>(b+prof.vram.ReaderBegin),reinterpret_cast<decltype(api.seek)>(b+prof.vram.ReaderSeek),reinterpret_cast<decltype(api.destroy)>(b+prof.vram.ReaderDestroy)};
        installed=true;return true;
    }catch(...){return false;}
}
bool SetEnabled(bool on,HWND panelWindow,const wchar_t* folder)noexcept{
    LastError error;if(on){
        if(!installed||!panelWindow||!IsWindow(panelWindow))return false;
        const DWORD thread=GetCurrentThreadId();DWORD pid=0;
        if(GetWindowThreadProcessId(panelWindow,&pid)!=thread||pid!=GetCurrentProcessId()||(owner&&owner!=thread))return false;
        owner=thread;panel=panelWindow;root=BrushLabInput::RootOwner(panel);if(!root)return false;
        if(!qpcFreq){LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);qpcFreq=freq.QuadPart;}
        if(folder)wcsncpy_s(output,folder,_TRUNCATE);loggedCanvasReason=~0u;loggedRejectionBits=0;loggedFrameReason=0;ClearRejectedBlanks();acceptedBlanks.fill(nullptr);acceptedBlankWrite=0;recentBuildQpcs.fill(0);recentBuildWrite=0;lastGpuSpriteId=0;lastGpuSpriteImage=nullptr;lastGpuSpriteW=0;lastGpuSpriteH=0;lastGpuVectorId=0;lastGpuVectorImage=nullptr;lastGpuVectorW=0;lastGpuVectorH=0;lastCutoffTipImage=nullptr;lastCutoffTipW=0;lastCutoffTipH=0;lastCutoffGeoId=0;cutoffBypassActive=false;for(auto& c:costs)c={};hostDuplicateSkips=0;classCursorRestores=0;classCursorHandled=0;nativeOutlineOnCanvas=true;boundView=nullptr;hoverPairValid=false;Invalidate();enabled=true;BrushLabInputTrace::TipState(true);Log("enabled");return true;
    }
    // Preserve shapeCache across enable/disable toggles so returning to the same brush
    // hits the cached HCURSOR in O(1) instead of rebuilding CreateIconIndirect (8-15ms)!
    if(owner&&!Owner())return false;enabled=false;ClearRejectedBlanks();recentBuildQpcs.fill(0);recentBuildWrite=0;lastGpuSpriteId=0;lastGpuSpriteImage=nullptr;lastGpuSpriteW=0;lastGpuSpriteH=0;lastGpuVectorId=0;lastGpuVectorImage=nullptr;lastGpuVectorW=0;lastGpuVectorH=0;lastCutoffTipImage=nullptr;lastCutoffTipW=0;lastCutoffTipH=0;lastCutoffGeoId=0;cutoffBypassActive=false;nativeOutlineOnCanvas=true;boundView=nullptr;hoverPairValid=false;BrushLabInputTrace::TipState(false);Invalidate();Log("disabled");LogCosts();return true;
}
HCURSOR WINAPI SetForHost(HCURSOR requested,decltype(&SetCursor) original)noexcept{
    if(!original)return nullptr;const DWORD entry=GetLastError();
    if(!Owner())return original(requested);
    CostScope timing(5);
    const auto logicalBefore=logicalPrevious;if(requested!=logicalBefore)ClearRejectedBlanks();HCURSOR chosen=requested;
    const bool cursorActive=ready||(regenerating&&owned&&!nativeOutlineOnCanvas);
    const bool replace=enabled.load(std::memory_order_relaxed)&&cursorActive&&IsVerifiedBlank(requested)&&Canvas();
    if(replace)chosen=owned;
    logicalPrevious=requested;
    // Same owned shape already selected after the complete current Canvas
    // check: SetCursor documents an immediate unchanged-handle return.
    // Keep the host's logical previous handle, not our implementation handle.
    if(replace&&chosen&&GetCursor()==owned){++hostDuplicateSkips;SetLastError(entry);return logicalBefore;}
    SetLastError(entry);HCURSOR previous=nullptr;{CostScope originalTiming(7);previous=original(chosen);}const DWORD error=GetLastError();
    if(previous==owned||previous==blankCopy)previous=logicalBefore;SetLastError(error);return previous;
}
bool HandleDefaultCursorMessage(HWND window,UINT message,WPARAM wp,LPARAM lp)noexcept{
    LastError error;
    if(message==WM_SETCURSOR&&Owner())ClearRejectedBlanks();
    const bool cursorActive=ready||(regenerating&&owned&&!nativeOutlineOnCanvas);
    if(message!=WM_SETCURSOR||LOWORD(lp)!=HTCLIENT||!enabled.load(std::memory_order_relaxed)||!Owner()||!cursorActive||!owned)return false;
    const auto selected=GetCursor();
    if(!selected||(selected!=owned&&!IsVerifiedBlank(selected)&&selected!=blankCopy))return false;
    if(!Canvas())return false;
    const auto cursorWindow=reinterpret_cast<HWND>(wp);
    if((window!=root&&window!=canvasEvidence.hit)||(cursorWindow!=root&&cursorWindow!=canvasEvidence.hit))return false;
    // Hit testing can enter a window procedure. Use fresh state after it returns.
    const bool freshActive=ready||(regenerating&&owned&&!nativeOutlineOnCanvas);
    if(!enabled.load(std::memory_order_relaxed)||!Owner()||!freshActive||!owned)return false;
    const auto classCursor=reinterpret_cast<HCURSOR>(GetClassLongPtrW(window,GCLP_HCURSOR));
    if(!classCursor||(!IsVerifiedBlank(classCursor)&&classCursor!=blankCopy))return false;
    const auto current=GetCursor();
    if(!current||(current!=owned&&!IsVerifiedBlank(current)&&current!=blankCopy))return false;
    if(current!=owned){CostScope timing(6);SetCursor(owned);}
    ++classCursorHandled;return true;
}
void AfterNativeCursorMessage(HWND window,UINT message,WPARAM wp,LPARAM lp)noexcept{
    LastError error;
    if(message==WM_SETCURSOR&&Owner())ClearRejectedBlanks();
    const bool cursorActive=ready||(regenerating&&owned&&!nativeOutlineOnCanvas);
    if(message!=WM_SETCURSOR||LOWORD(lp)!=HTCLIENT||!enabled.load(std::memory_order_relaxed)||!Owner()||!cursorActive||!owned)return;
    const auto selected=GetCursor();
    if(!selected||(!IsVerifiedBlank(selected)&&selected!=blankCopy))return;
    if(!Canvas())return;
    const auto cursorWindow=reinterpret_cast<HWND>(wp);
    if((window!=root&&window!=canvasEvidence.hit)||(cursorWindow!=root&&cursorWindow!=canvasEvidence.hit))return;
    // Do not modify the shared class cursor, hide intent, a tool's visible
    // cursor, or the original window procedure's return value. A nested return
    // sees owned and exits above; a normal rejected frame remains invalid.
    {CostScope timing(6);SetCursor(owned);}++classCursorRestores;
}
Status GetStatus()noexcept{if(owner&&!Owner())return {};auto s=counters;s.enabled=enabled.load();s.ready=ready;return s;}
TelemetrySnapshot Telemetry()noexcept{
    TelemetrySnapshot out{};
    out.enabled=enabled.load(std::memory_order_relaxed);
    out.ready=atomicTelemetry.ready.load(std::memory_order_relaxed);
    out.replaced=atomicTelemetry.replaced.load(std::memory_order_relaxed);
    out.builds=atomicTelemetry.builds.load(std::memory_order_relaxed);
    out.cacheHits=atomicTelemetry.cacheHits.load(std::memory_order_relaxed);
    out.fallbacks=atomicTelemetry.fallbacks.load(std::memory_order_relaxed);
    out.boundaryDeferrals=atomicTelemetry.boundaryDeferrals.load(std::memory_order_relaxed);
    out.hoverInvalidationsSkipped=atomicTelemetry.hoverSkipped.load(std::memory_order_relaxed);
    out.vectorCutoffBypasses=BrushLabOutlineBus::CutoffBypassReplacements();
    out.width=atomicTelemetry.width.load(std::memory_order_relaxed);
    out.height=atomicTelemetry.height.load(std::memory_order_relaxed);
    return out;
}
unsigned CurrentScreenDiameterPx()noexcept{
    const unsigned obs=atomicTelemetry.observedDiameterPx.load(std::memory_order_relaxed);
    if(obs>0)return obs;
    const unsigned w=atomicTelemetry.width.load(std::memory_order_relaxed);
    const unsigned h=atomicTelemetry.height.load(std::memory_order_relaxed);
    return (w>h)?w:h;
}
bool Enabled()noexcept{return enabled.load(std::memory_order_relaxed);}
}
