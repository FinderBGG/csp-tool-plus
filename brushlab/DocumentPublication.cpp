#include "DocumentPublication.h"
#include <new>
#include <utility>

namespace BrushLabDocumentPublication {
struct Domain {
    Native::OwnerRefs refs;Native::NativeDocumentAccess access;Native::ReaderAccess readerAccess{};
    Native::Snapshot snapshot;Route::Publication publication{};
    std::atomic<bool> active{false};std::atomic<uint64_t> readers{0};
    Generation generation{};Cause revoked{Cause::None};
    bool refsInitialized{},accessInitialized{},published{},retirementRequested{},retired{};
    Code code{Code::Ok};Native::ReadResult read{Native::ReadResult::Inactive};
    Native::Result referenceResult{Native::Result::Closed};Native::AccessResult accessResult{Native::AccessResult::Inactive};
};
namespace {
static_assert(std::atomic<Domain*>::is_always_lock_free&&std::atomic<uint64_t>::is_always_lock_free);
struct KeepError {DWORD value=GetLastError();~KeepError(){SetLastError(value);}};
struct Unlock {std::atomic_flag& flag;~Unlock(){flag.clear(std::memory_order_release);}};
void PinAddress() noexcept {}
bool Pin() noexcept {HMODULE module{};return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|
    GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&PinAddress),&module)!=FALSE;}
uint64_t Creation() noexcept {FILETIME c{},e{},k{},u{};return GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)?
    (uint64_t(c.dwHighDateTime)<<32)|c.dwLowDateTime:0;}
Route::Pair Number(Native::Pair p) noexcept {return {p.object,p.control};}
BrushLabDocumentRouteGate::Rect Number(Native::Box b) noexcept {return {b.left,b.top,b.right,b.bottom};}
Route::Geometry Number(Native::GeometryState s) noexcept {
    switch(s){case Native::GeometryState::Available:return Route::Geometry::Available;
    case Native::GeometryState::Empty:return Route::Geometry::Empty;
    case Native::GeometryState::Clipped:return Route::Geometry::Clipped;
    case Native::GeometryState::Malformed:return Route::Geometry::Malformed;
    default:return Route::Geometry::Unknown;}
}
bool Fill(const Native::Snapshot& snapshot,uint64_t epoch,Generation generation,Route::Publication& p) noexcept {
    if(!snapshot.valid||snapshot.documents.size()>Route::MaxDocuments||
       (snapshot.documents.empty()?snapshot.active!=SIZE_MAX:snapshot.active>=snapshot.documents.size()))return false;
    p.host={snapshot.root.process,snapshot.root.creation,snapshot.root.root};p.rootEpoch=epoch;p.generation=generation;
    p.capturedQpc=snapshot.root.observedQpc;p.rootScreen=Number(snapshot.root.screen);
    p.inventoryCount=static_cast<uint32_t>(snapshot.documents.size());
    p.activeIndex=p.inventoryCount?static_cast<uint32_t>(snapshot.active):Route::NoTarget;
    for(uint32_t n=0;n<p.inventoryCount;++n){const auto& d=snapshot.documents[n];auto& out=p.documents[n];
        out.token=generation*Route::MaxDocuments+n+1;out.canvasWindow=d.hwnd;
        out.canvas=Number(d.canvas);out.project=Number(d.project);out.rootLayer=Number(d.rootLayer);out.selectedLayer=Number(d.selectedLayer);
        out.tab=Number(d.tabScreen);out.close=Number(d.closeScreen);out.tabState=Number(d.tabGeometry);out.closeState=Number(d.closeGeometry);
    }
    return Route::value::Valid(p);
}
}
Lease::Lease(Domain* d) noexcept:domain_(d){}
Lease::~Lease() noexcept {Reset();}
Lease::Lease(Lease&& o) noexcept:domain_(o.domain_){o.domain_=nullptr;}
Lease& Lease::operator=(Lease&& o) noexcept {if(this!=&o){Reset();domain_=o.domain_;o.domain_=nullptr;}return *this;}
void Lease::Reset() noexcept {auto* d=domain_;domain_=nullptr;if(d)d->readers.fetch_sub(1,std::memory_order_seq_cst);}
const Route::Publication* Lease::Get() const noexcept {
    return domain_&&domain_->active.load(std::memory_order_seq_cst)?&domain_->publication:nullptr;
}
bool Manager::Owner() const noexcept {return initialized_&&owner_==GetCurrentThreadId();}
Domain* Manager::Find(Generation g) const noexcept {
    if(!g)return nullptr;
    for(size_t n=0;n<used_;++n)if(domains_[n]&&domains_[n]->generation==g)return domains_[n];
    return nullptr;
}
Code Manager::Check(const OwnerBoundary& b,bool native) const noexcept {
    if(!initialized_)return Code::NotInitialized;if(!Owner())return Code::WrongOwner;
    if(b.checkpoint==Checkpoint::None)return Code::UnsafeBoundary;
    if(b.checkpoint!=Checkpoint::OwnerIdle&&b.checkpoint!=Checkpoint::BeforeOwnerDispatch&&
       b.checkpoint!=Checkpoint::AfterOuterReturn)return Code::UnsafeBoundary;
    if(native&&(b.checkpoint==Checkpoint::BeforeOwnerDispatch||b.mouseBridgeDepth||b.coreCallbackDepth||b.nativeUpDepth||
                b.nativeObserversInFlight||b.nativeInputsInFlight))return Code::UnsafeBoundary;
    return Code::Ok;
}
Code Manager::Initialize(const Native::HostImage& image,HWND root,uint64_t epoch) noexcept {
    KeepError keep;if(initialized_)return Code::Identity;
    DWORD process{};const DWORD owner=GetWindowThreadProcessId(root,&process);
    const uint64_t creation=Creation();
    if(!root||!epoch||owner!=GetCurrentThreadId()||process!=GetCurrentProcessId()||!creation||
       GetAncestor(root,GA_ROOT)!=root||Native::VerifyProfile(image)!=Native::ProfileResult::Ok)return Code::Identity;
    if(!Pin())return Code::Pin;
    image_=image;host_={process,creation,reinterpret_cast<uintptr_t>(root)};owner_=owner;rootEpoch_=epoch;initialized_=true;
    return Code::Ok;
}
#ifdef BRUSHLAB_DOCUMENT_PUBLICATION_TESTING
Code Manager::InitializeFixture(BrushLabDocumentRouteGate::Host host,uint64_t epoch,
                               Native::ReaderAccess access,Native::NativeFunctions functions) noexcept {
    if(initialized_||!host.pid||!host.creation||!host.root||!epoch||!access.read||!access.observe||
       !functions.copy||!functions.lock||!functions.release)return Code::Identity;
    host_=host;rootEpoch_=epoch;owner_=GetCurrentThreadId();fixture_=true;fixtureAccess_=access;fixtureFunctions_=functions;
    initialized_=true;return Code::Ok;
}
#endif
void Manager::Revoke(Domain& d,Cause cause) noexcept {
    d.active.store(false,std::memory_order_seq_cst);
    auto* expected=&d;current_.compare_exchange_strong(expected,nullptr,std::memory_order_acq_rel);
    if(d.revoked==Cause::None)d.revoked=cause==Cause::None?Cause::Explicit:cause;
}
void Manager::Poison() noexcept {
    disabled_.store(true,std::memory_order_release);++invalidationSerial_;
    for(size_t n=0;n<used_;++n)Revoke(*domains_[n],Cause::Quarantine);
}
Code Manager::Cleanup(Domain& d,const OwnerBoundary& b) noexcept {
    const Code check=Check(b,true);if(check!=Code::Ok)return check;
    if(d.retired)return Code::Retired;if(!d.retirementRequested)return Code::Deferred;
    Revoke(d,d.revoked==Cause::None?Cause::Explicit:d.revoked);
    if(d.readers.load(std::memory_order_seq_cst))return Code::Deferred;
    // No LL/native busy section. Ref release may reenter; operation_ remains held.
    d.snapshot.Clear();
    if(d.refsInitialized){
        d.referenceResult=d.refs.Invalidate();
        if(d.referenceResult!=Native::Result::Ok||d.refs.Stats().quarantined){Poison();return d.code=Code::Quarantined;}
        d.referenceResult=d.refs.Drain();
        if(d.referenceResult!=Native::Result::Ok){Poison();return d.code=Code::Quarantined;}
        d.referenceResult=d.refs.Close();
        if(d.referenceResult!=Native::Result::Ok){Poison();return d.code=Code::Quarantined;}
        d.refsInitialized=false;
    }
    if(d.accessInitialized){d.accessResult=d.access.Invalidate();d.accessInitialized=false;}
    d.retired=true;return d.code=Code::Retired;
}
Code Manager::CaptureAndPublish(const OwnerBoundary& b,Generation& output) noexcept {
    KeepError keep;output=0;const Code check=Check(b,true);if(check!=Code::Ok)return check;
    if(disabled_.load(std::memory_order_acquire))return Code::Quarantined;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    // A failed refresh must not leave the old inventory offered as current.
    // Revocation retains every old reference and its explicit owner obligations.
    if(auto* previous=current_.load(std::memory_order_acquire))Revoke(*previous,Cause::Superseded);
    size_t slot=MaxGenerations;bool recycled=false;
    if(used_<MaxGenerations){
        slot=used_;
    }else{
        auto* active=current_.load(std::memory_order_acquire);
        Generation oldest=UINT64_MAX;
        for(size_t n=0;n<used_;++n){
            auto* candidate=domains_[n];
            if(!candidate){slot=n;recycled=true;break;}
            if(candidate!=active&&candidate->retired&&!candidate->active.load(std::memory_order_seq_cst)&&
               !candidate->readers.load(std::memory_order_seq_cst)&&!candidate->refsInitialized&&!candidate->accessInitialized&&
               candidate->generation<oldest){
                oldest=candidate->generation;slot=n;recycled=true;
            }
        }
        if(slot==MaxGenerations)return Code::Capacity;
    }
    Domain* d=new(std::nothrow) Domain;if(!d)return Code::Capacity;
    const Generation gen=++nextGeneration_;
    d->generation=gen;
    if(recycled){delete domains_[slot];domains_[slot]=d;}
    else domains_[used_++]=d;
    const uint64_t revision=invalidationSerial_;
    Code outcome=Code::Ok;
#ifdef BRUSHLAB_DOCUMENT_PUBLICATION_TESTING
    if(fixture_){d->readerAccess=fixtureAccess_;d->referenceResult=d->refs.InitializeFixture(fixtureFunctions_,owner_,d->generation);}
    else
#endif
    {
        d->accessResult=d->access.Initialize(image_,reinterpret_cast<HWND>(host_.root));
        if(d->accessResult!=Native::AccessResult::Ok)outcome=Code::Access;
        else {d->accessInitialized=true;d->readerAccess=d->access.Access();
            d->referenceResult=d->refs.InitializeHost(image_,owner_,d->generation);}
    }
    if(outcome==Code::Ok&&d->referenceResult!=Native::Result::Ok)outcome=Code::References;
    d->refsInitialized=d->referenceResult==Native::Result::Ok;
    Native::Reader reader(d->refs,d->readerAccess);
    if(outcome==Code::Ok){d->read=reader.Capture(host_.root,d->snapshot);if(d->read!=Native::ReadResult::Ok)outcome=Code::Capture;}
    if(outcome==Code::Ok){d->read=reader.Validate(d->snapshot);if(d->read!=Native::ReadResult::Ok)outcome=Code::Validate;}
    if(outcome==Code::Ok&&(!Fill(d->snapshot,rootEpoch_,d->generation,d->publication)||
       !BrushLabDocumentRouteGate::detail::Same(d->publication.host,host_)||d->snapshot.root.owner!=owner_))outcome=Code::Identity;
    if(outcome==Code::Ok&&(revision!=invalidationSerial_||disabled_.load(std::memory_order_acquire)))outcome=Code::Revoked;
    if(outcome!=Code::Ok){d->code=outcome;d->retirementRequested=true;
        const Code cleaned=Cleanup(*d,b);d->code=outcome;return cleaned==Code::Quarantined?cleaned:outcome;}
    d->published=true;d->active.store(true,std::memory_order_seq_cst);current_.store(d,std::memory_order_release);
    output=d->generation;return d->code=Code::Ok;
}
Lease Manager::BorrowPublished() const noexcept {
    auto* d=current_.load(std::memory_order_acquire);if(!d)return {};
    d->readers.fetch_add(1,std::memory_order_seq_cst);
    if(!d->active.load(std::memory_order_seq_cst)||disabled_.load(std::memory_order_acquire)||
       current_.load(std::memory_order_acquire)!=d){d->readers.fetch_sub(1,std::memory_order_seq_cst);return {};}
    return Lease(d);
}
const Route::Publication* Manager::ReadOwnerPublication(Generation g) const noexcept {
    if(!Owner()||disabled_.load(std::memory_order_acquire))return nullptr;const auto* d=Find(g);
    return d&&d->published&&!d->retired&&d->snapshot.valid&&d->active.load(std::memory_order_seq_cst)?&d->publication:nullptr;
}
Code Manager::Validate(Domain& d,const OwnerBoundary& b) noexcept {
    const Code check=Check(b,false);if(check!=Code::Ok)return check;
    if(disabled_.load(std::memory_order_acquire))return Code::Quarantined;
    if(d.retired)return Code::Retired;
    if(!d.published||!d.active.load(std::memory_order_seq_cst))return Code::Revoked;
    Native::Reader reader(d.refs,d.readerAccess);d.read=reader.Validate(d.snapshot);
    if(d.read!=Native::ReadResult::Ok){Revoke(d,Cause::NativeChanged);return d.code=Code::Validate;}
    if(!d.active.load(std::memory_order_seq_cst)||disabled_.load(std::memory_order_acquire))return Code::Revoked;
    return d.code=Code::Ok;
}
Code Manager::ValidateOwner(Generation g,const OwnerBoundary& b) noexcept {
    KeepError keep;const Code check=Check(b,false);if(check!=Code::Ok)return check;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    auto* d=Find(g);return d?Validate(*d,b):Code::UnknownGeneration;
}
Code Manager::HitOwner(Generation g,int32_t x,int32_t y,uint32_t& index,const OwnerBoundary& b) noexcept {
    return ValidateAndHitOwner(g,x,y,index,b);
}
Code Manager::ValidateAndHitOwner(Generation g,int32_t x,int32_t y,uint32_t& index,const OwnerBoundary& b) noexcept {
    KeepError keep;index=Route::NoTarget;const Code check=Check(b,false);if(check!=Code::Ok)return check;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    auto* d=Find(g);if(!d)return Code::UnknownGeneration;
    const Code valid=Validate(*d,b);if(valid!=Code::Ok)return valid;
    size_t hit=SIZE_MAX;if(!Native::Reader::Hit(d->snapshot,x,y,hit)||hit>=d->publication.inventoryCount)return Code::NoHit;
    index=static_cast<uint32_t>(hit);return Code::Ok;
}
Code Manager::ValidateAndHitPairOwner(Generation g,int32_t x1,int32_t y1,int32_t x2,int32_t y2,
                                      uint32_t& index1,uint32_t& index2,const OwnerBoundary& b) noexcept {
    KeepError keep;index1=Route::NoTarget;index2=Route::NoTarget;
    const Code check=Check(b,false);if(check!=Code::Ok)return check;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    auto* d=Find(g);if(!d)return Code::UnknownGeneration;
    const Code valid=Validate(*d,b);if(valid!=Code::Ok)return valid;
    size_t hit1=SIZE_MAX,hit2=SIZE_MAX;
    if(!Native::Reader::Hit(d->snapshot,x1,y1,hit1)||hit1>=d->publication.inventoryCount)return Code::NoHit;
    if(!Native::Reader::Hit(d->snapshot,x2,y2,hit2)||hit2>=d->publication.inventoryCount)return Code::NoHit;
    index1=static_cast<uint32_t>(hit1);index2=static_cast<uint32_t>(hit2);return Code::Ok;
}
Code Manager::CompareTargetOwner(Generation old,uint32_t target,Generation newer,TargetObservation& out,const OwnerBoundary& b) noexcept {
    KeepError keep;out={};const Code check=Check(b,false);if(check!=Code::Ok)return check;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    auto* previous=Find(old);auto* now=Find(newer);
    if(!previous||!now)return Code::UnknownGeneration;
    if(newer<=old||!previous->published||previous->retired||previous->retirementRequested||
       !previous->refsInitialized||target>=previous->publication.inventoryCount)return Code::NoMatch;
    const Code valid=Validate(*now,b);if(valid!=Code::Ok)return valid;
    if(now->publication.capturedQpc<previous->publication.capturedQpc)return Code::NoMatch;
    const auto& expected=previous->publication.documents[target];uint32_t found=Route::NoTarget;
    for(uint32_t n=0;n<now->publication.inventoryCount;++n)if(Route::value::SameIdentity(expected,now->publication.documents[n])){
        if(found!=Route::NoTarget)return Code::NoMatch;found=n;}
    if(found==Route::NoTarget)return Code::NoMatch;
    out={old,newer,rootEpoch_,now->publication.capturedQpc,target,found,true,now->publication.activeIndex==found};return Code::Ok;
}
Code Manager::RevokeOwner(Generation g,Cause cause) noexcept {
    KeepError keep;if(!Owner())return initialized_?Code::WrongOwner:Code::NotInitialized;
    auto* d=Find(g);if(!d)return Code::UnknownGeneration;++invalidationSerial_;Revoke(*d,cause);return Code::Ok;
}
Code Manager::StopOwner(Cause cause) noexcept {
    KeepError keep;if(!Owner())return initialized_?Code::WrongOwner:Code::NotInitialized;
    disabled_.store(true,std::memory_order_release);++invalidationSerial_;
    for(size_t n=0;n<used_;++n)Revoke(*domains_[n],cause);return Code::Ok;
}
Code Manager::RetireOwner(Generation g,const OwnerBoundary& b) noexcept {
    KeepError keep;if(!Owner())return initialized_?Code::WrongOwner:Code::NotInitialized;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    auto* d=Find(g);if(!d)return Code::UnknownGeneration;
    d->retirementRequested=true;Revoke(*d,Cause::Explicit);return Cleanup(*d,b);
}
Code Manager::PollRetirementOwner(const OwnerBoundary& b) noexcept {
    KeepError keep;const Code check=Check(b,true);if(check!=Code::Ok)return check;
    if(operation_.test_and_set(std::memory_order_acquire))return Code::Busy;Unlock unlock{operation_};
    Code result=Code::Ok;
    for(size_t n=0;n<used_;++n)if(domains_[n]->retirementRequested&&!domains_[n]->retired){
        const Code r=Cleanup(*domains_[n],b);if(r==Code::Quarantined)return r;if(r!=Code::Retired)result=r;}
    return result;
}
Status Manager::StatusOwner(Generation g) const noexcept {
    KeepError keep;Status s{};if(!Owner()){s.code=initialized_?Code::WrongOwner:Code::NotInitialized;return s;}
    s.disabled=disabled_.load(std::memory_order_acquire);s.slotsUsed=used_;
    const auto* d=g?Find(g):current_.load(std::memory_order_acquire);if(!d){s.code=Code::UnknownGeneration;return s;}
    s.code=d->code;s.read=d->read;s.references=d->referenceResult;s.access=d->accessResult;s.stats=d->refs.Stats();
    s.generation=d->generation;s.readers=d->readers.load(std::memory_order_seq_cst);s.revoked=d->revoked;
    s.retirementRequested=d->retirementRequested;s.retired=d->retired;return s;
}
}
