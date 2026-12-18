#pragma once
#include <cstddef>
#include <cstdint>
// Minimal Windows x64 ABI declarations transcribed from the supplied CELSYS
// Triglav headers. No CSP Tool PLUS loader or UI implementation is reused.
namespace vhsv::sdk {
using Int=std::int32_t;
using Object=void*;
inline constexpr Int module_init=0x0101,module_end=0x0102,filter_init=0x0201,filter_run=0x0202,filter_end=0x0203;
inline constexpr Int success=0,failed=-1,filter_kind=0x4380,rgb_layer=0x0102,process_abort=0x0104;
inline constexpr char module_id[]="ada96f53-9f57-473f-a283-173e5424d26b";
#pragma pack(push,1)
struct Rgb8 {std::uint8_t r,g,b;};
struct Strings {
    Int (*create_ascii)(Object*,const char*,Int);
    void* unused[4];
    Int (*release)(Object);
    void* remaining[4];
};
struct ModuleInit {
    Int (*version)(Int*,Object);
    Int (*id)(Object,Object);
    Int (*kind)(Object,Int);
};
struct FilterInit {
    Int (*category)(Object,Object,char);
    Int (*name)(Object,Object,char);
    Int (*preview)(Object,std::uint8_t);
    Int (*blank)(Object,std::uint8_t);
    Int (*targets)(Object,const Int*,Int);
    void* property;
    void* property_callback;
};
using GetColor=Int (*)(Rgb8*,std::uint8_t*,Object);
struct FilterRun {
    void* unused[13];
    GetColor main_color,sub_color,draw_color;
    Int (*process)(Int*,Object,Int);
    void* progress[2];
};
struct Server {
    void* records[256];
    void* services[256];
    Object host;
};
#pragma pack(pop)
static_assert(sizeof(void*)==8&&sizeof(Server)==4104);
static_assert(offsetof(Server,services)==2048&&offsetof(Server,host)==4096);
static_assert(offsetof(FilterRun,main_color)==104&&offsetof(FilterRun,process)==128);
static_assert(offsetof(Strings,release)==40);
bool register_module(Server&);
bool register_filter(Server&);
}
