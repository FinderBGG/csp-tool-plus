#pragma once
#include <cstdint>

namespace BrushAutoDraw {
constexpr uintptr_t CopyTag=0x42524155544f4431ull; // BRAUTOD1
constexpr uint32_t ProtocolVersion=1;
constexpr wchar_t HelperClass[]=L"CSP.BrushLab.AutoDraw.Helper.1";
enum class Command : uint32_t { Ready=1, Query=2, Claim=3, Complete=4, Cancel=5, PanelEpoch=6, RootEpoch=7, Deadline=8 };
enum Reply : uint32_t { Rejected=0x100, Accepted=0x101 };
// Fixed-width payload. wParam supplies the live helper HWND, not an address.
// HWNDs/FILETIMEs remain full-width integers, including in Python JSON records.
struct Packet {
    uint32_t bytes{sizeof(Packet)},version{ProtocolVersion};
    Command command{Command::Query};uint32_t reserved{};
    uint64_t nonce{},hostCreation{},helperCreation{},root{},canvas{},rootEpoch{},panelEpoch{};
};
static_assert(sizeof(Packet)==72,"AutoDraw packet ABI");
}
