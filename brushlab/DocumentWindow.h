#pragma once
#include "NativeDocumentProfile.h"
#include "TabClickDelivery.h"
#include <windows.h>

namespace BrushLabInput {struct MouseConfig;}
namespace BrushLabDocumentWindow {
struct Snapshot {
    bool registered{},requested{},armed{},bound{},claimed{},jobQueued{},jobStarted{},
         downEntered{},downReturned{},upEntered{},upReturned{},targetObserved{},finished{},retired{},rootEnded{},
         collectorEndObserved{},abandonedPair{},rootUiUnsettled{};
    uint64_t generation{},confirmationGeneration{},serial{},session{},sourceDown{},sourceUp{},
             clickDown{},clickUp{},nativeReturn{},outerReturn{},rootRiskQpc{};
    uint32_t inventoryCount{},sourceIndex{},targetIndex{32},reason{},publicationCode{},
             ownerHeldDown{},ownerHeldUp{},passedDown{},passedUp{},unknownDown{},unknownUp{},ownerDebt{},ownerEnd{};
    DWORD postError{},downException{},upException{};
};
// Owner-only immutable registration identity, distinct from a bound stroke.
// captureSession is the real once-configured session even if no DOWN occurred.
// An existing slot can outlive its panel HWND. Reading its stored panel value
// does not authorize use/reopening of that window or starting another capture.
struct CaptureBinding {
    uint64_t serial{},generation{},captureSession{};
    HWND panel{},root{};DWORD owner{};bool requested{};
};
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
// Explicit filter-panel opt-in, on a verified owner idle boundary. The diagnostic
// button remains a different operation and never enables this component.
bool Prepare(const BrushLabNativeDocuments::HostImage&,HWND panel) noexcept;
bool Requested() noexcept;
bool ReadCaptureBinding(HWND panel,CaptureBinding&) noexcept;
// Raw current registration identity for this owner/root. Its stored panel can
// be an older destroyed panel; this grants no permission to use that HWND.
bool ReadOwnerCaptureBinding(HWND root,CaptureBinding&) noexcept;
bool CanEnableBrush(HWND root) noexcept;
void ConfigureCapture(BrushLabInput::MouseConfig&) noexcept;
void BindSource(const BrushLabTabDelivery::StrokeKey&) noexcept;
void OwnerRelease(const BrushLabTabDelivery::StrokeKey&,uint64_t,uint64_t,uint64_t) noexcept;
void OuterReturn(uint64_t session,uint64_t up,uint64_t returned) noexcept;
void Cancel(BrushLabTabDelivery::Reason=BrushLabTabDelivery::Reason::Explicit) noexcept;
void RootBoundary(HWND,UINT) noexcept;
bool FilterDispatch(const MSG*) noexcept;
void Poll() noexcept;
Snapshot Status() noexcept;
void StatusText(wchar_t*,size_t) noexcept;
#else
inline bool Prepare(const BrushLabNativeDocuments::HostImage&,HWND) noexcept{return false;}
inline bool Requested() noexcept{return false;}
inline bool ReadCaptureBinding(HWND,CaptureBinding& out) noexcept{out={};return false;}
inline bool ReadOwnerCaptureBinding(HWND,CaptureBinding& out) noexcept{out={};return false;}
inline bool CanEnableBrush(HWND) noexcept{return true;}
inline void ConfigureCapture(BrushLabInput::MouseConfig&) noexcept{}
inline void BindSource(const BrushLabTabDelivery::StrokeKey&) noexcept{}
inline void OwnerRelease(const BrushLabTabDelivery::StrokeKey&,uint64_t,uint64_t,uint64_t) noexcept{}
inline void OuterReturn(uint64_t,uint64_t,uint64_t) noexcept{}
inline void Cancel(BrushLabTabDelivery::Reason=BrushLabTabDelivery::Reason::Explicit) noexcept{}
inline void RootBoundary(HWND,UINT) noexcept{}
inline bool FilterDispatch(const MSG*) noexcept{return false;}
inline void Poll() noexcept{}
inline Snapshot Status() noexcept{return {};}
inline void StatusText(wchar_t* out,size_t n) noexcept{if(n)out[0]=0;}
#endif
}
