#pragma once
#include <windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>

// Diagnostic only. All native calls retain their original thread and lifetime.
// Sampling has fixed storage and performs no allocation in a native callback.
namespace BrushLabStageCost {
enum Stage:unsigned {RowKernel,OwnedRow,SourceInit,BeforeRow,RegionExit,Count};
inline constexpr const char* Names[]={"row_kernel","owned_row","source_init","before_row","region_exit"};
inline constexpr unsigned Strides[]={64,64,1,64,1};
inline uint64_t Now()noexcept{LARGE_INTEGER x{};QueryPerformanceCounter(&x);return uint64_t(x.QuadPart);}
struct Bin {
    std::atomic<uint64_t> calls{0},samples{0},returned{0},exceptions{0},accepted{0},pixels{0},ticks{0},maxTicks{0},cycles{0},cyclesKnown{0};
};
struct State {
    const uint64_t serial,start,deadline,frequency;
    std::atomic<bool> active{true};std::atomic<unsigned> writers{0};
    std::array<Bin,Count> bins;
    bool saved=false,saveAttempted=false;uint64_t stopped=0;
    State(uint64_t id,uint64_t begin,uint64_t end,uint64_t hz):serial(id),start(begin),deadline(end),frequency(hz){}
};
inline std::atomic<State*> current{nullptr};
// Start/save are serialized by Runtime's UI/control lock. Retired saved,
// drained slots may be recycled once superseded by a newer session.
inline std::array<std::unique_ptr<State>,32> sessions;
inline size_t sessionCount=0;
inline uint64_t nextSerial=0;
struct Local {uint64_t serial=0;unsigned counters[Count]{};};
inline thread_local Local local;
inline bool Active()noexcept{auto s=current.load(std::memory_order_acquire);return s&&s->active.load(std::memory_order_acquire);}
inline bool Start(unsigned seconds=15) {
    auto old=current.load();if(old&&(!old->saved||old->writers.load()))return false;
    if(!seconds||seconds>15)return false;
    size_t slot=sessions.size();bool recycled=false;
    if(sessionCount<sessions.size()){
        slot=sessionCount;
    }else{
        uint64_t oldestSerial=UINT64_MAX;
        for(size_t i=0;i<sessions.size();++i){
            const auto* candidate=sessions[i].get();
            if(!candidate){slot=i;recycled=true;break;}
            if(candidate!=old&&!candidate->active.load(std::memory_order_acquire)&&candidate->saved&&
               !candidate->writers.load(std::memory_order_acquire)&&candidate->serial<oldestSerial){
                oldestSerial=candidate->serial;slot=i;recycled=true;
            }
        }
        if(slot==sessions.size())return false;
    }
    LARGE_INTEGER hz{};if(!QueryPerformanceFrequency(&hz)||hz.QuadPart<=0)return false;
    const uint64_t id=(nextSerial<sessionCount?uint64_t(sessionCount):nextSerial)+1;
    const auto begin=Now();auto s=std::make_unique<State>(id,begin,begin+uint64_t(seconds)*hz.QuadPart,uint64_t(hz.QuadPart));
    auto p=s.get();nextSerial=id;if(!recycled)++sessionCount;
    sessions[slot]=std::move(s);current.store(p,std::memory_order_release);return true;
}
inline void Stop()noexcept{if(auto s=current.load())s->active.store(false,std::memory_order_release);}
inline State* Ready()noexcept {
    auto s=current.load();if(!s||s->saveAttempted)return nullptr;
    if(s->active.load()&&Now()>=s->deadline)s->active.store(false,std::memory_order_release);
    if(s->active.load()||s->writers.load(std::memory_order_acquire))return nullptr;
    if(!s->stopped)s->stopped=Now();return s;
}
struct Frame {
    State* state=nullptr;Stage stage=RowKernel;uint64_t begin=0,cycle=0,pixels=0;bool cycleKnown=false;
};
inline void Begin(Frame& frame,Stage stage,int64_t pixels=0)noexcept{
    frame={};frame.stage=stage;
    auto s=current.load(std::memory_order_acquire);if(!s||!s->active.load(std::memory_order_acquire))return;
    if(local.serial!=s->serial){local={};local.serial=s->serial;}
    // Publish each complete stride. Remaining <=stride-1 calls per thread
    // and stage are deliberately reported as an unflushed lower-bound tail.
    if(++local.counters[stage]<Strides[stage])return;local.counters[stage]=0;
    const DWORD error=GetLastError();s->writers.fetch_add(1,std::memory_order_seq_cst);
    const auto now=Now();
    if(!s->active.load(std::memory_order_acquire)||now>=s->deadline){
        if(now>=s->deadline)s->active.store(false,std::memory_order_release);
        s->writers.fetch_sub(1,std::memory_order_release);SetLastError(error);return;
    }
    frame.state=s;frame.pixels=pixels>0&&pixels<=4096?uint64_t(pixels):0;
    frame.cycleKnown=QueryThreadCycleTime(GetCurrentThread(),&frame.cycle)!=FALSE;frame.begin=Now();SetLastError(error);
}
inline void End(Frame& frame,bool returned,bool accepted=true)noexcept{
    if(!frame.state)return;const DWORD error=GetLastError();const auto end=Now();uint64_t cycles=0;
    const bool known=QueryThreadCycleTime(GetCurrentThread(),&cycles)!=FALSE;
    auto& b=frame.state->bins[frame.stage];b.calls+=Strides[frame.stage];++b.samples;b.pixels+=frame.pixels;
    if(returned)++b.returned;else ++b.exceptions;if(returned&&accepted)++b.accepted;
    const auto elapsed=end-frame.begin;b.ticks+=elapsed;auto maximum=b.maxTicks.load();
    while(maximum<elapsed&&!b.maxTicks.compare_exchange_weak(maximum,elapsed)){}
    if(frame.cycleKnown&&known&&cycles>=frame.cycle){b.cycles+=cycles-frame.cycle;++b.cyclesKnown;}
    frame.state->writers.fetch_sub(1,std::memory_order_release);frame.state=nullptr;SetLastError(error);
}
class Scope {
    Frame frame_{};bool returned_=false,accepted_=false;
public:
    explicit Scope(Stage stage,int64_t pixels=0)noexcept{Begin(frame_,stage,pixels);}
    Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;
    void Returned(bool accepted=true)noexcept{returned_=true;accepted_=accepted;}
    ~Scope(){End(frame_,returned_,accepted_);}
};
inline bool Write(FILE* f,const State& s)noexcept {
    fprintf(f,"\"drawing_stage_cost\":{\"serial\":%llu,\"begin_qpc\":%llu,\"deadline_qpc\":%llu,\"stopped_qpc\":%llu,\"qpc_frequency\":%llu,\"sampling\":\"periodic_per_thread\",\"inclusive_nested_times\":true,\"timing_not_whole_stroke_speed\":true,\"bins\":[",s.serial,s.start,s.deadline,s.stopped,s.frequency);
    for(unsigned i=0;i<Count;++i){const auto& b=s.bins[i];fprintf(f,"%s{\"stage\":\"%s\",\"stride\":%u,\"unflushed_calls_per_thread_max\":%u,\"calls_lower_bound\":%llu,\"samples\":%llu,\"returned\":%llu,\"exceptions\":%llu,\"accepted_samples\":%llu,\"sampled_span_pixels\":%llu,\"original_ticks\":%llu,\"max_ticks\":%llu,\"thread_cycles\":%llu,\"cycles_known\":%llu}",i?",":"",Names[i],Strides[i],Strides[i]-1,b.calls.load(),b.samples.load(),b.returned.load(),b.exceptions.load(),b.accepted.load(),b.pixels.load(),b.ticks.load(),b.maxTicks.load(),b.cycles.load(),b.cyclesKnown.load());}
    fprintf(f,"]},");return !ferror(f);
}
}
