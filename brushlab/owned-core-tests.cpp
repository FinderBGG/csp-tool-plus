#include "BrushCpuPool.h"
#include <windows.h>
#include <iostream>
#include <random>
#include <functional>
#include <cstdlib>
#include "captured-shapes.h"

using namespace BrushLabOwned;
using Clock=std::chrono::steady_clock;
static size_t assertions=0;
static void Check(bool value,const char* why){++assertions;if(!value)throw std::runtime_error(why);}
static bool Equal(const std::vector<Pixel>& a,const std::vector<Pixel>& b){
    return a.size()==b.size()&&!std::memcmp(a.data(),b.data(),a.size()*sizeof(Pixel));
}
static void Reject(const std::function<void()>& fn){bool rejected=false;try{fn();}catch(const std::invalid_argument&){rejected=true;}Check(rejected,"invalid command accepted");}
static double CpuSeconds(){FILETIME birth{},exit{},kernel{},user{};
    Check(GetProcessTimes(GetCurrentProcess(),&birth,&exit,&kernel,&user)!=0,"GetProcessTimes");
    return double((uint64_t(kernel.dwHighDateTime)<<32|kernel.dwLowDateTime)+(uint64_t(user.dwHighDateTime)<<32|user.dwLowDateTime))*1e-7;
}
extern "C" void LegacyReference(const uint32_t*,size_t,const uint32_t*,size_t,const void*,size_t,const void*,size_t,void*);
struct Fixture {
    std::vector<uint32_t> tip,paper;
    std::vector<Row> rows;
    std::vector<Pixel> before;
    std::shared_ptr<const Resources> resource;
    Version version{1,2,3,4};
    Fixture(size_t count,size_t length,bool captured=false){
        std::mt19937 rng(20261106);tip.resize(256*256);paper.resize(64*64);
        for(auto& p:tip)p=rng()&65535;for(auto& p:paper)p=rng()&255;
        resource=Resources::Copy(42,1,tip,paper);
        size_t offset=0;
        for(size_t i=0;i<count;++i){Row r{};const auto& scalar=capturedShapes[i%capturedShapes.size()];
            const auto n=uint32_t(captured?scalar.length:length);
            r.geometry[0]=uint32_t(offset);r.geometry[1]=n;r.geometry[2]=256;r.geometry[3]=256;
            r.flags[0]=1;r.flags[1]=1;
            r.origin[0]=int32_t((rng()%128)<<15);r.origin[1]=int32_t((rng()%128)<<15);
            r.origin[2]=r.origin[0]+32768;r.origin[3]=r.origin[1]+16384;
            r.step[0]=r.step[2]=8192;r.step[1]=r.step[3]=2048;
            r.ink[0]=captured?scalar.initial:30000;r.ink[1]=captured?scalar.target:32768;
            r.ink[2]=uint32_t(i%2);r.ink[3]=1;
            r.colors[0]=captured?scalar.first:0xff2e2e;r.colors[1]=captured?scalar.second:0xffffff;
            r.colors[2]=256;r.colors[3]=uint32_t(i%2);
            r.paper[0]=r.paper[1]=64;r.paper[2]=-13;r.paper[3]=7;
            r.affine[0]=0x80000000u;r.affine[1]=0;r.affine[2]=0x40000000u;r.affine[3]=0;
            r.location[0]=captured?scalar.x:-100;r.location[1]=captured?scalar.y:int32_t(i)-80;
            rows.push_back(r);offset+=n;
        }
        before.resize(offset);for(auto& p:before)p={rng()%32769,rng()};
    }
    std::shared_ptr<const Command> Make(uint64_t sequence=0)const{return Command::Copy(resource,rows,before,version,sequence);}
    std::vector<Pixel> Reference()const{
        std::vector<Pixel> result(before.size());
        LegacyReference(tip.data(),tip.size(),paper.data(),paper.size(),rows.data(),rows.size(),before.data(),before.size(),result.data());return result;
    }
};
static std::shared_ptr<Ticket> Submit(CpuPool& pool,std::shared_ptr<const Command> command){
    auto s=pool.Submit(std::move(command));Check(s.admission==Admission::Accepted&&bool(s.ticket),"submit refused");return s.ticket;
}
static void Await(const std::shared_ptr<Ticket>& ticket){Check(ticket->Wait(std::chrono::seconds(10)),"worker timeout");}

static void Contracts(){
    Fixture f(8,33);auto c=f.Make();auto expected=Serial(*c);
    Check(Equal(expected,f.Reference()),"frozen R67 reference mismatch");
    auto source=c->Source();Check(c->Source()==f.resource,"resources not shared");
    // Caller mutations must not affect any owned command or resource.
    f.tip.assign(f.tip.size(),0);f.paper.assign(f.paper.size(),0);f.before.assign(f.before.size(),{});f.rows[0].ink[0]=0;
    Check(Equal(Serial(*c),expected),"caller storage alias");Check(c->Source()==source,"resource changed");
    Fixture valid(4,32);auto rows=valid.rows;
    rows[1].geometry[0]--;Reject([&]{Command::Copy(valid.resource,rows,valid.before,valid.version,0);});
    rows=valid.rows;rows[0].geometry[1]=UINT32_MAX;Reject([&]{Command::Copy(valid.resource,rows,valid.before,valid.version,0);});
    rows=valid.rows;rows[0].paper[0]=0;Reject([&]{Command::Copy(valid.resource,rows,valid.before,valid.version,0);});
    rows=valid.rows;rows[0].geometry[2]=INT32_MAX;Reject([&]{Command::Copy(valid.resource,rows,valid.before,valid.version,0);});
    rows=valid.rows;rows[0].colors[0]|=0xff000000u;Reject([&]{Command::Copy(valid.resource,rows,valid.before,valid.version,0);});
    Reject([&]{Command::Copy({},valid.rows,valid.before,valid.version,0);});
    Reject([&]{Command::Copy(valid.resource,valid.rows,valid.before,valid.version,UINT64_MAX);});
    Reject([&]{Command::Copy(valid.resource,valid.rows,valid.before,{},0);});
    auto before=valid.before;before[0].alpha=65536;Reject([&]{Command::Copy(valid.resource,valid.rows,before,valid.version,0);});
    auto paper=valid.paper;paper[0]=256;Reject([&]{Resources::Copy(42,1,valid.tip,paper);});
    auto tip=valid.tip;tip[0]=65536;Reject([&]{Resources::Copy(42,1,tip,valid.paper);});
    Reject([&]{CpuPool pool({0});});Reject([&]{CpuPool pool({5});});
}
static void States(){
    Fixture f(128,1024);CpuPool pool({4,4,2048,0});
    auto a=Submit(pool,f.Make(0)),b=Submit(pool,f.Make(1));Await(a);Await(b);
    PublicationCursor cursor(f.version,0);std::vector<Pixel> output(1,{123,456});
    Check(!cursor.Take(*b,output)&&output.size()==1&&output[0].alpha==123,"out of order publication");
    bool foreign=false;std::thread wrong([&]{foreign=cursor.Take(*a,output);});wrong.join();Check(!foreign,"foreign owner publication");
    Check(cursor.Take(*a,output)&&Equal(output,f.Reference()),"first publication");
    Check(!cursor.Take(*a,output),"same ticket published twice");
    Check(cursor.Take(*b,output)&&cursor.Next()==2,"second publication");
    auto duplicate=Submit(pool,f.Make(1));Await(duplicate);Check(!cursor.Take(*duplicate,output),"duplicate CPU/fallback sequence");
    auto old=Submit(pool,f.Make(2));Await(old);auto newer=f.version;++newer.generation;
    Check(cursor.Reset(newer,2)&&!cursor.Take(*old,output),"late old generation publication");
    auto cancelled=Submit(pool,f.Make(2));Await(cancelled);cancelled->Cancel();
    Check(cancelled->State()==Completion::Cancelled,"ready cancellation");
    cursor.Reset(f.version,2);Check(!cursor.Take(*cancelled,output),"cancelled result published");
    // Cancellation during a large asynchronous job; regardless of scheduling,
    // Cancel must prevent consumption, including cancellation after Ready.
    Fixture large(1024,1024);auto running=Submit(pool,large.Make(3));running->Cancel();Await(running);
    Check(running->State()==Completion::Cancelled,"in-flight cancellation");
    pool.Stop();Check(pool.Submit(f.Make()).admission==Admission::Stopped,"submit after stop");
    std::shared_ptr<Ticket> retained;
    {CpuPool stopping({2,2,4096,0});retained=Submit(stopping,large.Make());stopping.Stop();}
    Await(retained);Check(retained->State()==Completion::Cancelled||retained->State()==Completion::Ready,"destructor drain");
    CpuPool bounded({1,1,4096,0});auto command=large.Make();auto first=Submit(bounded,command);
    const auto refusal=bounded.Submit(command);Check(refusal.admission==Admission::Full&&!refusal.ticket,"bounded capacity");
    first->Cancel();Await(first);
    Fixture tiny(1,16);CpuPool inlinePool;auto inlineTask=Submit(inlinePool,tiny.Make());Await(inlineTask);
    Check(inlineTask->Counts().inlineWork&&inlineTask->Counts().peakWorkers==0,"tiny task not inline");
    Fixture singleChunk(1,3072);CpuPool noUsefulSplit({4,4,4096,0});
    auto unsplit=Submit(noUsefulSplit,singleChunk.Make());Await(unsplit);
    Check(unsplit->Counts().inlineWork&&unsplit->Counts().peakWorkers==0,"single chunk queued without parallel work");
    PublicationCursor unsplitCursor(singleChunk.version,0);
    Check(unsplitCursor.Take(*unsplit,output)&&Equal(output,singleChunk.Reference()),"inline chunk result");
}
static void MathAndParallel(){
    CpuPool pool({4,4,1024,0});std::mt19937 rng(87);
    for(unsigned iteration=0;iteration<36;++iteration){
        Fixture f(64,64);for(auto& r:f.rows){
            r.ink[0]=rng()%32769;r.ink[1]=rng()%32769;r.ink[2]=rng()%2;r.ink[3]=rng()%2;
            r.colors[0]=rng()&0xffffff;r.colors[1]=rng()&0xffffff;r.colors[2]=rng();r.colors[3]=rng()%2;
            for(unsigned k=0;k<4;++k){r.origin[k]=BrushRow::Signed(rng());r.step[k]=BrushRow::Signed(rng());r.affine[k]=rng();}
            r.flags[0]=rng()%2;r.flags[1]=rng()%2;r.paper[2]=BrushRow::Signed(rng());r.paper[3]=BrushRow::Signed(rng());
            r.location[0]=BrushRow::Signed(rng());r.location[1]=BrushRow::Signed(rng());
        }
        auto command=f.Make();const auto reference=f.Reference();Check(Equal(reference,Serial(*command)),"random scalar mismatch");
        auto ticket=Submit(pool,command);Await(ticket);std::vector<Pixel> output;PublicationCursor cursor(f.version,0);
        Check(cursor.Take(*ticket,output)&&Equal(reference,output),"random parallel mismatch");
        const auto count=ticket->Counts();Check(count.computedPixels==f.before.size()&&count.finishedChunks==count.chunks,"lost/double work");
    }
    Fixture captured(capturedShapes.size(),0,true);auto command=captured.Make();
    Check(Equal(Serial(*command),captured.Reference()),"captured scalar shapes mismatch");
    for(unsigned n:{1u,2u,4u}){CpuPool workers({n,4,1024,0});auto ticket=Submit(workers,command);Await(ticket);
        std::vector<Pixel> output;PublicationCursor cursor(captured.version,0);
        Check(cursor.Take(*ticket,output)&&Equal(output,Serial(*command)),"captured scalar parallel mismatch");
        Check(ticket->Counts().peakWorkers<=n,"worker bound");
        if(n==1)Check(ticket->Counts().peakWorkers==1,"one-worker negative control");
    }
}
static void Bench(){
    CpuPool p1({1,4,4096,2048}),p2({2,4,4096,2048}),p4({4,4,4096,2048});
    CpuPool* pools[]={nullptr,&p1,&p2,&p4};bool firstRecord=true;
    std::cout<<"{\"scope\":\"private owned pixel work, not host brush speed\",\"resource_copy_per_job\":false,\"records\":[";
    for(unsigned scenario=0;scenario<4;++scenario){
        Fixture f(scenario==0?1:scenario==1?capturedShapes.size():scenario==2?256:1024,scenario==0?128:256,scenario==1);
        const auto reference=f.Reference();unsigned bestPeak=0;
        // Warm all execution paths once; excluded from measurements.
        for(unsigned mode=0;mode<4;++mode){auto c=f.Make();if(!mode)(void)Serial(*c);else{auto t=Submit(*pools[mode],c);Await(t);}}
        for(unsigned repeat=0;repeat<7;++repeat)for(unsigned order=0;order<4;++order){
            const unsigned mode=(repeat%2)?3-order:order;
            const auto cpu=CpuSeconds();const auto begin=Clock::now();
            auto command=f.Make();const auto copied=Clock::now();
            std::vector<Pixel> output;WorkCounts counts{};
            if(!mode)output=Serial(*command);
            else {auto task=Submit(*pools[mode],command);Await(task);PublicationCursor cursor(f.version,0);
                Check(cursor.Take(*task,output),"benchmark publication");counts=task->Counts();bestPeak=(std::max)(bestPeak,counts.peakWorkers);}
            const auto end=Clock::now();const auto cpuEnd=CpuSeconds();
            Check(Equal(output,reference),"benchmark equality");
            if(!firstRecord)std::cout<<',';firstRecord=false;
            std::cout<<"{\"scenario\":"<<scenario<<",\"workers\":"<<(mode==0?0:mode==1?1:mode==2?2:4)
                <<",\"repeat\":"<<repeat<<",\"pixels\":"<<f.before.size()<<",\"snapshot_bytes\":"<<command->SnapshotBytes()
                <<",\"full_ms\":"<<std::chrono::duration<double,std::milli>(end-begin).count()
                <<",\"snapshot_ms\":"<<std::chrono::duration<double,std::milli>(copied-begin).count()
                <<",\"process_cpu_ms\":"<<(cpuEnd-cpu)*1000<<",\"peak_workers\":"<<counts.peakWorkers
                <<",\"inline\":"<<(counts.inlineWork?"true":"false")<<'}';
        }
        if(scenario>=2)Check(bestPeak>=2,"no useful concurrency observed");
    }
    std::cout<<"],\"assertions\":"<<assertions<<",\"passed\":true}\n";
}
int main(int argc,char** argv){try{
    if(argc>1&&std::string(argv[1])=="--bench"){Bench();return 0;}
    Contracts();States();MathAndParallel();
    std::cout<<"{\"passed\":true,\"assertions\":"<<assertions<<",\"captured_scalar_rows\":"<<capturedShapes.size()
        <<",\"native_pressure_tested\":false,\"host_publication_tested\":false}\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<'\n';return 1;}}
