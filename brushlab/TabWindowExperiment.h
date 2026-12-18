#pragma once
#include "TabClickDelivery.h"
#include <windows.h>

namespace BrushLabInput { struct MouseConfig; }
namespace BrushLabTabWindow {
// Controlled two-document experiment. Tokens are independent document-creation
// witnesses supplied by the scratch controller, never SDK document/layer IDs.
constexpr ULONG_PTR EnrollmentTag=0x42544431;
struct Enrollment {
    uint32_t bytes=sizeof(Enrollment),version=1;
    uint64_t pid{},creation{},root{},ownerThread{},sourceCanvas{},targetCanvas{};
    uint64_t sourceDocument{},targetDocument{},observedQpc{};
    RECT rootScreen{},sourceScreen{},targetTab{},targetBody{};
};
struct Snapshot {
    bool registered{},requested{},armed{},bound{},claimed{},alreadyActive{},jobQueued{},jobStarted{},
         downEntered{},downReturned{},upEntered{},upReturned{},targetObserved{},finished{};
    unsigned reason{},fallbackDown{},fallbackUp{},unknownDown{},unknownUp{};
    uint64_t serial{},session{},sourceDown{},sourceUp{},clickDown{},clickUp{},nativeReturn{},outerReturn{};
    DWORD postError{},downException{},upException{};
    uint64_t jobBeginQpc{},downBeginQpc{},downReturnQpc{},upBeginQpc{},upReturnQpc{};
    uint64_t ownerHeldDownQpc{},ownerHeldUpQpc{};
};
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
bool Register(HWND panel,WPARAM sender,const COPYDATASTRUCT*) noexcept;
bool SetEnabled(bool) noexcept;
bool CanStartDocumentRoute(HWND root) noexcept;
void ConfigureCapture(BrushLabInput::MouseConfig&) noexcept;
void BindSource(const BrushLabTabDelivery::StrokeKey&) noexcept;
void OwnerRelease(const BrushLabTabDelivery::StrokeKey&,uint64_t up,uint64_t returned,uint64_t ack) noexcept;
void OuterReturn(uint64_t session,uint64_t up,uint64_t returned) noexcept;
void Cancel(BrushLabTabDelivery::Reason why=BrushLabTabDelivery::Reason::Explicit) noexcept;
void Poll() noexcept;
bool FilterDispatch(const MSG*) noexcept;
Snapshot Status() noexcept;
void StatusText(wchar_t*,size_t) noexcept;
#else
inline bool Register(HWND,WPARAM,const COPYDATASTRUCT*) noexcept{return false;}
inline bool SetEnabled(bool) noexcept{return false;}
inline bool CanStartDocumentRoute(HWND) noexcept{return true;}
inline void ConfigureCapture(BrushLabInput::MouseConfig&) noexcept{}
inline void BindSource(const BrushLabTabDelivery::StrokeKey&) noexcept{}
inline void OwnerRelease(const BrushLabTabDelivery::StrokeKey&,uint64_t,uint64_t,uint64_t) noexcept{}
inline void OuterReturn(uint64_t,uint64_t,uint64_t) noexcept{}
inline void Cancel(BrushLabTabDelivery::Reason=BrushLabTabDelivery::Reason::Explicit) noexcept{}
inline void Poll() noexcept{}
inline bool FilterDispatch(const MSG*) noexcept{return false;}
inline Snapshot Status() noexcept{return {};}
inline void StatusText(wchar_t* out,size_t n) noexcept{if(n)out[0]=0;}
#endif
}
