#pragma once
#include <cstdint>
#include <limits>

// A single panel instance, driven only by its original UI thread. Ready is a
// prepared helper, never a drawing permit. Only the manual checkbox calls On.
namespace BrushAutoDraw {
enum class Phase : uint32_t { Detached=0, Ready=1, Requested=2, Running=3, Finished=4, Cancelled=5, Expired=6 };
constexpr uint64_t ReadyTicks=120000, RunTicks=45000; // GetTickCount64 milliseconds.
class Gate {
    Phase phase_{Phase::Detached};
    uint64_t panelEpoch_{},nonce_{},lastNonce_{},deadline_{};
public:
    void ResetForPanel(uint64_t panelEpoch) noexcept {
        if (panelEpoch && panelEpoch==panelEpoch_) return;
        panelEpoch_=panelEpoch;phase_=Phase::Detached;nonce_=lastNonce_=deadline_=0;
    }
    Phase State() const noexcept {return phase_;}
    uint64_t Nonce() const noexcept {return nonce_;}
    uint64_t Deadline() const noexcept {return deadline_;}
    bool Checked() const noexcept {return phase_==Phase::Requested || phase_==Phase::Running;}
    bool Ready(uint64_t nonce,uint64_t now) noexcept {
        if (!nonce || nonce<=lastNonce_ || Checked() || phase_==Phase::Ready ||
            now>std::numeric_limits<uint64_t>::max()-ReadyTicks) return false;
        lastNonce_=nonce_=nonce;deadline_=now+ReadyTicks;phase_=Phase::Ready;return true;
    }
    void Poll(uint64_t now,bool bindingAlive) noexcept {
        if (phase_!=Phase::Ready && !Checked()) return;
        if (!bindingAlive) {phase_=Phase::Cancelled;return;}
        if (now>=deadline_) phase_=Phase::Expired;
    }
    bool On(uint64_t now,bool bindingAlive) noexcept {
        Poll(now,bindingAlive);
        if (phase_!=Phase::Ready || now>std::numeric_limits<uint64_t>::max()-RunTicks) return false;
        deadline_=now+RunTicks;phase_=Phase::Requested;return true;
    }
    void Cancel() noexcept {
        if (phase_==Phase::Ready || Checked()) phase_=Phase::Cancelled;
    }
    bool Claim(uint64_t nonce,uint64_t now,bool bindingAlive) noexcept {
        Poll(now,bindingAlive);
        if (!nonce || nonce!=nonce_ || phase_!=Phase::Requested) return false;
        phase_=Phase::Running;return true;
    }
    bool Complete(uint64_t nonce,uint64_t now,bool bindingAlive) noexcept {
        Poll(now,bindingAlive);
        if (!nonce || nonce!=nonce_ || phase_!=Phase::Running) return false;
        phase_=Phase::Finished;return true;
    }
};
}
