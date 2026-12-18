#pragma once
#include "DocumentRouteGate.h"
#include <array>
#include <cstddef>

// Pure local values only. No journal append/reclaim/ACK, native reads, messages,
// input delivery, allocation, locks or waits. The caller owns stable storage and
// must independently prove native ownership/current facts before owner delivery.
namespace BrushLabDocumentRoute {
using namespace BrushLabDocumentRouteGate;
inline constexpr uint32_t MaxDocuments=32,NoTarget=MaxDocuments;
struct Pair {uint64_t object{},control{};};
enum class Geometry : uint32_t {Unknown,Available,Empty,Clipped,Malformed};
struct Document {
    uint64_t token{},canvasWindow{};
    Pair canvas{},project{},rootLayer{},selectedLayer{};
    Geometry tabState{Geometry::Unknown},closeState{Geometry::Unknown};
    Rect tab{},close{};
};
struct Publication {
    Host host{};
    uint64_t rootEpoch{},generation{},capturedQpc{};
    uint32_t inventoryCount{},activeIndex{NoTarget};
    Rect rootScreen{};
    std::array<Document,MaxDocuments> documents{};
};
struct Plan {
    Publication publication{};
    DWORD ownerThread{},collectorThread{};
    uint64_t firstSerial{},armedQpc{},deadlineQpc{},maxObservationAgeTicks{};
    bool allowIncompleteRawPair{};
};
struct Observation {
    // Immutable native publication remains separate from fresh Windows facts.
    const Publication* publication{};
    uint64_t windowObservedQpc{},activeCanvas{},foreground{},hit{};
    uint32_t modifiers{UINT32_MAX},otherButtons{UINT32_MAX};
};
struct RouteDecision {
    Delivery delivery{Delivery::Pass};
    bool candidateDown{},candidateUp{},deferOutsideHint{};
    uint32_t targetIndex{NoTarget},gateEvaluations{},publicationComparisons{},hitQueries{};
};
struct Selection {uint32_t targetIndex{NoTarget};DownReceipt down{};};
namespace value {
inline bool Same(Pair a,Pair b){return a.object==b.object&&a.control==b.control;}
inline bool Same(Rect a,Rect b){return a.left==b.left&&a.top==b.top&&a.right==b.right&&a.bottom==b.bottom;}
inline bool Full(Pair p){return p.object&&p.control;}
inline bool Optional(Pair p){return (!p.object&&!p.control)||Full(p);}
inline bool Known(Geometry g){return g==Geometry::Available||g==Geometry::Empty||g==Geometry::Clipped;}
inline bool SameIdentity(const Document& a,const Document& b){
    return a.canvasWindow==b.canvasWindow&&Same(a.canvas,b.canvas)&&Same(a.project,b.project)&&
        Same(a.rootLayer,b.rootLayer)&&Same(a.selectedLayer,b.selectedLayer);
}
inline bool Inside(Rect root,Rect r){return detail::Valid(r)&&detail::Contains(root,r.left,r.top)&&detail::Contains(root,r.right-1,r.bottom-1);}
inline bool Valid(const Publication& p){
    if(!detail::Same(p.host,p.host)||!p.rootEpoch||!p.generation||!p.capturedQpc||!detail::Valid(p.rootScreen)||
       p.inventoryCount>MaxDocuments||(p.inventoryCount?p.activeIndex>=p.inventoryCount:p.activeIndex!=NoTarget))return false;
    for(uint32_t n=0;n<p.inventoryCount;++n){const auto& d=p.documents[n];
        if(!d.token||!d.canvasWindow||!Full(d.canvas)||!Full(d.project)||!Full(d.rootLayer)||!Optional(d.selectedLayer))return false;
        if((d.tabState==Geometry::Available&&!Inside(p.rootScreen,d.tab))||
           (d.closeState==Geometry::Available&&!Inside(p.rootScreen,d.close)))return false;
        for(uint32_t m=0;m<n;++m){const auto& other=p.documents[m];
            if(d.token==other.token||d.canvasWindow==other.canvasWindow||Same(d.canvas,other.canvas))return false;}
    }return true;
}
inline bool SamePublication(const Publication& a,const Publication& b){
    if(!detail::Same(a.host,b.host)||a.rootEpoch!=b.rootEpoch||a.generation!=b.generation||
       a.capturedQpc!=b.capturedQpc||a.inventoryCount!=b.inventoryCount||a.activeIndex!=b.activeIndex||
       a.inventoryCount>MaxDocuments||!Same(a.rootScreen,b.rootScreen))return false;
    for(uint32_t n=0;n<a.inventoryCount;++n){const auto& x=a.documents[n];const auto& y=b.documents[n];
        if(x.token!=y.token||!SameIdentity(x,y)||x.tabState!=y.tabState||x.closeState!=y.closeState||
           !Same(x.tab,y.tab)||!Same(x.close,y.close))return false;
    }return true;
}
inline uint32_t Hit(const Publication& p,int32_t x,int32_t y){
    if(p.inventoryCount>MaxDocuments)return NoTarget;
    for(uint32_t n=0;n<p.inventoryCount;++n){const auto& d=p.documents[n];
        if(!Known(d.tabState)||!Known(d.closeState))return NoTarget;}
    for(uint32_t n=0;n<p.inventoryCount;++n){const auto& d=p.documents[n];
        if(d.closeState==Geometry::Available&&detail::Contains(d.close,x,y))return NoTarget;}
    uint32_t hit=NoTarget;
    for(uint32_t n=0;n<p.inventoryCount;++n){const auto& d=p.documents[n];
        if(d.tabState!=Geometry::Available||d.closeState!=Geometry::Available||!detail::Contains(d.tab,x,y))continue;
        if(hit!=NoTarget)return NoTarget;hit=n;
    }return hit;
}
}

class Router {
public:
    Router()=default;Router(const Router&)=delete;Router& operator=(const Router&)=delete;
    // Owner once. Storage must outlive collector/owner receipts; never reset an
    // old Router to register another generation, even after cancellation.
    bool Arm(const Plan& p) noexcept {
        if(p.ownerThread!=GetCurrentThreadId()||!p.collectorThread||!p.firstSerial||
           p.firstSerial>UINT64_MAX-MaxDocuments||!p.armedQpc||p.publication.capturedQpc>p.armedQpc||
           p.deadlineQpc<=p.armedQpc||!p.maxObservationAgeTicks||!value::Valid(p.publication))return false;
        unsigned zero=0;if(!ready_.compare_exchange_strong(zero,1))return false;
        plan_=p;const auto& map=plan_.publication;
        for(uint32_t n=0;n<map.inventoryCount;++n){if(n==map.activeIndex)continue;
            const auto& target=map.documents[n];const auto& source=map.documents[map.activeIndex];
            if(target.tabState!=Geometry::Available||target.closeState!=Geometry::Available)continue;
            ArmSpec spec{};spec.serial=p.firstSerial+n;spec.rootEpoch=map.rootEpoch;spec.inventoryGeneration=map.generation;
            spec.inventoryCount=map.inventoryCount;spec.ownerThread=p.ownerThread;spec.collectorThread=p.collectorThread;
            spec.host=map.host;spec.sourceCanvas=source.canvasWindow;spec.targetCanvas=target.canvasWindow;
            spec.sourceDocument=source.token;spec.targetDocument=target.token;spec.body=target.tab;spec.screenScope=map.rootScreen;
            spec.armedQpc=p.armedQpc;spec.deadlineQpc=p.deadlineQpc;spec.maxObservationAgeTicks=p.maxObservationAgeTicks;
            spec.allowIncompleteRawPair=p.allowIncompleteRawPair;
            if(!gates_[n].Arm(spec)){Cancel(Reason::OwnerMismatch);ready_.store(3,std::memory_order_release);return false;}
            eligible_[n]=true;
        }
        ready_.store(2,std::memory_order_release);return true;
    }
    bool BindSource(const StrokeKey& key) noexcept {
        if(!Owner()||Cancelled()!=Reason::None||bound_||plan_.publication.inventoryCount<2||
           key.canvas!=plan_.publication.documents[plan_.publication.activeIndex].canvasWindow)return false;
        bool any=false,okay=true;
        for(uint32_t n=0;n<MaxDocuments;++n)if(eligible_[n]){any=true;okay=gates_[n].BindSource(key)&&okay;}
        if(!any||!okay){Cancel(Reason::SourceMismatch);return false;}source_=key;bound_=true;return true;
    }
    // Fan out BEFORE or AFTER target selection. Never acknowledge source data.
    bool OwnerRelease(const StrokeKey& key,uint64_t up,uint64_t returned,uint64_t acknowledged) noexcept {
        if(!Owner()||!bound_||!detail::Same(key,source_))return false;
        bool any=false,okay=true;for(uint32_t n=0;n<MaxDocuments;++n)if(eligible_[n]){
            any=true;okay=gates_[n].OwnerRelease(key,up,returned,acknowledged)&&okay;}
        if(any&&okay){nativeUp_=up;nativeReturnedQpc_=returned;return true;}return false;
    }
    bool OuterReturn(const StrokeKey& key,uint64_t up,uint64_t qpc) noexcept {
        if(!Owner()||!bound_||!detail::Same(key,source_))return false;
        bool any=false,okay=true;for(uint32_t n=0;n<MaxDocuments;++n)if(eligible_[n]){
            any=true;okay=gates_[n].ObserveOuterReturn(key,up,qpc)&&okay;}
        if(any&&okay){outerUp_=up;outerReturnedQpc_=qpc;return true;}return false;
    }
    void Cancel(Reason reason=Reason::Explicit) noexcept {
        if(reason==Reason::None)return;
        auto empty=Reason::None;cancel_.compare_exchange_strong(empty,reason,std::memory_order_acq_rel);
        // Every element has stable storage; Cancel is independently atomic.
        for(auto& gate:gates_)gate.Cancel(reason);
    }
    Reason Cancelled()const noexcept{return cancel_.load(std::memory_order_acquire);}
    RouteDecision OnPacket(const Packet& packet,const Observation* observation,const OutsideStroke& stroke,bool stored) noexcept {
        RouteDecision answer{};
        if(ready_.load(std::memory_order_acquire)!=2||GetCurrentThreadId()!=plan_.collectorThread)return answer;
        uint32_t target=selected_.load(std::memory_order_acquire);
        const bool initialDown=target==NoTarget&&packet.message==WM_LBUTTONDOWN&&
            (packet.fields&BrushLabInput::MouseHitScope)&&packet.mouseHitScope==unsigned(BrushLabInput::MouseScope::NonCanvas);
        const bool pendingUp=target<MaxDocuments&&packet.message==WM_LBUTTONUP&&gates_[target].NeedsSourceUp();
        if(initialDown){
            if(observation){++answer.publicationComparisons;if(Current(*observation)){
                ++answer.hitQueries;target=value::Hit(plan_.publication,packet.x,packet.y);}}
            if(target==plan_.publication.activeIndex)target=NoTarget;
        }
        // Source MOVEs, completed pairs and cancelled ordinary traffic still
        // visit every Gate's cancellation checks, but never scan inventory or
        // geometry. Only a prospective DOWN or still-unpaired raw UP needs live.
        LiveInput live{};const bool hasLive=(initialDown||pendingUp)&&target<MaxDocuments&&observation&&
            MakeLive(target,packet,*observation,live,&answer);
        for(uint32_t n=0;n<MaxDocuments;++n)if(eligible_[n]){
            ++answer.gateEvaluations;
            const auto decision=gates_[n].OnPacket(packet,n==target&&hasLive?&live:nullptr,stroke,stored);
            if(decision.down){
                const auto old=selected_.load(std::memory_order_relaxed);
                if(old!=NoTarget&&old!=n){Cancel(Reason::RepeatedClick);continue;}
                // Receipt was release-published inside this exact Gate first.
                selected_.store(n,std::memory_order_release);answer.candidateDown=true;
                answer.deferOutsideHint=decision.deferOutsideHint&&Cancelled()==Reason::None&&gates_[n].Cancelled()==Reason::None;
            }
            if(decision.up&&selected_.load(std::memory_order_acquire)==n)answer.candidateUp=true;
        }
        answer.targetIndex=selected_.load(std::memory_order_acquire);return answer;
    }
    bool ReadSelection(Selection& output)const noexcept {
        const auto n=selected_.load(std::memory_order_acquire);if(n>=MaxDocuments)return false;
        DownReceipt down{};if(!gates_[n].ReadDown(down))return false;output={n,down};return true;
    }
    bool ReadUp(UpReceipt& output)const noexcept {const auto n=selected_.load(std::memory_order_acquire);return n<MaxDocuments&&gates_[n].ReadUp(output);}
    bool NeedsSourceUp()const noexcept {const auto n=selected_.load(std::memory_order_acquire);return n<MaxDocuments&&gates_[n].NeedsSourceUp();}
    // Full raw MSG equivalence/native owner ownership must be checked by the
    // future adapter. On false it must restore stop-before-pass, not silently
    // forward a UI message whose outside hint was deferred.
    bool OwnerHoldDown(uint64_t sequence,uint64_t qpc,const Observation& observation) noexcept {
        if(!Owner())return false;const auto n=selected_.load(std::memory_order_acquire);if(n>=MaxDocuments)return false;
        DownReceipt d{};UpReceipt u{};LiveInput live{};
        const bool complete=gates_[n].ReadUp(u);
        if(Cancelled()!=Reason::None||!gates_[n].ReadDown(d)||(!complete&&!plan_.allowIncompleteRawPair)||
           !MakeLive(n,d.packet,observation,live)||(complete&&value::Hit(plan_.publication,u.packet.x,u.packet.y)!=n)||
           live.activeCanvas!=live.sourceCanvas||live.modifiers||live.otherButtons){
            gates_[n].OwnerPassPair(Reason::LiveMismatch);Cancel(Reason::LiveMismatch);return false;
        }
        return complete?gates_[n].OwnerHoldDown(sequence,qpc):gates_[n].OwnerHoldLongDown(sequence,qpc,live);
    }
    // Exact original UP is still routed after cancellation; no new live query
    // may erase the obligation established by this owner's held DOWN.
    bool OwnerHoldUp(uint64_t sequence,uint64_t qpc) noexcept {
        if(!Owner())return false;const auto n=selected_.load(std::memory_order_acquire);
        return n<MaxDocuments&&gates_[n].OwnerHoldUp(sequence,qpc);
    }
    bool OwnerPassPair() noexcept {
        if(!Owner())return false;Cancel(Reason::HostDelivered);const auto n=selected_.load(std::memory_order_acquire);
        return n<MaxDocuments&&gates_[n].OwnerPassPair();
    }
    bool OwnerAwaitingUp()const noexcept {const auto n=selected_.load(std::memory_order_acquire);return n<MaxDocuments&&gates_[n].OwnerAwaitingUp();}
    // Owner history remains readable after cancellation, including abandonment.
    bool SelectedOwnerDebt(OwnerDebtStatus& out)const noexcept {
        if(!Owner())return false;const auto n=selected_.load(std::memory_order_acquire);
        return n<MaxDocuments&&gates_[n].ReadOwnerDebt(out);
    }
    bool RetireCancelledMissingRawUp(const RetirementEvidence& evidence) noexcept {
        if(!Owner())return false;const auto n=selected_.load(std::memory_order_acquire);DownReceipt d{};
        if(n>=MaxDocuments||!gates_[n].ReadDown(d)||evidence.armSerial!=d.armSerial||
           evidence.rootEpoch!=plan_.publication.rootEpoch||evidence.inventoryGeneration!=plan_.publication.generation||
           evidence.inventoryCount!=plan_.publication.inventoryCount)return false;
        return gates_[n].RetireCancelledMissingRawUp(evidence);
    }
    // This never clears an adapter's root-lifetime late-UP risk. The adapter
    // calls it only for an actual, correctly bound root WM_NCDESTROY observation.
    bool OwnerWindowDestroyed(const Host& host,uint64_t window,uint32_t message,uint64_t qpc) noexcept {
        if(!Owner()||window!=plan_.publication.host.root)return false;
        const auto n=selected_.load(std::memory_order_acquire);if(n>=MaxDocuments)return false;
        if(!gates_[n].OwnerWindowDestroyed(host,window,message,qpc))return false;
        Cancel(Reason::LiveMismatch);return true;
    }
    ClaimResult Claim(const Observation& observation,Ticket& ticket) noexcept {
        if(!Owner()||Cancelled()!=Reason::None)return ClaimResult::None;
        const auto n=selected_.load(std::memory_order_acquire);DownReceipt d{};LiveInput live{};
        if(n>=MaxDocuments||!gates_[n].ReadDown(d))return ClaimResult::None;
        if(!MakeLive(n,d.packet,observation,live)){Cancel(Reason::LiveMismatch);return ClaimResult::None;}
        return gates_[n].Claim(live,ticket);
    }
    bool ClaimStillLive(const Ticket& ticket,const Observation& observation) noexcept {
        if(!Owner()||Cancelled()!=Reason::None)return false;const auto n=selected_.load(std::memory_order_acquire);
        DownReceipt d{};LiveInput live{};
        if(n>=MaxDocuments||!gates_[n].ReadDown(d)||!MakeLive(n,d.packet,observation,live)){Cancel(Reason::LiveMismatch);return false;}
        return gates_[n].ClaimStillLive(ticket,live);
    }
    // Observation-only after a native source return. It never reclaims an old
    // ticket or authorizes a send under the new generation. The host adapter
    // still must retain native refs while proving these numeric identities.
    bool ObserveTargetActive(const Publication& newer)const noexcept {
        if(!Owner()||!nativeUp_||outerUp_!=nativeUp_||!nativeReturnedQpc_||
           newer.capturedQpc<outerReturnedQpc_||!value::Valid(newer))return false;
        const auto n=selected_.load(std::memory_order_acquire);if(n>=MaxDocuments)return false;
        const auto& old=plan_.publication;
        if(!detail::Same(old.host,newer.host)||old.rootEpoch!=newer.rootEpoch||newer.generation<=old.generation||
           !newer.inventoryCount||newer.activeIndex>=newer.inventoryCount)return false;
        return value::SameIdentity(old.documents[n],newer.documents[newer.activeIndex]);
    }
    Reason TargetReason(uint32_t n)const noexcept{return n<MaxDocuments?gates_[n].Cancelled():Reason::Scope;}
private:
    bool Owner()const noexcept{return ready_.load(std::memory_order_acquire)==2&&GetCurrentThreadId()==plan_.ownerThread;}
    bool Current(const Observation& o)const noexcept {
        return o.publication&&value::SamePublication(plan_.publication,*o.publication)&&
               o.windowObservedQpc>=plan_.publication.capturedQpc;
    }
    bool MakeLive(uint32_t n,const Packet& packet,const Observation& o,LiveInput& live,RouteDecision* diagnostics=nullptr)const noexcept {
        const auto& map=plan_.publication;
        if(n>=map.inventoryCount||n==map.activeIndex)return false;
        if(diagnostics)++diagnostics->publicationComparisons;
        if(!Current(o))return false;
        if(diagnostics)++diagnostics->hitQueries;
        if(value::Hit(map,packet.x,packet.y)!=n||
           o.windowObservedQpc<plan_.armedQpc||o.windowObservedQpc>plan_.deadlineQpc||
           o.foreground!=map.host.root||o.hit!=map.host.root||o.modifiers||o.otherButtons)return false;
        const auto& source=map.documents[map.activeIndex];const auto& target=map.documents[n];
        live={};live.host=map.host;live.rootEpoch=map.rootEpoch;live.inventoryGeneration=map.generation;
        live.sourceCanvas=source.canvasWindow;live.targetCanvas=target.canvasWindow;
        live.sourceDocument=source.token;live.targetDocument=target.token;live.body=target.tab;
        live.canvasCount=map.inventoryCount;live.registeredDocumentCount=map.inventoryCount;
        live.activeCanvas=o.activeCanvas;live.foreground=o.foreground;live.hit=o.hit;
        live.observedQpc=o.windowObservedQpc;live.modifiers=o.modifiers;live.otherButtons=o.otherButtons;return true;
    }
    Plan plan_{};std::array<Gate,MaxDocuments> gates_{};std::array<bool,MaxDocuments> eligible_{};
    std::atomic<unsigned> ready_{0};std::atomic<uint32_t> selected_{NoTarget};std::atomic<Reason> cancel_{Reason::None};
    StrokeKey source_{};bool bound_{};uint64_t nativeUp_{},outerUp_{},nativeReturnedQpc_{},outerReturnedQpc_{}; // owner only
};
}
