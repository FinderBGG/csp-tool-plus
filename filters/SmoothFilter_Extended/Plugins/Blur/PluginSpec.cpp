#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const ExtPluginSpec kSpec = {
        "E7B101A1-5C4F-4E2A-9B01-8D6C3F10A001",
        "SmoothFilter_Blur",
        ExtKind::Blur,
        101, 102, 'b', 'b',
        false, false, false, 0,
        nullptr, 0
    };
    return kSpec;
}
}
