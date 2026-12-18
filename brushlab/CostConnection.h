#pragma once
#include "MoveWorkCounter.h"
#include "TailGeometryRead.h"
#include "MoveWorkWinClock.h"
#include <cstdio>
#include <new>
#include <type_traits>

// Diagnostic shared by two translation units inside ONE independent DLL.
// Only calls already executing in a verified synchronous Consume may enter.
namespace BrushCostNext {
using Session=BrushMoveWork::Survey<BrushMoveWork::WinClock>;
inline Session once;
inline std::atomic<uint64_t> startedGeneration{};
inline thread_local bool withinMove{};

inline bool Start(uint64_t generation,DWORD requiredOwner) noexcept {
    if (!generation || requiredOwner!=BrushMoveWork::WinClock::Thread()) return false;
    const DWORD error=GetLastError();
    LARGE_INTEGER hz{};
    const bool started=QueryPerformanceFrequency(&hz) && hz.QuadPart>0 &&
                       once.StartOnOwner(uint64_t(hz.QuadPart)*15);
    if (started) startedGeneration.store(generation,std::memory_order_release);
    SetLastError(error);
    return started;
}
inline void Stop(uint64_t generation) noexcept {
    if (generation && startedGeneration.load(std::memory_order_acquire)==generation) once.Stop();
}

// Trivial storage lets an existing SEH finally block close the scope on both
// normal and exceptional returns, without wrapping or handling the exception.
struct MoveToken {
    alignas(Session::Move) unsigned char storage[sizeof(Session::Move)];
    Session::Move* scope;
    bool previous;
};
static_assert(std::is_trivial_v<MoveToken>);
inline void Open(MoveToken& token,uint64_t generation,uint64_t verifiedSequence) noexcept {
    token.scope=nullptr;
    token.previous=withinMove;
    const bool ok=generation && verifiedSequence &&
                  startedGeneration.load(std::memory_order_acquire)==generation && !once.Ready();
    if (!ok && !withinMove) return;
    token.scope=::new (static_cast<void*>(token.storage)) Session::Move(ok?&once:nullptr,verifiedSequence);
    withinMove=token.scope->Admitted();
}
inline void Close(MoveToken& token,bool returned) noexcept {
    if (!token.scope) return;
    if (returned) token.scope->Returned();
    token.scope->~Move();
    withinMove=token.previous;
}

// Tokens contain only small placement storage and a pointer, not the session
// records. The noinline wrappers are entered only with an existing Move/TLS
// observation boundary; an inactive 138 call still uses its original direct path.
struct AdmissionToken {alignas(Session::Admission) unsigned char storage[sizeof(Session::Admission)];Session::Admission* scope;};
struct FinishToken {alignas(Session::Finish) unsigned char storage[sizeof(Session::Finish)];Session::Finish* scope;};
static_assert(std::is_trivial_v<AdmissionToken> && std::is_trivial_v<FinishToken>);
inline bool AdmissionNeeded() noexcept {return Session::Admission::Needed();}
inline bool FinishNeeded() noexcept {return Session::Finish::Needed();}
inline void BeginAdmission(AdmissionToken& t,bool eligible,uint32_t caller,int32_t first,int32_t last,int32_t y) noexcept {
    t.scope=::new(static_cast<void*>(t.storage)) Session::Admission(eligible,caller,first,last,y);
}
inline void EndAdmission(AdmissionToken& t,bool returned,bool accepted) noexcept {
    const DWORD error=GetLastError();
    if(t.scope){if(returned)t.scope->Returned(accepted);t.scope->~Admission();t.scope=nullptr;}
    SetLastError(error);
}
inline void BeginFinish(FinishToken& t,uint32_t reason) noexcept {
    t.scope=::new(static_cast<void*>(t.storage)) Session::Finish(reason);
}
inline void EndFinish(FinishToken& t,bool returned) noexcept {
    const DWORD error=GetLastError();
    if(t.scope){if(returned)t.scope->Returned();t.scope->~Finish();t.scope=nullptr;}
    SetLastError(error);
}
template<class Region,class Sample>
__declspec(noinline) bool CountAdmission(Region* region,void* context,int first,int last,int y,Sample sample,uint32_t caller) {
    AdmissionToken token;BeginAdmission(token,true,caller,first,last,y);
    bool returned=false,result=false;
    __try {result=region->TryRow(context,first,last,y,sample);returned=true;}
    __finally {EndAdmission(token,returned,result);}
    return result;
}
template<class Function,class Region,class Sample>
__declspec(noinline) bool BarrierAdmission(Function next,Region* region,void* context,int first,int last,int y,Sample sample) {
    AdmissionToken token;BeginAdmission(token,false,0,first,last,y);bool returned=false,result=false;
    __try {result=next(region,context,first,last,y,sample);returned=true;}
    __finally {EndAdmission(token,returned,result);}
    return result;
}
template<class Function,class Region,class Reason>
__declspec(noinline) void CountFinish(Function next,Region* region,Reason reason) noexcept {
    FinishToken token;BeginFinish(token,uint32_t(reason));bool returned=false;
    __try {next(region,reason);returned=true;}
    __finally {EndFinish(token,returned);}
}

template<class Function,class Stats,class Sample>
__declspec(noinline) auto CountOwned(Function calc,void* ctx,int32_t first,int32_t last,int32_t y,
                                     Sample sample,const Stats before,Stats& stats) -> decltype(calc(ctx,first,last,y,sample,stats)) {
    using Outcome=decltype(calc(ctx,first,last,y,sample,stats));
    alignas(Session::Row) unsigned char store[sizeof(Session::Row)];
    auto* row=::new (static_cast<void*>(store)) Session::Row(int64_t(last)-first+1);
    Outcome result{};
    bool completed=false;
    __try {
        row->ObserveGeometry(ctx,first,last,y,BrushTailGeometry::ReadCheckedGeometry);
        result=calc(ctx,first,last,y,sample,stats);
        completed=true;
    } __finally {
        const DWORD error=GetLastError();
        if (completed) {
            if (result==Outcome::None) row->Returned(true,stats.resident-before.resident,
                stats.batched-before.batched,stats.nativeSample-before.nativeSample);
            else row->Returned(false);
        }
        row->~Row();
        SetLastError(error);
    }
    return result;
}

inline void Append(FILE* file,uint64_t generation,DWORD owner) noexcept {
    if (!file || !generation || startedGeneration.load(std::memory_order_acquire)!=generation || !once.Ready()) return;
    const DWORD error=GetLastError();
    std::fprintf(file,",\"owned_move_cost\":{\"owner\":%lu,\"generation\":%llu,\"stride\":256,"
        "\"row_scope\":\"synchronous_114_eligible_only\",\"cross_thread_unmeasured\":true,"
        "\"parts_timed\":false,\"move_limit\":%s,\"sequence_error\":%s,\"expired\":%s,\"moves\":[",
        owner,generation,once.MoveLimit()?"true":"false",once.SequenceError()?"true":"false",once.Expired()?"true":"false");
    for (size_t i=0;i<once.Size();++i) {
        const auto* r=once.TryRead(i);
        if (!r) break;
        std::fprintf(file,"%s{\"sequence\":%llu,\"begin\":%llu,\"end\":%llu,\"returned\":%u,"
            "\"rows\":%u,\"accepted\":%u,\"refused\":%u,\"abnormal\":%u,\"span\":%llu,"
            "\"resident_batch\":%llu,\"resident_scalar\":%llu,\"delegate_pixels\":%llu,"
            "\"selected_rows\":%u,\"excluded_samples\":%u,\"sampled_row_ticks\":%llu,"
            "\"tainted_rows\":%u,\"nested_rows\":%u,\"nested_moves\":%u,\"row_limit\":%u,\"in_flight_stop\":%u,"
            "\"invalid_counts\":%u,\"invalid_span\":%u,\"bad_clock\":%u,\"diagnostic_limit\":%u",
            i?",":"",r->sequence,r->begin,r->end,unsigned(r->returned),r->rows,r->accepted,r->refused,r->abnormal,r->span,
            r->residentBatch,r->residentScalar,r->delegated,r->samples,r->excludedSampledRows,r->sampledRowTicks,
            r->taintedRows,r->nestedRows,r->nestedMoves,unsigned(r->rowLimit),unsigned(r->cutAtStop),
            unsigned(r->invalidCounts),unsigned(r->invalidSpan),unsigned(r->badClock),unsigned(r->diagnosticLimit));
        r->publishedGpu.Write(file);
        r->savedReferenceRows.Append(file);
        std::fprintf(file,",\"empty_refusals_avoided\":%u",r->emptyRefusalsAvoided);
        std::fprintf(file,",\"single_pixel_searches_avoided\":%u",r->singlePixelSearchesAvoided);
        BrushTailGeometry::Append(file,r->boundary);
        if(const auto* records=once.TryReadAdmission(*r))BrushRowAdmission::Append(file,r->admission,records);
        std::fputc('}',file);
    }
    std::fputc(']',file);
    if (const auto* edges = once.ShortEdges()) BrushShortEdge::Append(file, *edges);
    std::fputc('}',file);
    SetLastError(error);
}
}
