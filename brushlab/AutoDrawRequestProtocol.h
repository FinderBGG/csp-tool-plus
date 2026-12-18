#pragma once
#include <cstdint>
#include "AutoDrawProtocol.h"

// Additive commands using the unchanged 72-byte AutoDraw Packet. These never
// grant Ready, On or Claim. nonce identifies one registration and one request.
namespace BrushAutoDrawRequest {
enum class Command : uint32_t {
    Register=9, Query=10, Ack=11, Cancel=12, RequestAssistant=13,
    StartTick=14, Deadline=15
};
enum class State : uint32_t {
    Unavailable=0, Listening=1, PendingUi=2, PendingAssistant=3,
    AckedUi=4, AckedAssistant=5, Cancelled=6, Expired=7
};
enum class Actor : uint32_t { UiButton=1, AssistantApi=2 };
constexpr wchar_t ChangedMessage[]=L"CSP.BrushLab.AutoDraw.StartRequest.1";
inline bool IsCommand(BrushAutoDraw::Command c) noexcept {
    const auto v=static_cast<uint32_t>(c);
    return v>=static_cast<uint32_t>(Command::Register)&&v<=static_cast<uint32_t>(Command::Deadline);
}
}
