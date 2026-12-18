#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const ExtPluginSpec kSpec = {
        "E7B101A3-5C4F-4E2A-9B03-8D6C3F10A003",
        "SmoothFilter_Smoothing",
        ExtKind::Smoothing,
        101, 102, 'b', 'm',
        false, false, false, 0,
        nullptr, 0
    };
    return kSpec;
}
}
