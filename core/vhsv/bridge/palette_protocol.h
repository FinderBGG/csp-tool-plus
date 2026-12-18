#pragma once
#include <array>
#include <cmath>
#include <cstdint>
namespace vhsv::palette {
constexpr std::uint32_t magic=0x31534856,version=1;
enum Status:std::uint32_t {ok=0,invalid=1,disabled=2,stale=3,busy=4,failed=5};
struct Request {
    std::uint32_t tag=magic,abi=version,operation=1,sequence=0,epoch=0,target=0;
    float h=0,s=0,v=0;std::uint32_t reserved=0;
};
struct Response {
    std::uint32_t tag=magic,abi=version,status=disabled,sequence=0,epoch=0,target=0xffffffffu,mode=0,revision=0;
    float h=0,s=0,v=0;std::array<std::uint32_t,3> rgb{};
    std::uint32_t pid=0,reserved=0;
};
static_assert(sizeof(Request)==40&&sizeof(Response)==64);
inline bool valid(const Request& r)noexcept{
    if(r.tag!=magic||r.abi!=version||r.reserved||r.operation<1||r.operation>4)return false;
    if(r.operation==1)return true;
    // Optional color-pair read / target-select operations; original frames stay unchanged.
    if(r.operation==3)return r.target<2;
    if(r.operation==4)return r.epoch&&r.target<2;
    return r.epoch&&r.target<2&&std::isfinite(r.h)&&std::isfinite(r.s)&&std::isfinite(r.v)
        &&r.h>=0&&r.h<=1&&r.s>=0&&r.s<=1&&r.v>=0&&r.v<=1;
}
}
