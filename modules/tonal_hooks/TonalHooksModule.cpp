#include "TonalHooks.h"

namespace TonalHooks
{
bool RegisterAll() noexcept
{
    const bool okHsv = Hsv::RegisterModule();
    const bool okCb  = ColorBalance::RegisterModule();
    const bool okTc  = ToneCurve::RegisterModule();
    return okHsv && okCb && okTc;
}
} // namespace TonalHooks
