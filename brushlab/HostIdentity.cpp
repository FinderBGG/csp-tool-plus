#include "HostIdentity.h"
#include "BrushHostProfileV2.h"

namespace BrushLabHost {
bool Allowed() noexcept {
    return BrushLabProfileV2::EnsureHostAllowed();
}
}
