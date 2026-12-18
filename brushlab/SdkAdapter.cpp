#include "SdkAdapter.h"
#include <cstring>
#if defined(BRUSHLAB_SDK_MOCK)
namespace BrushLabSdkTest {bool CancelNative(TriglavPlugInServer&) noexcept;}
#else
#include "NativeCancel.h"
#endif

namespace BrushLabSdk {
namespace {
struct String {
    TriglavPlugInStringService* service;
    TriglavPlugInStringObject value=nullptr;
    explicit String(TriglavPlugInStringService* s):service(s){}
    ~String(){if(value)service->releaseProc(value);}
};
bool Strings(TriglavPlugInStringService* s){
    return s&&s->createWithAsciiStringProc&&s->createWithUnicodeStringProc&&s->releaseProc;
}
bool Unicode(String& out,const wchar_t* value){
    size_t n=0;while(value[n])++n;
    return out.service->createWithUnicodeStringProc(&out.value,reinterpret_cast<const TriglavPlugInUniChar*>(value),static_cast<TriglavPlugInInt>(n))==kTriglavPlugInAPIResultSuccess&&out.value;
}
}
bool HasValidModuleInitializeServer(const TriglavPlugInServer& s) noexcept {
    const auto m=s.recordSuite.moduleInitializeRecord;
    return s.hostObject&&m&&m->getHostVersionProc&&m->setModuleIDProc&&m->setModuleKindProc;
}
bool RegisterModule(TriglavPlugInServer& s) noexcept {
    auto m=s.recordSuite.moduleInitializeRecord;auto strings=s.serviceSuite.stringService;
    if(!s.hostObject||!m||!Strings(strings)||!m->getHostVersionProc||!m->setModuleIDProc||!m->setModuleKindProc)return false;
    TriglavPlugInInt version=0;
    if(m->getHostVersionProc(&version,s.hostObject)!=kTriglavPlugInAPIResultSuccess||version<kTriglavPlugInNeedHostVersion)return false;
    String id(strings);
    // Use moduleKind=0 (non-filter) so CSP loads and retains CSP_BrushLab.dll for
    // the Settings Bridge V1 without registering a visible Filter menu entry.
    constexpr TriglavPlugInInt kHiddenModuleKind=0;
    return strings->createWithAsciiStringProc(&id.value,ModuleId,static_cast<TriglavPlugInInt>(std::strlen(ModuleId)))==kTriglavPlugInAPIResultSuccess&&id.value&&
        m->setModuleIDProc(s.hostObject,id.value)==kTriglavPlugInAPIResultSuccess&&
        m->setModuleKindProc(s.hostObject,kHiddenModuleKind)==kTriglavPlugInAPIResultSuccess;
}
bool RegisterFilter(TriglavPlugInServer& s) noexcept {
    auto f=s.recordSuite.filterInitializeRecord;auto strings=s.serviceSuite.stringService;
    if(!s.hostObject||!f||!Strings(strings)||!f->setFilterCategoryNameProc||!f->setFilterNameProc||
       !f->setCanPreviewProc||!f->setUseBlankImageProc||!f->setTargetKindsProc)return false;
    String category(strings),name(strings);const TriglavPlugInInt target=kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha;
    return Unicode(category,L"清漆层实验")&&Unicode(name,L"笔刷性能测试")&&
        f->setFilterCategoryNameProc(s.hostObject,category.value,'q')==kTriglavPlugInAPIResultSuccess&&
        f->setFilterNameProc(s.hostObject,name.value,'b')==kTriglavPlugInAPIResultSuccess&&
        f->setCanPreviewProc(s.hostObject,kTriglavPlugInBoolFalse)==kTriglavPlugInAPIResultSuccess&&
        f->setUseBlankImageProc(s.hostObject,kTriglavPlugInBoolTrue)==kTriglavPlugInAPIResultSuccess&&
        f->setTargetKindsProc(s.hostObject,&target,1)==kTriglavPlugInAPIResultSuccess;
}
bool AbortPixelTransaction(TriglavPlugInServer& s) noexcept {
    auto run=s.recordSuite.filterRunRecord;
    if(!s.hostObject||!run||!run->processProc)return false;
    // CSP 5.1.5's Abort process state alone is a no-op. Use the proven
    // cancellation transition of this unstarted, dialog-free handler first.
#if defined(BRUSHLAB_SDK_MOCK)
    if(!BrushLabSdkTest::CancelNative(s))return false;
#else
    if(!BrushLabNativeCancel::Cancel(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)),
        s.hostObject,reinterpret_cast<uintptr_t>(run->processProc)))return false;
#endif
    TriglavPlugInInt disposition=0;
    return run->processProc(&disposition,s.hostObject,kTriglavPlugInFilterRunProcessStateAbort)==kTriglavPlugInAPIResultSuccess&&
        disposition==kTriglavPlugInFilterRunProcessResultExit;
}
}
