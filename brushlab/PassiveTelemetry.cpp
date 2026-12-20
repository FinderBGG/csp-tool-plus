#include "PassiveTelemetry.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace BrushLabTelemetry {
namespace {

constexpr const char* kFlushNames[FlushReasonCount] = {
    "region_end", "suspend", "context_change", "format_change", "output_tile_change",
    "source_reader_change", "row_refused", "source_changed", "source_alias",
    "paper_changed", "capacity_rows", "capacity_pixels", "row_overlap",
    "add_rejected", "exception"
};

constexpr const char* kStageNames[GpuStageCount] = {
    "capture_to_queue", "queue_to_worker", "validate_and_upload", "bind_dispatch_clear",
    "issue_copy_and_flush", "until_map_ready", "readback_to_worker_return",
    "worker_return_to_owner_observation", "owner_validation_and_lock"
};

std::mutex gControlMutex;
SnapshotProvider gProvider = nullptr;
char gBuildTag[64] = "R223";
bool gThreadStarted = false;
std::atomic<bool> gEnabled{false};
std::atomic<uint64_t> gActivityPulse{0};
std::atomic<uint64_t> gLastActivityTick{0};
std::atomic<uint64_t> gLastReleaseTailUs{0};
std::atomic<uint64_t> gWrittenStrokes{0};

struct StrokeRow {
    uint64_t seq = 0;
    uint64_t durationMs = 0;
    uint64_t vramDabs = 0;
    uint64_t vramPixels = 0;
    uint64_t vramSyncs = 0;
    double vramTileHitPct = 0.0;
    uint64_t gpuBatches = 0;
    uint64_t gpuPixels = 0;
    uint64_t smallCpuBatches = 0;
    uint64_t smallCpuPixels = 0;
    uint64_t cpuFallback = 0;
    uint64_t timeouts = 0;
    double fieldHitPct = 0.0;
    double releaseTailMs = 0.0;
    uint64_t penEvents = 0;
    uint64_t penErrors = 0;
    uint64_t tipHoverSkipped = 0;
    uint64_t previewDeferred = 0;
    std::string topFlush;
    std::string topFieldMiss;
    std::string jsonFile;
};

std::deque<StrokeRow> gRecentRows;
constexpr size_t kMaxSummaryRows = 25;

bool EnsureBenchDir(wchar_t outDir[MAX_PATH]) noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 32) return false;
    wchar_t root[MAX_PATH]{};
    swprintf_s(root, L"%s\\CSPPlus", localApp);
    CreateDirectoryW(root, nullptr);
    swprintf_s(outDir, MAX_PATH, L"%s\\bench", root);
    if (!CreateDirectoryW(outDir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    return true;
}

bool DisabledBySentinel(const wchar_t* dir) noexcept {
    wchar_t sentinel[MAX_PATH]{};
    swprintf_s(sentinel, L"%s\\DISABLE", dir);
    return GetFileAttributesW(sentinel) != INVALID_FILE_ATTRIBUTES;
}

uint64_t Diff(uint64_t after, uint64_t before) noexcept {
    return after >= before ? (after - before) : 0ULL;
}

void FormatUtcNow(char buf[32]) noexcept {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    std::snprintf(buf, 32, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

void WriteStrokeReport(const wchar_t* dir, uint64_t seq, uint64_t durationMs,
                       const CounterSnapshot& a, const CounterSnapshot& b,
                       uint64_t releaseTailUs) noexcept {
    const uint64_t gpuPub = Diff(b.gpuPublished, a.gpuPublished);
    const uint64_t gpuPx = Diff(b.gpuPublishedPixels, a.gpuPublishedPixels);
    const uint64_t gpuTo = Diff(b.gpuTimeouts, a.gpuTimeouts);
    const uint64_t gpuBusy = Diff(b.gpuBusyBypass, a.gpuBusyBypass);
    const uint64_t gpuCool = Diff(b.gpuCooldownBypass, a.gpuCooldownBypass);
    const uint64_t gpuMis = Diff(b.gpuMismatches, a.gpuMismatches);
    const uint64_t gpuErr = Diff(b.gpuDeviceErrors, a.gpuDeviceErrors);
    const uint64_t cpuFb = Diff(b.cpuFallbackSuccess, a.cpuFallbackSuccess);
    const uint64_t cpuFbPx = Diff(b.cpuFallbackPixels, a.cpuFallbackPixels);
    const uint64_t cpuSh = Diff(b.cpuFromShared, a.cpuFromShared);
    const uint64_t smallOk = Diff(b.smallCpuSucceeded, a.smallCpuSucceeded);
    const uint64_t smallPx = Diff(b.smallCpuPixels, a.smallCpuPixels);
    const uint64_t smallDec = Diff(b.smallCpuDeclined, a.smallCpuDeclined);
    const uint64_t fieldCap = Diff(b.fieldCaptured, a.fieldCaptured);
    const uint64_t fieldPub = Diff(b.fieldPublished, a.fieldPublished);
    const uint64_t fieldPx = Diff(b.fieldPublishedPixels, a.fieldPublishedPixels);
    const uint64_t fieldBytes = Diff(b.fieldPayloadBytes, a.fieldPayloadBytes);
    const uint64_t missZero = Diff(b.fieldMissZeroBefore, a.fieldMissZeroBefore);
    const uint64_t missFixed = Diff(b.fieldMissNotFixedPaper, a.fieldMissNotFixedPaper);
    const uint64_t missPaperless = Diff(b.fieldMissPaperless, a.fieldMissPaperless);
    const uint64_t missFull = Diff(b.fieldMissNotFullNormal, a.fieldMissNotFullNormal);
    const uint64_t missWide = Diff(b.fieldMissWidthGt128, a.fieldMissWidthGt128);
    const uint64_t missAlpha = Diff(b.fieldMissInvalidAlpha, a.fieldMissInvalidAlpha);
    const uint64_t tipCopy = Diff(b.tipCopiedBytes, a.tipCopiedBytes);
    const uint64_t paperCopy = Diff(b.paperCopiedBytes, a.paperCopiedBytes);
    const uint64_t tipReuse = Diff(b.tipReuses, a.tipReuses);
    const uint64_t paperReuse = Diff(b.paperReuses, a.paperReuses);
    const uint64_t rowCopy = Diff(b.rowPixelCopiedBytes, a.rowPixelCopiedBytes);
    const uint64_t stageMeas = Diff(b.stageMeasured, a.stageMeasured);
    const uint64_t rtCalls = Diff(b.regionTailCalls, a.regionTailCalls);
    const uint64_t rtAdmit = Diff(b.regionTailAdmitted, a.regionTailAdmitted);
    const uint64_t rtRefuse = Diff(b.regionTailRefused, a.regionTailRefused);
    const uint64_t mbMatched = Diff(b.mouseBridgeMatched, a.mouseBridgeMatched);
    const uint64_t mbAdded = Diff(b.mouseBridgeAdded, a.mouseBridgeAdded);
    const uint64_t mbComp = Diff(b.mouseBridgeCompleted, a.mouseBridgeCompleted);
    const uint64_t mbUps = Diff(b.mouseBridgeUps, a.mouseBridgeUps);
    const uint64_t mbSoft = Diff(b.mouseBridgeSoftAborts, a.mouseBridgeSoftAborts);
    const uint64_t mbNonBrush = Diff(b.mouseBridgeNonBrushPassthroughs, a.mouseBridgeNonBrushPassthroughs);
    const uint64_t mbCoalesced = Diff(b.mouseBridgeCoalescedMicroMoves, a.mouseBridgeCoalescedMicroMoves);
    const uint64_t mbBurstCoal = Diff(b.burstCoalescedInvalidates, a.burstCoalescedInvalidates);
    const uint64_t mbBurstSupp = Diff(b.burstSuppressedUpdates, a.burstSuppressedUpdates);
    const uint64_t mbBurstFlush = Diff(b.burstFlushes, a.burstFlushes);
    const uint64_t penEv = Diff(b.inputPenEvents, a.inputPenEvents);
    const uint64_t inOv = Diff(b.inputOverflow, a.inputOverflow);

    const uint64_t penContact = Diff(b.penContactPackets, a.penContactPackets);
    const uint64_t penHover = Diff(b.penHoverUpdates, a.penHoverUpdates);
    const uint64_t penDowns = Diff(b.penDowns, a.penDowns);
    const uint64_t penUpdates = Diff(b.penContactUpdates, a.penContactUpdates);
    const uint64_t penUps = Diff(b.penUps, a.penUps);
    const uint64_t penHist = Diff(b.penHistorySamples, a.penHistorySamples);
    const uint64_t penEraser = Diff(b.penEraserPackets, a.penEraserPackets);
    const uint64_t penErr = Diff(b.penErrors, a.penErrors);
    const uint64_t penNonPen = Diff(b.penNonPenIgnored, a.penNonPenIgnored);
    const uint64_t penPSamp = Diff(b.penPressureSamples, a.penPressureSamples);
    const uint64_t penPNonZero = Diff(b.penPressureNonZero, a.penPressureNonZero);
    const uint64_t penPSum = Diff(b.penPressureSum, a.penPressureSum);
    std::array<uint64_t, 4> penPBuckets{};
    for (size_t i = 0; i < 4; ++i) penPBuckets[i] = Diff(b.penPressureBuckets[i], a.penPressureBuckets[i]);
    const double penPAvg = penPSamp ? (double(penPSum) / double(penPSamp)) : 0.0;
    const uint64_t penTilt = Diff(b.penTiltSamples, a.penTiltSamples);
    const uint64_t penRot = Diff(b.penRotationSamples, a.penRotationSamples);

    const uint64_t tipRep = Diff(b.tipReplaced, a.tipReplaced);
    const uint64_t tipBld = Diff(b.tipBuilds, a.tipBuilds);
    const uint64_t tipCache = Diff(b.tipCacheHits, a.tipCacheHits);
    const uint64_t tipFb = Diff(b.tipFallbacks, a.tipFallbacks);
    const uint64_t tipDef = Diff(b.tipBoundaryDeferrals, a.tipBoundaryDeferrals);
    const uint64_t tipHoverSkip = Diff(b.tipHoverInvalidationsSkipped, a.tipHoverInvalidationsSkipped);
    const uint64_t tipCutoffByp = Diff(b.tipVectorCutoffBypasses, a.tipVectorCutoffBypasses);
    const uint64_t prevEnq = Diff(b.previewEnqueues, a.previewEnqueues);
    const uint64_t prevStart = Diff(b.previewNativeStarts, a.previewNativeStarts);
    const uint64_t prevCan = Diff(b.previewCancels, a.previewCancels);
    const uint64_t prevDef = Diff(b.previewDeferredStarts, a.previewDeferredStarts);
    const uint64_t prevFl = Diff(b.previewQueueFlushes, a.previewQueueFlushes);

    const uint64_t vramDabs = Diff(b.vramDabs, a.vramDabs);
    const uint64_t vramRowsAcc = Diff(b.vramRowsAccepted, a.vramRowsAccepted);
    const uint64_t vramRowsRef = Diff(b.vramRowsRefused, a.vramRowsRefused);
    const uint64_t vramPx = Diff(b.vramPixels, a.vramPixels);
    const uint64_t vramSyncs = Diff(b.vramGpuSyncFlushes, a.vramGpuSyncFlushes);
    const uint64_t vramTilesRb = Diff(b.vramTilesReadBack, a.vramTilesReadBack);
    const uint64_t vramHits = Diff(b.vramTileHits, a.vramTileHits);
    const uint64_t vramMisses = Diff(b.vramTileMisses, a.vramTileMisses);
    const uint64_t vramBlanks = Diff(b.vramBlankFastInits, a.vramBlankFastInits);
    const uint64_t vramTipR = Diff(b.vramTipReuses, a.vramTipReuses);
    const uint64_t vramPapR = Diff(b.vramPaperReuses, a.vramPaperReuses);
    const uint64_t vramPaceF = Diff(b.vramDisplayPaceFlushes, a.vramDisplayPaceFlushes);
    const uint64_t vramEndF = Diff(b.vramStrokeEndFlushes, a.vramStrokeEndFlushes);
    const uint64_t vramB1 = Diff(b.vramB1ReadFlushes, a.vramB1ReadFlushes);
    const uint64_t vramB2 = Diff(b.vramB2UndoFlushes, a.vramB2UndoFlushes);
    const uint64_t vramB3 = Diff(b.vramB3EvictFlushes, a.vramB3EvictFlushes);
    const uint64_t vramB4 = Diff(b.vramB4WriteInvalidates, a.vramB4WriteInvalidates);
    const uint64_t vramB4Cow = Diff(b.vramB4CowFlushes, a.vramB4CowFlushes);
    const uint64_t vramB4Foreign = Diff(b.vramB4ForeignWriteInvalidates, a.vramB4ForeignWriteInvalidates);
    const uint64_t vramTipCache = Diff(b.vramTipCacheHits, a.vramTipCacheHits);
    const uint64_t vramAsyncQ = Diff(b.vramAsyncDabsQueued, a.vramAsyncDabsQueued);
    const uint64_t vramRenderSer = Diff(b.vramRenderDabSerialized, a.vramRenderDabSerialized);
    const uint64_t vramDabs2D = Diff(b.vramDabs2D, a.vramDabs2D);
    const uint64_t vramDabs2DQuad = Diff(b.vramDabs2DQuad, a.vramDabs2DQuad);
    const uint64_t vramAlphaOnly = Diff(b.vramAlphaOnlyDabs, a.vramAlphaOnlyDabs);
    const uint64_t vramRgbaTip = Diff(b.vramRgbaTipDabs, a.vramRgbaTipDabs);
    const uint64_t vramNonHq = Diff(b.vramNonHqDabs, a.vramNonHqDabs);
    const uint64_t vramMasked = Diff(b.vramMaskedDabs, a.vramMaskedDabs);
    const uint64_t vramMidFb = Diff(b.vramMidDabFallbacks, a.vramMidDabFallbacks);
    const uint64_t vramTipWatchOv = Diff(b.vramTipWatchOverflow, a.vramTipWatchOverflow);
    const uint64_t vramTipOver = Diff(b.vramTipOversize, a.vramTipOversize);
    const uint64_t vramTipLruEv = Diff(b.vramTipLruEvictions, a.vramTipLruEvictions);
    const uint64_t vramPapFast = Diff(b.vramPaperFastReuses, a.vramPaperFastReuses);
    const uint64_t vramPapFull = Diff(b.vramPaperFullCompares, a.vramPaperFullCompares);
    const uint64_t vramRefTiles = Diff(b.vramDab2DRefusedTiles, a.vramDab2DRefusedTiles);
    const uint64_t vramRefWet = Diff(b.vramDab2DRefusedWetMix, a.vramDab2DRefusedWetMix);
    const uint64_t vramPressFl = Diff(b.vramPressureFlushes, a.vramPressureFlushes);
    const uint64_t vramMergedDisp = Diff(b.vramDab2DMergedDispatches, a.vramDab2DMergedDispatches);
    const uint64_t vramPerTileDisp = Diff(b.vramDab2DPerTileDispatches, a.vramDab2DPerTileDispatches);
    const uint64_t vramLruBatch = Diff(b.vramLruBatchEvictions, a.vramLruBatchEvictions);
    const uint64_t vramStrokeDirHits = Diff(b.vramStrokeDirHits, a.vramStrokeDirHits);
    const uint64_t vramStrokeDirMisses = Diff(b.vramStrokeDirMisses, a.vramStrokeDirMisses);
    const uint64_t vramStrokeDirRetries = Diff(b.vramStrokeDirRetries, a.vramStrokeDirRetries);
    const uint64_t vramStrokeDirB1Repins = Diff(b.vramStrokeDirB1Repins, a.vramStrokeDirB1Repins);
    const uint64_t vramFlatTipDabs = Diff(b.vramFlatTipDabs, a.vramFlatTipDabs);
    const uint64_t vramPaperMipBuilds = Diff(b.vramPaperMipBuilds, a.vramPaperMipBuilds);
    const uint64_t vramCompositesDef = Diff(b.vramCompositesDeferred, a.vramCompositesDeferred);
    const uint64_t vramCompositesFl = Diff(b.vramCompositesFlushed, a.vramCompositesFlushed);
    const uint64_t vramParSplitSupp = Diff(b.vramParallelSplitsSuppressed, a.vramParallelSplitsSuppressed);
    const uint64_t vramGpuComp = Diff(b.vramGpuComposites, a.vramGpuComposites);
    const uint64_t vramGpuCompTiles = Diff(b.vramGpuCompositeTiles, a.vramGpuCompositeTiles);
    const uint64_t vramGpuCompFb = Diff(b.vramGpuCompositeFallbacks, a.vramGpuCompositeFallbacks);
    const uint64_t vramGpuBaseHits = Diff(b.vramGpuCompositeBaseHits, a.vramGpuCompositeBaseHits);
    const uint64_t vramGpuBaseUps = Diff(b.vramGpuCompositeBaseUploads, a.vramGpuCompositeBaseUploads);
    const uint64_t vramGpuDestDef = Diff(b.vramGpuCompositeDestDeferred, a.vramGpuCompositeDestDeferred);
    const uint64_t vramGpuDestFl = Diff(b.vramGpuCompositeDestFlushes, a.vramGpuCompositeDestFlushes);
    const uint64_t vramGpuColorStrokes = Diff(b.vramGpuCompositeColorStrokes, a.vramGpuCompositeColorStrokes);
    const uint64_t vramGpuDualComposites = Diff(b.vramGpuDualBrushComposites, a.vramGpuDualBrushComposites);
    const uint64_t vramGpuBlurCarries = Diff(b.vramGpuBlurGenCarries, a.vramGpuBlurGenCarries);
    const uint64_t vramGpuBlurSpatial = Diff(b.vramGpuBlurGenSpatial, a.vramGpuBlurGenSpatial);
    const uint64_t vramGpuBlurFb = Diff(b.vramGpuBlurGenFallbacks, a.vramGpuBlurGenFallbacks);
    const uint64_t vramGpuBlurSyncs = Diff(b.vramGpuBlurGenHostSyncs, a.vramGpuBlurGenHostSyncs);
    const uint64_t vramRibbonSer = Diff(b.vramRibbonDabsSerialized, a.vramRibbonDabsSerialized);
    const uint64_t vramMipDisp = Diff(b.vramDab2DMipDispatches, a.vramDab2DMipDispatches);
    const uint64_t vramMipBuilds = Diff(b.vramTipMipBuilds, a.vramTipMipBuilds);
    const uint64_t vramPingPong = Diff(b.vramPingPongOverlaps, a.vramPingPongOverlaps);
    const uint64_t vramWetM3Dabs = Diff(b.vramWetM3Dabs, a.vramWetM3Dabs);
    const uint64_t vramWetM3Percep = Diff(b.vramWetM3PerceptualDabs, a.vramWetM3PerceptualDabs);
    const uint64_t vramWetM3Init16 = Diff(b.vramWetM3Init16Tiles, a.vramWetM3Init16Tiles);
    const uint64_t vramWetM3SampB = Diff(b.vramWetM3SamplerBytesRead, a.vramWetM3SamplerBytesRead);
    const uint64_t vramWetM2Dabs = Diff(b.vramWetM2Dabs, a.vramWetM2Dabs);
    const uint64_t vramColorMixWetDabs = Diff(b.vramColorMixWetDabs, a.vramColorMixWetDabs);
    const uint64_t vramWetM2Percep = Diff(b.vramWetM2PerceptualDabs, a.vramWetM2PerceptualDabs);
    const uint64_t vramWetM2UUp = Diff(b.vramWetM2UnderlayUploads, a.vramWetM2UnderlayUploads);
    const uint64_t vramWetM2UHit = Diff(b.vramWetM2UnderlayHits, a.vramWetM2UnderlayHits);
    const uint64_t vramWetM2SampB = Diff(b.vramWetM2SamplerBytesRead, a.vramWetM2SamplerBytesRead);
    const uint64_t vramWetM1Dabs = Diff(b.vramWetM1Dabs, a.vramWetM1Dabs);
    const uint64_t vramWetM1Percep = Diff(b.vramWetM1PerceptualDabs, a.vramWetM1PerceptualDabs);
    const uint64_t vramSparseCulled = Diff(b.vramSparseTilesCulled, a.vramSparseTilesCulled);
    const uint64_t vramSparseShrunk = Diff(b.vramSparseDabsShrunk, a.vramSparseDabsShrunk);
    const uint64_t vramMultiBatches = Diff(b.vramMultiDabBatches, a.vramMultiDabBatches);
    const uint64_t vramMultiCoalesced = Diff(b.vramMultiDabDabsCoalesced, a.vramMultiDabDabsCoalesced);
    const uint64_t vramMultiCrossTip = Diff(b.vramMultiDabCrossTipBatches, a.vramMultiDabCrossTipBatches);
    const double vramHitPct = (vramHits + vramMisses) ? (100.0 * double(vramHits) / double(vramHits + vramMisses)) : 0.0;

    const uint64_t liqBilinear = Diff(b.liquifyWarpBilinear, a.liquifyWarpBilinear);
    const uint64_t liqNearest = Diff(b.liquifyWarpNearest, a.liquifyWarpNearest);
    const uint64_t liqApply = Diff(b.liquifyApplyNearest, a.liquifyApplyNearest);
    const uint64_t liqGpu = Diff(b.liquifyGpuWarps, a.liquifyGpuWarps);
    const uint64_t liqPx = Diff(b.liquifyPixels, a.liquifyPixels);
    const uint64_t liqT0Hits = Diff(b.liquifyT0Hits, a.liquifyT0Hits);
    const uint64_t liqT0Misses = Diff(b.liquifyT0Misses, a.liquifyT0Misses);
    const uint64_t liqFb = Diff(b.liquifyFallbacks, a.liquifyFallbacks);

    if (gpuPub == 0 && smallOk == 0 && cpuFb == 0 && rtCalls == 0 && vramDabs == 0 && penContact == 0 &&
        liqBilinear == 0 && liqNearest == 0 && liqApply == 0) return;

    std::array<uint64_t, FlushReasonCount> dFlush{};
    size_t topFlushIdx = 0;
    uint64_t topFlushVal = 0;
    for (size_t i = 0; i < FlushReasonCount; ++i) {
        dFlush[i] = Diff(b.flushReasons[i], a.flushReasons[i]);
        if (dFlush[i] > topFlushVal) { topFlushVal = dFlush[i]; topFlushIdx = i; }
    }

    std::array<double, GpuStageCount> stageAvgUs{};
    double stageSumUs = 0.0;
    if (stageMeas > 0) {
        for (size_t i = 0; i < GpuStageCount; ++i) {
            const uint64_t dns = Diff(b.stageNs[i], a.stageNs[i]);
            stageAvgUs[i] = double(dns) / (1000.0 * double(stageMeas));
            stageSumUs += stageAvgUs[i];
        }
    }

    const double fieldPct = gpuPub ? (100.0 * double(fieldPub) / double(gpuPub)) : 0.0;
    const DWORD pid = GetCurrentProcessId();
    char utc[32]{};
    FormatUtcNow(utc);

    char fileNameA[96]{};
    std::snprintf(fileNameA, sizeof(fileNameA), "stroke-%lu-%04llu.json", pid, static_cast<unsigned long long>(seq));
    wchar_t jsonPath[MAX_PATH]{};
    swprintf_s(jsonPath, L"%s\\stroke-%lu-%04llu.json", dir, pid, static_cast<unsigned long long>(seq));

    FILE* f = nullptr;
    if (_wfopen_s(&f, jsonPath, L"wb") == 0 && f) {
        std::fprintf(f,
            "{\n"
            "  \"schema\": 1,\n"
            "  \"build\": \"%s\",\n"
            "  \"pid\": %lu,\n"
            "  \"stroke_seq\": %llu,\n"
            "  \"utc\": \"%s\",\n"
            "  \"active_duration_ms\": %llu,\n"
            "  \"release_tail_ms\": %.3f,\n"
            "  \"batches\": {\n"
            "    \"gpu_published\": %llu, \"gpu_pixels\": %llu,\n"
            "    \"small_cpu_succeeded\": %llu, \"small_cpu_pixels\": %llu, \"small_cpu_declined\": %llu,\n"
            "    \"cpu_fallback_succeeded\": %llu, \"cpu_fallback_pixels\": %llu, \"cpu_from_shared\": %llu,\n"
            "    \"gpu_timeouts\": %llu, \"gpu_busy_bypass\": %llu, \"gpu_cooldown_bypass\": %llu,\n"
            "    \"gpu_mismatches\": %llu, \"gpu_device_errors\": %llu\n"
            "  },\n"
            "  \"owner_field\": {\n"
            "    \"captured\": %llu, \"published\": %llu, \"pixels\": %llu, \"payload_bytes\": %llu,\n"
            "    \"hit_rate_pct\": %.2f,\n"
            "    \"miss_reasons\": {\n"
            "      \"zero_before\": %llu, \"not_fixed_paper\": %llu, \"paperless\": %llu,\n"
            "      \"not_full_normal\": %llu, \"width_gt_128\": %llu, \"invalid_alpha\": %llu\n"
            "    }\n"
            "  },\n"
            "  \"bandwidth_bytes\": {\n"
            "    \"tip_copied\": %llu, \"paper_copied\": %llu, \"row_pixel_copied\": %llu,\n"
            "    \"tip_reuses\": %llu, \"paper_reuses\": %llu\n"
            "  },\n"
            "  \"region_tail\": {\n"
            "    \"calls\": %llu, \"tail_admitted\": %llu, \"tail_refused\": %llu\n"
            "  },\n"
            "  \"input\": {\n"
            "    \"mouse_matched\": %llu, \"mouse_added\": %llu, \"mouse_completed\": %llu, \"mouse_ups\": %llu, \"mouse_soft_aborts\": %llu,\n"
            "    \"mouse_non_brush_passthroughs\": %llu, \"mouse_coalesced_micro_moves\": %llu,\n"
            "    \"burst_coalesced_invalidates\": %llu, \"burst_suppressed_updates\": %llu, \"burst_flushes\": %llu,\n"
            "    \"pen_events\": %llu, \"input_overflow\": %llu\n"
            "  },\n"
            "  \"flush_reasons\": {",
            gBuildTag, pid, static_cast<unsigned long long>(seq), utc,
            static_cast<unsigned long long>(durationMs), double(releaseTailUs) / 1000.0,
            static_cast<unsigned long long>(gpuPub), static_cast<unsigned long long>(gpuPx),
            static_cast<unsigned long long>(smallOk), static_cast<unsigned long long>(smallPx), static_cast<unsigned long long>(smallDec),
            static_cast<unsigned long long>(cpuFb), static_cast<unsigned long long>(cpuFbPx), static_cast<unsigned long long>(cpuSh),
            static_cast<unsigned long long>(gpuTo), static_cast<unsigned long long>(gpuBusy), static_cast<unsigned long long>(gpuCool),
            static_cast<unsigned long long>(gpuMis), static_cast<unsigned long long>(gpuErr),
            static_cast<unsigned long long>(fieldCap), static_cast<unsigned long long>(fieldPub),
            static_cast<unsigned long long>(fieldPx), static_cast<unsigned long long>(fieldBytes), fieldPct,
            static_cast<unsigned long long>(missZero), static_cast<unsigned long long>(missFixed), static_cast<unsigned long long>(missPaperless),
            static_cast<unsigned long long>(missFull), static_cast<unsigned long long>(missWide), static_cast<unsigned long long>(missAlpha),
            static_cast<unsigned long long>(tipCopy), static_cast<unsigned long long>(paperCopy), static_cast<unsigned long long>(rowCopy),
            static_cast<unsigned long long>(tipReuse), static_cast<unsigned long long>(paperReuse),
            static_cast<unsigned long long>(rtCalls), static_cast<unsigned long long>(rtAdmit), static_cast<unsigned long long>(rtRefuse),
            static_cast<unsigned long long>(mbMatched), static_cast<unsigned long long>(mbAdded),
            static_cast<unsigned long long>(mbComp), static_cast<unsigned long long>(mbUps),
            static_cast<unsigned long long>(mbSoft),
            static_cast<unsigned long long>(mbNonBrush), static_cast<unsigned long long>(mbCoalesced),
            static_cast<unsigned long long>(mbBurstCoal), static_cast<unsigned long long>(mbBurstSupp),
            static_cast<unsigned long long>(mbBurstFlush),
            static_cast<unsigned long long>(penContact ? penContact : penEv), static_cast<unsigned long long>(inOv));

        for (size_t i = 0; i < FlushReasonCount; ++i) {
            std::fprintf(f, "%s\"%s\": %llu", i ? ", " : "", kFlushNames[i], static_cast<unsigned long long>(dFlush[i]));
        }
        std::fprintf(f, "},\n  \"vram_host\": {\n"
            "    \"dabs\": %llu, \"rows_accepted\": %llu, \"rows_refused\": %llu, \"pixels\": %llu,\n"
            "    \"gpu_sync_flushes\": %llu, \"tiles_read_back\": %llu,\n"
            "    \"tile_hits\": %llu, \"tile_misses\": %llu, \"tile_hit_rate_pct\": %.2f, \"blank_fast_inits\": %llu,\n"
            "    \"tip_reuses\": %llu, \"paper_reuses\": %llu,\n"
            "    \"display_pace_flushes\": %llu, \"stroke_end_flushes\": %llu,\n"
            "    \"b1_read\": %llu, \"b2_undo\": %llu, \"b3_evict\": %llu, \"b4_write\": %llu, \"b4_cow\": %llu, \"b4_foreign\": %llu,\n"
            "    \"tip_cache_hits\": %llu, \"async_dabs\": %llu, \"render_dab_serialized\": %llu,\n"
            "    \"dabs_2d\": %llu, \"dabs_2d_quad\": %llu, \"alpha_only_dabs\": %llu, \"rgba_tip_dabs\": %llu, \"non_hq_dabs\": %llu, \"masked_dabs\": %llu,\n"
            "    \"mid_dab_fallbacks\": %llu, \"fault_code\": %u, \"memory_tier\": %u, \"pool_max_slots\": %u,\n"
            "    \"tip_watch_overflow\": %llu, \"tip_oversize\": %llu, \"tip_lru_evictions\": %llu,\n"
            "    \"paper_fast_reuses\": %llu, \"paper_full_compares\": %llu,\n"
            "    \"dab2d_refused_tiles\": %llu, \"dab2d_refused_wet_mix\": %llu, \"pressure_flushes\": %llu,\n"
            "    \"dab2d_merged_dispatches\": %llu, \"dab2d_per_tile_dispatches\": %llu, \"lru_batch_evictions\": %llu,\n"
            "    \"mipmap_enabled\": %s, \"tip_sampling_mode\": %u, \"stroke_dir_hits\": %llu, \"stroke_dir_misses\": %llu, \"stroke_dir_retries\": %llu, \"stroke_dir_b1_repins\": %llu,\n"
            "    \"dab2d_mip_dispatches\": %llu, \"tip_mip_builds\": %llu, \"paper_mip_builds\": %llu, \"flat_tip_dabs\": %llu, \"ping_pong_overlaps\": %llu,\n"
            "    \"wet_m3_dabs\": %llu, \"wet_m3_perceptual_dabs\": %llu, \"wet_m3_init16_tiles\": %llu, \"wet_m3_sampler_bytes\": %llu,\n"
            "    \"wet_m2_dabs\": %llu, \"wet_m2_perceptual_dabs\": %llu, \"wet_m2_underlay_uploads\": %llu, \"wet_m2_underlay_hits\": %llu, \"wet_m2_sampler_bytes\": %llu,\n"
            "    \"wet_m1_dabs\": %llu, \"wet_m1_perceptual_dabs\": %llu, \"cal_readback_mbps\": %u, \"cal_fill_mpixs\": %u, \"comp_pace_ms\": %u,\n"
            "    \"sparse_tiles_culled\": %llu, \"sparse_dabs_shrunk\": %llu, \"multi_dab_batches\": %llu, \"multi_dab_dabs_coalesced\": %llu, \"multi_dab_cross_tip_batches\": %llu,\n"
            "    \"composite_pacer_hooked\": %s, \"composites_deferred\": %llu, \"composites_flushed\": %llu, \"composite_reject_mask\": %u,\n"
            "    \"parallel_split_hooked\": %s, \"parallel_splits_suppressed\": %llu,\n"
            "    \"gpu_composite_hooked\": %s, \"gpu_composite_ready\": %s, \"gpu_composites\": %llu, \"gpu_composite_tiles\": %llu, \"gpu_composite_fallbacks\": %llu, \"gpu_composite_base_hits\": %llu, \"gpu_composite_base_uploads\": %llu, \"gpu_composite_dest_deferred\": %llu, \"gpu_composite_dest_flushes\": %llu, \"gpu_composite_color_strokes\": %llu, \"gpu_dual_brush_composites\": %llu, \"gpu_composite_reject_mask\": %u, \"comp_diag_flags\": %u,\n"
            "    \"gpu_blurgen_hooked\": %s, \"gpu_blurgen_ready\": %s, \"gpu_blurgen_carries\": %llu, \"gpu_blurgen_spatial\": %llu, \"gpu_blurgen_fallbacks\": %llu, \"gpu_blurgen_host_syncs\": %llu, \"gpu_blurgen_reject_mask\": %u, \"gpu_blurgen_last_dim\": %u, \"gpu_blurgen_last_w\": %u, \"gpu_blurgen_last_h\": %u, \"gpu_blurgen_last_radius\": %u, \"gpu_blurgen_last_mode\": %u, \"gpu_blurgen_last_stretch\": %u, \"ribbon_brush_hooked\": %s, \"ribbon_dabs_serialized\": %llu, \"natural_media_mode\": %u,\n"
            "    \"color_mix_paint_mode\": %u, \"color_mix_wet_dabs\": %llu, \"color_mixing_pct\": %u, \"color_mix_persist_pct\": %u, \"color_mix_link_sliders\": %s, \"color_mix_last_fg_rgb\": \"#%06X\", \"color_mix_last_paint_rgb\": \"#%06X\",\n"
            "    \"b1_callers\": [",
            static_cast<unsigned long long>(vramDabs), static_cast<unsigned long long>(vramRowsAcc),
            static_cast<unsigned long long>(vramRowsRef), static_cast<unsigned long long>(vramPx),
            static_cast<unsigned long long>(vramSyncs), static_cast<unsigned long long>(vramTilesRb),
            static_cast<unsigned long long>(vramHits), static_cast<unsigned long long>(vramMisses),
            vramHitPct, static_cast<unsigned long long>(vramBlanks),
            static_cast<unsigned long long>(vramTipR), static_cast<unsigned long long>(vramPapR),
            static_cast<unsigned long long>(vramPaceF), static_cast<unsigned long long>(vramEndF),
            static_cast<unsigned long long>(vramB1), static_cast<unsigned long long>(vramB2),
            static_cast<unsigned long long>(vramB3), static_cast<unsigned long long>(vramB4),
            static_cast<unsigned long long>(vramB4Cow), static_cast<unsigned long long>(vramB4Foreign),
            static_cast<unsigned long long>(vramTipCache), static_cast<unsigned long long>(vramAsyncQ),
            static_cast<unsigned long long>(vramRenderSer),
            static_cast<unsigned long long>(vramDabs2D), static_cast<unsigned long long>(vramDabs2DQuad),
            static_cast<unsigned long long>(vramAlphaOnly), static_cast<unsigned long long>(vramRgbaTip),
            static_cast<unsigned long long>(vramNonHq), static_cast<unsigned long long>(vramMasked),
            static_cast<unsigned long long>(vramMidFb), b.vramFaultCode, b.vramMemoryTier, b.vramPoolMaxSlots,
            static_cast<unsigned long long>(vramTipWatchOv), static_cast<unsigned long long>(vramTipOver),
            static_cast<unsigned long long>(vramTipLruEv),
            static_cast<unsigned long long>(vramPapFast), static_cast<unsigned long long>(vramPapFull),
            static_cast<unsigned long long>(vramRefTiles), static_cast<unsigned long long>(vramRefWet),
            static_cast<unsigned long long>(vramPressFl),
            static_cast<unsigned long long>(vramMergedDisp), static_cast<unsigned long long>(vramPerTileDisp),
            static_cast<unsigned long long>(vramLruBatch),
            b.vramMipmapEnabled ? "true" : "false",
            static_cast<unsigned>(b.vramTipSamplingMode),
            static_cast<unsigned long long>(vramStrokeDirHits),
            static_cast<unsigned long long>(vramStrokeDirMisses),
            static_cast<unsigned long long>(vramStrokeDirRetries),
            static_cast<unsigned long long>(vramStrokeDirB1Repins),
            static_cast<unsigned long long>(vramMipDisp),
            static_cast<unsigned long long>(vramMipBuilds),
            static_cast<unsigned long long>(vramPaperMipBuilds),
            static_cast<unsigned long long>(vramFlatTipDabs),
            static_cast<unsigned long long>(vramPingPong),
            static_cast<unsigned long long>(vramWetM3Dabs),
            static_cast<unsigned long long>(vramWetM3Percep),
            static_cast<unsigned long long>(vramWetM3Init16),
            static_cast<unsigned long long>(vramWetM3SampB),
            static_cast<unsigned long long>(vramWetM2Dabs),
            static_cast<unsigned long long>(vramWetM2Percep),
            static_cast<unsigned long long>(vramWetM2UUp),
            static_cast<unsigned long long>(vramWetM2UHit),
            static_cast<unsigned long long>(vramWetM2SampB),
            static_cast<unsigned long long>(vramWetM1Dabs),
            static_cast<unsigned long long>(vramWetM1Percep),
            b.vramCalReadbackMBps,
            b.vramCalFillMPixPerSec,
            b.vramCompositePaceMs,
            static_cast<unsigned long long>(vramSparseCulled),
            static_cast<unsigned long long>(vramSparseShrunk),
            static_cast<unsigned long long>(vramMultiBatches),
            static_cast<unsigned long long>(vramMultiCoalesced),
            static_cast<unsigned long long>(vramMultiCrossTip),
            b.vramCompositePacerHooked ? "true" : "false",
            static_cast<unsigned long long>(vramCompositesDef),
            static_cast<unsigned long long>(vramCompositesFl),
            b.vramCompositeLastRejectMask,
            b.vramParallelSplitHooked ? "true" : "false",
            static_cast<unsigned long long>(vramParSplitSupp),
            b.vramGpuCompositeHooked ? "true" : "false",
            b.vramGpuCompositeReady ? "true" : "false",
            static_cast<unsigned long long>(vramGpuComp),
            static_cast<unsigned long long>(vramGpuCompTiles),
            static_cast<unsigned long long>(vramGpuCompFb),
            static_cast<unsigned long long>(vramGpuBaseHits),
            static_cast<unsigned long long>(vramGpuBaseUps),
            static_cast<unsigned long long>(vramGpuDestDef),
            static_cast<unsigned long long>(vramGpuDestFl),
            static_cast<unsigned long long>(vramGpuColorStrokes),
            static_cast<unsigned long long>(vramGpuDualComposites),
            b.vramGpuCompositeLastRejectMask,
            b.vramCompositeDiagFlags,
            b.vramGpuBlurGenHooked ? "true" : "false",
            b.vramGpuBlurGenReady ? "true" : "false",
            static_cast<unsigned long long>(vramGpuBlurCarries),
            static_cast<unsigned long long>(vramGpuBlurSpatial),
            static_cast<unsigned long long>(vramGpuBlurFb),
            static_cast<unsigned long long>(vramGpuBlurSyncs),
            b.vramGpuBlurGenLastRejectMask,
            b.vramGpuBlurGenLastDim,
            b.vramGpuBlurGenLastW,
            b.vramGpuBlurGenLastH,
            b.vramGpuBlurGenLastRadius,
            b.vramGpuBlurGenLastMode,
            b.vramGpuBlurGenLastStretch,
            b.vramRibbonBrushHooked ? "true" : "false",
            static_cast<unsigned long long>(vramRibbonSer),
            b.vramNaturalMediaMode,
            b.vramColorMixPaintMode,
            static_cast<unsigned long long>(vramColorMixWetDabs),
            b.vramColorMixingPct,
            b.vramColorMixPersistPct,
            b.vramColorMixLinkSliders ? "true" : "false",
            b.vramColorMixLastFgRgb & 0xFFFFFFu,
            b.vramColorMixLastPaintRgb & 0xFFFFFFu);
        {
            uint32_t emitted = 0;
            for (uint32_t i = 0; i < b.vramB1CallerCount && i < CounterSnapshot::kMaxB1Callers; ++i) {
                const auto& cur = b.vramB1Callers[i];
                uint64_t callerPrevFl = 0, callerPrevTl = 0;
                for (uint32_t j = 0; j < a.vramB1CallerCount && j < CounterSnapshot::kMaxB1Callers; ++j) {
                    if (a.vramB1Callers[j].rva == cur.rva) {
                        callerPrevFl = a.vramB1Callers[j].flushes;
                        callerPrevTl = a.vramB1Callers[j].tiles;
                        break;
                    }
                }
                const uint64_t dFl = Diff(cur.flushes, callerPrevFl);
                const uint64_t dTl = Diff(cur.tiles, callerPrevTl);
                if (dFl > 0) {
                    std::fprintf(f, "%s{\"rva\":\"0x%x\",\"flushes\":%llu,\"tiles\":%llu}",
                        emitted ? ", " : "", cur.rva,
                        static_cast<unsigned long long>(dFl),
                        static_cast<unsigned long long>(dTl));
                    ++emitted;
                }
            }
        }
        std::fprintf(f, "]\n  },\n  \"gpu_stages\": {\"measured\": %llu, \"total_us\": %.2f, \"avg_us\": {",
            static_cast<unsigned long long>(stageMeas), stageSumUs);
        for (size_t i = 0; i < GpuStageCount; ++i) {
            std::fprintf(f, "%s\"%s\": %.2f", i ? ", " : "", kStageNames[i], stageAvgUs[i]);
        }
        std::fprintf(f, "}},\n"
            "  \"pen\": {\n"
            "    \"contact_packets\": %llu, \"hover_updates\": %llu, \"downs\": %llu, \"contact_updates\": %llu, \"ups\": %llu,\n"
            "    \"history_samples\": %llu, \"eraser_packets\": %llu, \"errors\": %llu, \"non_pen_ignored\": %llu,\n"
            "    \"pressure_samples\": %llu, \"pressure_non_zero\": %llu, \"pressure_avg\": %.1f, \"pressure_min\": %u, \"pressure_max\": %u,\n"
            "    \"pressure_buckets\": [%llu, %llu, %llu, %llu],\n"
            "    \"tilt_samples\": %llu, \"max_abs_tilt\": %u, \"rotation_samples\": %llu\n"
            "  },\n"
            "  \"tip_cursor\": {\n"
            "    \"enabled\": %s, \"ready\": %s, \"width\": %u, \"height\": %u,\n"
            "    \"replaced\": %llu, \"builds\": %llu, \"cache_hits\": %llu, \"fallbacks\": %llu, \"boundary_deferrals\": %llu, \"hover_invalidations_skipped\": %llu, \"vector_cutoff_bypasses\": %llu\n"
            "  },\n"
            "  \"preview_queue\": {\n"
            "    \"enabled\": %s, \"enqueues\": %llu, \"native_starts\": %llu, \"cancels\": %llu, \"deferred_starts\": %llu, \"flushes\": %llu\n"
            "  },\n"
            "  \"liquify\": {\n"
            "    \"installed\": %s, \"enabled\": %s, \"avx2\": %s, \"gpu_ready\": %s, \"resolved_mask\": %u,\n"
            "    \"warp_bilinear\": %llu, \"warp_nearest\": %llu, \"apply_nearest\": %llu, \"gpu_warps\": %llu,\n"
            "    \"pixels\": %llu, \"t0_hits\": %llu, \"t0_misses\": %llu, \"fallbacks\": %llu\n"
            "  },\n"
            "  \"l2_semantic\": {\n"
            "    \"attempted\": %s, \"recognized\": %s, \"from_cache\": %s, \"module_mask\": %u, \"total_rvas\": %u\n"
            "  },\n"
            "  \"third_party_conflict_mask\": %u\n}\n",
            static_cast<unsigned long long>(penContact), static_cast<unsigned long long>(penHover),
            static_cast<unsigned long long>(penDowns), static_cast<unsigned long long>(penUpdates),
            static_cast<unsigned long long>(penUps), static_cast<unsigned long long>(penHist),
            static_cast<unsigned long long>(penEraser), static_cast<unsigned long long>(penErr),
            static_cast<unsigned long long>(penNonPen), static_cast<unsigned long long>(penPSamp),
            static_cast<unsigned long long>(penPNonZero), penPAvg,
            b.penLastStrokePressureMin, b.penLastStrokePressureMax,
            static_cast<unsigned long long>(penPBuckets[0]), static_cast<unsigned long long>(penPBuckets[1]),
            static_cast<unsigned long long>(penPBuckets[2]), static_cast<unsigned long long>(penPBuckets[3]),
            static_cast<unsigned long long>(penTilt), b.penLastStrokeMaxAbsTilt,
            static_cast<unsigned long long>(penRot),
            b.tipEnabled ? "true" : "false", b.tipReady ? "true" : "false", b.tipWidth, b.tipHeight,
            static_cast<unsigned long long>(tipRep), static_cast<unsigned long long>(tipBld),
            static_cast<unsigned long long>(tipCache), static_cast<unsigned long long>(tipFb),
            static_cast<unsigned long long>(tipDef), static_cast<unsigned long long>(tipHoverSkip),
            static_cast<unsigned long long>(tipCutoffByp),
            b.previewQueueEnabled ? "true" : "false",
            static_cast<unsigned long long>(prevEnq), static_cast<unsigned long long>(prevStart),
            static_cast<unsigned long long>(prevCan), static_cast<unsigned long long>(prevDef),
            static_cast<unsigned long long>(prevFl),
            b.liquifyInstalled ? "true" : "false", b.liquifyEnabled ? "true" : "false",
            b.liquifyAvx2 ? "true" : "false", b.liquifyGpuReady ? "true" : "false",
            b.liquifyResolvedMask,
            static_cast<unsigned long long>(liqBilinear), static_cast<unsigned long long>(liqNearest),
            static_cast<unsigned long long>(liqApply), static_cast<unsigned long long>(liqGpu),
            static_cast<unsigned long long>(liqPx), static_cast<unsigned long long>(liqT0Hits),
            static_cast<unsigned long long>(liqT0Misses), static_cast<unsigned long long>(liqFb),
            b.l2SemanticAttempted ? "true" : "false", b.l2SemanticRecognized ? "true" : "false",
            b.l2SemanticFromCache ? "true" : "false", b.l2SemanticModuleMask,
            b.l2SemanticTotalRvas, b.thirdPartyConflictMask);
        std::fclose(f);
        gWrittenStrokes.fetch_add(1, std::memory_order_relaxed);
    }

    // Determine dominant OwnerField miss reason
    const std::pair<const char*, uint64_t> misses[] = {
        {"zero_before", missZero}, {"not_fixed_paper", missFixed}, {"paperless", missPaperless},
        {"not_full_normal", missFull}, {"width_gt_128", missWide}, {"invalid_alpha", missAlpha}
    };
    const char* topMissName = "-";
    uint64_t topMissVal = 0;
    for (const auto& m : misses) {
        if (m.second > topMissVal) { topMissVal = m.second; topMissName = m.first; }
    }

    StrokeRow row{};
    row.seq = seq;
    row.durationMs = durationMs;
    row.vramDabs = vramDabs;
    row.vramPixels = vramPx;
    row.vramSyncs = vramSyncs;
    row.vramTileHitPct = vramHitPct;
    row.gpuBatches = gpuPub;
    row.gpuPixels = gpuPx;
    row.smallCpuBatches = smallOk;
    row.smallCpuPixels = smallPx;
    row.cpuFallback = cpuFb;
    row.timeouts = gpuTo;
    row.fieldHitPct = fieldPct;
    row.releaseTailMs = double(releaseTailUs) / 1000.0;
    row.penEvents = penContact ? penContact : penEv;
    row.penErrors = penErr;
    row.tipHoverSkipped = tipHoverSkip;
    row.previewDeferred = prevDef;
    row.topFlush = topFlushVal ? (std::string(kFlushNames[topFlushIdx]) + "(" + std::to_string(topFlushVal) + ")") : "-";
    row.topFieldMiss = topMissVal ? (std::string(topMissName) + "(" + std::to_string(topMissVal) + ")") : "-";
    row.jsonFile = fileNameA;

    gRecentRows.push_back(std::move(row));
    while (gRecentRows.size() > kMaxSummaryRows) gRecentRows.pop_front();

    wchar_t mdPath[MAX_PATH]{};
    swprintf_s(mdPath, L"%s\\latest_summary.md", dir);
    FILE* md = nullptr;
    if (_wfopen_s(&md, mdPath, L"wb") == 0 && md) {
        std::fprintf(md, "# Tier 2 Passive Stroke Telemetry (%s, PID %lu)\n\n", gBuildTag, pid);
        std::fprintf(md, "Updated: `%s` | Directory: `%%LOCALAPPDATA%%\\CSPPlus\\bench`\n\n", utc);
        std::fprintf(md, "| # | Active(ms) | Tail(ms) | VRAM Dabs | VRAM Mpx | VRAM Syncs | TileHit%% | P1 GPU | SmallCPU | Fallback | T/O | Pen | File |\n");
        std::fprintf(md, "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---|\n");
        for (const auto& r : gRecentRows) {
            std::fprintf(md, "| %llu | %llu | %.1f | %llu | %.2f | %llu | %.1f%% | %llu | %llu | %llu | %llu | %llu | `%s` |\n",
                         static_cast<unsigned long long>(r.seq),
                         static_cast<unsigned long long>(r.durationMs),
                         r.releaseTailMs,
                         static_cast<unsigned long long>(r.vramDabs),
                         double(r.vramPixels) / 1e6,
                         static_cast<unsigned long long>(r.vramSyncs),
                         r.vramTileHitPct,
                         static_cast<unsigned long long>(r.gpuBatches),
                         static_cast<unsigned long long>(r.smallCpuBatches),
                         static_cast<unsigned long long>(r.cpuFallback),
                         static_cast<unsigned long long>(r.timeouts),
                         static_cast<unsigned long long>(r.penEvents),
                         r.jsonFile.c_str());
        }
        if (penContact > 0 || penErr > 0 || tipHoverSkip > 0 || prevDef > 0 || prevEnq > 0) {
            std::fprintf(md, "\n## Latest Stroke (#%llu) Phase 3 Telemetry\n\n", static_cast<unsigned long long>(seq));
            if (penContact > 0 || penErr > 0) {
                std::fprintf(md, "- **Tablet PC Pen**: contact=`%llu` (downs=`%llu`, updates=`%llu`, ups=`%llu`, history=`%llu`, hover=`%llu`), errors=`%llu`, non_pen_ignored=`%llu`, pressure=`%u..%u` (avg `%.1f`, buckets `[%llu,%llu,%llu,%llu]`), tilt_samples=`%llu` (max `%u`°), rotation_samples=`%llu`\n",
                             static_cast<unsigned long long>(penContact), static_cast<unsigned long long>(penDowns),
                             static_cast<unsigned long long>(penUpdates), static_cast<unsigned long long>(penUps),
                             static_cast<unsigned long long>(penHist), static_cast<unsigned long long>(penHover),
                             static_cast<unsigned long long>(penErr), static_cast<unsigned long long>(penNonPen),
                             b.penLastStrokePressureMin, b.penLastStrokePressureMax, penPAvg,
                             static_cast<unsigned long long>(penPBuckets[0]), static_cast<unsigned long long>(penPBuckets[1]),
                             static_cast<unsigned long long>(penPBuckets[2]), static_cast<unsigned long long>(penPBuckets[3]),
                             static_cast<unsigned long long>(penTilt), b.penLastStrokeMaxAbsTilt,
                             static_cast<unsigned long long>(penRot));
            }
            if (b.tipEnabled || tipHoverSkip > 0 || tipRep > 0) {
                std::fprintf(md, "- **TipCursor**: enabled=`%s`, ready=`%s`, size=`%ux%u`, replaced=`%llu`, builds=`%llu`, fallbacks=`%llu`, hover_invalidations_skipped=`%llu`\n",
                             b.tipEnabled ? "true" : "false", b.tipReady ? "true" : "false", b.tipWidth, b.tipHeight,
                             static_cast<unsigned long long>(tipRep), static_cast<unsigned long long>(tipBld),
                             static_cast<unsigned long long>(tipFb), static_cast<unsigned long long>(tipHoverSkip));
            }
            if (b.previewQueueEnabled || prevEnq > 0 || prevDef > 0) {
                std::fprintf(md, "- **PreviewQueue**: enabled=`%s`, enqueues=`%llu`, native_starts=`%llu`, deferred_starts=`%llu`, flushes=`%llu`, cancels=`%llu`\n",
                             b.previewQueueEnabled ? "true" : "false",
                             static_cast<unsigned long long>(prevEnq), static_cast<unsigned long long>(prevStart),
                             static_cast<unsigned long long>(prevDef), static_cast<unsigned long long>(prevFl),
                             static_cast<unsigned long long>(prevCan));
            }
        }
        if (stageMeas > 0) {
            std::fprintf(md, "\n## Latest Stroke (#%llu) 9-Stage GPU Breakdown (`measured=%llu`, `total=%.1f us/batch`)\n\n",
                         static_cast<unsigned long long>(seq), static_cast<unsigned long long>(stageMeas), stageSumUs);
            std::fprintf(md, "| Stage | Avg (us) | Share |\n|---|---:|---:|\n");
            for (size_t i = 0; i < GpuStageCount; ++i) {
                const double pct = stageSumUs > 0.0 ? (100.0 * stageAvgUs[i] / stageSumUs) : 0.0;
                std::fprintf(md, "| `%s` | %.2f | %.1f%% |\n", kStageNames[i], stageAvgUs[i], pct);
            }
        }
        std::fclose(md);
    }
}

void WatcherThread() noexcept {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    CounterSnapshot baseline{};
    bool hasBaseline = false;
    bool inStroke = false;
    uint64_t seenPulse = 0;
    uint64_t strokeStartTick = 0;
    uint64_t strokeSeq = 0;

    for (;;) {
        Sleep(100);
        if (!gEnabled.load(std::memory_order_acquire)) {
            inStroke = false;
            hasBaseline = false;
            continue;
        }
        SnapshotProvider provider = nullptr;
        {
            std::lock_guard<std::mutex> lock(gControlMutex);
            provider = gProvider;
        }
        if (!provider) continue;

        const uint64_t pulse = gActivityPulse.load(std::memory_order_acquire);
        const uint64_t now = GetTickCount64();

        if (!hasBaseline) {
            if (provider(baseline)) {
                hasBaseline = true;
                seenPulse = pulse;
            }
            continue;
        }

        if (pulse != seenPulse) {
            if (!inStroke) {
                inStroke = true;
                strokeStartTick = gLastActivityTick.load(std::memory_order_acquire);
                if (!strokeStartTick || strokeStartTick > now) strokeStartTick = now;
            }
            seenPulse = pulse;
            continue;
        }

        if (inStroke) {
            const uint64_t lastTick = gLastActivityTick.load(std::memory_order_acquire);
            if (now >= lastTick && (now - lastTick) >= 650ULL) {
                CounterSnapshot after{};
                if (provider(after)) {
                    wchar_t dir[MAX_PATH]{};
                    if (EnsureBenchDir(dir) && !DisabledBySentinel(dir)) {
                        const uint64_t durationMs = lastTick >= strokeStartTick ? (lastTick - strokeStartTick) : 0ULL;
                        const uint64_t tailUs = gLastReleaseTailUs.exchange(0, std::memory_order_acq_rel);
                        WriteStrokeReport(dir, ++strokeSeq, durationMs, baseline, after, tailUs);
                    }
                    baseline = after;
                }
                inStroke = false;
            }
        } else {
            // Keep pre-stroke baseline fresh while completely idle.
            CounterSnapshot fresh{};
            if (provider(fresh)) baseline = fresh;
        }
    }
}

} // namespace

void Configure(SnapshotProvider provider, const char* buildTag) noexcept {
    std::lock_guard<std::mutex> lock(gControlMutex);
    gProvider = provider;
    if (buildTag && *buildTag) {
        std::snprintf(gBuildTag, sizeof(gBuildTag), "%s", buildTag);
    }
}

void SetEnabled(bool enabled) noexcept {
    gEnabled.store(enabled, std::memory_order_release);
    if (!enabled) return;
    std::lock_guard<std::mutex> lock(gControlMutex);
    if (!gThreadStarted) {
        try {
            std::thread(WatcherThread).detach();
            gThreadStarted = true;
        } catch (...) {}
    }
}

bool Enabled() noexcept {
    return gEnabled.load(std::memory_order_acquire);
}

void NotifyActivity() noexcept {
    gLastActivityTick.store(GetTickCount64(), std::memory_order_relaxed);
    gActivityPulse.fetch_add(1, std::memory_order_release);
}

void NotifyReleaseTailUs(uint64_t tailUs) noexcept {
    gLastReleaseTailUs.store(tailUs, std::memory_order_release);
}

uint64_t WrittenStrokes() noexcept {
    return gWrittenStrokes.load(std::memory_order_relaxed);
}

} // namespace BrushLabTelemetry
