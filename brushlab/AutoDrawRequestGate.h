#pragma once
#include "AutoDrawRequestProtocol.h"
#include <limits>

// Owner-thread single slot, independent of the existing drawing Gate.
// Reset invalidates this panel's slot but never rewinds the replay watermark.
namespace BrushAutoDrawRequest {
class Gate {
    uint64_t panelEpoch_{},nonce_{},lastNonce_{},started_{},deadline_{};
    State state_{State::Unavailable};
public:
    void ResetForPanel(uint64_t panelEpoch) noexcept {
        if(panelEpoch&&panelEpoch==panelEpoch_)return;
        panelEpoch_=panelEpoch;nonce_=lastNonce_=started_=deadline_=0;state_=State::Unavailable;
    }
    uint64_t Nonce() const noexcept {return nonce_;}
    uint64_t Started() const noexcept {return started_;}
    uint64_t Deadline() const noexcept {return deadline_;}
    void Poll(uint64_t now) noexcept {
        if(deadline_&&now>=deadline_&&(state_==State::PendingUi||state_==State::PendingAssistant||
           state_==State::AckedUi||state_==State::AckedAssistant))state_=State::Expired;
    }
    State Current() const noexcept {return state_;}
    bool Register(uint64_t nonce) noexcept {
        if(nonce_==nonce&&nonce)return true; // Same live binding: no reset.
        if(nonce_||!nonce||nonce<=lastNonce_||nonce>static_cast<uint64_t>(INT64_MAX))return false;
        lastNonce_=nonce_=nonce;state_=State::Listening;return true;
    }
    bool Request(Actor actor,uint64_t now) noexcept {
        Poll(now);
        if(actor!=Actor::UiButton&&actor!=Actor::AssistantApi)return false;
        const auto pending=actor==Actor::UiButton?State::PendingUi:State::PendingAssistant;
        const auto acked=actor==Actor::UiButton?State::AckedUi:State::AckedAssistant;
        if(state_==pending||state_==acked)return true; // Duplicate, never new work.
        if(state_!=State::Listening||!now||now>std::numeric_limits<uint64_t>::max()-120000)return false;
        started_=now;deadline_=now+120000;state_=pending;return true;
    }
    bool Ack(uint64_t nonce,uint64_t now) noexcept {
        Poll(now);
        if(!nonce||nonce!=nonce_)return false;
        if(state_==State::PendingUi)state_=State::AckedUi;
        else if(state_==State::PendingAssistant)state_=State::AckedAssistant;
        else if(state_!=State::AckedUi&&state_!=State::AckedAssistant)return false;
        return true;
    }
    void Cancel() noexcept {if(nonce_)state_=State::Cancelled;}
    void Reset() noexcept {nonce_=started_=deadline_=0;state_=State::Unavailable;}
};
}
