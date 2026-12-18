#include "NativeDocumentAccess.h"
#include <cstring>
#include <cwchar>
#include <limits>
#include <utility>

namespace BrushLabNativeDocuments {
namespace {
constexpr wchar_t RootClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040";
constexpr wchar_t CanvasClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
constexpr wchar_t Property[]=L"C9FB4C62-118E-4CAE-A5C4-576E35364137";
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
constexpr wchar_t TestRoot[]=L"BrushDocumentAccessFixture.Root.20261118";
constexpr wchar_t TestCanvas[]=L"BrushDocumentAccessFixture.Canvas.20261118";
constexpr wchar_t TestProperty[]=L"BrushDocumentAccessFixture.Backend.20261118";
#endif
struct KeepError {DWORD value=GetLastError();~KeepError(){SetLastError(value);}};
struct EndObserve {bool& value;~EndObserve(){value=false;}};
bool CopyBytes(uintptr_t address,void* out,size_t n) noexcept {
    __try {std::memcpy(out,reinterpret_cast<const void*>(address),n);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Creation(uint64_t& value) noexcept {
    FILETIME c{},x{},k{},u{};if(!GetProcessTimes(GetCurrentProcess(),&c,&x,&k,&u))return false;
    value=(uint64_t(c.dwHighDateTime)<<32)|c.dwLowDateTime;return value!=0;
}
bool Class(HWND w,const wchar_t* expected) noexcept {
    wchar_t name[128]{};const int n=GetClassNameW(w,name,128);
    return n>0&&n<127&&std::wcscmp(name,expected)==0;
}
bool RootFacts(HWND w,const wchar_t* name,DWORD pid,DWORD tid) noexcept {
    DWORD actual{};return w&&IsWindow(w)&&GetWindowThreadProcessId(w,&actual)==tid&&actual==pid&&
        GetAncestor(w,GA_ROOT)==w&&Class(w,name);
}
Box BoxOf(const RECT& r) noexcept {return {r.left,r.top,r.right,r.bottom};}
bool SameRect(const RECT& a,const RECT& b) noexcept {
    return a.left==b.left&&a.top==b.top&&a.right==b.right&&a.bottom==b.bottom;
}
struct Enumeration {
    HWND root{};DWORD process{},owner{};const wchar_t* canvasClass{};size_t count{};
    AccessResult result{AccessResult::Ok};std::vector<WindowInfo>* canvases{};
};
BOOL CALLBACK Child(HWND w,LPARAM arg) noexcept {
    auto& e=*reinterpret_cast<Enumeration*>(arg);
    if(++e.count>2048){e.result=AccessResult::Capacity;return FALSE;}
    wchar_t name[128]{};const int n=GetClassNameW(w,name,128);
    if(n<=0||n>=127){e.result=AccessResult::Enumeration;return FALSE;}
    if(std::wcscmp(name,e.canvasClass)!=0)return TRUE;
    DWORD pid{};
    if(GetWindowThreadProcessId(w,&pid)!=e.owner||pid!=e.process||GetAncestor(w,GA_ROOT)!=e.root||!IsChild(e.root,w)){
        e.result=AccessResult::Changed;return FALSE;}
    if(e.canvases->size()>=32){e.result=AccessResult::Capacity;return FALSE;}
    RECT rect{};if(!GetWindowRect(w,&rect)||rect.right<rect.left||rect.bottom<rect.top){e.result=AccessResult::Geometry;return FALSE;}
    for(const auto& seen:*e.canvases)if(seen.hwnd==reinterpret_cast<uintptr_t>(w)){e.result=AccessResult::Changed;return FALSE;}
    // Capacity was reserved outside the callback. No window text/native getter.
    e.canvases->push_back({reinterpret_cast<uintptr_t>(w),BoxOf(rect),IsWindowVisible(w)!=FALSE});return TRUE;
}
}

AccessResult NativeDocumentAccess::Bind(const HostImage& host,HWND root,bool requireProfile) noexcept {
    KeepError error;
    if(root_||active_)return last_=AccessResult::AlreadyBound;
    const DWORD current=GetCurrentThreadId(),pid=GetCurrentProcessId();DWORD rootPid{};
    if(GetWindowThreadProcessId(root,&rootPid)!=current||rootPid!=pid)return last_=AccessResult::WrongOwner;
    if(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))!=host.base||
       (requireProfile&&VerifyProfile(host)!=ProfileResult::Ok))return last_=AccessResult::Profile;
    const wchar_t* rootClass=RootClass;const wchar_t* property=Property;
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
    if(!requireProfile){rootClass=TestRoot;property=TestProperty;fixture_=true;}
#else
    if(!requireProfile)return last_=AccessResult::Profile;
#endif
    if(!RootFacts(root,rootClass,pid,current))return last_=AccessResult::Root;
    uint64_t creation{};if(!Creation(creation))return last_=AccessResult::Process;
    const auto backend=reinterpret_cast<uintptr_t>(GetPropW(root,property));
    if(!backend)return last_=AccessResult::Property;
    if(!RootFacts(root,rootClass,pid,current)||reinterpret_cast<uintptr_t>(GetPropW(root,property))!=backend)
        return last_=AccessResult::Changed;
    host_=host;root_=root;backend_=backend;process_=pid;owner_=current;creation_=creation;active_=true;
    return last_=AccessResult::Ok;
}
AccessResult NativeDocumentAccess::Initialize(const HostImage& host,HWND root) noexcept {return Bind(host,root,true);}
bool NativeDocumentAccess::CurrentRoot() const noexcept {
    if(!active_||GetCurrentThreadId()!=owner_||GetCurrentProcessId()!=process_||
       reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))!=host_.base)return false;
    const wchar_t* rootClass=RootClass;const wchar_t* property=Property;
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
    if(fixture_){rootClass=TestRoot;property=TestProperty;}
#endif
    uint64_t current{};
    return Creation(current)&&current==creation_&&RootFacts(root_,rootClass,process_,owner_)&&
        reinterpret_cast<uintptr_t>(GetPropW(root_,property))==backend_;
}
bool NativeDocumentAccess::Read(uintptr_t address,void* out,size_t n) noexcept {
    KeepError error;
    if(GetCurrentThreadId()!=owner_)return false;
    if(!active_){last_=AccessResult::Inactive;return false;}
    if(!address||!out||!n||n>256||address>std::numeric_limits<uintptr_t>::max()-n||
       reinterpret_cast<uintptr_t>(out)>std::numeric_limits<uintptr_t>::max()-n){last_=AccessResult::Memory;return false;}
    if(!CopyBytes(address,out,n)){last_=AccessResult::Memory;return false;}
    last_=AccessResult::Ok;return true;
}
bool NativeDocumentAccess::Observe(uintptr_t root,RootObservation& out) noexcept {
    KeepError error;
    if(GetCurrentThreadId()!=owner_)return false;
    if(!active_){last_=AccessResult::Inactive;return false;}
    if(observing_){last_=AccessResult::Busy;return false;}
    if(root!=reinterpret_cast<uintptr_t>(root_)){last_=AccessResult::Root;return false;}
    if(!CurrentRoot()){active_=false;last_=AccessResult::Changed;return false;}
    observing_=true;EndObserve ending{observing_};
    try {
        RootObservation observed;observed.canvases.reserve(32);
        RECT screen{},client{};POINT origin{};
        if(!GetWindowRect(root_,&screen)||!GetClientRect(root_,&client)||!ClientToScreen(root_,&origin)||
           screen.right<=screen.left||screen.bottom<=screen.top||client.right<=client.left||client.bottom<=client.top){
            last_=AccessResult::Geometry;return false;}
        const wchar_t* canvasClass=CanvasClass;
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
        if(fixture_)canvasClass=TestCanvas;
#endif
        Enumeration e{root_,process_,owner_,canvasClass,0,AccessResult::Ok,&observed.canvases};
        // EnumChildWindows has no meaningful return contract. Callback state
        // records limits/failures; root/backend/geometry are checked again below.
        (void)EnumChildWindows(root_,Child,reinterpret_cast<LPARAM>(&e));
        if(e.result!=AccessResult::Ok){last_=e.result;return false;}
        RECT endScreen{},endClient{};POINT endOrigin{};
        if(!CurrentRoot()){active_=false;last_=AccessResult::Changed;return false;}
        if(!GetWindowRect(root_,&endScreen)||!GetClientRect(root_,&endClient)||!ClientToScreen(root_,&endOrigin)||
           !SameRect(screen,endScreen)||!SameRect(client,endClient)||origin.x!=endOrigin.x||origin.y!=endOrigin.y){
            last_=AccessResult::Changed;return false;}
        LARGE_INTEGER qpc{};if(!QueryPerformanceCounter(&qpc)||qpc.QuadPart<=0){last_=AccessResult::Process;return false;}
        observed.root=root;observed.backend=backend_;observed.process=process_;observed.owner=owner_;observed.creation=creation_;
        observed.screen=BoxOf(screen);observed.client=BoxOf(client);observed.clientScreenX=origin.x;observed.clientScreenY=origin.y;
        observed.observedQpc=uint64_t(qpc.QuadPart);out=std::move(observed);last_=AccessResult::Ok;return true;
    }catch(...){last_=AccessResult::Memory;return false;}
}
bool NativeDocumentAccess::ReadCallback(void* context,uintptr_t address,void* out,size_t n) noexcept {
    KeepError error;return context&&static_cast<NativeDocumentAccess*>(context)->Read(address,out,n);
}
bool NativeDocumentAccess::ObserveCallback(void* context,uintptr_t root,RootObservation& out) noexcept {
    KeepError error;return context&&static_cast<NativeDocumentAccess*>(context)->Observe(root,out);
}
ReaderAccess NativeDocumentAccess::Access() noexcept {
    KeepError error;if(owner_!=GetCurrentThreadId()||!active_)return {};
    return {this,host_.base,host_.mappedSize,ReadCallback,ObserveCallback};
}
AccessResult NativeDocumentAccess::Invalidate() noexcept {
    KeepError error;if(owner_&&owner_!=GetCurrentThreadId())return AccessResult::WrongOwner;
    active_=false;return last_=AccessResult::Inactive;
}
AccessResult NativeDocumentAccess::LastResult() const noexcept {
    KeepError error;return owner_&&owner_!=GetCurrentThreadId()?AccessResult::WrongOwner:last_;
}
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
AccessResult NativeDocumentAccess::InitializeFixture(HWND root) noexcept {
    KeepError error;
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    return Bind({base,nt->OptionalHeader.SizeOfImage,{}},root,false);
}
const wchar_t* NativeDocumentAccess::FixtureRootClass() noexcept {return TestRoot;}
const wchar_t* NativeDocumentAccess::FixtureCanvasClass() noexcept {return TestCanvas;}
const wchar_t* NativeDocumentAccess::FixtureProperty() noexcept {return TestProperty;}
#endif
}
