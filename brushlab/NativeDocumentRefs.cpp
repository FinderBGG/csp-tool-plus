#include "NativeDocumentRefs.h"
#include <cstring>
#include <limits>
#include <utility>

namespace BrushLabNativeDocuments {
namespace {
static_assert(std::atomic<uint64_t>::is_always_lock_free);
struct KeepError { DWORD value=GetLastError(); ~KeepError(){SetLastError(value);} };
constexpr uint64_t Tag(uint64_t serial,uint32_t state) noexcept {return serial*8+state;}
constexpr uint32_t Kind(uint64_t tag) noexcept {return uint32_t(tag&7);}
bool SafeRead(uintptr_t address,void* out,size_t bytes) noexcept {
    __try {std::memcpy(out,reinterpret_cast<const void*>(address),bytes);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Within(const HostImage& im,size_t rva,size_t n) noexcept {
    return im.base && rva<=im.mappedSize && n<=im.mappedSize-rva &&
        im.base<=std::numeric_limits<uintptr_t>::max()-im.mappedSize;
}
template<class T> bool ReadAt(const HostImage& im,size_t rva,T& out) noexcept {
    return Within(im,rva,sizeof(T))&&SafeRead(im.base+rva,&out,sizeof(T));
}
template<size_t N> bool Same(const HostImage& im,size_t rva,const uint8_t(&bytes)[N]) noexcept {
    uint8_t actual[N]{};
    return Within(im,rva,N)&&SafeRead(im.base+rva,actual,N)&&std::memcmp(actual,bytes,N)==0;
}
template<size_t N> bool Name(const HostImage& im,size_t rva,const char(&name)[N]) noexcept {
    char actual[N]{};
    return Within(im,rva,N)&&SafeRead(im.base+rva,actual,N)&&std::memcmp(actual,name,N)==0;
}
int NativeFilter(DWORD code) noexcept {
    // Let C++ EH unwind its own stack; catch it at the outer boundary.
    return code==0xe06d7363u?EXCEPTION_CONTINUE_SEARCH:EXCEPTION_EXECUTE_HANDLER;
}
DWORD CopySeh(CopySharedFn f,Pair* out,const Pair* src,Pair** returned) {
    __try {*returned=f(out,src);return 0;}
    __except(NativeFilter(GetExceptionCode())) {return GetExceptionCode();}
}
DWORD LockSeh(LockWeakFn f,const Pair* src,Pair* out,Pair** returned) {
    __try {*returned=f(src,out);return 0;}
    __except(NativeFilter(GetExceptionCode())) {return GetExceptionCode();}
}
DWORD ReleaseSeh(ReleaseControlFn f,uintptr_t* control) {
    __try {f(control);return 0;}
    __except(NativeFilter(GetExceptionCode())) {return GetExceptionCode();}
}
DWORD AcquireNative(NativeFunctions f,bool weak,const Pair* src,Pair* out,Pair** returned) noexcept {
    try {return weak?LockSeh(f.lock,src,out,returned):CopySeh(f.copy,out,src,returned);}
    catch(...){return 0xe06d7363u;}
}
DWORD ReleaseNative(ReleaseControlFn f,uintptr_t* control) noexcept {
    try {return ReleaseSeh(f,control);}catch(...){return 0xe06d7363u;}
}
bool Executable(uintptr_t address) noexcept {
    MEMORY_BASIC_INFORMATION m{};
    if(!VirtualQuery(reinterpret_cast<const void*>(address),&m,sizeof(m))||m.State!=MEM_COMMIT||
       (m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    const DWORD p=m.Protect&0xff;
    return p==PAGE_EXECUTE||p==PAGE_EXECUTE_READ||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;
}
}

ProfileResult VerifyProfile(const HostImage& im) noexcept {
    KeepError error;
    const auto& prof=BrushLabProfileV2::Active();
    if(im.actualFileSha256!=prof.hostSha256Bytes)return ProfileResult::Identity;
    if(!prof.imageSize||im.mappedSize!=prof.imageSize||!Within(im,0,im.mappedSize))return ProfileResult::Range;
    uint16_t mz{},machine{},magic{};uint32_t nt{},signature{},stamp{},size{};
    if(!ReadAt(im,0,mz)||!ReadAt(im,0x3c,nt))return ProfileResult::Read;
    if(mz!=0x5a4d||nt>0x1000)return ProfileResult::Pe;
    if(!ReadAt(im,nt,signature)||!ReadAt(im,nt+4,machine)||!ReadAt(im,nt+8,stamp)||
       !ReadAt(im,nt+24,magic)||!ReadAt(im,nt+0x50,size))return ProfileResult::Read;
    if(signature!=0x4550||machine!=0x8664||magic!=0x20b||stamp!=prof.timeDateStamp||size!=im.mappedSize)
        return ProfileResult::Pe;
    if(prof.source==CspProfileV2::ProfileSource::Builtin){
        if(!Same(im,Profile::SharedCopy,Profile::SharedCopyBytes)||
           !Same(im,Profile::ReleaseControl,Profile::ReleaseControlBytes)||
           !Same(im,Profile::WeakLock,Profile::WeakLockBytes))return ProfileResult::Code;
    }else{
        if(!BrushLabProfileV2::VerifyDocumentGuards(im.base))return ProfileResult::Code;
    }
    if(!Name(im,prof.document.PWViewTypeDescriptor+16,".?AVPWView@Planeswalker@@")||
       !Name(im,prof.document.WeakCanvasHolderTypeDescriptor+16,
           ".?AV?$holder@V?$weak_ptr@VPWCanvas@Planeswalker@@@boost@@@any@boost@@"))return ProfileResult::Type;
    uintptr_t col{};uint32_t values[6]{};
    if(!ReadAt(im,prof.document.WeakCanvasHolderVtable-8,col)||col<im.base||
       !Within(im,col-im.base,sizeof(values))||!SafeRead(col,values,sizeof(values)))return ProfileResult::Type;
    if(values[0]!=1||values[1]!=0||values[3]!=prof.document.WeakCanvasHolderTypeDescriptor||values[5]!=col-im.base)
        return ProfileResult::Type;
    return ProfileResult::Ok;
}

bool OwnerRefs::Owner() const noexcept {return ownerThread_!=0&&ownerThread_==GetCurrentThreadId();}
Result OwnerRefs::Init(NativeFunctions f,DWORD t,uint64_t e) noexcept {
    KeepError error;
    if(initialized_||!f.copy||!f.lock||!f.release||!t||!e||e<=epoch_)return Result::Closed;
    if(t!=GetCurrentThreadId()||(ownerThread_&&t!=ownerThread_))return Result::WrongThread;
    if(Stats().live||Stats().queued||Stats().quarantined)return Result::Outstanding;
    functions_=f;ownerThread_=t;epoch_=e;initialized_=true;active_=true;busy_=false;poisoned_=false;
    lastFault_=0;return Result::Ok;
}
Result OwnerRefs::InitializeHost(const HostImage& im,DWORD t,uint64_t e) noexcept {
    KeepError error;
    if(t!=GetCurrentThreadId())return Result::WrongThread;
    const auto& doc=BrushLabProfileV2::Active().document;
    if(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))!=im.base||VerifyProfile(im)!=ProfileResult::Ok||
       !Executable(im.base+doc.SharedCopy)||!Executable(im.base+doc.WeakLock)||
       !Executable(im.base+doc.ReleaseControl))return Result::ProfileMismatch;
    return Init({reinterpret_cast<CopySharedFn>(im.base+doc.SharedCopy),
        reinterpret_cast<LockWeakFn>(im.base+doc.WeakLock),
        reinterpret_cast<ReleaseControlFn>(im.base+doc.ReleaseControl)},t,e);
}
OwnerAnchor OwnerRefs::Anchor(uintptr_t object) noexcept {
    KeepError error;OwnerAnchor a;
    if(Owner()&&initialized_&&active_&&!busy_&&!poisoned_&&object){a.domain_=this;a.epoch_=epoch_;a.object_=object;}
    return a;
}
Result OwnerRefs::CopyRoot(const OwnerAnchor& a,const Pair* s,Ref& out) noexcept {return Acquire(nullptr,&a,s,false,out);}
Result OwnerRefs::CopyHeld(const Ref& p,const Pair* s,Ref& out) noexcept {return Acquire(&p,nullptr,s,false,out);}
Result OwnerRefs::LockHeld(const Ref& p,const Pair* s,Ref& out) noexcept {return Acquire(&p,nullptr,s,true,out);}
Result OwnerRefs::Acquire(const Ref* parent,const OwnerAnchor* anchor,const Pair* source,bool weak,Ref& out) noexcept {
    KeepError error;
    if(!Owner())return Result::WrongThread;
    if(!initialized_)return Result::Closed;
    if(!active_||poisoned_)return Result::Invalidated;
    if(busy_)return Result::Busy;
    if(out.domain_)return Result::OutputNotEmpty;
    if(parent){if(parent->domain_!=this||!Read(parent->index_,parent->serial_).control)return Result::BadParent;}
    else if(!anchor||anchor->domain_!=this||anchor->epoch_!=epoch_||!anchor->object_||weak||
            anchor->object_>std::numeric_limits<uintptr_t>::max()-Profile::RootSashSlot||
            reinterpret_cast<uintptr_t>(source)!=anchor->object_+Profile::RootSashSlot)return Result::BadAnchor;
    const uintptr_t address=reinterpret_cast<uintptr_t>(source);
    const uintptr_t pool=reinterpret_cast<uintptr_t>(slots_);
    if(!address||(address%alignof(Pair))||address>std::numeric_limits<uintptr_t>::max()-sizeof(Pair)||
       (address<pool+sizeof(slots_)&&address+sizeof(Pair)>pool))return Result::BadSlot;
    size_t index=Count;
    for(size_t i=0;i<Count;++i)if(Kind(slots_[i].tag.load(std::memory_order_acquire))==uint32_t(State::Free)){index=i;break;}
    if(index==Count||nextSerial_>=std::numeric_limits<uint64_t>::max()/8)return Result::Capacity;
    Slot& slot=slots_[index];const uint64_t serial=++nextSerial_;slot.pair={};
    slot.tag.store(Tag(serial,uint32_t(State::Acquiring)),std::memory_order_release);busy_=true;
    Pair* returned=nullptr;
    const DWORD fault=AcquireNative(functions_,weak,source,&slot.pair,&returned);
    busy_=false;
    if(fault){lastFault_=fault;poisoned_=true;active_=false;
        // Copy and weak lock publish control before acquiring its count. After a
        // fault its ownership cannot be inferred from non-null output. Never retry.
        slot.tag.store(Tag(serial,uint32_t(State::Quarantined)),std::memory_order_release);return Result::NativeFault;}
    if(!slot.pair.control){const bool malformed=slot.pair.object!=0||returned!=&slot.pair;slot.pair={};
        slot.tag.store(Tag(serial,uint32_t(State::Free)),std::memory_order_release);
        if(malformed){poisoned_=true;active_=false;return Result::NativeContract;}return Result::Empty;}
    ++acquisitions_;
    slot.tag.store(Tag(serial,uint32_t(State::Live)),std::memory_order_release);
    if(returned!=&slot.pair||!slot.pair.object){
        const Result cleanup=ReleaseSlot(index);poisoned_=true;active_=false;
        return cleanup==Result::Ok?Result::NativeContract:cleanup;
    }
    // Fixture/native release reentry may invalidate the domain; an acquisition
    // never republishes a usable handle after such invalidation.
    if(!active_){const Result cleanup=ReleaseSlot(index);return cleanup==Result::Ok?Result::Invalidated:cleanup;}
    out.domain_=this;out.index_=index;out.serial_=serial;return Result::Ok;
}
Pair OwnerRefs::Read(size_t i,uint64_t serial) const noexcept {
    KeepError error;
    if(!Owner()||!initialized_||!active_||poisoned_||busy_||i>=Count)return {};
    if(slots_[i].tag.load(std::memory_order_acquire)!=Tag(serial,uint32_t(State::Live)))return {};
    return slots_[i].pair;
}
Result OwnerRefs::Release(size_t i,uint64_t serial) noexcept {
    KeepError error;if(i>=Count||!serial)return Result::Empty;
    Slot& slot=slots_[i];uint64_t expected=Tag(serial,uint32_t(State::Live));
    if(!slot.tag.compare_exchange_strong(expected,Tag(serial,uint32_t(State::Queued)),std::memory_order_acq_rel))
        return Kind(expected)==uint32_t(State::Quarantined)&&expected/8==serial?Result::Quarantined:Result::Empty;
    if(!Owner())return Result::Deferred;
    if(busy_)return Result::Deferred;
    return ReleaseSlot(i);
}
Result OwnerRefs::ReleaseSlot(size_t i) noexcept {
    Slot& slot=slots_[i];uint64_t tag=slot.tag.load(std::memory_order_acquire);
    if(Kind(tag)!=uint32_t(State::Live)&&Kind(tag)!=uint32_t(State::Queued))return Result::Empty;
    if(busy_)return Result::Busy;
    const uint64_t serial=tag/8;
    while(!slot.tag.compare_exchange_weak(tag,Tag(serial,uint32_t(State::Releasing)),std::memory_order_acq_rel)){
        if(tag/8!=serial||(Kind(tag)!=uint32_t(State::Live)&&Kind(tag)!=uint32_t(State::Queued)))return Result::Empty;
    }
    Pair owned=slot.pair;slot.pair={};busy_=true;
    const DWORD fault=owned.control?ReleaseNative(functions_.release,&owned.control):0;
    busy_=false;
    if(fault){lastFault_=fault;active_=false;poisoned_=true;slot.pair=owned;
        slot.tag.store(Tag(serial,uint32_t(State::Quarantined)),std::memory_order_release);return Result::NativeFault;}
    ++releases_;slot.tag.store(Tag(serial,uint32_t(State::Free)),std::memory_order_release);return Result::Ok;
}
Result OwnerRefs::Invalidate() noexcept {
    KeepError error;if(!Owner())return Result::WrongThread;if(!initialized_)return Result::Closed;
    active_=false;return Result::Ok;
}
Result OwnerRefs::Collect() noexcept {
    KeepError error;if(!Owner())return Result::WrongThread;if(!initialized_)return Result::Closed;
    if(busy_)return Result::Busy;
    Result result=Result::Ok;
    for(size_t i=0;i<Count;++i)if(Kind(slots_[i].tag.load(std::memory_order_acquire))==uint32_t(State::Queued)){
        const Result r=ReleaseSlot(i);if(r!=Result::Ok)result=r;}
    return result;
}
Result OwnerRefs::Drain() noexcept {
    KeepError error;if(!Owner())return Result::WrongThread;if(!initialized_)return Result::Closed;
    if(active_||busy_)return Result::Busy;
    Result result=Result::Ok;
    // Reverse creation order is not assumed by index reuse: select highest tag.
    for(size_t pass=0;pass<Count;++pass){size_t index=Count;uint64_t newest=0;
        for(size_t i=0;i<Count;++i){const uint64_t tag=slots_[i].tag.load(std::memory_order_acquire);
            if((Kind(tag)==uint32_t(State::Live)||Kind(tag)==uint32_t(State::Queued))&&tag>newest){newest=tag;index=i;}}
        if(index==Count)break;const Result r=ReleaseSlot(index);if(r!=Result::Ok)result=r;
    }
    if(Stats().quarantined)return Result::Quarantined;return result;
}
Result OwnerRefs::Close() noexcept {
    KeepError error;if(!Owner())return Result::WrongThread;if(!initialized_)return Result::Closed;
    if(active_||busy_)return Result::Busy;
    const RefStats s=Stats();if(s.live||s.queued||s.quarantined)return Result::Outstanding;
    initialized_=false;functions_={};return Result::Ok;
}
RefStats OwnerRefs::Stats() const noexcept {
    KeepError error;RefStats s{};
    // Only atomic state counts may be read off-owner; native counters stay owner-only.
    for(const Slot& slot:slots_){switch(State(Kind(slot.tag.load(std::memory_order_acquire)))){
        case State::Live:case State::Acquiring:case State::Releasing:++s.live;break;
        case State::Queued:++s.queued;break;case State::Quarantined:++s.quarantined;break;default:break;}}
    if(Owner()){s.acquisitions=acquisitions_;s.releases=releases_;s.lastFault=lastFault_;}return s;
}
Ref::~Ref() noexcept {(void)Reset();}
Ref::Ref(Ref&& other) noexcept:domain_(other.domain_),serial_(other.serial_),index_(other.index_){other.domain_=nullptr;other.serial_=0;}
Ref& Ref::operator=(Ref&& other) noexcept {
    if(this!=&other){(void)Reset();domain_=other.domain_;serial_=other.serial_;index_=other.index_;other.domain_=nullptr;other.serial_=0;}return *this;
}
Pair Ref::Get() const noexcept {return domain_?domain_->Read(index_,serial_):Pair{};}
Result Ref::Reset() noexcept {
    OwnerRefs* d=domain_;const uint64_t serial=serial_;const size_t i=index_;domain_=nullptr;serial_=0;
    return d?d->Release(i,serial):Result::Empty;
}
}
