#pragma once
#include "BrushGpuCompute.h"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <memory>
#include <functional>
#include <chrono>
#include <immintrin.h>

// Isolated request handoff. Only owned vectors cross the worker boundary. A
// timed-out owner never keeps a native buffer or reader alive for the worker.
namespace BrushOwnedWorker {
using BrushGpuCompute::Job;using BrushGpuCompute::Pixel;
class Worker {
    struct Request {
        explicit Request(const Job& input):job(input){}
        const Job job;std::vector<Pixel> result;
        std::atomic<bool> done{false},cancelled{false};bool success=false;
    };
    std::function<std::vector<Pixel>(const Job&)> calculate;
    std::mutex mutex;std::condition_variable wake;std::shared_ptr<Request> queued;
    std::atomic<bool> stopping{false},busy{false};std::thread thread;
    void Run()noexcept{
        for(;;){std::shared_ptr<Request> request;
            {std::unique_lock<std::mutex> lock(mutex);wake.wait(lock,[&]{return stopping.load()||queued;});
                if(stopping.load()&&!queued)return;request=std::move(queued);}
            if(!request)continue;
            try{if(!request->cancelled.load(std::memory_order_acquire)){
                    auto result=calculate(request->job);
                    if(!request->cancelled.load(std::memory_order_acquire)){request->result=std::move(result);request->success=true;}
                }}catch(...){++errors;}
            request->done.store(true,std::memory_order_release);busy.store(false,std::memory_order_release);++completed;
        }
    }
public:
    std::atomic<uint64_t> submitted{0},completed{0},timeouts{0},busyRefusals{0},errors{0},copiedBytes{0};
    explicit Worker(std::function<std::vector<Pixel>(const Job&)> fn):calculate(std::move(fn)),thread([this]{Run();}){}
    Worker(const Worker&)=delete;Worker& operator=(const Worker&)=delete;
    ~Worker(){Stop();if(thread.joinable())thread.join();}
    // Production integration must stop from the normal application lifecycle,
    // never run this destructor/join inside DllMain or a native brush callback.
    void Stop()noexcept{
        try{std::lock_guard<std::mutex> lock(mutex);stopping.store(true,std::memory_order_release);}
        catch(...){stopping.store(true,std::memory_order_release);}
        wake.notify_one();
    }
    bool Idle()const noexcept{return !stopping.load(std::memory_order_acquire)&&!busy.load(std::memory_order_acquire);}
    bool Try(const Job& job,std::vector<Pixel>& result,unsigned microseconds=500)noexcept{
        bool free=false;
        if(stopping.load(std::memory_order_acquire)||!busy.compare_exchange_strong(free,true,std::memory_order_acq_rel)){++busyRefusals;return false;}
        std::shared_ptr<Request> request;
        try{
            request=std::make_shared<Request>(job);
            copiedBytes+=job.tip.size()*4+job.paper.size()*4+job.rows.size()*sizeof(BrushGpuCompute::Row)+job.before.size()*sizeof(Pixel);
            {std::lock_guard<std::mutex> lock(mutex);
                if(stopping.load(std::memory_order_acquire)){busy.store(false,std::memory_order_release);return false;}
                queued=request;}
            ++submitted;wake.notify_one();
        }catch(...){busy.store(false,std::memory_order_release);++errors;return false;}
        const auto limit=std::chrono::steady_clock::now()+std::chrono::microseconds(microseconds);
        // No OS timer-granularity sleep and no UI message pumping on the owner.
        // This is a checked elapsed-time budget, not a real-time scheduling
        // guarantee: Windows may preempt either thread at any point.
        while(!request->done.load(std::memory_order_acquire)){
            if(std::chrono::steady_clock::now()>=limit){request->cancelled.store(true,std::memory_order_release);++timeouts;return false;}
            _mm_pause();
        }
        if(!request->success)return false;
        result=std::move(request->result);return true;
    }
};
}
