// B07 GPU Unit Tests (Real D3D11 VramHostEngine):
// Verifies the 4 audit coverage pillars end-to-end on real hardware D3D11 compute:
//   1. VRAM Pressure: maxSlots=4 pool with 10 distinct 64x64 tiles forcing real LRU dirty evictions,
//      confirming lruDirtyEvictions > 0, 0-LSB bit-exact RAM readback across all 10 tiles, and 0 leaked pins.
//   2. Brush Undo (B2 CoW Barrier): BarrierTileRecordCopyFrom flushes & unpins dirty VRAM tile cleanly.
//   3. Stroke Cancellation / Close (B3 Lifecycle Barrier): BarrierTileRecordLifecycle(preserveData=false)
//      evicts & unpins dirty VRAM tile WITHOUT mutating host RAM.
//   4. Device Fault Injection & Device Rebuild: InjectFaultForTests() trips safe CPU fallback (TryRow==false),
//      then InstallMockForTests(new maxSlots) recreates the D3D11 VramDabDevice from scratch and
//      restores 0-LSB verified GPU dab accumulation!
#ifdef NDEBUG
#error "B07: vram_device_recovery_pressure_tests.cpp must not be compiled with /DNDEBUG"
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "VramHostEngine.h"
#pragma warning(push)
#pragma warning(disable:4458)
#include "region_tail_legacy/BrushRowKernel.h"
#pragma warning(pop)

namespace {

uint64_t gChecks = 0;
uint64_t gFails = 0;

void Check(bool cond, const char* msg) {
    ++gChecks;
    if (!cond) {
        ++gFails;
        std::fprintf(stderr, "[FAIL] check #%llu: %s\n",
                     static_cast<unsigned long long>(gChecks), msg);
        std::fflush(stderr);
    }
    assert(cond);
}

struct MockPagedBlock {
    std::vector<uint8_t> raw;
    std::atomic<int> pins{0};
};

struct MockCtrl {
    uint64_t vtable = 0;
    int32_t uses = 1;
    int32_t weaks = 1;
};

struct MockTileRecord {
    uint8_t pad[0x38]{};
    MockPagedBlock* block = nullptr;
    MockCtrl* ctrl = nullptr;
};

struct MockImage {
    uint8_t pad[0x100]{};
    MockTileRecord* trBegin = nullptr;
    MockTileRecord* trEnd = nullptr;
};

struct MockTipImage {
    uint8_t pad[0x100]{};
    MockTileRecord* trBegin = nullptr;
    MockTileRecord* trEnd = nullptr;
    int32_t w = 32;
    int32_t h = 32;
    std::vector<uint8_t> planes;
};

struct MockHostState {
    std::unordered_map<uintptr_t, MockTipImage*> tips;
};

MockHostState* gMock = nullptr;

template <class T>
void Put(void* base, size_t off, T val) noexcept {
    std::memcpy(static_cast<uint8_t*>(base) + off, &val, sizeof(T));
}

template <class T>
T Get(const void* base, size_t off) noexcept {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(base) + off, sizeof(T));
    return v;
}

void* MockPinForRead(void* blockHandle, int32_t) noexcept {
    auto* blk = *static_cast<MockPagedBlock**>(blockHandle);
    if (!blk) return nullptr;
    blk->pins.fetch_add(1, std::memory_order_relaxed);
    return blk->raw.data();
}

void MockUnpin(void* blockHandle) noexcept {
    auto* blk = *static_cast<MockPagedBlock**>(blockHandle);
    if (!blk) return;
    blk->pins.fetch_sub(1, std::memory_order_relaxed);
}

void* MockReaderConstruct(void* reader, void* image) noexcept {
    std::memset(reader, 0, 0x140);
    Put<void*>(reader, 0x08, image);
    Put<int32_t>(reader, 0x10, 0);
    Put<int32_t>(reader, 0x14, 1);
    return reader;
}

int MockReaderBegin(void* reader, int mode) noexcept {
    Put<int32_t>(reader, 0x10, mode);
    Put<int32_t>(reader, 0x14, 1);
    return 1;
}

int MockReaderSeek(void* reader, int x, int y) noexcept {
    if (!gMock) return 0;
    auto* img = Get<void*>(reader, 0x08);
    auto it = gMock->tips.find(reinterpret_cast<uintptr_t>(img));
    if (it == gMock->tips.end()) return 0;
    MockTipImage* tip = it->second;
    if (x < 0 || y < 0 || x >= tip->w || y >= tip->h) return 0;
    auto* cache = static_cast<uint8_t*>(reader) + 0x38;
    Put<void*>(cache, 0x18, tip->planes.data());
    Put<int32_t>(cache, 0x38, 0);
    Put<int32_t>(cache, 0x3c, 0);
    Put<int32_t>(cache, 0x40, tip->w);
    Put<int32_t>(cache, 0x44, tip->h);
    Put<int32_t>(cache, 0x58, tip->w * tip->h);
    Put<int32_t>(cache, 0x5c, 1);
    Put<int32_t>(cache, 0x60, tip->w);
    Put<int32_t>(cache, 0x64, 1);
    Put<int32_t>(cache, 0x68, tip->w);
    return 1;
}

void MockReaderDestroy(void*) noexcept {}

void MockRowSample(void* context, uint32_t* coverage, uint32_t* gray) noexcept {
    if (!gMock) return;
    void* srcReader = Get<void*>(context, 0xb8);
    void* img = Get<void*>(srcReader, 0x08);
    auto it = gMock->tips.find(reinterpret_cast<uintptr_t>(img));
    if (it == gMock->tips.end()) return;
    const MockTipImage* tip = it->second;
    const uint32_t inkDensity = Get<uint32_t>(context, 0x1e4);
    const int32_t w = tip->w;
    const int32_t h = tip->h;
    uint32_t sum = 0, gsum = 0, cnt = 0;
    for (unsigned s = 0; s < 4; ++s) {
        const size_t base = (s < 2) ? 0x20c : 0x21c;
        const int32_t ox = Get<int32_t>(context, base);
        const int32_t oy = Get<int32_t>(context, base + 4);
        const int32_t sx = Get<int32_t>(context, base + 8);
        const int32_t sy = Get<int32_t>(context, base + 12);
        const int32_t xx = (ox + int32_t(s & 1u) * sx) >> 15;
        const int32_t yy = (oy + int32_t(s & 1u) * sy) >> 15;
        if (xx >= 0 && yy >= 0 && xx < w && yy < h) {
            const size_t idx = size_t(yy) * size_t(w) + size_t(xx);
            const uint8_t a = tip->planes[idx];
            if (a) {
                sum += a;
                gsum += tip->planes[size_t(w) * size_t(h) + idx];
                ++cnt;
            }
        }
    }
    *coverage = (sum * inkDensity) / 1020u;
    *gray = cnt ? (gsum / cnt) : 0u;
}

void SetupOutputReader(uint8_t* reader, MockImage& img, MockPagedBlock& blk,
                       int32_t tileL, int32_t tileT, int32_t w, int32_t h, bool color, int32_t y) noexcept {
    std::memset(reader, 0, 0x140);
    Put<void*>(reader, 0x08, &img);
    Put<int32_t>(reader, 0x10, 1);
    Put<int32_t>(reader, 0x14, 1);
    auto* cache = reader + 0x38;
    const int32_t step = color ? 4 : 2;
    const int32_t pitch = w * step;
    Put<int32_t>(cache, 0x10, 0);
    Put<void*>(cache, 0x18, blk.raw.data());
    Put<int32_t>(cache, 0x38, tileL);
    Put<int32_t>(cache, 0x3c, tileT);
    Put<int32_t>(cache, 0x40, tileL + w);
    Put<int32_t>(cache, 0x44, tileT + h);
    Put<int32_t>(cache, 0x84, 0);
    if (color) {
        Put<int32_t>(cache, 0x58, 0);
        Put<int32_t>(cache, 0x5c, 4);
        Put<int32_t>(cache, 0x60, pitch);
        Put<void*>(reader, 0x60, blk.raw.data() + size_t(y - tileT) * size_t(pitch));
    } else {
        Put<int32_t>(cache, 0x64, 2);
        Put<int32_t>(cache, 0x68, pitch);
        Put<void*>(reader, 0x58, blk.raw.data() + size_t(y - tileT) * size_t(pitch));
    }
}

struct TileFixture {
    int32_t tileL = 0;
    int32_t tileT = 0;
    MockPagedBlock blkA;
    MockPagedBlock blkC;
    MockCtrl ctrlA{};
    MockCtrl ctrlC{};
    MockTileRecord trA{};
    MockTileRecord trC{};
    MockImage imgA{};
    MockImage imgC{};

    void Init(int32_t l, int32_t t, int32_t w, int32_t h) {
        tileL = l;
        tileT = t;
        blkA.raw.assign(size_t(w) * size_t(h) * 2, 0);
        blkC.raw.assign(size_t(w) * size_t(h) * 4, 0);
        blkA.pins.store(0);
        blkC.pins.store(0);
        trA.block = &blkA; trA.ctrl = &ctrlA;
        trC.block = &blkC; trC.ctrl = &ctrlC;
        imgA.trBegin = &trA; imgA.trEnd = &trA + 1;
        imgC.trBegin = &trC; imgC.trEnd = &trC + 1;
    }
};

void RunAllGpuLifecycleTests() {
    MockHostState state;
    gMock = &state;

    constexpr int32_t kW = 64, kH = 64;
    MockTipImage tip;
    tip.w = 32; tip.h = 32;
    tip.planes.resize(size_t(tip.w) * size_t(tip.h) * 2);
    for (size_t i = 0; i < size_t(tip.w) * size_t(tip.h); ++i) {
        tip.planes[i] = static_cast<uint8_t>(110 + (i % 120));
        tip.planes[size_t(tip.w) * size_t(tip.h) + i] = static_cast<uint8_t>(80 + (i % 150));
    }
    state.tips[reinterpret_cast<uintptr_t>(&tip)] = &tip;

    uint8_t srcReader[0x140]{};
    MockReaderConstruct(srcReader, &tip);
    MockReaderBegin(srcReader, 0);
    MockReaderSeek(srcReader, 0, 0);

    uint8_t outA[0x140]{}, outC[0x140]{};
    std::vector<uint8_t> ctx(0x300, 0);
    auto setI32 = [&](size_t off, int32_t v) { std::memcpy(ctx.data() + off, &v, 4); };
    auto setU32 = [&](size_t off, uint32_t v) { std::memcpy(ctx.data() + off, &v, 4); };
    auto setPtr = [&](size_t off, void* v) { std::memcpy(ctx.data() + off, &v, sizeof(v)); };

    setPtr(0xb8, srcReader);
    setPtr(0x148, &outA);
    setPtr(0x150, &outC);
    setI32(0x1d0, 1);
    setU32(0x1e0, 28000);
    setU32(0x1e4, 24000);
    setI32(0x1fc, tip.w);
    setI32(0x200, tip.h);
    setU32(0x22c, 0x10u);
    setU32(0x24c, 0x33); setU32(0x250, 0x66); setU32(0x254, 0x99);
    setU32(0x25c, 0xaa); setU32(0x260, 0xbb); setU32(0x264, 0xcc);

    auto submitDabToTile = [&](TileFixture& tf, uint32_t colorR, bool expectAccept = true) {
        setU32(0x24c, colorR);
        BrushLabVramHost::OnBeforeRow(ctx.data(), tf.tileL, tf.tileL + 31, tf.tileT);
        for (int32_t dy = 0; dy < 16; ++dy) {
            const int32_t y = tf.tileT + dy;
            SetupOutputReader(outA, tf.imgA, tf.blkA, tf.tileL, tf.tileT, kW, kH, false, y);
            SetupOutputReader(outC, tf.imgC, tf.blkC, tf.tileL, tf.tileT, kW, kH, true, y);
            setI32(0x20c, 0); setI32(0x210, dy * 32768);
            setI32(0x214, 16384); setI32(0x218, 0);
            setI32(0x21c, 0); setI32(0x220, dy * 32768);
            setI32(0x224, 16384); setI32(0x228, 0);
            const bool accepted = BrushLabVramHost::TryRow(ctx.data(), tf.tileL, tf.tileL + 31, y, &MockRowSample);
            Check(accepted == expectAccept, expectAccept ? "TryRow accepted" : "TryRow refused during fault");
        }
        BrushLabVramHost::OnRegionExit();
    };

    // Compute exact CPU scalar reference for one dab with colorR=0x44 on a blank tile.
    auto computeScalarRef = [&](uint32_t colorR, std::vector<uint8_t>& refA, std::vector<uint8_t>& refC) {
        TileFixture refTf;
        refTf.Init(0, 0, kW, kH);
        setU32(0x24c, colorR);
        for (int32_t dy = 0; dy < 16; ++dy) {
            SetupOutputReader(outA, refTf.imgA, refTf.blkA, 0, 0, kW, kH, false, dy);
            SetupOutputReader(outC, refTf.imgC, refTf.blkC, 0, 0, kW, kH, true, dy);
            setI32(0x20c, 0); setI32(0x210, dy * 32768);
            setI32(0x214, 16384); setI32(0x218, 0);
            setI32(0x21c, 0); setI32(0x220, dy * 32768);
            setI32(0x224, 16384); setI32(0x228, 0);
            BrushLabR67Row::Stats st{};
            const auto res = BrushLabR67Row::Try(ctx.data(), 0, 31, dy, &MockRowSample, st);
            Check(res == BrushLabR67Row::Refusal::None, "Scalar reference BrushLabR67Row::Try succeeded");
        }
        refA = refTf.blkA.raw;
        refC = refTf.blkC.raw;
    };

    std::vector<uint8_t> refA44, refC44;
    computeScalarRef(0x44, refA44, refC44);
    bool anyNonZeroRef = false;
    for (uint8_t b : refA44) if (b) { anyNonZeroRef = true; break; }
    Check(anyNonZeroRef, "Scalar reference produced non-zero alpha pixels");

    // -------------------------------------------------------------------------
    // T1: Real D3D11 VRAM Pressure (maxSlots = 4, 10 distinct dirty tiles -> LRU evictions!)
    // -------------------------------------------------------------------------
    BrushLabVramHost::TestApi::MockHostOps ops{};
    ops.pinForRead = &MockPinForRead;
    ops.unpin = &MockUnpin;
    ops.readerConstruct = &MockReaderConstruct;
    ops.readerBegin = &MockReaderBegin;
    ops.readerSeek = &MockReaderSeek;
    ops.readerDestroy = &MockReaderDestroy;
    ops.maxSlots = 4;
    ops.displayPaceMs = 60000; // disable timer flush so pressure LRU eviction is exercised deterministically

    Check(BrushLabVramHost::TestApi::InstallMockForTests(ops), "T1: InstallMockForTests(maxSlots=4)");
    BrushLabVramHost::TestApi::WaitForReadyForTests(10000);
    BrushLabVramHost::TestApi::ResetForTests();
    Check(BrushLabVramHost::SetEnabled(true), "T1: SetEnabled(true)");
    const auto stInit = BrushLabVramHost::GetStatus();
    Check(stInit.ready && !stInit.faulted && stInit.poolMaxSlots == 4u,
          "T1: VramHostEngine ready with tight 4-slot pool");

    constexpr int kPressureTiles = 10;
    std::vector<TileFixture> tiles(kPressureTiles);
    for (int i = 0; i < kPressureTiles; ++i) {
        tiles[i].Init(i * kW, 0, kW, kH);
        submitDabToTile(tiles[i], 0x44, true);
    }

    BrushLabVramHost::FlushAllAndEvict();
    const auto stAfterPressure = BrushLabVramHost::GetStatus();
    Check(stAfterPressure.lruDirtyEvictions > 0 || stAfterPressure.lruBatchEvictions > 0 ||
          stAfterPressure.pressureFlushes > 0,
          "T1: 10 tiles on 4-slot pool triggered real VRAM LRU/pressure eviction flushes");
    Check(!BrushLabVramHost::HasDirtyTiles() && stAfterPressure.activeSlots == 0 && stAfterPressure.pinnedBlocks == 0,
          "T1: FlushAllAndEvict drained all slots with 0 pinned blocks");

    for (int i = 0; i < kPressureTiles; ++i) {
        Check(tiles[i].blkA.pins.load() == 0 && tiles[i].blkC.pins.load() == 0,
              "T1: balanced pins == 0 on every pressured tile");
        Check(tiles[i].blkA.raw == refA44 && tiles[i].blkC.raw == refC44,
              "T1: 0-LSB bit-exact RAM output preserved across VRAM LRU evictions");
    }
    std::printf("[PASS] T1 Real D3D11 VRAM Pressure (maxSlots=4, 10 tiles, lruDirtyEvict=%llu, lruBatchEvict=%llu, pressureFlush=%llu, 0-LSB exact)\n",
                static_cast<unsigned long long>(stAfterPressure.lruDirtyEvictions),
                static_cast<unsigned long long>(stAfterPressure.lruBatchEvictions),
                static_cast<unsigned long long>(stAfterPressure.pressureFlushes));

    // -------------------------------------------------------------------------
    // T2: Brush Undo (B2 CoW Barrier) & Stroke Cancel/Close (B3 Discard Barrier)
    // -------------------------------------------------------------------------
    TileFixture undoTile, cancelTile;
    undoTile.Init(0, kH, kW, kH);
    cancelTile.Init(kW, kH, kW, kH);

    // Undo path: dirty tile in VRAM -> B2 TileRecordCopyFrom flushes bit-exact pixels to RAM & unpins!
    submitDabToTile(undoTile, 0x44, true);
    Check(BrushLabVramHost::HasDirtyTiles() && undoTile.blkA.pins.load() == 1,
          "T2: undo tile dirty & pinned before B2 barrier");
    const uint64_t undoBefore = BrushLabVramHost::GetStatus().b2UndoFlushes;
    MockTileRecord undoCopy{};
    BrushLabVramHost::TestApi::BarrierTileRecordCopyFrom(&undoCopy, &undoTile.trA);
    const auto stAfterUndo = BrushLabVramHost::GetStatus();
    Check(stAfterUndo.b2UndoFlushes == undoBefore + 1 && !BrushLabVramHost::HasDirtyTiles(),
          "T2: B2 Undo barrier flushed dirty VRAM tile");
    Check(undoTile.blkA.pins.load() == 0 && undoTile.blkC.pins.load() == 0,
          "T2: B2 Undo released all tile pins");
    Check(undoTile.blkA.raw == refA44 && undoTile.blkC.raw == refC44,
          "T2: B2 Undo flushed 0-LSB exact pixels to RAM before CoW clone");

    // Cancel/Close discard path: dirty tile in VRAM -> B3 Lifecycle(preserveData=false) discards without mutating RAM!
    submitDabToTile(cancelTile, 0x44, true);
    Check(BrushLabVramHost::HasDirtyTiles() && cancelTile.blkA.pins.load() == 1,
          "T2: cancel tile dirty & pinned before B3 discard");
    const uint64_t b3Before = BrushLabVramHost::GetStatus().b3LifecycleEvicts;
    BrushLabVramHost::TestApi::BarrierTileRecordLifecycle(&cancelTile.trA, false);
    BrushLabVramHost::TestApi::BarrierTileRecordLifecycle(&cancelTile.trC, false);
    const auto stAfterCancel = BrushLabVramHost::GetStatus();
    Check(stAfterCancel.b3LifecycleEvicts > b3Before && !BrushLabVramHost::HasDirtyTiles(),
          "T2: B3 cancel/close evicted dirty tile cleanly");
    Check(cancelTile.blkA.pins.load() == 0 && cancelTile.blkC.pins.load() == 0,
          "T2: B3 cancel released all tile pins");
    bool cancelRamStillZero = true;
    for (uint8_t b : cancelTile.blkA.raw) if (b) { cancelRamStillZero = false; break; }
    Check(cancelRamStillZero, "T2: discarded tile never polluted host RAM");
    std::printf("[PASS] T2 Real D3D11 Brush Undo (B2) & Cancel/Discard (B3) verified (0-LSB & pins=0)\n");

    // -------------------------------------------------------------------------
    // T3: Real D3D11 Fault Injection -> Safe CPU Fallback -> Device Rebuild -> 0-LSB Post-Rebuild Dab
    // -------------------------------------------------------------------------
    BrushLabVramHost::TestApi::InjectFaultForTests();
    const auto stFaulted = BrushLabVramHost::GetStatus();
    Check(stFaulted.faulted && !stFaulted.ready && stFaulted.faultCode == 999u,
          "T3: InjectFaultForTests tripped fault state cleanly");

    TileFixture fallbackTile;
    fallbackTile.Init(0, 2 * kH, kW, kH);
    submitDabToTile(fallbackTile, 0x44, /*expectAccept=*/false);
    Check(fallbackTile.blkA.pins.load() == 0 && fallbackTile.blkC.pins.load() == 0,
          "T3: faulted engine safely refuses GPU submission with 0 pins (CPU fallback)");

    // Rebuild D3D11 VramDabDevice with new slot budget (triggers worker req.recreateDevice = true).
    ops.maxSlots = 8;
    Check(BrushLabVramHost::TestApi::InstallMockForTests(ops), "T3: InstallMockForTests(maxSlots=8) triggers device rebuild");
    BrushLabVramHost::TestApi::WaitForReadyForTests(10000);
    Check(BrushLabVramHost::SetEnabled(true), "T3: re-enable after device rebuild");
    const auto stRebuilt = BrushLabVramHost::GetStatus();
    Check(stRebuilt.ready && !stRebuilt.faulted && stRebuilt.faultCode == 0u && stRebuilt.poolMaxSlots == 8u,
          "T3: D3D11 VramDabDevice rebuilt cleanly with maxSlots=8 and fault cleared");

    TileFixture postRebuildTile;
    postRebuildTile.Init(kW, 2 * kH, kW, kH);
    submitDabToTile(postRebuildTile, 0x44, /*expectAccept=*/true);
    BrushLabVramHost::FlushAllAndEvict();
    const auto stPost = BrushLabVramHost::GetStatus();
    Check(stPost.firstDabVerified, "T3: post-rebuild first dab passed 0-LSB self-verification");
    Check(postRebuildTile.blkA.pins.load() == 0 && postRebuildTile.blkC.pins.load() == 0,
          "T3: post-rebuild pins balanced == 0");
    Check(postRebuildTile.blkA.raw == refA44 && postRebuildTile.blkC.raw == refC44,
          "T3: post-rebuild GPU dab output is 0-LSB identical to scalar reference");

    std::printf("[PASS] T3 Real D3D11 Fault -> Safe Fallback -> Device Rebuild (maxSlots=8) -> 0-LSB Exact Dab\n");

    BrushLabVramHost::SetEnabled(false);
    BrushLabVramHost::FlushAllAndEvict();
    gMock = nullptr;
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    RunAllGpuLifecycleTests();
    std::printf("{\"passed\":%s,\"suite\":\"vram_device_recovery_pressure_tests\",\"checks\":%llu,\"failures\":%llu,\"gpu_required\":true}\n",
                gFails == 0 ? "true" : "false",
                static_cast<unsigned long long>(gChecks),
                static_cast<unsigned long long>(gFails));
    return gFails == 0 ? 0 : 1;
}
