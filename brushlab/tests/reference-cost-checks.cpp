#include "OwnedBridge.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <stdexcept>

// These method bodies are copied verbatim from the respective input tree by check.py.
// The isolated process supplies its own function and never attaches to an application.
#include "reference-methods.inc"

using BrushLabBridge::Job;
using BrushLabBridge::Pixel;
using BrushLabBridge::State;

static void Check(bool ok,const char* what){
    if(!ok) throw std::runtime_error(what);
}
static void Dump(const char* path){
    FILE* fp=nullptr;
    Check(fopen_s(&fp,path,"wb")==0,"open JSON");
    fputs("{",fp);OwnedBridge::Write(fp);fputs("\"fixture_end\":true}",fp);
    Check(fclose(fp)==0,"flush JSON");
}
static bool fail;
static unsigned forwards;
static void* seenOwner;
static const Job* seenInput;
static DWORD entryError;
struct Marker{int code;};
static void Original(void* owner,const Job& job,std::vector<Pixel>& output){
    ++forwards;seenOwner=owner;seenInput=&job;entryError=GetLastError();
    SetLastError(0x14a9);
    if(fail) throw Marker{417};
    output={{3,7}};
    SetLastError(0x14a9);
}
static void HookBehavior(){
    State s;OwnedBridge::state=&s;OwnedBridge::referenceOriginal=Original;
    Job job;job.before.resize(7);
    std::vector<Pixel> output;
    SetLastError(0x30bd);
    OwnedBridge::ReferenceHook(&s, job, output);
    Check(GetLastError()==0x14a9 && entryError==0x30bd && forwards==1,"disabled forward");
    Check(output.size()==1 && output[0].alpha==3 && seenOwner==&s && seenInput==&job,"output or arguments");
    Dump("off.json");
    s.Enable(true);SetLastError(0x2d21);
    OwnedBridge::ReferenceHook(&s,job,output);
    Check(GetLastError()==0x14a9 && entryError==0x2d21 && forwards==2,"success return");
    // The Job remains alive while its storage is unreadable. The throwing implementation
    // intentionally never inspects it. Exception accounting must avoid inspecting it too.
    void* page=VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    Check(page!=nullptr,"allocate fixture page");
    auto* protectedJob=new(page) Job;
    DWORD old{};
    Check(VirtualProtect(page,4096,PAGE_NOACCESS,&old)!=0,"protect job");
    fail=true;bool caught=false;
    SetLastError(0x6029);
    try{OwnedBridge::ReferenceHook(&s,*protectedJob,output);}
    catch(const Marker& e){caught=e.code==417 && GetLastError()==0x14a9;}
    Check(caught && forwards==3 && entryError==0x6029 && seenInput==protectedJob,"exception identity");
    Check(VirtualProtect(page,4096,PAGE_READWRITE,&old)!=0,"unprotect job");
    protectedJob->~Job();VirtualFree(page,0,MEM_RELEASE);
    fail=false;s.Enable(false);
    Dump("hook.json");OwnedBridge::state=nullptr;
}
static void Exact(){
    State s;OwnedBridge::state=&s;
    Job job;
    // Includes every exclusive upper edge, zero, both sides of 8192 and input beyond the last bucket.
    const size_t sizes[]={0,1,7,255,256,1023,1024,4095,4096,8191,8192,16383,16384,65536};
    for(size_t i=0;i<sizeof sizes/sizeof *sizes;++i){
        job.before.resize(sizes[i]);s.RecordReference(job,10+i,true);
        if(i%3==0)s.RecordReference(job,200+i,false);
    }
    s.Enable(true);s.Enable(false);
    Dump("exact.json");
    s.RecordReference(job,UINT64_MAX,false);s.RecordReference(job,UINT64_MAX,true);
    Dump("wrap.json");
    OwnedBridge::state=nullptr;
}
static void Concurrent(){
    State s;OwnedBridge::state=&s;
    std::array<Job,6> jobs;
    const size_t widths[]={7,256,1024,4096,8192,16384};
    for(size_t i=0;i<jobs.size();++i)jobs[i].before.resize(widths[i]);
    std::atomic<unsigned> ready{},done{};
    std::atomic<bool> start{},sampled{};
    std::vector<std::thread> threads;
    for(unsigned i=0;i<jobs.size();++i)threads.emplace_back([&,i](){
        ++ready;
        while(!start.load()) std::this_thread::yield();
        for(unsigned j=0;j<15000;++j){
            s.RecordReference(jobs[i],10+i,true);
            if(j%5==0)s.RecordReference(jobs[i],0,false);
            if(j==7000)while(!sampled.load())std::this_thread::yield();
        }
        ++done;
    });
    while(ready.load()!=jobs.size())std::this_thread::yield();
    start=true;
    do{
        if(s.counts.nativeSizeCalls[0].load()>0) {
            Dump("during.json");
            sampled=true;
            break;
        }
        std::this_thread::yield();
    }while(true);
#ifdef SNAPSHOT_CANDIDATE
    unsigned long long samples=0;
    do{
        auto sample=s.counts.ReferenceCost();
        uint64_t calls=sample.errors,ticks=0;
        for(size_t i=0;i<jobs.size();++i){calls+=sample.bucketCalls[i];ticks+=sample.bucketTicks[i];}
        Check(calls==sample.calls && ticks==sample.ticks,"live snapshot arithmetic");
        ++samples;
    }while(done.load()!=jobs.size());
    printf("live snapshots %llu\n",samples);
#endif
    for(auto& t:threads)t.join();
    Dump("concurrent.json");OwnedBridge::state=nullptr;
}

int main(){
    try{
        Dump("absent.json");
        HookBehavior();Exact();Concurrent();
        puts("PASS reference accounting");return 0;
    }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 1;}
}
