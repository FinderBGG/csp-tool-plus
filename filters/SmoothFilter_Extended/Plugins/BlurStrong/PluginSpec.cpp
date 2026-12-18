#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const ExtPluginSpec kSpec = {
        "E7B101A2-5C4F-4E2A-9B02-8D6C3F10A002",
        "SmoothFilter_BlurStrong",
        ExtKind::BlurStrong,
        101, 102, 'b', 's',
        false, false, false, 0,
        nullptr, 0
    };
    return kSpec;
}
}
