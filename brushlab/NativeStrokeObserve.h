#pragma once
#include <windows.h>
#include <cstdint>

// Observation only. Never delays, suppresses or reconstructs native drawing.
namespace BrushLabNativeStroke {
struct Snapshot {
    bool installed=false,enabled=false,saved=false,drained=false;
    DWORD owner=0;
    uint64_t generation=0,records=0,overflow=0,inputsBegan=0,inputsReturned=0,inputsAbnormal=0;
    uint64_t consumeEntered=0,consumeReturned=0,consumeAbnormal=0,releaseEntered=0,releaseReturned=0,releaseAbnormal=0;
    uint64_t resourcesCleared=0,readFailures=0,unexpectedType=0,wrongThread=0,noInputScope=0,scopeOverflow=0,disabledWithWork=0;
    uint64_t observersInFlight=0,inputsInFlight=0;
    wchar_t evidence[1300]{};
};
bool Install(uintptr_t hostBase) noexcept; // private MinHook already initialized by Runtime
bool SetEnabled(bool on,DWORD owner) noexcept;
// Pair each true return with EndInput, including abnormal unwinding. Overflow scopes
// suppress nested observation to avoid misattributing work to the parent sequence.
bool BeginInput(uint64_t sequence,uint32_t kind) noexcept;
void EndInput(bool completed) noexcept;
// Lock-free monotonic counter of PWBrushToolStroke::Consume entries observed
// inside owner BeginInput..EndInput scopes (distinguishes real brush tools
// from non-brush tools such as Liquify, Selection, Move, Transform, Hand).
uint64_t ConsumeCount() noexcept;
using StrokeTickFn = void(*)() noexcept;
void SetStrokeTickCallback(StrokeTickFn fn) noexcept;
Snapshot Status() noexcept;
// Requires OFF and no scopes/callbacks in flight; caller is a control/panel path.
bool WriteEvidence(const wchar_t* folder) noexcept;
}

