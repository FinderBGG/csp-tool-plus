// Reconstruct public test buffers from previously saved owned brush jobs.
// The resident rectangle is the full captured tip. Values beyond the tip use
// the four-tap reference. Native tile switching and scheduling are not timed.
#define NOMINMAX
#include <windows.h>
#include "GrayLookupRow.h"
#include "OldLookup.h"
#include "OwnedBridgeAbi.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

using BrushGpuCompute::Row;
using BrushGpuCompute::Pixel;
using BrushSampling::Load;
using BrushSampling::Store;
static void Check(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
template<class T> static std::vector<T> Read(std::ifstream& f,size_t size){
    std::vector<T> data(size);
    f.read(reinterpret_cast<char*>(data.data()),sizeof(T)*size);Check(bool(f),"job truncated");return data;
}
struct Capture {
    std::vector<uint8_t> tip,paper;
    std::vector<Row> rows;
    std::vector<Pixel> before,after;
    explicit Capture(const char* path){
        std::ifstream f(path,std::ios::binary);
        auto h=Read<uint64_t>(f,8);
        Check(h[0]==0x003938424f4a4c42 && h[1]==1 && h[2] && h[2]<=1048576 && h[3] && h[3]<=1048576 &&
              h[4] && h[4]<=256 && h[5] && h[5]<=65536 && h[6]==144 && h[7]==8,"bad job header");
        auto raw=Read<uint32_t>(f,h[2]);tip.resize(2*raw.size());
        for(size_t i=0;i<raw.size();++i){tip[2*i]=uint8_t(raw[i]);tip[2*i+1]=uint8_t(raw[i]>>8);}
        for(auto v:Read<uint32_t>(f,h[3])){Check(v<256,"paper range");paper.push_back(uint8_t(v));}
        rows=Read<Row>(f,h[4]);before=Read<Pixel>(f,h[5]);after=Read<Pixel>(f,h[5]);
        Check(f.peek()==EOF,"trailing bytes");
    }
};
struct Fixture {
    const Capture& job;Row row;
    std::array<uint8_t,0x300> c{};std::array<uint8_t,0x140> reader{};
    std::array<uint8_t,0x80> a{},rgb{};std::array<uint8_t,0xa0> paper{};
    std::vector<uint16_t> alpha;std::vector<uint32_t> colors;
    explicit Fixture(const Capture& job,const Row& r):job(job),row(r),alpha(r.geometry[1]),colors(r.geometry[1]){
        Check(row.geometry[1] && row.geometry[1]<=4096 && row.geometry[0]+uint64_t(row.geometry[1])<=job.before.size() &&
            row.geometry[2]*uint64_t(row.geometry[3])*2==job.tip.size() && row.paper[0]*int64_t(row.paper[1])==job.paper.size(),"row extent");
        Store<int32_t>(c.data(),0x1d0,1);Store<int32_t>(c.data(),0x22c,0x10);
        Store<uint32_t>(c.data(),0x1fc,r.geometry[2]);Store<uint32_t>(c.data(),0x200,r.geometry[3]);
        Store<uint32_t>(c.data(),0x230,r.flags[0]);Store<uint32_t>(c.data(),0x234,r.flags[1]);
        for(unsigned i=0;i<4;++i){
            Store<int32_t>(c.data(),(i<2?0x214:0x224)+(i%2)*4,r.step[i]);
            Store<uint32_t>(c.data(),std::array<int,4>{0x1e4,0x1e0,0x1dc,0x1e8}[i],r.ink[i]);
        }
        for(unsigned i=0;i<2;++i)for(unsigned j=0;j<3;++j)
            Store<uint32_t>(c.data(),0x24c+16*i+4*j,(r.colors[i]>>(16-8*j))&255);
        auto* k=reader.data()+0x38;
        Store<int32_t>(k,0x40,r.geometry[2]);Store<int32_t>(k,0x44,r.geometry[3]);
        Store<int32_t>(k,0x58,1);
        for(auto off:{0x5c,0x64})Store<int32_t>(k,off,2);
        for(auto off:{0x60,0x68})Store<int32_t>(k,off,2*r.geometry[2]);
        auto* t=paper.data();
        Store<uint32_t>(t,0x48,4);Store<uint32_t>(t,0x4c,r.colors[2]);Store<int32_t>(t,0x54,!r.colors[3]);
        Store<int32_t>(t,0x68,r.paper[2]);Store<int32_t>(t,0x6c,r.paper[3]);
        Store<int32_t>(t,0x70,r.paper[0]);Store<int32_t>(t,0x74,r.paper[1]);Store<int32_t>(t,0x78,r.paper[0]);
        Store<uint64_t>(t,0x60,uint64_t(r.affine[0])|(uint64_t(r.affine[1])<<32));
        Store<uint64_t>(t,0x58,uint64_t(r.affine[2])|(uint64_t(r.affine[3])<<32));
    }
    void Wire(){
        Store<void*>(c.data(),0xb8,reader.data());Store<void*>(c.data(),0x148,a.data());
        Store<void*>(c.data(),0x150,rgb.data());Store<void*>(c.data(),0x38,paper.data());
        Store<const uint8_t*>(paper.data(),0x40,job.paper.data());
        Store<uint16_t*>(a.data(),0x58,alpha.data());Store<uint32_t*>(rgb.data(),0x60,colors.data());
        Store<const uint8_t*>(reader.data(),0x50,job.tip.data());
    }
    void Reset(){
        for(unsigned i=0;i<4;++i)Store<int32_t>(c.data(),(i<2?0x20c:0x21c)+(i%2)*4,row.origin[i]);
        for(size_t i=0;i<alpha.size();++i){
            auto pixel=job.before[row.geometry[0]+i];alpha[i]=uint16_t(pixel.alpha);colors[i]=pixel.rgb;
        }
    }
};
static void FullTipReference(void* context,uint32_t* coverage,uint32_t* gray){
    auto* k=Load<uint8_t*>(context,0xb8)+0x38;
    auto* tip=Load<const uint8_t*>(k,0x18);
    const int w=Load<int32_t>(k,0x40),h=Load<int32_t>(k,0x44);
    uint32_t sum=0,g=0,count=0;
    for(auto base:{0x20c,0x21c}){
        auto x=Load<uint32_t>(context,base),y=Load<uint32_t>(context,base+4);
        auto dx=Load<uint32_t>(context,base+8),dy=Load<uint32_t>(context,base+12);
        for(unsigned j=0;j<2;++j,x+=dx,y+=dy){
            int xx=BrushRow::Signed(x)>>15,yy=BrushRow::Signed(y)>>15;
            if(Load<int32_t>(context,0x230))xx=std::clamp(xx,0,w-1);
            if(Load<int32_t>(context,0x234))yy=std::clamp(yy,0,h-1);
            if(xx<0||xx>=w||yy<0||yy>=h)continue;
            auto at=2*(size_t(yy)*w+xx);
            if(auto a=tip[at]){sum+=a;g+=tip[at+1];++count;}
        }
        Store<uint32_t>(context,base,x);Store<uint32_t>(context,base+4,y);
    }
    *coverage=(sum*(*coverage))/1020;*gray=count?g/count:0;
}
static volatile uint64_t sink{};
template<class Sampler,bool NeedGray> static auto AliasBlock(Fixture& f,std::vector<uint8_t>& tip,int spacing){
    // Emit immediately changes the bytes that later samples of this pixel see.
    f.Wire();f.Reset();auto* k=f.reader.data()+0x38;
    Store<uint8_t*>(k,0x18,tip.data());Store<int32_t>(k,0x40,4);Store<int32_t>(k,0x44,1);
    Store<int32_t>(k,0x60,8);Store<int32_t>(k,0x68,8);
    for(auto base:{0x20c,0x21c}){
        Store<int32_t>(f.c.data(),base,base==0x21c?spacing:0);Store<int32_t>(f.c.data(),base+4,0);
        Store<int32_t>(f.c.data(),base+8,0);Store<int32_t>(f.c.data(),base+12,0);
    }
    std::array<uint32_t,36> result{};
    Sampler sampler;sampler.Read(f.c.data(),true);
    bool ok=sampler.template Batch<NeedGray>(32768,[&](unsigned i,uint32_t a,uint32_t g){
        result[2*i]=a;result[2*i+1]=g;
        tip[0]=i%3?uint8_t(a+i):0;tip[1]=uint8_t(g+37);
    });
    Check(ok,"alias fixture declined");sampler.Publish();
    result[32]=Load<uint32_t>(k,8);result[33]=Load<uint32_t>(k,12);
    result[34]=uint32_t(Load<uint8_t*>(k,0x20)-tip.data());result[35]=uint32_t(Load<uint8_t*>(k,0x28)-tip.data());
    return result;
}
template<bool New> static double Run(std::vector<Fixture>& rows,unsigned passes,bool verify){
    uint64_t check=0;
    const auto start=std::chrono::steady_clock::now();
    for(unsigned p=0;p<passes;++p)for(auto& f:rows){
        f.Reset();
        auto x=f.row.location[0],y=f.row.location[1],end=x+int(f.row.geometry[1])-1;
        if constexpr(New){
            BrushRow::Stats stats;
            Check(BrushLabLookup::Try(f.c.data(),x,end,y,FullTipReference,stats)==BrushRow::Refusal::None,"candidate refused");
        }else{
            BrushRowOld::Stats stats;
            Check(LookupOld::Try(f.c.data(),x,end,y,FullTipReference,stats)==BrushRowOld::Refusal::None,"parent refused");
        }
        if(verify)for(size_t i=0;i<f.alpha.size();++i){
            auto expected=f.job.after[f.row.geometry[0]+i];
            Check(expected.alpha==f.alpha[i]&&expected.rgb==f.colors[i],"differs from saved RGBA pixel");
        }
        check+=f.colors.back()+uint64_t(f.alpha.back());
    }
    auto end=std::chrono::steady_clock::now();sink=check;
    return std::chrono::duration<double,std::milli>(end-start).count();
}
int main(int argc,char** argv){try{
    Check(argc>=3,"missing captured jobs");std::vector<Capture> jobs;
    for(int i=2;i<argc;++i)jobs.emplace_back(argv[i]);
    std::vector<Fixture> rows;size_t pixels=0;
    for(auto& job:jobs)for(auto& r:job.rows){rows.emplace_back(job,r);pixels+=r.geometry[1];}
    for(auto& f:rows)f.Wire();
    for(int spacing:{0,32768})for(unsigned initial:{0u,1u,128u,255u}){
        Fixture f(jobs[0],jobs[0].rows[0]);std::vector<uint8_t> old={uint8_t(initial),45,200,123,80,29,0,255},now=old;
        auto a=AliasBlock<BrushRowOld::Sampler,true>(f,old,spacing);
        auto b=AliasBlock<BrushRow::Sampler,true>(f,now,spacing);
        Check(a==b&&old==now,"alias bytes, intermediate samples or final cursor changed");
    }
    Run<false>(rows,2,true);Run<true>(rows,2,true);
    std::cout<<"{\"passed\":true,\"rows\":"<<rows.size()<<",\"pixels\":"<<pixels<<",\"paired_ms\":[";
    if(std::string(argv[1])=="time")for(int i=0;i<24;++i){
        double a,b;
        if(i%2){b=Run<true>(rows,64,false);a=Run<false>(rows,64,false);}
        else{a=Run<false>(rows,64,false);b=Run<true>(rows,64,false);}
        std::cout<<(i?",":"")<<"["<<a<<","<<b<<"]";
    }
    std::cout<<"]}";return 0;
}catch(const std::exception& e){std::cerr<<e.what();return 1;}}
