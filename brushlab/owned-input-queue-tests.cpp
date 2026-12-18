#include "OwnedInputQueue.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <stdexcept>
using namespace BrushLabOwnedInput;
static std::atomic<unsigned> checks{0};
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);std::exit(2);}}while(0)
struct Payload {int x=0,y=0;uint32_t pressure=0,flags=0;uint64_t nativeTime=0;};
struct Lease {uint64_t session=1,context=2,generation=3;};
using Q=Queue<Payload,Lease>;
static bool Valid(const Lease& lease,const Stamp& s){return lease.session==s.session&&lease.context==s.context&&lease.generation==s.generation;}
static Stamp S(uint64_t sequence,uint64_t stroke=9,uint64_t generation=3){return {1,2,generation,stroke,sequence};}
static Payload P(uint32_t n){return {static_cast<int>(n),-static_cast<int>(n),n%8192,n,n*101ull};}
static std::shared_ptr<const Lease> NewLease(){return std::make_shared<const Lease>();}
static Consume Done(Kind,const Stamp&,const Payload&,const Lease&){return Consume::Committed;}
struct ThreadProbe {Q* queue;std::shared_ptr<const Lease> lease;};
static DWORD WINAPI WrongThread(void* raw){auto& p=*static_cast<ThreadProbe*>(raw);CHECK(!p.queue->Append(Kind::Down,S(1),P(1),p.lease));CHECK(!p.queue->CancelOnOwner());CHECK(p.queue->Drain(5,Valid,Done).state==DrainState::WrongThread);return 0;}
struct ProducerProbe {Q* queue=nullptr;std::atomic<bool> ready{false};std::shared_ptr<const Lease> lease;};
static DWORD WINAPI Producer(void* raw){
    auto& p=*static_cast<ProducerProbe*>(raw);const auto deadline=GetTickCount64()+10000;
    while(!p.ready.load(std::memory_order_acquire)){if(GetTickCount64()>deadline)return 1;SwitchToThread();}
    for(unsigned n=1;n<=9000;++n){
        for(;;){const auto s=p.queue->Status();if(s.failure!=Failure::None)return 2;if(s.published-s.committed<32)break;if(GetTickCount64()>deadline)return 3;SwitchToThread();}
        if(!p.queue->Append(n%3==1?Kind::Down:n%3==0?Kind::Up:Kind::Move,S(n*2,(n-1)/3+1),P(n),p.lease))return 4;
    }
    return 0;
}
int main(){
    const auto owner=GetCurrentThreadId();
    {
        Q q(8,owner,owner);auto lease=NewLease();std::weak_ptr<const Lease> weak=lease;
        for(unsigned n=1;n<=6;++n)CHECK(q.Append(n%3==1?Kind::Down:n%3==0?Kind::Up:Kind::Move,S(n,n<=3?9:10),P(n),lease));
        lease.reset();CHECK(!weak.expired());std::vector<uint64_t> seen;unsigned ups=0;
        auto consumer=[&](Kind kind,const Stamp& stamp,const Payload& payload,const Lease&){
            const auto expected=P(static_cast<unsigned>(stamp.inputSequence));CHECK(!memcmp(&payload,&expected,sizeof(payload)));seen.push_back(stamp.inputSequence);if(kind==Kind::Up)++ups;return Consume::Committed;
        };
        CHECK(q.Drain(0,Valid,consumer).state==DrainState::Budget&&seen.empty());
        auto result=q.Drain(2,Valid,consumer);CHECK(result.state==DrainState::Budget&&result.committed==2&&ups==0);
        result=q.Drain(20,Valid,consumer);CHECK(result.state==DrainState::Drained&&result.committed==4&&ups==2&&weak.expired());
        CHECK((seen==std::vector<uint64_t>{1,2,3,4,5,6}));CHECK(q.Status().committed==6&&q.Status().lastCommittedInput==6&&q.Status().failure==Failure::None);
        auto lease2=NewLease();CHECK(q.Append(Kind::Down,S(8,11),P(8),lease2));CHECK(q.Append(Kind::Up,S(12,11),P(12),lease2));CHECK(q.Drain(8,Valid,Done).committed==2); // Real IDs may have gaps.
    }
    {
        Q q(3,owner,owner);auto lease=NewLease();CHECK(q.Append(Kind::Down,S(1),P(1),lease));CHECK(q.Append(Kind::Move,S(2),P(2),lease));CHECK(q.Append(Kind::Up,S(3),P(3),lease));
        std::vector<uint64_t> seen;bool retry=true;
        auto consumer=[&](Kind kind,const Stamp& stamp,const Payload&,const Lease&){
            if(stamp.inputSequence==2&&retry)return Consume::Retry;
            if(kind==Kind::Up)CHECK(!retry&&seen.size()==2);seen.push_back(stamp.inputSequence);return Consume::Committed;
        };
        auto r=q.Drain(1000000,Valid,consumer);CHECK(r.state==DrainState::Retry&&r.committed==1&&q.Status().committed==1);
        r=q.Drain(1000000,Valid,consumer);CHECK(r.state==DrainState::Retry&&r.committed==0&&seen.size()==1);
        retry=false;r=q.Drain(3,Valid,consumer);CHECK(r.state==DrainState::Drained&&r.committed==2&&seen.size()==3);
    }
    {
        Q q(2,owner,owner);auto lease=NewLease();CHECK(q.Append(Kind::Down,S(1),P(1),lease));CHECK(q.Append(Kind::Move,S(2),P(2),lease));CHECK(!q.Append(Kind::Up,S(3),P(3),lease));
        unsigned calls=0;auto consume=[&](Kind,const Stamp&,const Payload&,const Lease&){++calls;return Consume::Committed;};
        CHECK(q.Drain(10,Valid,consume).state==DrainState::Failed&&calls==0);CHECK(q.Status().published==2&&q.Status().committed==0&&q.Status().failure==Failure::Overflow&&!q.Status().consumerOutcomeUncertain);
    }
    for(unsigned invalid=0;invalid<5;++invalid){
        Q q(5,owner,owner);auto lease=NewLease();CHECK(q.Append(Kind::Down,S(2),P(2),lease));
        if(invalid==0)CHECK(!q.Append(Kind::Move,S(2),P(2),lease));
        if(invalid==1)CHECK(!q.Append(Kind::Down,S(3),P(3),lease));
        if(invalid==2)CHECK(!q.Append(Kind::Move,S(3,10),P(3),lease));
        if(invalid==3)CHECK(!q.Append(Kind::Move,S(3,9,4),P(3),lease));
        if(invalid==4)CHECK(!q.Append(static_cast<Kind>(99),S(3),P(3),lease));
        CHECK(q.Status().failure==(invalid==0?Failure::Sequence:Failure::StrokeOrder)&&q.Status().published==1);
    }
    {
        Q q(2,owner,owner);auto lease=NewLease();CHECK(q.Append(Kind::Down,S(1,9,4),P(1),lease));
        CHECK(q.Drain(5,Valid,Done).state==DrainState::Failed&&q.Status().failure==Failure::Context&&!q.Status().consumerOutcomeUncertain);
    }
    {
        Q q(2,owner,owner);auto lease=NewLease();CHECK(q.Append(Kind::Down,S(1),P(1),lease));CHECK(q.CancelOnOwner());CHECK(!q.Append(Kind::Up,S(2),P(2),lease));
        CHECK(q.Drain(5,Valid,Done).state==DrainState::Failed&&q.Status().failure==Failure::Cancelled&&q.Status().committed==0);
    }
    {
        Q q(2,owner,owner);ThreadProbe probe{&q,NewLease()};HANDLE t=CreateThread(nullptr,0,WrongThread,&probe,0,nullptr);CHECK(t&&WaitForSingleObject(t,2000)==WAIT_OBJECT_0);CloseHandle(t);
        CHECK(q.Status().failure==Failure::None&&q.Status().published==0);CHECK(q.Append(Kind::Down,S(1),P(1),probe.lease));
        auto consumer=[&](Kind,const Stamp&,const Payload&,const Lease&){CHECK(q.Drain(1,Valid,Done).state==DrainState::Reentered);CHECK(!q.CancelOnOwner());return Consume::Committed;};
        CHECK(q.Drain(5,Valid,consumer).state==DrainState::Drained);
    }
    for(unsigned mode=0;mode<3;++mode){
        Q q(3,owner,owner);auto lease=NewLease();CHECK(q.Append(Kind::Down,S(1),P(1),lease));CHECK(q.Append(Kind::Move,S(2),P(2),lease));CHECK(q.Append(Kind::Up,S(3),P(3),lease));
        auto valid=[&](const Lease& l,const Stamp& s){if(mode==2&&s.inputSequence==2)throw std::runtime_error("validate");return Valid(l,s);};
        auto consumer=[&](Kind,const Stamp& s,const Payload&,const Lease&){if(s.inputSequence==2){if(mode==0)return Consume::Failed;throw std::runtime_error("consume");}return Consume::Committed;};
        CHECK(q.Drain(5,valid,consumer).state==DrainState::Failed);CHECK(q.Status().committed==1&&q.Status().lastCommittedInput==1);
        CHECK(q.Status().failure==(mode==0?Failure::Consumer:Failure::Exception)&&q.Status().consumerOutcomeUncertain==(mode!=2));
        CHECK(q.Drain(5,Valid,Done).state==DrainState::Failed&&q.Status().committed==1);
    }
    {
        Q q(1,owner,owner);CHECK(!q.Append(Kind::Down,S(1),P(1),{}));CHECK(q.Status().failure==Failure::MissingLease);
        Q empty(0,owner,owner);CHECK(empty.Status().failure==Failure::Context);
    }
    {
        ProducerProbe probe{};probe.lease=NewLease();DWORD producerId=0;
        HANDLE thread=CreateThread(nullptr,0,Producer,&probe,0,&producerId);CHECK(thread&&producerId);
        Q q(32,producerId,owner);probe.queue=&q;probe.ready.store(true,std::memory_order_release);
        const auto readyDeadline=GetTickCount64()+3000;while(q.Status().published<32&&GetTickCount64()<readyDeadline)SwitchToThread();
        Sleep(20);CHECK(q.Status().published==32&&q.Status().committed==0); // Producer blocked; no overwrite.
        unsigned next=1,retries=0;bool retry=false;const auto deadline=GetTickCount64()+10000;
        auto consume=[&](Kind kind,const Stamp& stamp,const Payload& payload,const Lease&){
            if(next%17==0&&!retry){retry=true;++retries;return Consume::Retry;}retry=false;
            CHECK(stamp.inputSequence==next*2&&stamp.stroke==(next-1)/3+1);
            CHECK(kind==(next%3==1?Kind::Down:next%3==0?Kind::Up:Kind::Move));const auto expected=P(next);CHECK(!memcmp(&payload,&expected,sizeof(payload)));++next;return Consume::Committed;
        };
        while(q.Status().committed<9000&&GetTickCount64()<deadline){const auto r=q.Drain(7,Valid,consume);CHECK(r.state!=DrainState::Failed);SwitchToThread();}
        CHECK(WaitForSingleObject(thread,1000)==WAIT_OBJECT_0);DWORD code=99;CHECK(GetExitCodeThread(thread,&code)&&code==0);CloseHandle(thread);
        CHECK(next==9001&&retries==9000/17&&q.Status().failure==Failure::None&&q.Status().lastCommittedInput==18000);
    }
    printf("{\"passed\":true,\"checks\":%u,\"private_only\":true,\"concurrent_owned_samples\":9000,\"native_consumer_connected\":false,\"native_lifetime_proven\":false}\n",checks.load());
}
