#pragma once
#include "OwnedBrushCommand.h"
#include "PaddedOwnedRows.h"
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <deque>
#include <chrono>

namespace BrushLabOwned {
enum class Completion {Working,Ready,Cancelled,Failed,Consumed};
struct WorkCounts {size_t chunks=0,finishedChunks=0,computedPixels=0;unsigned peakWorkers=0;bool inlineWork=false;};
class CpuPool;
class PublicationCursor;
class Ticket {
    friend class CpuPool;friend class PublicationCursor;
    // Only CpuPool may mint the key; {} cannot bypass its private constructor.
    class ConstructionKey { friend class CpuPool; ConstructionKey() noexcept {} };
    struct Chunk {size_t begin,end;};
    std::shared_ptr<const Command> command_;
    std::vector<Pixel> result_;
    // Points only inside command_ when the owner supplied an exclusive copy.
    std::vector<Pixel>& output_;
    std::vector<Pixel>& Output() noexcept { return output_; }
    std::vector<Chunk> chunks_;
    size_t next_=0; // pool mutex only
    std::atomic<size_t> finished_{0},pixels_{0};
    std::atomic<unsigned> active_{0},peak_{0};
    std::atomic<bool> cancelled_{false},failed_{false};
    mutable std::mutex mutex_;
    std::condition_variable done_;
    Completion state_=Completion::Working;
    bool inline_=false;
private:
    // Optional empty storage is transferred, never borrowed by a worker. If a
    // later allocation or computation fails, the caller stays empty but may
    // lose capacity; this Ticket owns the storage until all workers release it.
    static std::vector<Pixel> ResultStorage(size_t count,std::vector<Pixel>* emptyStorage) {
        std::vector<Pixel> result;
        if(emptyStorage && emptyStorage->empty() && emptyStorage->capacity()>=count)
            result.swap(*emptyStorage);
        result.resize(count); // Preserve complete value initialization.
        return result;
    }
public:
    explicit Ticket(ConstructionKey,std::shared_ptr<const Command> c,size_t grain,
                    std::vector<Pixel>* emptyStorage=nullptr,std::vector<Pixel>* inPlace=nullptr)
        :command_(std::move(c)),result_(inPlace ? std::vector<Pixel>{} : ResultStorage(command_->Pixels(),emptyStorage)),
         output_(inPlace ? *inPlace : result_){
        // Each threshold chunk consumes at least grain, plus at most one tail.
        // Capacity is a bounded upper limit; the partition below is unchanged.
        const auto pixelCount=command_->Pixels();
        chunks_.reserve((std::min)(command_->Rows().size(),(pixelCount?1+(pixelCount-1)/grain:0)));
        size_t begin=0,pixels=0;
        for(size_t i=0;i<command_->Rows().size();++i){pixels+=command_->Rows()[i].geometry[1];
            if(pixels>=grain){chunks_.push_back({begin,i+1});begin=i+1;pixels=0;}
        }
        if(begin<command_->Rows().size())chunks_.push_back({begin,command_->Rows().size()});
    }
private:
    void Finish(){
        std::lock_guard<std::mutex> lock(mutex_);
        state_=failed_.load()?Completion::Failed:cancelled_.load()?Completion::Cancelled:Completion::Ready;
        done_.notify_all();
    }
public:
    void Cancel(){
        std::lock_guard<std::mutex> lock(mutex_);
        if(state_==Completion::Consumed)return;
        cancelled_.store(true,std::memory_order_release);
        if(state_==Completion::Ready){state_=Completion::Cancelled;done_.notify_all();}
    }
    Completion State()const{std::lock_guard<std::mutex> lock(mutex_);return state_;}
    bool Wait(std::chrono::milliseconds limit){
        std::unique_lock<std::mutex> lock(mutex_);
        return done_.wait_for(lock,limit,[&]{return state_!=Completion::Working;});
    }
    // While Working, computedPixels is published at completed chunk boundaries.
    // Terminal counts include every completed row, including cancelled prefixes.
    WorkCounts Counts()const noexcept{return {chunks_.size(),finished_.load(),pixels_.load(),peak_.load(),inline_};}
};

// This is an OWNED-BUFFER handoff guard, not an implementation of CSP document
// publication. The host adapter must separately prove its transaction boundary.
// One owner thread consumes each sequence exactly once; old generations or
// out-of-order results remain uncommitted, including CPU/GPU duplicate results.
class PublicationCursor {
    std::thread::id owner_=std::this_thread::get_id();
    Version version_;uint64_t next_;
public:
    PublicationCursor(Version version,uint64_t first):version_(version),next_(first){}
    bool Reset(Version version,uint64_t first)noexcept{
        if(std::this_thread::get_id()!=owner_)return false;version_=version;next_=first;return true;
    }
    bool Take(Ticket& ticket,std::vector<Pixel>& destination){
        if(std::this_thread::get_id()!=owner_)return false;
        std::lock_guard<std::mutex> lock(ticket.mutex_);
        if(ticket.state_!=Completion::Ready||!(ticket.command_->Stamp()==version_)||ticket.command_->Sequence()!=next_)
            return false;
        destination=std::move(ticket.Output());ticket.state_=Completion::Consumed;++next_;return true;
    }
    uint64_t Next()const noexcept{return next_;}
};

struct PoolOptions {unsigned workers=2;size_t capacity=4,chunkPixels=4096,inlinePixels=2048;bool paddedRows=false;};
struct PaddedCounts {uint64_t builds,hits,busy,failed,rows,retries,retryHits,recoveredPixels;};
enum class Admission {Accepted,Full,Stopped};
struct Submission {Admission admission;std::shared_ptr<Ticket> ticket;};
class CpuPool {
    friend struct RetryTestAccess;
    PoolOptions options_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_=false;
    std::deque<std::shared_ptr<Ticket>> queue_;
    std::vector<std::shared_ptr<Ticket>> active_;
    std::vector<std::thread> workers_;
    std::mutex preparedMutex_;
    std::shared_ptr<const BrushComputeNext::PaddedTip> prepared_;
    std::atomic<uint64_t> builds_{0},hits_{0},busy_{0},failed_{0},paddedRows_{0};
    std::atomic<uint64_t> retries_{0},retryHits_{0},recoveredPixels_{0};

    std::shared_ptr<const BrushComputeNext::PaddedTip> TryTip(const Command& c,size_t row,bool& busy) noexcept {
        constexpr size_t maxPreparedTexels=4096; // Captured 50x50 tips. Bound cold work inside the worker deadline.
        const auto& first=c.Rows()[row];
        if(c.Pixels()<8192 || c.Source()->Input().tip.size()>maxPreparedTexels ||
           first.flags[0] || first.flags[1] || !BrushComputeNext::PaperRow::Covers(first))return {};
        try {
            std::unique_lock<std::mutex> lock(preparedMutex_,std::try_to_lock);
            if(!lock.owns_lock()){busy=true;++busy_;return {};}
            if(prepared_ && prepared_->Matches(c) && prepared_->SameShape(first)){++hits_;return prepared_;}
            // The prepared plane is shaped from row zero. Ragged commands may
            // legally use a different factorization of the same plane.
            if(first.geometry[2]!=c.Rows()[0].geometry[2] || first.geometry[3]!=c.Rows()[0].geometry[3])return {};
            prepared_=std::make_shared<const BrushComputeNext::PaddedTip>(c);
            ++builds_;return prepared_;
        } catch(...) {++failed_;return {};}
    }
    std::shared_ptr<const BrushComputeNext::PaddedTip> RetryReady(const Command& c,const Row& row) noexcept {
        ++retries_;
        try{
            std::unique_lock<std::mutex> lock(preparedMutex_,std::try_to_lock);
            if(lock.owns_lock() && prepared_ && prepared_->Matches(c) && prepared_->SameShape(row)){
                ++retryHits_;return prepared_;
            }
        } catch(...) {++failed_;}
        return {};
    }
    void Work(const std::shared_ptr<Ticket>& task,Ticket::Chunk chunk,bool onWorker)noexcept{
        unsigned current=0;
        if(onWorker){current=task->active_.fetch_add(1)+1;unsigned peak=task->peak_.load();
            while(peak<current&&!task->peak_.compare_exchange_weak(peak,current)){}
        }
        const auto& command=*task->command_;
        auto& output=task->Output();
        bool busy=false;
        auto tip=options_.paddedRows && onWorker && !task->cancelled_.load(std::memory_order_acquire)
            ? TryTip(command,chunk.begin,busy) : nullptr;
        size_t row=chunk.begin,completedPixels=0;
        if(busy){
            constexpr uint32_t minUsefulPixels=256;
            uint32_t scalarPixels=0;
            while(row<chunk.end && scalarPixels<minUsefulPixels && !task->cancelled_.load(std::memory_order_acquire)){
                ComputeRows(command,row,row+1,output);
                const auto n=command.Rows()[row++].geometry[1];
                scalarPixels+=n;completedPixels+=n;
            }
            if(row<chunk.end && !task->cancelled_.load(std::memory_order_acquire)){
                const auto& last=command.Rows()[chunk.end-1];
                if(last.geometry[0]+last.geometry[1]-command.Rows()[row].geometry[0]>=minUsefulPixels)
                    tip=RetryReady(command,command.Rows()[row]);
            }
        }
        // command and tip remain strongly held and immutable throughout this chunk.
        // RetryReady has finished; never carry this proof into another chunk.
        const auto* matchedTip=tip && tip->Matches(command) ? tip.get() : nullptr;
        uint64_t padded=0,recoveredPixels=0;
        for(;row<chunk.end&&!task->cancelled_.load(std::memory_order_acquire);++row){
            if(matchedTip){
                if(BrushComputeNext::MatchedRows::ComputeOne(command,row,*matchedTip,output)){
                    ++padded;if(busy)recoveredPixels+=command.Rows()[row].geometry[1];
                }
            }
            else ComputeRows(*task->command_,row,row+1,output);
            completedPixels+=task->command_->Rows()[row].geometry[1];
        }
        if(padded)paddedRows_.fetch_add(padded,std::memory_order_relaxed);
        if(recoveredPixels)recoveredPixels_.fetch_add(recoveredPixels,std::memory_order_relaxed);
        // Publish before completion becomes visible; cancellation keeps its finished prefix.
        if(completedPixels)task->pixels_.fetch_add(completedPixels,std::memory_order_relaxed);
        if(onWorker)task->active_.fetch_sub(1);
        if(task->finished_.fetch_add(1,std::memory_order_acq_rel)+1==task->chunks_.size()){
            {std::lock_guard<std::mutex> lock(mutex_);
                auto it=std::find(active_.begin(),active_.end(),task);if(it!=active_.end())active_.erase(it);
            }
            task->Finish();
        }
    }
    void Run()noexcept{
        for(;;){std::shared_ptr<Ticket> task;Ticket::Chunk chunk{};
            {std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock,[&]{return stopping_||!queue_.empty();});
                if(queue_.empty()){if(stopping_)return;continue;}
                task=queue_.front();chunk=task->chunks_[task->next_++];
                if(task->next_==task->chunks_.size())queue_.pop_front();
            }
            Work(task,chunk,true);
        }
    }
public:
    PaddedCounts PaddedStats()const noexcept {return {builds_.load(),hits_.load(),busy_.load(),failed_.load(),paddedRows_.load(),
        retries_.load(),retryHits_.load(),recoveredPixels_.load()};}
    explicit CpuPool(PoolOptions options={}):options_(options){
        if(!options.workers||options.workers>4||!options.capacity||options.capacity>16||!options.chunkPixels)
            throw std::invalid_argument("pool bounds");
        active_.reserve(options.capacity);workers_.reserve(options.workers);
        try{for(unsigned i=0;i<options.workers;++i)workers_.emplace_back([this]{Run();});}
        catch(...){Stop();for(auto& t:workers_)if(t.joinable())t.join();throw;}
    }
    // Pre-wake worker threads asynchronously with a tiny private synthetic command so the first
    // real CPU fallback never suffers cold thread-creation / TLS / cache stalls.
    void WarmupAsync() noexcept {
        try {
            std::vector<uint32_t> tip(16, 0x00ffu);
            std::vector<uint32_t> paper(1, 0u);
            std::vector<Pixel> before(64, Pixel{0u, 0u});
            Row r{};
            r.geometry[0]=0; r.geometry[1]=64; r.geometry[2]=4; r.geometry[3]=4;
            r.flags[0]=1; r.flags[1]=1; r.step[0]=1<<15; r.step[2]=1<<15;
            r.ink[0]=16384; r.ink[1]=32768; r.paper[0]=1; r.paper[1]=1;
            auto res = Resources::Copy(1, 1, tip, paper);
            auto cmd = Command::Copy(std::move(res), std::vector<Row>{r}, before, {1, 1, 1, 1}, 0);
            (void)Submit(std::move(cmd));
        } catch (...) {}
    }
    CpuPool(const CpuPool&)=delete;CpuPool& operator=(const CpuPool&)=delete;
    ~CpuPool(){Stop();for(auto& t:workers_)if(t.joinable())t.join();}
    void Stop(){
        {std::lock_guard<std::mutex> lock(mutex_);stopping_=true;
            for(auto& t:active_)t->cancelled_.store(true,std::memory_order_release);
        }
        wake_.notify_all();
    }
private:
    template<class MakeTicket>
    Submission SubmitTicket(MakeTicket&& makeTicket){
        std::shared_ptr<Ticket> task;
        {std::lock_guard<std::mutex> lock(mutex_);
            if(stopping_)return {Admission::Stopped,{}};
            if(active_.size()>=options_.capacity)return {Admission::Full,{}};
            task=makeTicket();
            // One chunk cannot use more than one worker. Avoid a wake/wait
            // round trip even when the pixel threshold alone would queue it.
            task->inline_=task->command_->Pixels()<=options_.inlinePixels||task->chunks_.size()==1;
            if(!task->inline_)queue_.push_back(task);
            active_.push_back(task);
        }
        if(task->inline_){for(const auto chunk:task->chunks_)Work(task,chunk,false);}
        else wake_.notify_all();
        return {Admission::Accepted,std::move(task)};
    }
public:
    Submission Submit(std::shared_ptr<const Command> command,std::vector<Pixel>* emptyStorage=nullptr){
        if(!command)throw std::invalid_argument("null command");
        return SubmitTicket([&] {
            return std::make_shared<Ticket>(Ticket::ConstructionKey{},std::move(command),options_.chunkPixels,emptyStorage);
        });
    }
    Submission Submit(WorkCommand work){
        if(!work.command_)throw std::invalid_argument("empty working copy");
        return SubmitTicket([&] {
            // Validation proves disjoint, contiguous rows. Every pixel reads its
            // own old value before its sole write. No output is exposed until Take.
            auto* pixels=&work.command_->before_;
            return std::make_shared<Ticket>(Ticket::ConstructionKey{},std::move(work.command_),
                                            options_.chunkPixels,nullptr,pixels);
        });
    }
};
}
