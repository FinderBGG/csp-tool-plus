#pragma once
/*
 * TransformHostProfile.h — Clean Profile v2 Host Address Binding for Channel A Transform
 */
#include "ChannelAProfileRuntime.h"
#include <cstdint>

namespace TransformHost {
inline bool Supported() noexcept {
    return ChannelAClean::ProfileCache::Instance().HasVerifiedCore() &&
           (ChannelAClean::IsCsp() || ChannelAClean::IsUdm());
}

inline uintptr_t Rva(uintptr_t source) noexcept {
    return static_cast<uintptr_t>(
        ChannelAClean::ResolveCanonicalRva(static_cast<uint32_t>(source)));
}
} // namespace TransformHost
