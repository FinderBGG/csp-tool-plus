#pragma once
#include "InputTrace.h"
#include "InputJournal.h"
#include <windows.h>

namespace BrushLabInputTrace {
// An association between observed mouse packets. A hit HWND alone does not
// identify a document or establish that its pixels have finished drawing.
using OutsideStroke = BrushLabInput::OutsideStroke;

// Reads original packets by zero-based journal index without advancing the
// consumer. Run once for a qualified click, never on each mouse move.
template<class Read>
OutsideStroke StrokeBeforeOutsideDown(const BrushLabInput::Packet& click, Read read) noexcept {
    using namespace BrushLabInput;
    const auto ordinary = [](const Packet& p) {
        return p.source==Source::MouseLowLevel && (p.fields & KeyboardModifiers) &&
               !p.keyStates && (p.extraInfo & 0xffffff00u)!=0xff515700u;
    };
    if (!ordinary(click) || !click.session || !click.context || !click.observedQpc ||
        !click.targetWindow || click.sequence<3 || click.message!=WM_LBUTTONDOWN ||
        !(click.fields & MouseHitScope) || click.mouseHitScope!=uint32_t(MouseScope::NonCanvas)) return {};

    OutsideStroke result{};
    uint64_t later=click.observedQpc;
    // The cap only bounds identification of a click. It never limits drawing
    // samples or the recorded stroke. Missing or ambiguous history stays unknown.
    constexpr unsigned maxReads=1024;
    uint64_t index=click.sequence-1;
    for (unsigned n=0; index && n<maxReads; ++n) {
        --index;
        Packet p{};
        if (!read(index,p) || p.sequence!=index+1 || p.session!=click.session ||
            p.context!=click.context || !p.observedQpc || p.observedQpc>later || !ordinary(p)) return {};
        later=p.observedQpc;
        if (p.message==WM_MOUSEMOVE) continue;
        if (result.downSequence) {
            // Establish that the candidate DOWN was preceded by a released button.
            if (p.message==WM_LBUTTONUP) return result;
            return {};
        }
        if (!result.upSequence) {
            if (p.message!=WM_LBUTTONUP) return {};
            result.upSequence=p.sequence;
            result.upQpc=p.observedQpc;
            continue;
        }
        if (p.message!=WM_LBUTTONDOWN || !p.targetWindow || !(p.fields & MouseHitScope) ||
            p.mouseHitScope!=uint32_t(MouseScope::Canvas)) return {};
        result.session=p.session;
        result.context=p.context;
        result.downHit=p.targetWindow;
        result.downSequence=p.sequence;
        result.downQpc=p.observedQpc;
        result.clickSequence=click.sequence;
        result.clickQpc=click.observedQpc;
    }
    // At the start of this capture the first classified DOWN anchors the stroke.
    return index==0 && result.downSequence ? result : OutsideStroke{};
}

// The held owner lease pins journal storage. This out-of-prefix observation can
// stop an old binding, but never supplies a drawing point or advances a read or ACK.
bool RecentOutsideDown(const MouseRead&,uint64_t downSequence,uint64_t context,
                       uint64_t downQpc,BrushLabInput::Packet& out)noexcept;
OutsideStroke ReadOutsideStroke(const MouseRead&,const BrushLabInput::Packet& click)noexcept;
// Called by the owner when this specific outside DOWN ends its actual binding.
// The saving worker consumes this identity after all leases end.
struct BoundStrokeStart {uint64_t session=0, context=0, canvas=0, sequence=0, qpc=0;};
OutsideStroke PinStoppedOutsideStroke(const MouseRead&,const BrushLabInput::Packet&,const BoundStrokeStart&)noexcept;
}
