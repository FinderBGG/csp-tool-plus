#pragma once
#include <cstdint>
#ifdef BRUSHLAB_TEST_BUILD
#include <cassert>
#ifndef BRUSHLAB_CONTRACT_CHECK
#define BRUSHLAB_CONTRACT_CHECK(expr) assert(expr)
#endif
#else
#if defined(_MSC_VER)
#include <intrin.h>
#ifndef BRUSHLAB_CONTRACT_CHECK
// S01: Keep fail-fast runtime contract enforcement in release DLL without emitting
// __FILEW__ local absolute build paths via CRT _wassert().
#define BRUSHLAB_CONTRACT_CHECK(expr) \
    do { if (!(expr)) { __fastfail(7u /* FAST_FAIL_FATAL_APP_EXIT */); } } while (0)
#endif
#else
#include <cstdlib>
#ifndef BRUSHLAB_CONTRACT_CHECK
#define BRUSHLAB_CONTRACT_CHECK(expr) do { if (!(expr)) { std::abort(); } } while (0)
#endif
#endif
#endif

namespace BrushLabQueue {
// UI-thread-local scheduling policy only. The native list owns all requests.
// Admission (exact caller/frame/manager/list/host checks) belongs to Runtime.
struct SharedPair {void* object=nullptr;void* control=nullptr;};
struct Ops {
    // false guarantees no reference was acquired and destination remains empty.
    // Mutating native helpers may propagate an exception. A partial native
    // mutation is not converted to a refusal and must not be retried.
    bool (*retain)(SharedPair*,const SharedPair*)=nullptr;
    void (*reset)(SharedPair*)=nullptr;
    int (*start)(void*)=nullptr;
};
enum class Reason : unsigned {
    ScopeExit,NestedDispatch,Consumer,UnknownStart,OtherManager,Disable,
    EpochChanged,RetainRefused,Exception,Count
};
constexpr unsigned ReasonCount=static_cast<unsigned>(Reason::Count);
constexpr const char* ReasonNames[ReasonCount]={"scope_exit","nested_dispatch","consumer",
    "unknown_start","other_manager","disable","epoch_changed","retain_refused","exception"};
struct Counters {
    // entries counts Start hooks, deferred counts omitted exact-caller starts,
    // forwardedEntries counts calls taking the original path. originalStarts
    // also includes explicit Flush calls, so it has a different denominator.
    uint64_t entries=0,deferred=0,forwardedEntries=0,retained=0,released=0,
        originalStarts=0,flushes=0,retainRefused=0,admissionRefused=0,resetCalls=0;
    uint64_t reasons[ReasonCount]{};
};
struct State {
    SharedPair pending{};
    Ops pendingOps{};
    void* selectedManager=nullptr;
    uint64_t epoch=0,scope=0,revision=0;
    unsigned depth=0,barriers=0,busy=0;
    bool eligible=false;
    Counters counters{};

    bool HasPending() const noexcept {return pending.object!=nullptr;}
    bool Allows(uint64_t e,uint64_t s) const noexcept {
        return eligible&&depth==1&&!barriers&&!busy&&e&&s&&epoch==e&&scope==s;
    }
    void Enter(uint64_t e,uint64_t s,bool allow) {
        ++revision;
        if(depth++) {eligible=false;Flush(Reason::NestedDispatch);return;}
        // A prior scope must have drained; recover without dropping native work.
        if(HasPending())Flush(Reason::ScopeExit);
        epoch=e;scope=s;selectedManager=nullptr;eligible=allow&&e&&s;
    }
    void Leave() {
        if(!depth)return;
        ++revision;
        if(depth>1){--depth;return;}
        eligible=false;
        // Native exceptions must still close the policy scope.
#ifdef _WIN32
        __try {Flush(Reason::ScopeExit);}
        __finally {depth=0;barriers=0;epoch=0;scope=0;selectedManager=nullptr;}
#else
        try {Flush(Reason::ScopeExit);} catch(...) {CloseScope();throw;}
        CloseScope();
#endif
    }
    void BeginBoundary(Reason reason=Reason::Consumer) {
        ++barriers;++revision;Flush(reason);
    }
    void EndBoundary() noexcept {if(barriers)--barriers;++revision;}
    void Disable(Reason reason=Reason::Disable) {
        eligible=false;++revision;Flush(reason);
    }
    // Called before a non-target enqueue. A native same-target cancellation is
    // deliberately not a boundary: it removes the obsolete queued request.
    void BeforeUnknownEnqueue() {Flush(Reason::Consumer);}

    int Start(void* manager,const SharedPair* borrowed,uint64_t e,uint64_t s,
              bool canDefer,const Ops& ops) {
        ++counters.entries;
        BRUSHLAB_CONTRACT_CHECK(ops.start); // A published native hook must always have its original.
        const bool changed=(epoch!=e||scope!=s)&&HasPending();
        if(changed){eligible=false;++revision;}
        if(selectedManager&&selectedManager!=manager){
            eligible=false;Flush(Reason::OtherManager);
        }
        if(canDefer&&Allows(e,s)&&manager&&borrowed&&borrowed->object==manager&&
           borrowed->control&&ops.retain&&ops.reset) {
            if(!HasPending()) {
                SharedPair held{};
                const auto before=revision;
                const bool retained=Acquire(held,borrowed,ops);
                if(retained){
                    ++counters.retained;
                    if(before==revision&&Allows(e,s)&&held.object==manager&&held.control==borrowed->control){
                        pending=held;pendingOps=ops;selectedManager=manager;
                    }else{
                        Drop(held,ops);
                    }
                }else{
                    BRUSHLAB_CONTRACT_CHECK(!held.object&&!held.control);
                    ++counters.retainRefused;
                    ++counters.reasons[static_cast<unsigned>(Reason::RetainRefused)];
                }
            }
            if(HasPending()&&pending.object==manager){++counters.deferred;return 0;}
        }
        ++counters.admissionRefused;++counters.forwardedEntries;
        // A non-admitted Start for the pending manager IS the flush. Never
        // flush it and subsequently invoke the same original a second time.
        if(HasPending()&&pending.object==manager)return InvokeHeld(changed?Reason::EpochChanged:Reason::UnknownStart);
        if(HasPending())Flush(Reason::OtherManager);
        return InvokeUnheld(manager,ops.start);
    }
    int Flush(Reason reason) {return HasPending()?InvokeHeld(reason):0;}

private:
    void CloseScope() noexcept {depth=0;barriers=0;epoch=0;scope=0;selectedManager=nullptr;}
    bool Acquire(SharedPair& held,const SharedPair* borrowed,const Ops& ops) {
        ++busy;bool result=false;
#ifdef _WIN32
        __try {result=ops.retain(&held,borrowed);}
        __finally {--busy;}
#else
        try {result=ops.retain(&held,borrowed);} catch(...) {--busy;throw;}
        --busy;
#endif
        return result;
    }
    void Drop(SharedPair& held,const Ops& ops) {
        ++busy;++counters.resetCalls;
#ifdef _WIN32
        __try {ops.reset(&held);++counters.released;}
        __finally {--busy;}
#else
        try {ops.reset(&held);++counters.released;} catch(...) {--busy;throw;}
        --busy;
#endif
    }
    int InvokeUnheld(void* manager,int (*original)(void*)) {
        ++busy;++counters.originalStarts;
        int result=0;
#ifdef _WIN32
        __try {result=original(manager);}
        __finally {--busy;}
#else
        try {result=original(manager);} catch(...) {--busy;throw;}
        --busy;
#endif
        return result;
    }
    int InvokeHeld(Reason reason) {
        SharedPair held=pending;
        const Ops ops=pendingOps;
        pending={};pendingOps={};++revision;
        ++counters.flushes;++counters.reasons[static_cast<unsigned>(reason)];
        ++busy;++counters.originalStarts;
        int result=0;
        bool completed=false;
#ifdef _WIN32
        __try {result=ops.start(held.object);completed=true;}
        __finally {
            if(!completed)++counters.reasons[static_cast<unsigned>(Reason::Exception)];
            __try {Drop(held,ops);}
            __finally {--busy;}
        }
#else
        try {result=ops.start(held.object);completed=true;}
        catch(...) {++counters.reasons[static_cast<unsigned>(Reason::Exception)];try {Drop(held,ops);} catch(...) {--busy;throw;}--busy;throw;}
        try {Drop(held,ops);} catch(...) {--busy;throw;}--busy;
#endif
        return result;
    }
};
}
