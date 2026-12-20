// S03 Test Fixture DLL — Configurable non-functional CSPPlusCore.dll decoy
// Used by core_resolve_handshake_tests.cpp to verify BrushLabCoreResolve rejects
// same-path, same-export-name decoys with invalid ABI, invalid structSize,
// invalid phase, missing mandatory commit flags (including POST_BATCH_OK),
// ROLLBACK_BROKEN, failing/crashing CSPPlus_GetInitStatusV1, or missing exports.

#define CSPPLUS_CORE_EXPORTS
#include <CspPlusExports.h>
#include <windows.h>
#include <cstring>

namespace {
struct DecoyConfig {
    uint32_t structSize = sizeof(CspPlusInitStatusV1);
    uint32_t abiVersion = CSPPLUS_INIT_STATUS_ABI_V1;
    uint32_t phase = CSPPLUS_INIT_PHASE_IDLE;
    uint32_t flags = 0u;
    uint32_t requiredTotal = 0u;
    uint32_t requiredSucceeded = 0u;
    uint32_t optionalTotal = 0u;
    uint32_t optionalSucceeded = 0u;
    int returnOk = 1;
    int triggerAccessViolation = 0;
};

DecoyConfig gCfg{};
} // namespace

extern "C" {

__declspec(dllexport) void Decoy_ConfigureStatus(
    uint32_t structSize,
    uint32_t abiVersion,
    uint32_t phase,
    uint32_t flags,
    uint32_t requiredTotal,
    uint32_t requiredSucceeded,
    uint32_t optionalTotal,
    uint32_t optionalSucceeded,
    int returnOk,
    int triggerAccessViolation) {
    gCfg.structSize = structSize;
    gCfg.abiVersion = abiVersion;
    gCfg.phase = phase;
    gCfg.flags = flags;
    gCfg.requiredTotal = requiredTotal;
    gCfg.requiredSucceeded = requiredSucceeded;
    gCfg.optionalTotal = optionalTotal;
    gCfg.optionalSucceeded = optionalSucceeded;
    gCfg.returnOk = returnOk;
    gCfg.triggerAccessViolation = triggerAccessViolation;
}

CSPPLUS_EXPORT CspPlusHostProfileV2ViewPtr CSPPlus_GetHostProfileV2(void) {
    return nullptr;
}

CSPPLUS_EXPORT bool CSPPlus_GetBrushBridgeV1(CspModBrushBridgeV1* out) {
    if (!out) return false;
    return false;
}

#ifndef S03_DECOY_OMIT_INIT_STATUS
CSPPLUS_EXPORT bool CSPPlus_GetInitStatusV1(CspPlusInitStatusV1* outStatus) {
    if (gCfg.triggerAccessViolation) {
        volatile int* bad = nullptr;
        *bad = 42;
    }
    if (!outStatus || !gCfg.returnOk) {
        return false;
    }
    std::memset(outStatus, 0, sizeof(*outStatus));
    outStatus->structSize = gCfg.structSize;
    outStatus->abiVersion = gCfg.abiVersion;
    outStatus->phase = gCfg.phase;
    outStatus->flags = gCfg.flags;
    outStatus->requiredTotal = gCfg.requiredTotal;
    outStatus->requiredSucceeded = gCfg.requiredSucceeded;
    outStatus->optionalTotal = gCfg.optionalTotal;
    outStatus->optionalSucceeded = gCfg.optionalSucceeded;
    std::memcpy(outStatus->reason, "decoy_fixture", 14);
    return true;
}
#endif

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) {
    return TRUE;
}
