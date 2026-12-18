#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const ExtPluginSpec kSpec = {
        "E7B101A4-5C4F-4E2A-9B04-8D6C3F10A004",
        "SmoothFilter_Sharpen",
        ExtKind::Sharpen,
        101, 102, 's', 's',
        false, false, false, 0,
        nullptr, 0
    };
    return kSpec;
}
}
