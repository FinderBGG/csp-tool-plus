#pragma once
#include "TriglavAbi.h"
#include "ExtParams.h"

extern "C" __declspec(dllexport) void TRIGLAV_PLUGIN_API TriglavPluginCall(
    TriglavPlugInInt* result,
    TriglavPlugInPtr* data,
    const TriglavPlugInInt selector,
    TriglavPlugInServer* pluginServer,
    TriglavPlugInPtr reserved);
