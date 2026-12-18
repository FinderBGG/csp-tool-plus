#pragma once
// R96 research helper. No host access, hooks, calls, allocations or native lifetime.
// Exact CSP 5.1.5 profile established from static raw initialization + observed R67 wrapper packets.
// Callers must separately validate source identity, owner thread, HWND/client transform,
// geometry, tool generation, capture, complete journal and original callback lifetime.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace Csp515MouseRaw {
constexpr std::size_t Size = 0x88;
using Packet = std::array<std::uint8_t, Size>;
template<class T> inline T Read(const Packet& p, std::size_t off) noexcept {
    T value{}; std::memcpy(&value, p.data()+off, sizeof value); return value;
}
template<class T> inline void Write(Packet& p, std::size_t off, T value) noexcept {
    std::memcpy(p.data()+off, &value, sizeof value);
}
enum class Kind : std::uint32_t { Move=1, Down=4, Up=6 };
enum class Reject : std::uint32_t {
    None, Type, Buttons, CoordinateRange, CoordinatePair, Modifiers, Source,
    AxisOrWheel, Defaults, Pressure, TimeWidth, ExtraInfo
};
inline Reject ValidateOrdinaryUnmodified(const Packet& p) noexcept {
    const auto type=Read<std::uint32_t>(p,0), buttons=Read<std::uint32_t>(p,0xc);
    if(type!=1 && type!=4 && type!=6) return Reject::Type;
    if((type==4 && buttons!=1)||(type==6 && buttons!=0)||(type==1 && buttons>1)) return Reject::Buttons;
    const auto x=Read<std::int32_t>(p,4), y=Read<std::int32_t>(p,8);
    if(x < -32768 || x > 32767 || y < -32768 || y > 32767) return Reject::CoordinateRange;
    if(Read<double>(p,0x68)!=static_cast<double>(x) || Read<double>(p,0x70)!=static_cast<double>(y)) return Reject::CoordinatePair;
    if(Read<std::uint32_t>(p,0x38)!=0) return Reject::Modifiers;
    if(Read<std::uint32_t>(p,0x5c)!=1) return Reject::Source;
    for(auto off:{0x10u,0x14u,0x18u,0x1cu}) if(Read<std::uint32_t>(p,off)!=0) return Reject::AxisOrWheel;
    for(auto off:{0x20u,0x28u,0x30u}) if(Read<double>(p,off)!=0.0) return Reject::AxisOrWheel;
    if(Read<std::uint32_t>(p,0x3c)!=15 || Read<std::uint32_t>(p,0x54)!=90) return Reject::Defaults;
    for(auto off:{0x50u,0x58u,0x60u,0x80u}) if(Read<std::uint32_t>(p,off)!=0) return Reject::Defaults;
    if(Read<double>(p,0x40)!=1.0 || Read<double>(p,0x78)!=1.0) return Reject::Pressure;
    if(Read<std::uint64_t>(p,0x48)>std::numeric_limits<std::uint32_t>::max()) return Reject::TimeWidth;
    // Restrict initial experiment to actual observed option state. Nonzero may be
    // legitimate native extraInfo; forward untouched rather than classifying it here.
    if(Read<std::uint32_t>(p,0x84)!=0) return Reject::ExtraInfo;
    // +64..+67 is uninitialized native padding; explicitly do not inspect it.
    return Reject::None;
}
inline bool IsHeldMove(const Packet& p) noexcept {
    return ValidateOrdinaryUnmodified(p)==Reject::None &&
        Read<std::uint32_t>(p,0)==1 && Read<std::uint32_t>(p,0xc)==1;
}
// Clone a real admitted native MOVE and change only its two coordinate pairs.
// Native pressure, native timestamp, every flag and padding remain untouched.
// Source event time/QPC/sequence must be recorded separately by the queue; this
// helper deliberately makes no source→native clock claim or timestamp conversion.
inline bool CloneHeldMoveAt(const Packet& observedNativeMove, std::int32_t x,
                            std::int32_t y, Packet& out) noexcept {
    if(!IsHeldMove(observedNativeMove) || x < -32768 || x > 32767 || y < -32768 || y > 32767) return false;
    Packet candidate=observedNativeMove;
    Write(candidate,4,x); Write(candidate,8,y);
    Write(candidate,0x68,static_cast<double>(x)); Write(candidate,0x70,static_cast<double>(y));
    if(!IsHeldMove(candidate)) return false;
    out=candidate; return true;
}
}

namespace Csp515MouseRaw {
// Source timing is translated by the real DOWN's native timestamp. This preserves
// source-relative intervals; the translation includes the DOWN dispatch delay.
// It is not a claim that the source and QPC epoch were measured to be identical.
struct SourceClock {
    std::uint32_t sourceDown=0, nativeDown=0, maxElapsed=0, lastElapsed=0;
    bool bound=false;
};
inline bool BindSourceClock(const Packet& nativeDown, std::uint32_t sourceDownTick,
                            std::uint32_t maxStrokeMs, SourceClock& out) noexcept {
    if(ValidateOrdinaryUnmodified(nativeDown)!=Reject::None ||
       Read<std::uint32_t>(nativeDown,0)!=4 || maxStrokeMs==0 || maxStrokeMs>60000) return false;
    const auto native=Read<std::uint64_t>(nativeDown,0x48);
    // Original native clock wraps at DWORD. Reject transfer at DOWN when the
    // bounded experiment could cross that wrap, before taking responsibility
    // for any queued point. The LL clock itself may wrap within the stroke.
    if(native+maxStrokeMs>std::numeric_limits<std::uint32_t>::max()) return false;
    out={sourceDownTick,static_cast<std::uint32_t>(native),maxStrokeMs,0,true};return true;
}
inline bool CloneEventAtSourceTime(const Packet& nativeTemplate, std::uint32_t sourceTick,
                                   const SourceClock& clock, Packet& out,
                                   SourceClock& nextClock) noexcept {
    if(!clock.bound || ValidateOrdinaryUnmodified(nativeTemplate)!=Reject::None) return false;
    const std::uint32_t elapsed=sourceTick-clock.sourceDown; // defined modulo 2^32
    if(elapsed>clock.maxElapsed || elapsed<clock.lastElapsed) return false;
    const std::uint64_t stamp=static_cast<std::uint64_t>(clock.nativeDown)+elapsed;
    if(stamp>std::numeric_limits<std::uint32_t>::max()) return false;
    Packet candidate=nativeTemplate;Write(candidate,0x48,stamp);
    SourceClock next=clock;next.lastElapsed=elapsed;
    out=candidate;nextClock=next;return true;
}
inline bool CloneHeldMoveAtSourceTime(const Packet& observedNativeMove,
                                      std::int32_t x, std::int32_t y,
                                      std::uint32_t sourceTick, const SourceClock& clock,
                                      Packet& out, SourceClock& nextClock) noexcept {
    Packet candidate{};
    if(!CloneHeldMoveAt(observedNativeMove,x,y,candidate))return false;
    return CloneEventAtSourceTime(candidate,sourceTick,clock,out,nextClock);
}
}
