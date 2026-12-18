#pragma once
#include "bridge/csp_event_abi.h"
#include "bridge/csp_snapshot.h"
#include "bridge/csp_event_source.h"
#include "color/vhsv.h"
#include "loader/callback_gate.h"
#include <windows.h>
#include <atomic>
#include <cstring>

namespace vhsv::loader {
struct EventObservation {
    std::uint32_t thread=0,event_id=0,subscribed_id=0,phase=0;
    std::uint64_t elapsed_ms=0;
    std::uint16_t stack_frames=0;
    std::array<std::uint32_t,64> host_stack_rvas{};
    bool snapshot_valid=false;
    csp_515_6a80::SelectionSnapshot snapshot{};
    const char* bridge_action="not_connected";
    bool bridge_active=false,bridge_pending=false;
    std::uint64_t bridge_revision=0;
    std::uint32_t bridge_writer_return_rva=0;
    VHsv bridge_requested{};
};
class NativeEventTrial {
public:
    using Sink=void(*)(void*,EventObservation&,std::uint32_t,std::span<const std::uintptr_t>)noexcept;
    using FastFilter=bool(*)(void*,std::uint32_t key,bool& need_stack)noexcept;
private:
    using Connection=csp_515_6a80::EventConnection;
    std::uintptr_t base_=0;
    std::uint32_t image_size_=csp_515_6a80::host_image_size;
    std::uint32_t thread_=0;
    std::array<Connection,csp_515_6a80::color_event_keys.size()> connections_{};
    std::size_t owned_=0;
    inline static CallbackGate<NativeEventTrial> gate_;
    std::uint64_t generation_=0,start_tick_=0;
    inline static std::atomic_uint32_t off_thread_callbacks_{0};
    inline static std::atomic_uint32_t total_callbacks_{0};
    inline static std::atomic_uint32_t busy_callbacks_{0},failed_callbacks_{0};
    std::uint32_t off_thread_before_=0;
    std::uint32_t total_before_=0;
    std::uint32_t busy_before_=0,failed_before_=0;
    Sink sink_=nullptr;
    void* sink_owner_=nullptr;
    bool record_events_=true;
    FastFilter fast_filter_=nullptr;
    EventObservation scratch_{};
    template<class T>static bool read(std::uintptr_t address,T& value)noexcept{
        SIZE_T count=0;return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&value,sizeof value,&count)&&count==sizeof value;
    }
    static int callback(const csp_515_6a80::EventPayload* payload,const void* event)noexcept{
        ++total_callbacks_; // Counts entries even after the owner has detached.
        const auto thread=GetCurrentThreadId();
        if(thread!=(*payload)[1]){++off_thread_callbacks_;return 0;}
        try{
            auto result=gate_.visit((*payload)[0],[&](NativeEventTrial& self){
                const auto& ht=vhsv::host_table();
                if(!self.record_events_){
                    ++self.total_observed;
                    std::uint32_t event_id=0;
                    if(!read(reinterpret_cast<std::uintptr_t>(event)+8,event_id))return;
                    std::uint32_t key=0;
                    for(std::size_t i=0;i<self.ids.size();++i)if(self.ids[i]==event_id){key=ht.color_event_keys[i];break;}
                    bool need_stack=true;
                    if(self.fast_filter_&&!self.fast_filter_(self.sink_owner_,key,need_stack))return;
                    auto& value=self.scratch_;
                    value.thread=thread;value.subscribed_id=static_cast<std::uint32_t>((*payload)[2]);
                    value.event_id=event_id;value.phase=self.phase;value.snapshot_valid=false;value.stack_frames=0;
                    std::array<std::uintptr_t,64> raw_frames{};
                    if(need_stack){
                        std::array<void*,64> frames{};
                        value.stack_frames=CaptureStackBackTrace(1,static_cast<DWORD>(frames.size()),frames.data(),nullptr);
                        for(unsigned i=0;i<value.stack_frames;++i){
                            const auto pc=reinterpret_cast<std::uintptr_t>(frames[i]);
                            raw_frames[i]=pc;
                            value.host_stack_rvas[i]=(pc>=self.base_&&pc-self.base_<self.image_size_)
                                ?static_cast<std::uint32_t>(pc-self.base_):0u;
                        }
                    }
                    if(self.sink_)self.sink_(self.sink_owner_,value,key,std::span(raw_frames).first(value.stack_frames));
                    return;
                }
                if(self.count==self.events.size()){
                    self.overflow=true;
                    // Lost notifications must revoke the write session.
                    EventObservation invalid{};
                    if(self.sink_)self.sink_(self.sink_owner_,invalid,0,{});
                    return;
                }
                auto& value=self.events[self.count++];
                value={};++self.total_observed;
                value.thread=thread;value.subscribed_id=static_cast<std::uint32_t>((*payload)[2]);
                value.phase=self.phase;value.elapsed_ms=GetTickCount64()-self.start_tick_;
                std::array<void*,64> frames{};
                std::array<std::uintptr_t,64> raw_frames{};
                value.stack_frames=CaptureStackBackTrace(1,static_cast<DWORD>(frames.size()),frames.data(),nullptr);
                for(unsigned i=0;i<value.stack_frames;++i){
                    const auto pc=reinterpret_cast<std::uintptr_t>(frames[i]);
                    raw_frames[i]=pc;
                    if(pc>=self.base_&&pc-self.base_<self.image_size_)
                        value.host_stack_rvas[i]=static_cast<std::uint32_t>(pc-self.base_);
                }
                std::uintptr_t singleton=0,again=0;
                csp_515_6a80::SelectionSnapshot second{};
                const bool id_read=read(reinterpret_cast<std::uintptr_t>(event)+8,value.event_id);
                value.snapshot_valid=id_read&&read(self.base_+ht.rva_color_singleton,singleton)&&singleton
                    &&vhsv::read_host_selection_snapshot(singleton,value.snapshot)&&vhsv::read_host_selection_snapshot(singleton,second)
                    &&!std::memcmp(&value.snapshot,&second,sizeof second)
                    &&read(self.base_+ht.rva_color_singleton,again)&&again==singleton
                    &&csp_515_6a80::decode_snapshot(value.snapshot,self.base_).has_value();
                if(self.sink_){
                    std::uint32_t key=0;
                    for(std::size_t i=0;i<self.ids.size();++i)if(self.ids[i]==value.event_id)key=ht.color_event_keys[i];
                    self.sink_(self.sink_owner_,value,key,std::span(raw_frames).first(value.stack_frames));
                }
            });
            if(result==CallbackGate<NativeEventTrial>::Result::Busy)++busy_callbacks_;
        }catch(...){++failed_callbacks_;}
        return 0; // Do not consume/suppress any native notification.
    }
public:
    const char* status="not_armed";
    std::array<std::uint32_t,csp_515_6a80::color_event_keys.size()> ids{};
    // Heap-owned by the SDK context in external capture mode; bounded memory.
    std::array<EventObservation,4096> events{};
    std::size_t count=0;
    std::uint64_t total_observed=0;
    std::uint32_t phase=0;
    bool overflow=false,subscribed=false,disconnected=false;
    NativeEventTrial(Sink sink=nullptr,void* owner=nullptr,bool record_events=true,FastFilter fast_filter=nullptr)
        :sink_(sink),sink_owner_(owner),record_events_(record_events),fast_filter_(fast_filter){}
    NativeEventTrial(const NativeEventTrial&)=delete;
    NativeEventTrial& operator=(const NativeEventTrial&)=delete;
    ~NativeEventTrial(){stop();}
    bool arm(std::uintptr_t base,bool on_ui){
        using namespace csp_515_6a80;
        if(!on_ui||generation_||subscribed){status="requires_fresh_observer_on_foreground_UI_thread";return false;}
        base_=base;image_size_=vhsv::query_pe_section_bounds(base).image_size;thread_=GetCurrentThreadId();
        const auto& ht=vhsv::host_table();
        if(!ht.is_profile_v2){
            struct Signature{std::uint32_t rva;const char* hex;};
            constexpr Signature signatures[]{
                {0x1cee720,"40534883ec50e8a5e2ffff488bd8488d0deb7c8803e8b671cfff8bd0488d4c24"},
                {0x2fc8c80,"48895c241048896c2418565741564883ec50498bf84c8bf2488bd983b9b00000"},
                {0x1cebf80,"48895c24084889742410574883ec2048833db1a3880300418bf8488bf2488bd9"},
                {0x1a200a0,"40534883ec20418bc1488bda488d51604d8bc8448bc0488bcbe872640d00488b"},
                {0x1af6530,"48895c24185556574154415541564157488dac2470ffffff4881ec9001000048"},
                {0x1a20640,"48895c242055565741564157488d6c24e04881ec20010000488b05c9ac7a0348"},
                {0x1a1ed40,"48895c241048894c240855565741544155415641574883ec404d8be84c8bfa4c"},
                {0x1a20ed0,"48894c2408534883ec40488bd9488b49108039007537488b03488b4010488b50"},
                {0x1a190c0,"48895c24084889742410574883ec30488bf1488b7928488b5920483bdf741690"},
                {0x3be8a0,"48895c2410488974241848897c2420554154415541564157488d6c24c94881ec"},
                {0x19e58f0,"40534883ec30488bd948894c2428488d054b0000004883c118488d5424204889"},
            };
            for(const auto& signature:signatures){
                std::array<unsigned char,32> actual{},expected{};
                const auto nibble=[](char x){return x<='9'?x-'0':x-'a'+10;};
                for(unsigned i=0;i<32;++i)expected[i]=static_cast<unsigned char>((nibble(signature.hex[2*i])<<4)|nibble(signature.hex[2*i+1]));
                if(!read(base+signature.rva,actual)||actual!=expected){status="event_code_differs_or_unreadable";return false;}
            }
        }
        const auto identifier=reinterpret_cast<std::uint32_t(*)(void*)>(base+ht.fn_get_atom_id);
        const auto& keys=ht.color_event_keys;
        for(std::size_t i=0;i<keys.size();++i){
            ids[i]=identifier(reinterpret_cast<void*>(base+keys[i]));
            if(!ids[i]){status="event_identifier_unavailable";return false;}
            for(std::size_t j=0;j<i;++j)if(ids[i]==ids[j]){status="event_identifiers_not_distinct";return false;}
        }
        static const EventFunctionTable table{0,callback};
        const auto connect=reinterpret_cast<Connection*(*)(Connection*,const EventSlot*,std::uint32_t)>(base+ht.fn_color_event_connect);
        off_thread_before_=off_thread_callbacks_.load();
        total_before_=total_callbacks_.load();
        busy_before_=busy_callbacks_.load();failed_before_=failed_callbacks_.load();
        start_tick_=GetTickCount64();
        generation_=gate_.attach(*this);
        if(!generation_){status="another_observer_active";return false;}
        try{
            for(std::size_t i=0;i<keys.size();++i){
                EventSlot slot{};
                slot.function_tag=reinterpret_cast<std::uintptr_t>(&table)|1;
                slot.payload={generation_,thread_,ids[i],0};
                auto result=connect(&connections_[i],&slot,ids[i]);
                ++owned_; // Any returned native token must be released, even on mismatch.
                if(result!=&connections_[i]||!connections_[i].body||!connections_[i].control){
                    status="native_subscription_empty_or_mismatched";stop();return false;
                }
            }
        }catch(...){stop();throw;}
        subscribed=true;status="subscribed";return true;
    }
    void stop(){
        // First revoke access and wait for a reader. Native disconnect may itself
        // dispatch; no gate lock is held while calling the host cleanup routine.
        if(generation_){gate_.detach(*this,generation_);generation_=0;}
        if(owned_){
            csp_515_6a80::clear_connections(base_,connections_.data(),owned_);
            owned_=0;disconnected=true;
        }
    }
    std::uint32_t off_thread_callbacks()const{return off_thread_callbacks_.load()-off_thread_before_;}
    std::uint32_t callback_entries()const{return total_callbacks_.load()-total_before_;}
    std::uint32_t busy_callbacks()const{return busy_callbacks_.load()-busy_before_;}
    std::uint32_t failed_callbacks()const{return failed_callbacks_.load()-failed_before_;}
    std::uint32_t owner_thread()const{return thread_;}
    std::uint64_t elapsed_ms()const{return GetTickCount64()-start_tick_;}
};
}
