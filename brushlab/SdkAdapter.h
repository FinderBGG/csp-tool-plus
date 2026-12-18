#pragma once
#include "TriglavAbi.h"

namespace BrushLabSdk {
inline constexpr char ModuleId[]="95cdfbff-055a-4b7b-9854-8426fa34323c";
bool HasValidModuleInitializeServer(const TriglavPlugInServer&) noexcept;
bool RegisterModule(TriglavPlugInServer&) noexcept;
bool RegisterFilter(TriglavPlugInServer&) noexcept;
bool AbortPixelTransaction(TriglavPlugInServer&) noexcept;
}
