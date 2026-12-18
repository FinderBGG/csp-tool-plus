#pragma once
#include "color/vhsv.h"
#include <cstdint>
#include <optional>

namespace vhsv {
// Host adapter must supply identity+lifetime and verified event provenance.
// This class never reads/writes native memory or infers echo from RGB equality.
struct Target {std::uint64_t identity, lifetime; bool operator==(const Target&) const=default;};
struct Subscription {Target target;std::uint64_t session,epoch;bool operator==(const Subscription&) const=default;};
struct Ticket {Subscription subscription;std::uint64_t generation,sequence;bool operator==(const Ticket&) const=default;};
struct Write {Ticket ticket;Bgra rgb;};
enum class Notice {Accepted,Stale,Invalid};
class ColorSession {
public:
    ColorSession();
    ColorSession(const ColorSession&)=delete;
    ColorSession& operator=(const ColorSession&)=delete;
    bool open(Target target,Bgra actual);
    void close();
    std::optional<Write> edit(VHsv requested);
    // actual must already be normalized by a verified host precision adapter.
    // revision is assigned at the host UI-thread observation, NOT at delivery.
    Notice acknowledge(Ticket ticket,Bgra actual,std::uint64_t revision);
    Notice external(Subscription subscription,Bgra actual,std::uint64_t revision);
    std::optional<Write> cancel();
    bool commit(); // Cannot commit while the final native write is unconfirmed.
    bool active() const {return active_;}
    VHsv requested() const {return requested_;}
    Bgra actual() const {return actual_;}
    std::optional<Ticket> pending() const {return pending_;}
    Subscription subscription() const {return subscription_;}
    // Recheck on the native UI thread immediately before applying a queued write.
    bool can_apply(Ticket t) const {return active_&&pending_&&t==*pending_;}
private:
    bool active_=false,cancelling_=false;
    const std::uint64_t session_id_;
    Subscription subscription_{};
    std::uint64_t epoch_=0,host_revision_=0;
    std::uint64_t generation_=0,sequence_=0;
    VHsv requested_{};
    Bgra original_{},actual_{};
    std::optional<Ticket> pending_;
};
}
