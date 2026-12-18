#include "ApplyEffectsBatch.h"
#include "BatchProgressWindow.h"
#include "EffectsHistory.h"
#include "LayerTreeTraverser.h"
#include "ChannelAProfileRuntime.h"

#include <atomic>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

namespace CspPlusEffectsBatch {
namespace {

using CspPlusEffects::BatchPlan;
using CspPlusEffects::BatchProgressWindow;
using CspPlusEffects::EffectsHistory;
using CspPlusEffects::EffectsLocation;
using CspPlusEffects::LayerRef;
namespace LayerOps = CspPlusEffects::LayerOps;

std::atomic<bool> gAvailable{false};
std::atomic<bool> gEnabled{false};
std::atomic<bool> gDetailedHistory{false};

void RequireStep(bool ok, const char* expr, int line) {
    if (!ok) {
        throw std::runtime_error(std::string("AE-") + std::to_string(line) + ": " + expr);
    }
}
#define CSPPLUS_REQUIRE_STEP(expr) RequireStep((expr), #expr, __LINE__)

void EmitCheckpoint(EffectsHistory& history, bool detailed, const std::wstring& desc) {
    if (detailed) {
        CSPPLUS_REQUIRE_STEP(history.Checkpoint(desc));
    }
}

void SelectAndVerify(EffectsHistory& history, bool detailed,
                     const LayerRef& target, const std::wstring& label) {
    CSPPLUS_REQUIRE_STEP(LayerOps::SelectOnly(target, true));
    const LayerRef actual = LayerOps::ActiveLayer();
    if (actual.ptr != target.ptr) {
        CspPlus::CspPlusHost::Logf("EffectsBatch",
            "Selection verification mismatch: expected=%p actual=%p",
            reinterpret_cast<void*>(target.ptr), reinterpret_cast<void*>(actual.ptr));
    }
    CSPPLUS_REQUIRE_STEP(LayerOps::IsValidHandle(target) && actual.ptr == target.ptr);
    EmitCheckpoint(history, detailed, label);
}

void ApplyEffectsToSingleTarget(EffectsHistory& history, bool detailed,
                                const BatchPlan& plan, size_t targetIdx) {
    const auto& relPath = plan.targetPaths[targetIdx];
    const LayerRef expectedOriginal = plan.targetLayers[targetIdx];
    const LayerRef effectsFolder = plan.location.effectsFolder;
    const LayerRef effectsParent = plan.location.parentFolder;
    const int effectsIndex = plan.location.effectsIndex;

    std::vector<LayerRef> folderChain;
    folderChain.push_back(effectsParent);
    for (size_t i = 0; i + 1 < relPath.size(); ++i) {
        folderChain.push_back(LayerOps::ChildTopDown(folderChain.back(), relPath[i]));
    }
    const LayerRef parent = folderChain.back();
    const int leafIndex = relPath.back();
    const LayerRef original = LayerOps::ChildTopDown(parent, leafIndex);
    CSPPLUS_REQUIRE_STEP(original.SameAs(expectedOriginal));

    std::vector<int> absoluteParentPath = plan.location.parentPath;
    absoluteParentPath.insert(absoluteParentPath.end(), relPath.begin(), relPath.end() - 1);

    const std::wstring prefix = std::wstring(LayerOps::Name(original)) + L" | ";
    auto checkpoint = [&](const std::wstring& step) {
        EmitCheckpoint(history, detailed, prefix + step);
    };

    // 1. Expand target's ancestor folders and snapshot sibling count.
    for (size_t i = 1; i < folderChain.size(); ++i) {
        CSPPLUS_REQUIRE_STEP(LayerOps::SetFolderExpanded(folderChain[i], true));
    }
    const int beforeCount = LayerOps::ChildCount(parent);
    checkpoint(L"expand target ancestor folders");

    // 2. Duplicate target layer; keep original untouched as carrier underneath.
    const LayerRef carrier = original;
    SelectAndVerify(history, detailed, carrier, prefix + L"select carrier");
    CSPPLUS_REQUIRE_STEP(LayerOps::DuplicateSelection());
    checkpoint(L"duplicate target layer");

    LayerRef workCopy = LayerOps::ChildTopDown(parent, leafIndex);
    CSPPLUS_REQUIRE_STEP(LayerOps::IsValidHandle(workCopy) &&
                         workCopy.ptr != carrier.ptr &&
                         LayerOps::ChildTopDown(parent, leafIndex + 1).ptr == carrier.ptr);
    CSPPLUS_REQUIRE_STEP(LayerOps::SetVisible(workCopy, true));
    CSPPLUS_REQUIRE_STEP(LayerOps::SetOpacity(workCopy, 256u));
    CSPPLUS_REQUIRE_STEP(LayerOps::SetMaskVisible(workCopy, false));
    CSPPLUS_REQUIRE_STEP(LayerOps::SetClipped(workCopy, false));
    checkpoint(L"normalize work copy attributes");

    // 3. Duplicate the EFFECTS folder and move it directly above workCopy.
    SelectAndVerify(history, detailed, effectsFolder, prefix + L"select source effects folder");
    CSPPLUS_REQUIRE_STEP(LayerOps::DuplicateSelection());
    checkpoint(L"duplicate effects folder");

    const LayerRef effectsCopy = LayerOps::ChildTopDown(effectsParent, effectsIndex);
    CSPPLUS_REQUIRE_STEP(effectsCopy.ptr != effectsFolder.ptr && LayerOps::IsFolder(effectsCopy));
    CSPPLUS_REQUIRE_STEP(LayerOps::SetVisible(effectsCopy, true));
    CSPPLUS_REQUIRE_STEP(LayerOps::SetFolderExpanded(effectsCopy, false));
    checkpoint(L"enable and collapse effects folder copy");

    SelectAndVerify(history, detailed, effectsCopy, prefix + L"select effects folder copy");
    int downSteps = -1 - effectsIndex;
    for (const int idx : relPath) downSteps += idx + 1;
    for (int step = 0; step < downSteps; ++step) {
        CSPPLUS_REQUIRE_STEP(LayerOps::DocumentRoot().ptr == plan.documentRoot.ptr);
        CSPPLUS_REQUIRE_STEP(history.Active());
        CSPPLUS_REQUIRE_STEP(LayerOps::MoveSelectionDown());
        checkpoint(L"move effects folder copy down");
    }

    // 4. Expand effects copy, clip every child effect layer, and lift workCopy inside.
    CSPPLUS_REQUIRE_STEP(LayerOps::SetFolderExpanded(effectsCopy, true));
    const int effectChildCount = LayerOps::ChildCount(effectsCopy);
    CSPPLUS_REQUIRE_STEP(effectChildCount > 0);
    for (int i = 0; i < effectChildCount; ++i) {
        CSPPLUS_REQUIRE_STEP(LayerOps::SetClipped(LayerOps::ChildTopDown(effectsCopy, i), true));
    }
    checkpoint(L"clip effect children");

    SelectAndVerify(history, detailed, workCopy, prefix + L"select work copy");
    CSPPLUS_REQUIRE_STEP(LayerOps::MoveSelectionUp());
    checkpoint(L"lift work copy into effects folder copy");

    CSPPLUS_REQUIRE_STEP(LayerOps::ChildCount(effectsCopy) == effectChildCount + 1);
    for (int i = 0; i < effectChildCount; ++i) {
        CSPPLUS_REQUIRE_STEP(LayerOps::AppendSelection(LayerOps::ChildTopDown(effectsCopy, i)));
    }
    CSPPLUS_REQUIRE_STEP(LayerOps::AppendSelection(effectsCopy));
    checkpoint(L"select effects folder copy and children");

    // 5. Merge selected effects onto workCopy, replace carrier pixels atomically, delete temp.
    CSPPLUS_REQUIRE_STEP(LayerOps::MergeSelectedLayers());
    checkpoint(L"merge selected layers");

    const LayerRef merged = LayerOps::ChildTopDown(parent, leafIndex);
    CSPPLUS_REQUIRE_STEP(LayerOps::IsValidHandle(merged) &&
                         merged.ptr != carrier.ptr && merged.ptr != original.ptr);
    CSPPLUS_REQUIRE_STEP(LayerOps::ChildTopDown(parent, leafIndex + 1).ptr == carrier.ptr);
    CSPPLUS_REQUIRE_STEP(history.ReplacePixels(carrier, merged, absoluteParentPath, leafIndex));
    checkpoint(L"replace carrier pixels");

    CSPPLUS_REQUIRE_STEP(history.DeleteTemporary(merged, carrier, absoluteParentPath, leafIndex));
    checkpoint(L"delete temporary raster");

    // 6. Verify carrier invariant and re-collapse ancestor folders.
    const LayerRef verified = LayerOps::ChildTopDown(parent, leafIndex);
    CSPPLUS_REQUIRE_STEP(LayerOps::IsValidHandle(verified) &&
                         verified.ptr == carrier.ptr &&
                         LayerOps::ChildCount(parent) == beforeCount);
    for (size_t i = 1; i < folderChain.size(); ++i) {
        CSPPLUS_REQUIRE_STEP(LayerOps::SetFolderExpanded(folderChain[i], false));
    }
    checkpoint(L"restore target ancestor collapse");
}

void ShowInfoMessage(const wchar_t* text) noexcept {
    CspPlus::CspPlusHost::ShowNativeMessage(
        CspPlus::CspPlusHost::GetNativeWindowHandle(),
        text, L"CSP+ \x6e05\x6f06\x5c42", MB_OK | MB_ICONINFORMATION);
}

void ShowErrorMessage(const wchar_t* text) noexcept {
    CspPlus::CspPlusHost::ShowNativeMessage(
        CspPlus::CspPlusHost::GetNativeWindowHandle(),
        text, L"CSP+ \x6e05\x6f06\x5c42", MB_OK | MB_ICONERROR);
}

std::wstring Utf8ToWide(const char* utf8) {
    if (!utf8 || !*utf8) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), needed);
    return out;
}

bool InitBatchModule() noexcept {
    Init();
    return Available();
}

void ShutdownBatchModule() noexcept {
    Disable();
}

bool SetBatchEnabled(bool on) noexcept {
    if (on) Enable();
    else Disable();
    return true;
}

} // namespace

void Init() noexcept {
    gAvailable.store(false, std::memory_order_release);
    if (!ChannelAClean::ProfileCache::Instance().HasVerifiedCore()) return;
    LayerOps::Init();
    const bool ok = LayerOps::IsReady() && EffectsHistory::Init();
    gAvailable.store(ok, std::memory_order_release);
    CspPlus::CspPlusHost::Logf("EffectsBatch",
        "Channel A ApplyEffectsBatch init: available=%d", ok ? 1 : 0);
}

bool Available() noexcept { return gAvailable.load(std::memory_order_acquire); }
void Enable() noexcept { if (Available()) gEnabled.store(true, std::memory_order_release); }
void Disable() noexcept { gEnabled.store(false, std::memory_order_release); }
bool IsEnabled() noexcept { return gEnabled.load(std::memory_order_acquire); }

void SetDetailedHistory(bool enabled) noexcept {
    gDetailedHistory.store(enabled, std::memory_order_release);
}

bool IsDetailedHistory() noexcept {
    return gDetailedHistory.load(std::memory_order_acquire);
}

bool CanApplyEffects() noexcept {
    if (!Available() || !IsEnabled()) return false;
    const LayerRef root = LayerOps::DocumentRoot();
    EffectsLocation loc{};
    return LayerOps::LocateEffectsFolder(root, loc);
}

void RunApplyEffects() noexcept {
    if (!Available() || !IsEnabled()) return;

    const LayerRef root = LayerOps::DocumentRoot();
    BatchPlan plan{};
    if (!LayerOps::BuildBatchPlan(root, plan)) {
        if (plan.budgetExceeded) {
            ShowErrorMessage(L"Layer plan is invalid or exceeds the bounded operation budget. No layers were modified.");
        }
        return;
    }

    if (plan.targetLayers.empty()) {
        CspPlus::CspPlusHost::Log("EffectsBatch",
            "Apply Effects empty plan: no eligible layers below EFFECTS; no document changes");
        ShowInfoMessage(
            L"\x201c\x540e\x671f / EFFECTS\x201d\x7ec4\x4e0b\x65b9\x6ca1\x6709\x53ef\x5904\x7406\x7684\x56fe\x5c42\x3002\n\n"
            L"\x8bf7\x5c06\x5f85\x5904\x7406\x7684\x7ed8\x753b\x56fe\x5c42\x653e\x5728\x8be5\x7ec4\x4e0b\x65b9\xff1b"
            L"\x7ec4\x5185\x53ea\x653e\x9700\x8981\x5e94\x7528\x7684\x540e\x671f\x6548\x679c\x3002\x7eb8\x5f20\x3001"
            L"\x8c03\x6574\x56fe\x5c42\x53ca\x9501\x5b9a\x56fe\x5c42\x4f1a\x8df3\x8fc7\x3002\n\x672a\x4fee\x6539\x753b\x5e03\x3002");
        return;
    }

    const uint32_t total = static_cast<uint32_t>(plan.targetLayers.size());
    const bool detailed = gDetailedHistory.load(std::memory_order_acquire);
    CspPlus::CspPlusHost::Logf("EffectsBatch",
        "Apply Effects plan: %u layers, %llu moves; scope parent=%p depth=%zu",
        total, static_cast<unsigned long long>(plan.plannedMoves),
        reinterpret_cast<void*>(plan.location.parentFolder.ptr),
        plan.location.ancestorFolders.size());

    EffectsHistory history;
    BatchProgressWindow progress;
    uint32_t processed = 0;

    try {
        progress.Open(CspPlus::CspPlusHost::GetNativeWindowHandle(), total);

        CSPPLUS_REQUIRE_STEP(LayerOps::DocumentRoot().ptr == plan.documentRoot.ptr);
        CSPPLUS_REQUIRE_STEP(history.Begin(plan.documentRoot));

        CSPPLUS_REQUIRE_STEP(LayerOps::SetVisible(plan.location.effectsFolder, false));
        EmitCheckpoint(history, detailed, L"hide original effects folder");
        for (const auto& snap : plan.savedFolders) {
            CSPPLUS_REQUIRE_STEP(LayerOps::SetFolderExpanded(snap.folder, false));
            EmitCheckpoint(history, detailed, L"collapse folder " + std::wstring(LayerOps::Name(snap.folder)));
        }
        for (const auto& anc : plan.location.ancestorFolders) {
            CSPPLUS_REQUIRE_STEP(LayerOps::SetFolderExpanded(anc, true));
            EmitCheckpoint(history, detailed, L"expand ancestor " + std::wstring(LayerOps::Name(anc)));
        }

        // Synchronize raw visibility toggle of original effects folder once.
        SelectAndVerify(history, detailed, plan.location.effectsFolder, L"select effects folder");
        CSPPLUS_REQUIRE_STEP(LayerOps::MoveSelectionDown());
        CSPPLUS_REQUIRE_STEP(LayerOps::MoveSelectionUp());
        EmitCheckpoint(history, detailed, L"refresh effects folder hidden state");

        for (uint32_t idx = 0; idx < total; ++idx) {
            processed = idx;
            progress.Update(idx + 1, total, std::wstring(LayerOps::Name(plan.targetLayers[idx])));
            CSPPLUS_REQUIRE_STEP(LayerOps::DocumentRoot().ptr == plan.documentRoot.ptr);
            ApplyEffectsToSingleTarget(history, detailed, plan, idx);
        }
        processed = total;

        CSPPLUS_REQUIRE_STEP(LayerOps::SetLocked(plan.location.effectsFolder, true));
        EmitCheckpoint(history, detailed, L"lock original effects folder");
        SelectAndVerify(history, detailed, plan.location.effectsFolder, L"reselect original effects folder");

        CSPPLUS_REQUIRE_STEP(LayerOps::DocumentRoot().ptr == plan.documentRoot.ptr);
        for (const auto& snap : plan.savedFolders) {
            CSPPLUS_REQUIRE_STEP(LayerOps::IsValidHandle(snap.folder) &&
                                 LayerOps::SetFolderExpanded(snap.folder, snap.wasExpanded));
            EmitCheckpoint(history, detailed, L"restore folder collapse " + std::wstring(LayerOps::Name(snap.folder)));
        }
        CSPPLUS_REQUIRE_STEP(history.Commit());
        progress.Close();
    } catch (const std::exception& err) {
        progress.Close();
        const bool restored = history.Rollback();
        CspPlus::CspPlusHost::Logf("EffectsBatch",
            "Apply Effects FAILED layer=%u/%u: %s; rollback=%d",
            processed + 1, total, err.what(), restored ? 1 : 0);
        std::wstring msg = restored
            ? L"\x5e94\x7528\x540e\x671f\x7ec4\x5df2\x505c\x6b62\xff0c\x5df2\x64a4\x56de\x672c\x6b21\x5904\x7406\x3002\n\n\x5931\x8d25\x6b65\x9aa4\xff1a"
            : L"\x5e94\x7528\x540e\x671f\x7ec4\x5df2\x505c\x6b62\xff0c\x81ea\x52a8\x64a4\x56de\x672a\x5b8c\x6574\x5b8c\x6210\xff0c\x8bf7\x5148\x4e0d\x8981\x4fdd\x5b58\x8986\x76d6\x539f\x6587\x4ef6\x3002\n\n\x5931\x8d25\x6b65\x9aa4\xff1a";
        msg += Utf8ToWide(err.what());
        if (!restored) {
            msg += L"\n\x6062\x590d\x8bb0\x5f55\x5df2\x4fdd\x7559\xff0c\x672c\x8fdb\x7a0b\x5df2\x6682\x505c\x6279\x91cf\x540e\x671f\x3002\x8bf7\x68c0\x67e5\x753b\x5e03\x5e76\x53e6\x5b58\x9700\x8981\x4fdd\x7559\x7684\x5185\x5bb9\xff0c\x518d\x91cd\x65b0\x542f\x52a8\x3002";
        }
        ShowErrorMessage(msg.c_str());
    } catch (...) {
        progress.Close();
        const bool restored = history.Rollback();
        CspPlus::CspPlusHost::Logf("EffectsBatch",
            "Apply Effects FAILED: unknown exception; rollback=%d", restored ? 1 : 0);
        ShowErrorMessage(restored
            ? L"\x5e94\x7528\x540e\x671f\x7ec4\x9047\x5230\x5f02\x5e38\xff0c\x5df2\x64a4\x56de\x672c\x6b21\x5904\x7406\x3002"
            : L"\x5e94\x7528\x540e\x671f\x7ec4\x9047\x5230\x5f02\x5e38\xff0c\x81ea\x52a8\x64a4\x56de\x672a\x5b8c\x6574\x5b8c\x6210\xff0c\x8bf7\x5148\x4e0d\x8981\x4fdd\x5b58\x8986\x76d6\x539f\x6587\x4ef6\x3002");
    }
}

void RegisterWithCore() noexcept {
    CspPlus::EffectsBatchProvider provider{};
    provider.canApply = &CanApplyEffects;
    provider.apply = &RunApplyEffects;
    provider.setDetailedHistory = &SetDetailedHistory;
    CspPlus::CspPlusModules::RegisterEffectsBatchProvider(provider);

    CspPlus::ModuleDescriptor desc{};
    desc.name = "channelA.applyEffects";
    desc.tier = 2u;
    desc.featureBit = CspPlus::FeatureBits::ApplyEffects;
    desc.initFn = &InitBatchModule;
    desc.shutdownFn = &ShutdownBatchModule;
    desc.isAvailableFn = &Available;
    desc.isActiveFn = &IsEnabled;
    desc.setEnabledFn = &SetBatchEnabled;
    CspPlus::CspPlusModules::RegisterModule(desc);
}

} // namespace CspPlusEffectsBatch
