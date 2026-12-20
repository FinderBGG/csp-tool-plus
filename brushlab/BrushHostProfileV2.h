#pragma once
// Runtime Multi-Version HostProfileV2 Loader & Guard Verifier for CSP_BrushLab.dll.
// - Dynamically queries CSPPlusCore.dll via GetModuleHandleW + GetProcAddress (ZERO static PE import)
//   and enforces HostProfileViewAllowsScope(view, kProfileScopeBrushLab) (S02).
// - Standalone fallback enforces the same S02 trust boundary as Core:
//   * Production: only <installDir>\profiles\<sha>.json verified against index.json (size + fileSha256 + revision),
//     or compiled Builtin 5.1.5 table ONLY when running host SHA-256 == BrushHostProfile::HostSha256.
//   * %LOCALAPPDATA%\CSPPlus\profiles\ (AppDataJson & auto_*.json L2 scan cache) and forceOverride are
//     strictly blocked in production unless explicit dev override is enabled
//     (CSPPLUS_ALLOW_DEV_PROFILE_OVERRIDE=1 or %LOCALAPPDATA%\CSPPlus\ENABLE_DEV_PROFILE_OVERRIDE).
// - Verifies verified==true, optional .text codeSectionHash (3-state: NotConfigured/Verified/Mismatch/ReadFailed),
//   and ALL guards against live process memory before enabling ANY BrushLab hooks.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <HostProfileV2.h>
#include "BrushHostAddressProfile.h"

namespace BrushLabProfileV2 {

using MemReaderFn = std::function<bool(uintptr_t addr, void* out, size_t len)>;

struct BrushGuardEntry {
    CspProfileV2::GuardSpec spec{};
    std::string symbol;
    bool isWrite = false;   // true for "write" (hooked/patched), false for "call" / other
    bool chained = false;   // true for HookAxis/HookQuad (may carry CSPMOD.dll 0xE9 detour)
};

struct IatSlotRuntime {
    uint32_t rva = 0;
    const char* name = nullptr;
};

struct BrushLabRuntimeProfile {
    // Metadata
    CspProfileV2::ProfileSource source = CspProfileV2::ProfileSource::None;
    CspProfileV2::HostFamily hostFamily = CspProfileV2::HostFamily::Unknown;
    uint32_t schemaVersion = 0;
    uint32_t profileRevision = 0;
    uint32_t minPluginAbi = 0;
    uint32_t maxPluginAbi = 0;
    bool forceOverride = false;
    bool verified = false;
    bool isPackedHost = false;
    std::string hostSha256;
    std::array<uint8_t, 32> hostSha256Bytes{};
    std::string hostVersion;
    std::string hostDisplayName;
    std::string profilePathUtf8;
    std::string codeSectionHash;
    CspProfileV2::ProfileTrustState trustState = CspProfileV2::ProfileTrustState::Untrusted;
    CspProfileV2::ProfilePurpose purpose = CspProfileV2::ProfilePurpose::None;
    CspProfileV2::ProfileCodeHashState codeHashState = CspProfileV2::ProfileCodeHashState::NotConfigured;
    uint32_t allowedModuleScopeMask = CspProfileV2::kProfileScopeNone;
    std::string trustNote;

    // PE bounds & constants
    uint32_t imageSize = 0;
    uint32_t timeDateStamp = 0;
    uint32_t textBegin = 0;
    uint32_t textEnd = 0;
    uint32_t textVirtualEnd = 0;
    uint32_t rdataBegin = 0;
    uint32_t rdataEnd = 0;

    // IAT slots (27)
    struct {
        uint32_t DispatchMessageW = 0;
        uint32_t BeginPaint = 0;
        uint32_t EndPaint = 0;
        uint32_t GetPropW = 0;
        uint32_t InvalidateRect = 0;
        uint32_t UpdateWindow = 0;
        uint32_t SetCursor = 0;
        uint32_t GetUpdateRect = 0;
        uint32_t GetUpdateRgn = 0;
        uint32_t DefWindowProcW = 0;
        uint32_t SendMessageTimeoutW = 0;
        uint32_t GetMessageW = 0;
        uint32_t SendNotifyMessageW = 0;
        uint32_t SendMessageW = 0;
        uint32_t PeekMessageW = 0;
        uint32_t CallWindowProcW = 0;
        uint32_t DestroyWindow = 0;
        uint32_t ShowWindow = 0;
        uint32_t MoveWindow = 0;
        uint32_t SetWindowPos = 0;
        uint32_t SetParent = 0;
        uint32_t WaitForSingleObject = 0;
        uint32_t WaitForSingleObjectEx = 0;
        uint32_t Sleep = 0;
        uint32_t MsgWaitForMultipleObjects = 0;
        uint32_t MessageBoxW = 0;
        uint32_t DoDragDrop = 0;
    } iat{};

    // VRAM (21)
    struct {
        uint32_t PinForRead = 0;
        uint32_t PinForWrite = 0;
        uint32_t TileRecordCopyFrom = 0;
        uint32_t TileRecordMoveFrom = 0;
        uint32_t BlockCompress = 0;
        uint32_t BlockEvictRaw = 0;
        uint32_t BlockBgCompress = 0;
        uint32_t TileRecordDtor = 0;
        uint32_t TileRecordCompactOrFree = 0;
        uint32_t TileRecordClear = 0;
        uint32_t TileRecordResetBlock = 0;
        uint32_t BlockSerialize = 0;
        uint32_t StrokeFlushFinish = 0;
        uint32_t RenderDab = 0;
        uint32_t HookAxis = 0;
        uint32_t HookQuad = 0;
        uint32_t BlockUnpin = 0;
        uint32_t ReaderConstruct = 0;
        uint32_t ReaderBegin = 0;
        uint32_t ReaderSeek = 0;
        uint32_t ReaderDestroy = 0;
    } vram{};

    // Tip (16)
    struct {
        uint32_t Draw = 0;
        uint32_t Generate = 0;
        uint32_t Blit = 0;
        uint32_t BlendScanline = 0;
        uint32_t InvalidateView = 0;
        uint32_t Update = 0;
        uint32_t DrawCallerFunc = 0;
        uint32_t BlitCallerReturn = 0;
        uint32_t DrawCallerReturn = 0;
        uint32_t CallOldRect = 0;
        uint32_t ReturnOldRect = 0;
        uint32_t CallNewRect = 0;
        uint32_t ReturnNewRect = 0;
        uint32_t SelfVtable = 0;
        uint32_t DcVtable = 0;
        uint32_t ImageVtable = 0;
    } tip{};

    // Paint (15 + 2-element array)
    struct {
        uint32_t Root = 0;
        uint32_t Content = 0;
        uint32_t Present = 0;
        uint32_t Dispatch = 0;
        uint32_t InvalidateWrapper = 0;
        uint32_t ContentCallerA = 0;
        uint32_t ContentCallerB = 0;
        uint32_t PresentCaller = 0;
        uint32_t InvalidateWrapperReturn = 0;
        uint32_t InvalidateDirtyReturn = 0;
        uint32_t InvalidateFullReturn = 0;
        uint32_t MouseDefaultEventCaller = 0;
        uint32_t WindowVtable = 0;
        uint32_t StrokePreviewVtable = 0;
        uint32_t StrokePreviewCOL = 0;
        std::array<uint32_t, 2> InvalidateCallers{};
    } paint{};

    // Stroke (5)
    struct {
        uint32_t Vtable = 0;
        uint32_t Consume = 0;
        uint32_t Initialize = 0;
        uint32_t ReleaseResources = 0;
        uint32_t Destructor = 0;
    } stroke{};

    // Document (37 used + 7 anchors)
    struct {
        uint32_t SharedCopy = 0;
        uint32_t ReleaseControl = 0;
        uint32_t WeakLock = 0;
        uint32_t PWViewTypeDescriptor = 0;
        uint32_t WeakCanvasHolderTypeDescriptor = 0;
        uint32_t WeakCanvasHolderVtable = 0;
        uint32_t SashVtable = 0;
        uint32_t WorkContainerVtable = 0;
        uint32_t WorkTabBarVtable = 0;
        uint32_t WorkTabVtable = 0;
        uint32_t ScrollViewVtable = 0;
        uint32_t CanvasViewVtable = 0;
        uint32_t CanvasOpenGLVtable = 0;
        uint32_t CanvasVtable = 0;
        uint32_t ProjectVtable = 0;
        uint32_t LayerVtable = 0;
        uint32_t UXAdaptorVtable = 0;
        uint32_t UXRootVtable = 0;
        uint32_t SurfaceVtable = 0;
        uint32_t VaultVtable = 0;
        uint32_t CloseButtonVtable = 0;
        uint32_t ViewInfoHolderVtable = 0;
        uint32_t TabKeyHolderVtable = 0;
        uint32_t LayerManagerVtable = 0;
        uint32_t KeyboardVtable = 0;
        uint32_t ActiveModelVtable = 0;
        uint32_t PropertyTableVtable = 0;
        uint32_t PropertyTableFunc1 = 0;
        uint32_t PropertyTableFunc2 = 0;
        uint32_t ViewSlot288Func = 0;
        uint32_t RootGlobal = 0;
        uint32_t TabKeyGlobal = 0;
        uint32_t InstanceGlobal = 0;
        uint32_t FactoryGlobal = 0;
        uint32_t ViewInfoKeyValue = 0;
        uint32_t RegistryCb0 = 0;
        uint32_t RegistryCb1 = 0;
    } document{};

    // Brush (5)
    struct {
        uint32_t SampleTip = 0;
        uint32_t FillRow = 0;
        uint32_t RenderDab = 0;
        uint32_t AxisCallerReturn = 0;
        uint32_t QuadCallerReturn = 0;
    } brush{};

    // Route (9)
    struct {
        uint32_t PaintPropertyString = 0;
        uint32_t HookWindow = 0;
        uint32_t HookEvent = 0;
        uint32_t HookDab = 0;
        uint32_t HookFilter = 0;
        uint32_t HookQuad = 0;
        uint32_t HookAxis = 0;
        uint32_t HookRow = 0;
        uint32_t HookCursor = 0;
    } route{};

    // Preview (4)
    struct {
        uint32_t PropConfigureReturn = 0;
        uint32_t PropEnqueueReturn = 0;
        uint32_t SubtoolConfigureReturn = 0;
        uint32_t SubtoolEnqueueReturn = 0;
    } preview{};

    // Queue (13 + 8-element array)
    struct {
        uint32_t Enqueue = 0;
        uint32_t Start = 0;
        uint32_t Cancel = 0;
        uint32_t Sync = 0;
        uint32_t Reset = 0;
        uint32_t CallerFunc = 0;
        uint32_t EnqueueReturn = 0;
        uint32_t StartReturn = 0;
        uint32_t CancelReturn = 0;
        uint32_t StartContReturn = 0;
        uint32_t StartAltReturn = 0;
        uint32_t ManagerVtable = 0;
        uint32_t ManagerCOL = 0;
        std::array<uint32_t, 8> EnqueueReturns{};
    } queue{};

    // Cost (10)
    struct {
        uint32_t Controller = 0;
        uint32_t Subtool = 0;
        uint32_t Configure = 0;
        uint32_t Prepare = 0;
        uint32_t Job = 0;
        uint32_t Worker = 0;
        uint32_t Complete = 0;
        uint32_t Alternate = 0;
        uint32_t Notify = 0;
        uint32_t Copy = 0;
    } cost{};

    // Generator (4)
    struct {
        uint32_t Entry = 0;
        uint32_t Helper = 0;
        uint32_t ScaleReturn = 0;
        uint32_t GenerateReturn = 0;
    } generator{};

    // Cancel (7)
    struct {
        uint32_t Process = 0;
        uint32_t HostVtable = 0;
        uint32_t HostCOL = 0;
        uint32_t OperationVtable = 0;
        uint32_t OperationCOL = 0;
        uint32_t ControlVtable = 0;
        uint32_t ControlCOL = 0;
    } cancel{};

    // Tool (6 used)
    struct {
        uint32_t AppHostGlobal = 0;
        uint32_t URApplicationVtable = 0;
        uint32_t ToolManagerVtable = 0;
        uint32_t BrushToolVtable = 0;
        uint32_t BrushTrackingToolVtable = 0;
        uint32_t CopyStampToolVtable = 0;
    } tool{};

    // Stylus (5)
    struct {
        uint32_t TabletPCOnPointer = 0;
        uint32_t TabletPCConvertPenInfo = 0;
        uint32_t WintabOnMessage = 0;
        uint32_t GetTabletManager = 0;
        uint32_t DispatchPenEvent = 0;
    } stylus{};

    // Complete flat map of all parsed RVAs (including anchor symbols) and guards
    std::unordered_map<std::string, uint32_t> allRvas;
    std::vector<BrushGuardEntry> guards;

    uint32_t LookupRva(const char* name) const noexcept {
        if (!name || !*name) return 0;
        const auto it = allRvas.find(name);
        return it != allRvas.end() ? it->second : 0;
    }

    const BrushGuardEntry* FindGuard(const char* symbol, CspProfileV2::GuardKind kind = CspProfileV2::GuardKind::Prologue) const noexcept {
        if (!symbol || !*symbol) return nullptr;
        for (const auto& g : guards) {
            if (g.spec.kind == kind && g.symbol == symbol) return &g;
        }
        return nullptr;
    }

    std::array<IatSlotRuntime, 21> User32IatSlots() const noexcept {
        return {{
            {iat.DispatchMessageW, "DispatchMessageW"},
            {iat.BeginPaint, "BeginPaint"},
            {iat.EndPaint, "EndPaint"},
            {iat.GetPropW, "GetPropW"},
            {iat.InvalidateRect, "InvalidateRect"},
            {iat.UpdateWindow, "UpdateWindow"},
            {iat.SetCursor, "SetCursor"},
            {iat.GetUpdateRect, "GetUpdateRect"},
            {iat.GetUpdateRgn, "GetUpdateRgn"},
            {iat.DefWindowProcW, "DefWindowProcW"},
            {iat.SendMessageTimeoutW, "SendMessageTimeoutW"},
            {iat.GetMessageW, "GetMessageW"},
            {iat.SendNotifyMessageW, "SendNotifyMessageW"},
            {iat.SendMessageW, "SendMessageW"},
            {iat.PeekMessageW, "PeekMessageW"},
            {iat.CallWindowProcW, "CallWindowProcW"},
            {iat.DestroyWindow, "DestroyWindow"},
            {iat.ShowWindow, "ShowWindow"},
            {iat.MoveWindow, "MoveWindow"},
            {iat.SetWindowPos, "SetWindowPos"},
            {iat.SetParent, "SetParent"},
        }};
    }
};

struct CandidateJson {
    CspProfileV2::ProfileSource source = CspProfileV2::ProfileSource::InstallJson;
    bool isFragment = false;
    std::string pathUtf8;
    std::string contentUtf8;
    CspProfileV2::ProfileTrustState trustState = CspProfileV2::ProfileTrustState::Untrusted;
    CspProfileV2::ProfilePurpose purpose = CspProfileV2::ProfilePurpose::None;
    uint32_t allowedModuleScopeMask = CspProfileV2::kProfileScopeNone;
    std::string trustNote;
};

struct ProfileIndexEntry {
    std::string sha256;
    std::string file;
    uint64_t fileSize = 0;
    std::string fileSha256;
    uint32_t profileRevision = 0;
    uint32_t minPluginAbi = 0;
    uint32_t maxPluginAbi = 0;
};

struct ProfileResolutionDecision {
    bool usable = false;
    CspProfileV2::ModuleStatus status = CspProfileV2::ModuleStatus::Uninitialized;
    CspProfileV2::ProfileSource source = CspProfileV2::ProfileSource::None;
    CspProfileV2::ProfileTrustState trustState = CspProfileV2::ProfileTrustState::Untrusted;
    CspProfileV2::ProfilePurpose purpose = CspProfileV2::ProfilePurpose::None;
    CspProfileV2::ProfileCodeHashState codeHashState = CspProfileV2::ProfileCodeHashState::NotConfigured;
    uint32_t allowedModuleScopeMask = CspProfileV2::kProfileScopeNone;
    bool devOverrideEnabled = false;
    bool devOverrideUsed = false;
    std::string profilePathUtf8;
    std::string reason;
    std::vector<std::string> diagnostics;
};

struct JsonParsedNumber {
    enum class Kind : uint8_t { Invalid, Int, UInt, Double };
    Kind kind = Kind::Invalid;
    int64_t i = 0;
    uint64_t u = 0;
    double d = 0.0;
};

// Dynamic CSPPlusCore.dll C ABI bridge (zero static PE import)
const CspProfileV2::HostProfileV2View* QuerySharedView() noexcept;
bool IsStageBlockedBySafeMode(const char* stageName = "channelA.brushLab", uint32_t tier = 3) noexcept;
void NotifyStageEnter(const char* stageName = "channelA.brushLab") noexcept;

// Process-wide singleton access
bool EnsureInitialized(uintptr_t hostBase = 0) noexcept;
bool EnsureHostAllowed() noexcept;
bool IsReady() noexcept;
CspProfileV2::ModuleStatus Status() noexcept;
const BrushLabRuntimeProfile& Active() noexcept;
const char* LastErrorSummary() noexcept;
const ProfileResolutionDecision& LastDecision() noexcept;

// Pure testable parsing / selection / verification helpers
bool ComputeFileSha256Hex(const wchar_t* path, std::string& outHex, std::array<uint8_t, 32>* outBytes = nullptr) noexcept;
bool ParseSha256Hex(const std::string& hex, std::array<uint8_t, 32>& outBytes) noexcept;
bool ParsePatternString(const std::string& pat, uint8_t bytes[32], uint8_t mask[32], uint8_t& len) noexcept;
BrushLabRuntimeProfile MakeBuiltin515Profile();

// X01 / X02 direct production JSON parser verification helpers
bool ParseJsonNumberStrict(const char* rawJson, size_t rawLen, JsonParsedNumber& out) noexcept;
bool ParseJsonStringStrict(const char* rawJson, size_t rawLen, std::string& out) noexcept;
bool ParseJsonStrictForTests(const char* rawJson, size_t rawLen) noexcept;

// S02 profile trust-boundary, index.json & .text codeSectionHash helpers
bool IsDevProfileOverrideEnabled(const std::wstring& appDataBase = {}) noexcept;
bool ParseProfileIndexJson(
    const char* rawJson,
    size_t rawLen,
    std::vector<ProfileIndexEntry>& outEntries,
    std::string* outError = nullptr);
bool VerifyProfileAgainstIndex(
    const BrushLabRuntimeProfile& profile,
    uint64_t actualFileSize,
    const std::string& actualFileSha256,
    const std::vector<ProfileIndexEntry>& indexEntries,
    std::string* outReason = nullptr) noexcept;
CspProfileV2::ProfileCodeHashState EvaluateCodeSectionHashState(
    const std::string& expectedHash,
    const std::function<bool(std::string&)>& computeRuntimeHashFn,
    std::string* outActualHash = nullptr) noexcept;
bool ComputeRuntimeTextSectionSha256(
    uintptr_t hostBase,
    const MemReaderFn& reader,
    std::string& outHex) noexcept;
bool EvaluateSharedViewCandidate(
    const CspProfileV2::HostProfileV2View* sharedView,
    const std::string& runningSha,
    BrushLabRuntimeProfile& outProfile,
    ProfileResolutionDecision& outDecision,
    bool& outFatalCodeHashFailure);
bool ResolveStandaloneProfile(
    const std::wstring& installProfilesDir,
    const std::wstring& appDataBaseDir,
    const std::string& runningSha,
    bool allowDevOverride,
    const std::function<bool(std::string&)>& computeRuntimeCodeHashFn,
    BrushLabRuntimeProfile& outProfile,
    ProfileResolutionDecision& outDecision);

bool ParseBrushLabJson(
    const char* rawJson,
    size_t rawLen,
    const std::string& expectedHostSha256,
    CspProfileV2::ProfileSource source,
    const std::string& pathUtf8,
    BrushLabRuntimeProfile& outProfile,
    std::string* outError = nullptr);

bool SelectBestCandidate(
    const std::vector<CandidateJson>& candidates,
    const std::string& expectedHostSha256,
    BrushLabRuntimeProfile& outProfile,
    std::string* outError = nullptr,
    bool allowDevOverride = false);

bool VerifyGuard(
    uintptr_t hostBase,
    const BrushGuardEntry& guard,
    const MemReaderFn& reader) noexcept;

bool VerifyAllGuards(
    uintptr_t hostBase,
    const BrushLabRuntimeProfile& profile,
    const MemReaderFn& reader,
    std::string* outFailedSymbol = nullptr) noexcept;

bool VerifyStructuralInvariants(
    uintptr_t hostBase,
    const BrushLabRuntimeProfile& profile,
    const MemReaderFn& reader,
    uintptr_t pointerBase = 0,
    std::string* outError = nullptr) noexcept;

bool LoadAndVerifyFromJson(
    const char* rawJson,
    size_t rawLen,
    const std::string& expectedHostSha256,
    uintptr_t hostBase,
    const MemReaderFn& reader,
    BrushLabRuntimeProfile& outProfile,
    CspProfileV2::ModuleStatus& outStatus,
    uintptr_t pointerBase = 0,
    std::string* outError = nullptr);

// Subsystem-scoped live verification helpers (safe to call AFTER other subsystems have installed hooks)
bool LiveReadMemory(uintptr_t addr, void* out, size_t len) noexcept;
bool VerifyRuntimeGuards(uintptr_t hostBase) noexcept;
bool VerifyTipGuards(uintptr_t hostBase) noexcept;
bool VerifyStrokeGuards(uintptr_t hostBase) noexcept;
bool VerifyStylusGuards(uintptr_t hostBase) noexcept;
bool VerifyVramGuards(uintptr_t hostBase) noexcept;
bool VerifyVramDab2DGuards(uintptr_t hostBase) noexcept;
bool VerifyDocumentGuards(uintptr_t hostBase) noexcept;
bool VerifyCancelGuards(uintptr_t hostBase) noexcept;

} // namespace BrushLabProfileV2
