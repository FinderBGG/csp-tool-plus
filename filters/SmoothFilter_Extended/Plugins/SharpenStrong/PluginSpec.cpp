#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const ExtPluginSpec kSpec = {
        "E7B101A5-5C4F-4E2A-9B05-8D6C3F10A005",
        "SmoothFilter_SharpenStrong",
        ExtKind::SharpenStrong,
        101, 102, 's', 'm',
        false, false, false, 0,
        nullptr, 0
    };
    return kSpec;
}
}
