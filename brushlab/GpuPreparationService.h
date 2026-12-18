#pragma once
#include <windows.h>
#include <process.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>
#include <vector>

// Control only. No UI/input, native field writes, worker Stop or retry.
// Before Start the integrator must verify/PIN both modules and the process-lifetime
// Worker pointer, and supply a validated, bounded, completely owned synthetic Job.
namespace BrushLabGpuPreparation {
enum class Phase : unsigned { Idle, Running, Succeeded, Failed };
enum class Reason : unsigned {
    None, InvalidArguments, InvalidJob, ThreadLaunchFailed, WorkerRefused,
    OutputSize, ScalarMismatch, CallbackException, Cancelled
};
enum class StartResult : unsigned { Started, Duplicate, Invalid, LaunchFailed };
struct Snapshot {
    Phase phase=Phase::Idle;
    Reason reason=Reason::None,executionReason=Reason::None;
    uint64_t generation=0,comparedPixels=0;
    bool cancelled=false,qualified=false,tryReturned=false,tryAccepted=false;
    DWORD tryLastError=0,threadError=0;
};

template<class Job,class Pixel> class Service {
public:
    using Row=typename std::remove_reference_t<decltype(std::declval<Job>().rows)>::value_type;
    using WorkerFunction=bool(*)(void*,const Job&,std::vector<Pixel>&,unsigned);
    using ScalarFunction=Pixel(*)(const Job&,const Row&,size_t,Pixel);
    static constexpr unsigned PreparationMicroseconds=5000000;
private:
    struct ErrorScope {DWORD saved=GetLastError();~ErrorScope(){SetLastError(saved);}};
    struct State {std::mutex mutex;Snapshot value;};
    std::shared_ptr<State> state_=std::make_shared<State>();
    struct Work {
        std::shared_ptr<State> state;
        WorkerFunction call;
        void* worker;
        ScalarFunction scalar;
        Job job;
        Work(std::shared_ptr<State> s,WorkerFunction f,void* p,ScalarFunction k,Job&& j)
            :state(std::move(s)),call(f),worker(p),scalar(k),job(std::move(j)){}
    };
    // Defensive bounds/coverage for the complete comparison, not a replacement
    // for the synthetic Job's shader/format validation at the integration boundary.
    static bool Comparable(const Job& j) noexcept {
        if(j.rows.empty()||j.rows.size()>4096||j.before.empty()||j.before.size()>1048576||
           j.tip.empty()||j.paper.empty()||j.tip.size()>1048576||j.paper.size()>1048576)return false;
        size_t at=0;
        for(const auto& r:j.rows){
            const size_t n=r.geometry[1];
            if(r.geometry[0]!=at||!n||n>4096||n>j.before.size()-at)return false;
            at+=n;
        }
        return at==j.before.size();
    }
    static unsigned __stdcall Run(void* raw) noexcept {
        std::unique_ptr<Work> work(static_cast<Work*>(raw));
        Snapshot finished;finished.phase=Phase::Failed;
        try {
            std::vector<Pixel> output;
            finished.tryAccepted=work->call(work->worker,work->job,output,PreparationMicroseconds);
            finished.tryLastError=GetLastError();finished.tryReturned=true;
            if(!finished.tryAccepted)finished.executionReason=Reason::WorkerRefused;
            else if(output.size()!=work->job.before.size())finished.executionReason=Reason::OutputSize;
            else {
                bool equal=true;
                for(const auto& r:work->job.rows){
                    for(size_t x=0;x<r.geometry[1];++x){
                        const size_t at=r.geometry[0]+x;
                        const auto expected=work->scalar(work->job,r,x,work->job.before[at]);
                        ++finished.comparedPixels;
                        if(expected.alpha!=output[at].alpha||expected.rgb!=output[at].rgb)equal=false;
                    }
                }
                if(!equal)finished.executionReason=Reason::ScalarMismatch;
                else finished.phase=Phase::Succeeded;
            }
            // Output is deliberately destroyed here, before publishing completion.
        }catch(...){finished.executionReason=Reason::CallbackException;}
        {
            std::lock_guard<std::mutex> lock(work->state->mutex);
            const auto generation=work->state->value.generation;
            const bool cancelled=work->state->value.cancelled;
            finished.threadError=work->state->value.threadError;
            finished.generation=generation;finished.cancelled=cancelled;
            finished.reason=finished.executionReason;
            if(cancelled){finished.phase=Phase::Failed;if(finished.reason==Reason::None)finished.reason=Reason::Cancelled;}
            finished.qualified=finished.phase==Phase::Succeeded&&!cancelled;
            work->state->value=finished;
        }
        return 0;
    }
public:
    Service()=default;Service(const Service&)=delete;Service& operator=(const Service&)=delete;
    // No joining destructor. The detached control thread owns State+Job; production
    // integration keeps the service/modules pinned for process lifetime.
    ~Service()=default;
    StartResult Start(WorkerFunction function,void* worker,Job owned,
                      ScalarFunction scalar,uint64_t generation) noexcept {
        ErrorScope error;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if(state_->value.phase!=Phase::Idle)return StartResult::Duplicate;
        if(!function||!worker||!scalar||!generation){
            state_->value.reason=Reason::InvalidArguments;return StartResult::Invalid;
        }
        if(!Comparable(owned)){state_->value.reason=Reason::InvalidJob;return StartResult::Invalid;}
        state_->value={};state_->value.phase=Phase::Running;state_->value.generation=generation;
        try {
            auto work=std::make_unique<Work>(state_,function,worker,scalar,std::move(owned));
            unsigned threadId=0;
            const auto handle=_beginthreadex(nullptr,0,Run,work.get(),0,&threadId);
            if(!handle){state_->value.phase=Phase::Failed;state_->value.reason=state_->value.executionReason=Reason::ThreadLaunchFailed;state_->value.threadError=GetLastError();return StartResult::LaunchFailed;}
            work.release();
            // Closing our thread HANDLE does not stop or wait for either worker.
            if(!CloseHandle(reinterpret_cast<HANDLE>(handle)))state_->value.threadError=GetLastError();
            return StartResult::Started;
        }catch(...){state_->value.phase=Phase::Failed;state_->value.reason=state_->value.executionReason=Reason::ThreadLaunchFailed;return StartResult::LaunchFailed;}
    }
    void Cancel(uint64_t generation) noexcept {
        ErrorScope error;std::lock_guard<std::mutex> lock(state_->mutex);
        auto& s=state_->value;
        if(!generation||s.phase==Phase::Idle||s.generation!=generation)return;
        s.cancelled=true;s.qualified=false;
        if(s.phase==Phase::Succeeded){s.phase=Phase::Failed;if(s.reason==Reason::None)s.reason=Reason::Cancelled;}
    }
    Snapshot Get() const noexcept {
        ErrorScope error;std::lock_guard<std::mutex> lock(state_->mutex);return state_->value;
    }
    bool Qualified(uint64_t generation) const noexcept {
        const auto s=Get();return generation&&s.generation==generation&&s.phase==Phase::Succeeded&&s.qualified&&!s.cancelled;
    }
};
}
