// The contention lock below belongs to this isolated pool instance. No live host.
#include "BrushCpuPool.h"
#include <iostream>
namespace BrushLabOwned {
struct RetryTestAccess {
    static std::unique_lock<std::mutex> HoldPreparation(CpuPool& pool){return std::unique_lock<std::mutex>(pool.preparedMutex_);}
};
}
using namespace BrushLabOwned;
void Require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
auto Make(const std::vector<uint32_t>& lengths){
    auto resource=Resources::Copy(1,1,std::vector<uint32_t>(2500,128),std::vector<uint32_t>(40000,35));
    std::vector<Row> rows;
    std::vector<Pixel> before;
    for(auto n:lengths){
        Row r{};
        r.geometry[0]=uint32_t(before.size());r.geometry[1]=n;r.geometry[2]=r.geometry[3]=50;
        r.ink[0]=24576;r.ink[1]=32768;r.ink[3]=1;r.colors[1]=0xffddaa;r.colors[2]=86;
        r.paper[0]=r.paper[1]=200;r.affine[0]=0x80000000u;r.affine[1]=2;
        rows.push_back(r);before.insert(before.end(),n,{0,0xaa000000});
    }
    return Command::Copy(resource,rows,before,{1,1,1,1},1);
}
int main(){try{
    // Sixteen full 512-pixel chunks plus a tail with a precisely known
    // candidate retry boundary, while the worker always loses the cache lock.
    for(unsigned tail:{0,1,255,256}){
        std::vector<uint32_t> lengths(32,256);lengths.push_back(256);
        if(tail)lengths.push_back(tail);
        auto c=Make(lengths);
        auto expected=Serial(*c);
        CpuPool pool({1,2,512,0,true});
        auto held=RetryTestAccess::HoldPreparation(pool);
        auto task=pool.Submit(c);
        Require(task.ticket && task.ticket->Wait(std::chrono::seconds(3)),"occupied preparation mutex stalled worker");
        const auto stats=pool.PaddedStats();
        Require(stats.busy==17 && stats.retries==16+(tail==256) && !stats.retryHits && !stats.builds,
                "tail triggered wrong number of retries");
        std::vector<Pixel> result;PublicationCursor cursor(c->Stamp(),c->Sequence());
        Require(cursor.Take(*task.ticket,result) && !memcmp(expected.data(),result.data(),result.size()*sizeof(Pixel)),
                "tail duplicate or missing row");
        Require(task.ticket->Counts().computedPixels==c->Pixels(),"contended accounting double counted");
    }
    auto c=Make(std::vector<uint32_t>(4096,256));
    CpuPool pool({1,2,4096,0,true});
    auto held=RetryTestAccess::HoldPreparation(pool);
    auto task=pool.Submit(c);
    const auto stop=std::chrono::steady_clock::now()+std::chrono::seconds(1);
    while(!pool.PaddedStats().busy && std::chrono::steady_clock::now()<stop)std::this_thread::yield();
    Require(pool.PaddedStats().busy>0,"test never reached contended worker");
    task.ticket->Cancel();
    Require(task.ticket->Wait(std::chrono::seconds(2)) && task.ticket->State()==Completion::Cancelled &&
            task.ticket->Counts().computedPixels<c->Pixels(),"in-flight cancellation did not stop before full work");
    PublicationCursor cursor(c->Stamp(),c->Sequence());std::vector<Pixel> sentinel{{55,66}};
    Require(!cursor.Take(*task.ticket,sentinel) && sentinel[0].alpha==55 && sentinel[0].rgb==66,"cancelled work published");
    std::cout<<"{\"passed\":true,\"tail_sizes\":[0,1,255,256],\"inflight_cancel\":true,\"pixels_at_cancel\":"
             <<task.ticket->Counts().computedPixels<<"}\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
