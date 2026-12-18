#include "OwnedBridge.h"
#include "InkSampleStatus.h"
#include <array>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs=std::filesystem;
using BrushLabBridge::Job;
using BrushLabBridge::Pixel;
using BrushLabSmallInk::Phase;

// Only the requested and saved owned-data functions are taken verbatim from
// Runtime.cpp. This fixture has no installation, native address or input API.
namespace BrushLabRuntime {
std::mutex control;
using Exclusive=std::lock_guard<std::mutex>;
wchar_t outputDirectory[1024]{},message[384]{};
void Message(const wchar_t* value) noexcept {wcscpy_s(message,value);}
void Log(const wchar_t*) noexcept {}
bool EnsureDirectory() noexcept {return fs::is_directory(outputDirectory);}
uint64_t CreationTime() noexcept {return 123;}
int64_t Qpc() noexcept {LARGE_INTEGER q{};QueryPerformanceCounter(&q);return q.QuadPart;}
namespace Drawing {
void Flush() noexcept {}
void Write(FILE* file) noexcept {fputs("\"drawing_fixture\":true,",file);}
}
namespace OwnedBridge {
std::atomic<BrushLabBridge::State*> state{nullptr};
#include "runtime-owned-write.inc"
}
#include "runtime-save-functions.inc"
}

struct Sample {Job job;std::vector<Pixel> result;};
template<class T> void Read(std::ifstream& input,std::vector<T>& output,size_t count) {
    output.resize(count);
    assert(input.read(reinterpret_cast<char*>(output.data()),std::streamsize(count*sizeof(T))));
}
Sample Open(const fs::path& file,size_t rows,size_t pixels) {
    std::ifstream input(file,std::ios::binary);
    std::array<uint64_t,8> h{};
    assert(input.read(reinterpret_cast<char*>(h.data()),sizeof h));
    const std::array<uint64_t,8> expected{0x003938424f4a4c42ull,1,2500,40000,rows,pixels,
                                        sizeof(BrushGpuCompute::Row),sizeof(Pixel)};
    assert(h==expected);
    Sample sample;
    Read(input,sample.job.tip,h[2]);Read(input,sample.job.paper,h[3]);
    Read(input,sample.job.rows,h[4]);Read(input,sample.job.before,h[5]);Read(input,sample.result,h[5]);
    assert(input.peek()==EOF);
    return sample;
}
void SelectDirectory(const fs::path& root,const wchar_t* name) {
    const auto path=root/name;
    assert(fs::create_directory(path));
    wcscpy_s(BrushLabRuntime::outputDirectory,path.c_str());
}
void WriteExpected(const fs::path& path,const Sample& sample) {
    std::ofstream out(path,std::ios::binary);
    const uint64_t h[]{0x003938424f4a4c42ull,1,sample.job.tip.size(),sample.job.paper.size(),
                       sample.job.rows.size(),sample.job.before.size(),sizeof(BrushGpuCompute::Row),sizeof(Pixel)};
    out.write(reinterpret_cast<const char*>(h),sizeof h);
    auto write=[&](const auto& a){out.write(reinterpret_cast<const char*>(a.data()),
                                           std::streamsize(a.size()*sizeof(a[0])));};
    write(sample.job.tip);write(sample.job.paper);write(sample.job.rows);write(sample.job.before);write(sample.result);
    assert(out.good());
}
void DescribeAll(const fs::path& root) {
    const auto path=root/L"all-phases.json";
    FILE* file=nullptr;
    assert(_wfopen_s(&file,path.c_str(),L"wx")==0&&file);
    fputs("[",file);
    constexpr Phase phases[]{Phase::Off,Phase::Armed,Phase::Ready,Phase::Saved,Phase::BatchLimit,
                            Phase::PixelLimit,Phase::TimeLimit,Phase::CopyFailed,Phase::SaveFailed};
    for(size_t i=0;i<std::size(phases);++i){
        BrushLabSmallInk::Report report{};
        report.phase=phases[i];report.pixels=7;report.ink=1;report.batches=8;
        report.copyError=ERROR_NOT_ENOUGH_MEMORY;report.saveError=ERROR_FILE_EXISTS;
        wcscpy_s(report.fileName,L"样本\\\"\n.bin");
        wchar_t text[240]{};
        BrushLabInkStatus::Describe(report,text);
        assert(wcslen(text)>5&&wcslen(text)<239);
        assert(BrushLabInkStatus::CanArm(report)==
               (phases[i]!=Phase::Armed&&phases[i]!=Phase::Ready&&phases[i]!=Phase::SaveFailed));
        if(i)fputs(",",file);
        fputs("{",file);
        assert(BrushLabInkStatus::Write(file,report,phases[i]!=Phase::SaveFailed));
        fputs("\"fixture\":true}",file);
    }
    fputs("]",file);
    assert(!ferror(file)&&fclose(file)==0);
}

int wmain(int argc,wchar_t** argv) {
    using namespace BrushLabRuntime;
    assert(argc==4&&fs::is_empty(argv[3]));
    const fs::path root=argv[3];
    const auto shortSample=Open(argv[1],1,7),large=Open(argv[2],159,10295);
    BrushLabBridge::State state;
    assert(!RequestInkSample()&&!SaveOwnedCpu());
    OwnedBridge::state=&state;
    assert(!RequestInkSample());
    state.Enable(true);state.RequestSnapshots();
    assert(RequestInkSample()&&!RequestInkSample());
    SelectDirectory(root,L"pending");
    assert(SaveOwnedCpu()&&state.SmallInkStatus().phase==Phase::Armed);

    state.CaptureReference(shortSample.job,shortSample.result);
    state.CaptureReference(large.job,large.result);
    assert(state.Captured()==2&&state.SmallInkStatus().phase==Phase::Armed);
    Sample inkSample=shortSample;
    inkSample.result[0].alpha=32768;
    inkSample.result[0].rgb=0x00010203;
    WriteExpected(root/L"expected-ink.bin",inkSample);
    const auto before=inkSample.job.before,returned=inkSample.result;
    state.CaptureReference(inkSample.job,inkSample.result);
    assert(memcmp(before.data(),inkSample.job.before.data(),before.size()*sizeof(Pixel))==0);
    assert(memcmp(returned.data(),inkSample.result.data(),returned.size()*sizeof(Pixel))==0);
    auto report=state.SmallInkStatus();
    assert(report.phase==Phase::Ready&&report.pixels==7&&report.ink==1&&state.Captured()==2);
    assert(!RequestInkSample());
    state.Enable(false);
    assert(!RequestInkSample()&&state.SmallInkStatus().phase==Phase::Ready);

    // A pre-existing capture filename must survive. Original two slots still
    // save, and Runtime must expose partial failure with the saved retry copy.
    SelectDirectory(root,L"collision");
    const auto collision=fs::path(outputDirectory)/report.fileName;
    {std::ofstream existing(collision,std::ios::binary);existing<<"foreign-sentinel";}
    assert(!SaveOwnedCpu()&&state.SmallInkStatus().phase==Phase::SaveFailed);
    assert(fs::file_size(collision)==16&&state.Captured()==2&&!RequestInkSample());
    assert(wcsstr(message,L"再次保存"));
    inkSample.job.tip[0]^=0xffffff;
    inkSample.job.paper[0]^=0xffffff;
    inkSample.job.before[0]={};inkSample.result[0]={};
    SelectDirectory(root,L"retry");
    assert(SaveOwnedCpu()&&state.SmallInkStatus().phase==Phase::Saved&&state.Captured()==2);
    SelectDirectory(root,L"saved-repeat");
    assert(SaveOwnedCpu()&&state.SmallInkStatus().phase==Phase::Saved);
    state.Enable(true);
    assert(RequestInkSample()&&state.SmallInkStatus().phase==Phase::Armed);
    state.Enable(false);
    assert(state.SmallInkStatus().phase==Phase::Off);
    SelectDirectory(root,L"stopped");
    assert(SaveOwnedCpu());
    DescribeAll(root);
    OwnedBridge::state=nullptr;
    puts("PASS Runtime request/save: frozen functions, genuine backend, pending/ready/collision/retry/repeat/stop, two legacy slots, owned input unchanged, phase serialization.");
}
