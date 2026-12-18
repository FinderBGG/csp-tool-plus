#define NOMINMAX
#include "OwnedBridge.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace fs=std::filesystem;
using BrushGpuCompute::Job;
using BrushGpuCompute::Row;
using BrushGpuCompute::Pixel;
using BrushLabSmallInk::Phase;
using BrushLabSmallInk::Storage;

static void Require(bool ok,const char* m){if(!ok)throw std::runtime_error(m);}
static Job Load(const fs::path& path){
    std::ifstream f(path,std::ios::binary);
    std::array<uint64_t,8> h{};
    f.read(reinterpret_cast<char*>(h.data()),sizeof h);
    Require(f && h[0]==0x003938424f4a4c42ull && h[1]==1 && h[2]&&h[2]<=1048576 && h[3]&&h[3]<=1048576 &&
            h[4]&&h[4]<=256 && h[5]&&h[5]<=65536 && h[6]==sizeof(Row) && h[7]==sizeof(Pixel),"header");
    Job j; j.tip.resize(h[2]);j.paper.resize(h[3]);j.rows.resize(h[4]);j.before.resize(h[5]);j.after.resize(h[5]);
    auto read=[&](auto& v){f.read(reinterpret_cast<char*>(v.data()),v.size()*sizeof(v[0]));Require(bool(f),"short read");};
    read(j.tip);read(j.paper);read(j.rows);read(j.before);read(j.after);Require(f.peek()==EOF,"trailing bytes");
    return j;
}
static bool Same(const Job& a,const Job& b){
    auto equal=[](const auto& x,const auto& y){return x.size()==y.size() && (x.empty() || !memcmp(x.data(),y.data(),x.size()*sizeof(x[0])));};
    return equal(a.tip,b.tip)&&equal(a.paper,b.paper)&&equal(a.rows,b.rows)&&equal(a.before,b.before)&&equal(a.after,b.after);
}
static Job Derive(const Job& big){
    const auto row=big.rows.at(17);
    const unsigned off=row.geometry[0],n=row.geometry[1];
    Require(big.before.size()==7389 && off==288 && n==33,"positive control source");
    Job j; j.tip=big.tip;j.paper=big.paper;j.rows={row};j.rows[0].geometry[0]=0;
    j.before.assign(big.before.begin()+off,big.before.begin()+off+n);
    j.after.assign(big.after.begin()+off,big.after.begin()+off+n);
    return j;
}
static void BlockFile(const fs::path& p){std::ofstream f(p,std::ios::binary);f<<"existing fixture";Require(bool(f),"fixture write");}
static void Untouched(const fs::path& p){
    std::ifstream f(p,std::ios::binary);std::string content;std::getline(f,content);
    Require(content=="existing fixture","existing data replaced");
}
static BrushLabSmallInk::Selector::Clock::time_point fakeNow;
static auto TestClock() noexcept -> BrushLabSmallInk::Selector::Clock::time_point{return fakeNow;}

static void StateCases(const Job& real,const Job& empty) {
    Storage s(&TestClock);Require(!s.Arm(0) && s.Arm(1),"nonzero owner epoch");
    auto old=s.PendingGeneration();
    fakeNow+=std::chrono::seconds(45);s.Observe(old,real,real.after);
    Require(s.Status().phase==Phase::TimeLimit && s.Status().batches==0,"deadline");
    Require(s.Arm(1),"rearm");auto generation=s.PendingGeneration();
    s.Observe(old,real,real.after);Require(s.Status().batches==0,"old token used");
    s.Stop();s.Observe(generation,real,real.after);
    Require(s.Status().phase==Phase::Off && !s.PendingGeneration(),"cancel");
    Require(s.Arm(1),"empty run");
    for(unsigned i=0;i<128;++i)s.Observe(s.PendingGeneration(),empty,empty.after);
    Require(s.Status().phase==Phase::BatchLimit && s.Status().batches==128 && s.Status().compared==896,"batch limit");
    auto bounded=real;bounded.before.assign(4095,{});bounded.after=bounded.before;bounded.rows[0].geometry[1]=4095;
    Require(s.Arm(2),"pixel run");
    for(unsigned i=0;i<8;++i)s.Observe(s.PendingGeneration(),bounded,bounded.after);
    s.Observe(s.PendingGeneration(),real,real.after);
    Require(s.Status().phase==Phase::PixelLimit && s.Status().compared==32760,"partial job");
    for(int i=0;i<6;++i) {
        Job invalid=real;
        if(i==0) invalid.tip.clear();
        if(i==1) invalid.paper.resize(1024*1024);
        if(i==2) invalid.tip[0]=0x10000;
        if(i==3) invalid.paper[0]=256;
        if(i==4) ++invalid.rows[0].geometry[2];
        if(i==5) invalid.after[0].alpha=0x10000;
        Require(s.Arm(3),"after refusal rearm");
        s.Observe(s.PendingGeneration(),invalid,invalid.after);
        Require(s.Status().phase==Phase::CopyFailed && s.Status().copyError==ERROR_INVALID_DATA &&
                !s.PendingGeneration() && !s.Status().fileName[0],"copy rejected");
    }
    Require(s.Arm(4),"thread test arm");generation=s.PendingGeneration();
    std::array<std::thread,8> threads;
    for(auto& t:threads)t=std::thread([&]{s.Observe(generation,real,real.after);});
    for(auto& t:threads)t.join();
    Require(s.Status().phase==Phase::Ready && s.Status().batches==1 && s.Status().ink==2,"concurrent one-shot");
}

int main(int argc,char**argv)try{
    Require(argc==5,"input list, positive parent, legacy large, output directory");
    const Job parent=Load(argv[2]);const Job original=Derive(parent);const Job second=Load(argv[3]);
    const fs::path out(argv[4]);Require(fs::create_directory(out),"new output");
    BrushLabBridge::State owner;
    Require(!owner.ArmSmallInk() && owner.SmallInkStatus().phase==Phase::Off,"CPU disabled");
    owner.Enable(true);owner.RequestSnapshots();Require(owner.ArmSmallInk() && !owner.ArmSmallInk(),"duplicate arm");
    std::ifstream list(argv[1]);std::string str;unsigned jobs=0;Job first;
    while(std::getline(list,str)){
        auto j=Load(str);if(!jobs)first=j;
        owner.CaptureReference(j,j.after);
        ++jobs;
    }
    auto report=owner.SmallInkStatus();
    Require(jobs==40 && report.phase==Phase::Armed && report.batches==40 && report.compared==280 &&
            owner.Captured()==1 && owner.SaveSmallInk(out.c_str()) && fs::is_empty(out),"40 genuine empty jobs");
    owner.CaptureReference(second,second.after);Require(owner.Captured()==2,"legacy large slot");
    auto input=original;auto reference=input.after;input.after.assign(1,{888,999});
    owner.CaptureReference(input,reference);
    report=owner.SmallInkStatus();
    Require(report.phase==Phase::Ready && report.batches==42 && report.compared==313 && report.pixels==33 &&
            report.ink==2 && report.generation!=0 && report.session!=0 && report.fileName[0],"real returned buffer selected");
    input={};reference.clear();reference.shrink_to_fit();
    owner.StopSmallInk();owner.Enable(false);
    Require(owner.SmallInkStatus().phase==Phase::Ready && !owner.ArmSmallInk(),"disable retains deep copy");
    owner.Enable(true);Require(!owner.ArmSmallInk(),"pending capture overwritten");
    fs::path destination=out/report.fileName,temp=destination;temp+=L".part";
    Require(!owner.SaveSmallInk((out/"no-such-directory").c_str()) && owner.SmallInkStatus().phase==Phase::SaveFailed &&
            owner.SmallInkStatus().saveError!=0 && !owner.ArmSmallInk(),"failed save cannot lose sample");
    BlockFile(temp);Require(!owner.SaveSmallInk(out.c_str()),"existing scratch name");
    Untouched(temp);fs::remove(temp);
    BlockFile(destination);Require(!owner.SaveSmallInk(out.c_str()),"existing final name");
    Untouched(destination);Require(!fs::exists(temp),"new scratch not removed");fs::remove(destination);
    Require(owner.SaveSmallInk(out.c_str()) && owner.SaveSmallInk(out.c_str()),"save retry");
    report=owner.SmallInkStatus();
    Require(report.phase==Phase::Saved && !report.saveError && Same(Load(destination),original),"roundtrip all five planes");
    Require(owner.Save(out.c_str()),"both legacy files saved");
    unsigned n=0,foundFirst=0,foundSecond=0,foundSpecial=0;
    for(const auto& e:fs::directory_iterator(out)){
        ++n;
        if(e.path()==destination)++foundSpecial;
        else {
            Require(e.path().filename().wstring().find(L"owned-job-")==0,"unexpected archive");
            const auto sample=Load(e.path());
            foundFirst+=Same(sample,first);foundSecond+=Same(sample,second);
        }
    }
    Require(n==3 && foundFirst==1 && foundSecond==1 && foundSpecial==1,"legacy bytes or archive count");
    Require(owner.ArmSmallInk() && owner.SmallInkStatus().generation!=report.generation,"rearm after successful save");
    owner.Enable(false);Require(owner.SmallInkStatus().phase==Phase::Off,"disable while armed");
    StateCases(original,first);
    std::cout<<"{\"passed\":true,\"real_small_jobs\":40,\"real_small_compared\":280,\"real_small_selected\":0,"
      "\"derived_parent_pixels\":7389,\"derived_row_index\":17,\"derived_row_pixels\":33,\"derived_visible_positive\":2,"
      "\"validated_legacy_files\":2,\"validated_new_files\":1,\"rejected_copy_cases\":6,"
      "\"save_failure_retry_cases\":3,\"concurrent_callers\":8,\"input_and_separate_return_roundtrip\":true}";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what();return 1;}
