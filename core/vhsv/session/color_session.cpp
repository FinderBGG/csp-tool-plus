#include "session/color_session.h"
#include <atomic>
namespace vhsv {
namespace {std::atomic<std::uint64_t> next_session{0};}
ColorSession::ColorSession():session_id_(++next_session){}
bool ColorSession::open(Target t,Bgra rgb) {
    auto value=inverse(rgb);if(!value)return false;
    ++generation_;subscription_={t,session_id_,++epoch_};host_revision_=0;
    active_=true;cancelling_=false;pending_.reset();
    original_=actual_=rgb;requested_=*value;return true;
}
void ColorSession::close(){active_=false;cancelling_=false;pending_.reset();++generation_;}
std::optional<Write> ColorSession::edit(VHsv request) {
    if(!active_||cancelling_) return std::nullopt;
    auto rgb=forward(request);if(!rgb)return std::nullopt;
    // The UI adapter provides clamped values via from_ui; normalize other callers too.
    requested_=*from_ui(double(request.h6)*60,double(request.s)*100,double(request.v)*100,request.a);
    Ticket t{subscription_,generation_,++sequence_};pending_=t;return Write{t,*rgb};
}
Notice ColorSession::acknowledge(Ticket t,Bgra rgb,std::uint64_t revision) {
    if(!can_apply(t)||revision<=host_revision_)return Notice::Stale;
    if(!finite(rgb))return Notice::Invalid;
    actual_=rgb;host_revision_=revision;pending_.reset();
    if(cancelling_)close();
    return Notice::Accepted;
}
Notice ColorSession::external(Subscription sub,Bgra rgb,std::uint64_t revision) {
    if(!active_||sub!=subscription_||revision<=host_revision_)return Notice::Stale;
    auto value=inverse(rgb);if(!value)return Notice::Invalid;
    requested_=preserve_neutral_hue(*value,rgb,requested_.h6);
    actual_=rgb;host_revision_=revision;pending_.reset();++generation_;cancelling_=false;return Notice::Accepted;
}
std::optional<Write> ColorSession::cancel() {
    if(!active_)return std::nullopt;
    Ticket t{subscription_,++generation_,++sequence_};pending_=t;cancelling_=true;
    return Write{t,original_};
}
bool ColorSession::commit(){if(!active_||pending_||cancelling_)return false;close();return true;}
}
