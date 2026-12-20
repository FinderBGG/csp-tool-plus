// B07 CPU Unit Tests (GPU-free):
// Covers VramTilePool, VramWetTilePool, PlanTipCacheBind, MakeBudgetForTier, and SSE2 pack/unpack:
//   1. Brush Undo / CoW backing-change flush-before-rebind semantics
//   2. Stroke Cancellation (DiscardAllDirty without mutating host RAM)
//   3. VRAM Pressure (byte-cap slot normalization, single & batched LRU eviction with protected slots,
//      32-slot tip-cache LRU + byte-budget eviction, multi-tier budget scaling)
//   4. Device Rebuild state reset contract (ResetAll clean re-acquisition)
//   5. SSE2 PackHostTileToPixels / UnpackRowBandToHostTile 0-LSB round-trip
//   6. Explicit /UNDEBUG assertion liveness guard + --assert-negative-control mode.
#ifdef NDEBUG
#error "B07: vram_lifecycle_pressure_tests.cpp must not be compiled with /DNDEBUG"
#endif

#include <windows.h>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "VramTilePool.h"
#include "VramDabDevice.h"

namespace {

using namespace BrushLabVram;

uint64_t gChecks = 0;

void Check(bool cond, const char* msg) {
    ++gChecks;
    if (!cond) {
        std::fprintf(stderr, "[FAIL] check #%llu: %s\n",
                     static_cast<unsigned long long>(gChecks), msg);
        std::fflush(stderr);
        std::exit(1);
    }
    assert(cond);
}

struct MockTileBacking {
    uint32_t w = 64;
    uint32_t h = 64;
    std::vector<uint16_t> alpha;
    std::vector<uint32_t> color;
    uintptr_t alphaBlock = 0;
    uintptr_t colorBlock = 0;
    uint32_t gen = 1;

    MockTileBacking(uint32_t width, uint32_t height, uintptr_t aBlk, uintptr_t cBlk, uint32_t generation = 1)
        : w(width), h(height), alpha(size_t(width) * height, 0), color(size_t(width) * height, 0),
          alphaBlock(aBlk), colorBlock(cBlk), gen(generation) {}

    HostTileView View() noexcept {
        HostTileView v{};
        v.alphaData = reinterpret_cast<uint8_t*>(alpha.data());
        v.alphaPitch = int32_t(w * sizeof(uint16_t));
        v.colorData = reinterpret_cast<uint8_t*>(color.data());
        v.colorPitch = int32_t(w * sizeof(uint32_t));
        v.alphaBlock = alphaBlock;
        v.colorBlock = colorBlock;
        v.alphaGen = gen;
        v.colorGen = gen;
        return v;
    }
};

// Test 1: VRAM Pressure — byte-cap normalization, tier scaling, single & batched LRU eviction,
// dirty eviction flush callback, and 32-slot tip-cache LRU + byte-budget eviction.
void TestVramPressureAndLruEviction() {
    // 1a. PoolConfig byte-cap normalization (256x256x8B = 512 KB/slot -> 2 MB cap => max 4 slots)
    PoolConfig cfg{};
    cfg.maxTileWidth = 256;
    cfg.maxTileHeight = 256;
    cfg.maxSlots = 128;
    cfg.maxVramBytes = 2ULL * 1024ULL * 1024ULL;
    VramTilePool pool(cfg);
    Check(pool.MaxSlots() == 4u, "T1a: PoolConfig::Normalize clamps maxSlots to 4 under 2MB cap");
    Check(pool.TotalPoolBytes() == 2ULL * 1024ULL * 1024ULL, "T1a: TotalPoolBytes == 2MB");

    // 1b. Multi-tier budget scaling (Low / Medium / High GPU VRAM)
    const auto bLow = MakeBudgetForTier(0, 2ULL << 30);
    const auto bMid = MakeBudgetForTier(1, 4ULL << 30);
    const auto bHigh = MakeBudgetForTier(2, 12ULL << 30);
    Check(bLow.maxSlots == 256 && bMid.maxSlots == 512 && bHigh.maxSlots == 1024,
          "T1b: tiered maxSlots scaling 256/512/1024");
    Check(bLow.tipCacheMaxBytes < bMid.tipCacheMaxBytes && bMid.tipCacheMaxBytes < bHigh.tipCacheMaxBytes,
          "T1b: tiered tipCacheMaxBytes strictly increasing");

    // 1c. Single-slot LRU eviction under pressure flushes oldest dirty victim BEFORE rebinding.
    std::vector<MockTileBacking> tiles;
    tiles.reserve(6);
    for (uint32_t i = 0; i < 6; ++i) {
        tiles.emplace_back(64, 64, 0xA000u + i * 2u, 0xA001u + i * 2u, 1u);
    }
    std::vector<uint32_t> flushedVictims;
    auto onEvict = [&](uint32_t slotIdx) {
        flushedVictims.push_back(slotIdx);
        // Simulate writeback into victim's host backing before unbind.
        const auto& s = pool.Slot(slotIdx);
        Check(s.occupied && s.dirty, "T1c: eviction callback invoked while victim still bound & dirty");
        auto* a = reinterpret_cast<uint16_t*>(s.host.alphaData);
        a[0] = static_cast<uint16_t>(0x1000u + slotIdx);
        pool.MarkClean(slotIdx);
    };

    for (uint32_t i = 0; i < 4; ++i) {
        TileKey k{0x1000u, 0x2000u, int32_t(i * 64), 0, 64, 64};
        bool miss = false;
        const int32_t slot = pool.Acquire(k, tiles[i].View(), miss, onEvict);
        Check(slot == int32_t(i) && miss, "T1c: fill initial 4 slots");
        pool.MarkDirty(uint32_t(slot), 0, 0, 64, 64, i + 1);
    }
    Check(pool.OccupiedCount() == 4 && pool.DirtyCount() == 4, "T1c: pool full & all 4 dirty");

    // Touch slot 0 so slot 1 becomes least-recently-used.
    {
        TileKey k0{0x1000u, 0x2000u, 0, 0, 64, 64};
        bool miss = true;
        const int32_t slot = pool.Acquire(k0, tiles[0].View(), miss, onEvict);
        Check(slot == 0 && !miss, "T1c: touching tile 0 is a cache hit");
    }

    // Acquire tile 4 -> must evict slot 1 (oldest) and flush it first!
    {
        TileKey k4{0x1000u, 0x2000u, 256, 0, 64, 64};
        bool miss = false;
        const int32_t slot = pool.Acquire(k4, tiles[4].View(), miss, onEvict);
        Check(slot == 1 && miss, "T1c: LRU evicted oldest slot 1 for tile 4");
        Check(flushedVictims.size() == 1 && flushedVictims[0] == 1, "T1c: dirty victim flushed before unbind");
        Check(tiles[1].alpha[0] == 0x1001u, "T1c: victim host RAM received flushed data");
        Check(pool.FindByBlock(tiles[1].alphaBlock) == -1, "T1c: evicted block removed from blockMap");
        Check(pool.FindByBlock(tiles[4].alphaBlock) == 1, "T1c: new tile block indexed in blockMap");
        Check(pool.Stats().lruEvictions == 1 && pool.Stats().dirtyEvictionFlushes == 1,
              "T1c: LRU & dirty eviction counters accurate");
        pool.MarkDirty(uint32_t(slot), 0, 0, 32, 32, 10);
    }

    // 1d. Batched LRU eviction protects active slots (CollectLruVictimsExcluding).
    std::vector<uint8_t> protectedMask(4, 0);
    protectedMask[0] = 1;
    protectedMask[1] = 1;
    std::vector<uint32_t> allVictims, dirtyVictims;
    const uint32_t got = pool.CollectLruVictimsExcluding(3, protectedMask, allVictims, dirtyVictims);
    Check(got == 2 && allVictims.size() == 2 && dirtyVictims.size() == 2,
          "T1d: CollectLruVictimsExcluding skips protected slots 0 & 1");
    Check((allVictims[0] == 2 && allVictims[1] == 3),
          "T1d: unprotected victims ordered oldest-first (slots 2, 3)");

    // 1e. 32-slot Tip Cache LRU + Byte-Budget Eviction under VRAM pressure.
    std::array<TipCacheSlotMeta, kTipCacheSlots> tipSlots{};
    uint64_t tipClock = 0;
    constexpr size_t kTipBudgetBytes = 4ULL * 1024ULL * 1024ULL; // 4 MB tight tip budget
    std::vector<size_t> budgetEvicts;
    uint32_t totalBudgetEvicts = 0;
    uint32_t totalLruEvicts = 0;
    for (uint64_t id = 1; id <= 40; ++id) {
        size_t slot = 0;
        bool wasLru = false;
        // 512x512 tip = 1 MB each -> at most 4 fit inside 4 MB budget!
        const bool hit = PlanTipCacheBind(tipSlots, tipClock, kTipBudgetBytes, id, 512u * 512u, slot, wasLru, budgetEvicts);
        Check(!hit, "T1e: fresh tip id is a miss");
        if (wasLru) ++totalLruEvicts;
        totalBudgetEvicts += static_cast<uint32_t>(budgetEvicts.size());
        size_t residentBytes = 0;
        for (const auto& s : tipSlots) residentBytes += s.allocBytes;
        Check(residentBytes <= kTipBudgetBytes, "T1e: resident tip bytes strictly capped at maxBytes");
    }
    Check(totalBudgetEvicts >= 30u, "T1e: byte-budget eviction reclaimed old tips under pressure");
    // Re-binding the most recent tip (id=40) must hit!
    {
        size_t slot = 999;
        bool wasLru = false;
        const bool hit = PlanTipCacheBind(tipSlots, tipClock, kTipBudgetBytes, 40, 512u * 512u, slot, wasLru, budgetEvicts);
        Check(hit && slot < kTipCacheSlots && !wasLru && budgetEvicts.empty(), "T1e: recent tip hits cache");
    }

    std::printf("[PASS] T1 VRAM pressure (pool cap=4, LRU+batch evict, tip budget evicts=%u)\n", totalBudgetEvicts);
}

// Test 2: Brush Undo / CoW backing-change flush-before-rebind semantics.
void TestUndoCowBackingChange() {
    PoolConfig cfg{};
    cfg.maxTileWidth = 64;
    cfg.maxTileHeight = 64;
    cfg.maxSlots = 8;
    VramTilePool pool(cfg);

    MockTileBacking preUndo(64, 64, 0xB100u, 0xB101u, 1u);
    MockTileBacking postCow(64, 64, 0xB200u, 0xB201u, 2u);
    std::fill(postCow.alpha.begin(), postCow.alpha.end(), uint16_t(0x2222u));

    const TileKey key{0x3000u, 0x4000u, 0, 0, 64, 64};
    uint32_t cowFlushes = 0;
    auto onEvict = [&](uint32_t slotIdx) {
        ++cowFlushes;
        const auto& s = pool.Slot(slotIdx);
        // Write dirty pixels to the OLD backing (preUndo) before CoW rebind!
        Check(s.host.alphaData == reinterpret_cast<uint8_t*>(preUndo.alpha.data()),
              "T2: CoW flush targets pre-undo backing buffer");
        preUndo.alpha[7] = 0x7777u;
        preUndo.color[7] = 0xFF112233u;
        pool.MarkClean(slotIdx);
    };

    bool miss = false;
    const int32_t s0 = pool.Acquire(key, preUndo.View(), miss, onEvict);
    Check(s0 == 0 && miss, "T2: bind pre-undo tile");
    pool.MarkDirty(0, 0, 0, 64, 64, 1);

    // Same TileKey now points to CoW-cloned backing (new block + gen=2) as after Undo snapshot!
    const int32_t s1 = pool.Acquire(key, postCow.View(), miss, onEvict);
    Check(s1 == 0 && miss && cowFlushes == 1, "T2: CoW backing change flushed dirty pre-undo tile before rebind");
    Check(preUndo.alpha[7] == 0x7777u && preUndo.color[7] == 0xFF112233u,
          "T2: pre-undo backing preserved flushed stroke pixels");
    Check(postCow.alpha[7] == 0x2222u, "T2: new CoW backing untouched by old flush");
    Check(pool.FindByBlock(preUndo.alphaBlock) == -1 && pool.FindByBlock(postCow.alphaBlock) == 0,
          "T2: blockMap switched cleanly to new CoW block");

    std::printf("[PASS] T2 Brush Undo / CoW backing-change flush-before-rebind verified\n");
}

// Test 3: Stroke Cancellation (DiscardAllDirty) on both 8-bit VramTilePool and 16-bit VramWetTilePool.
void TestStrokeCancellationDiscard() {
    PoolConfig cfg{};
    cfg.maxTileWidth = 64;
    cfg.maxTileHeight = 64;
    cfg.maxSlots = 8;
    VramTilePool pool(cfg);
    VramWetTilePool wetPool(cfg);

    MockTileBacking t0(64, 64, 0xC100u, 0xC101u, 1u);
    MockTileBacking t1(64, 64, 0xC200u, 0xC201u, 1u);
    std::fill(t0.alpha.begin(), t0.alpha.end(), uint16_t(1234u));
    std::fill(t0.color.begin(), t0.color.end(), uint32_t(0x11223344u));
    std::fill(t1.alpha.begin(), t1.alpha.end(), uint16_t(5678u));
    std::fill(t1.color.begin(), t1.color.end(), uint32_t(0x55667788u));

    auto neverFlush = [](uint32_t) { Check(false, "T3: cancel must not evict-flush"); };
    bool miss = false;
    int32_t s0 = pool.Acquire({0x5000u, 0x6000u, 0, 0, 64, 64}, t0.View(), miss, neverFlush);
    int32_t s1 = pool.Acquire({0x5000u, 0x6000u, 64, 0, 64, 64}, t1.View(), miss, neverFlush);
    pool.MarkDirty(uint32_t(s0), 0, 0, 64, 64, 1);
    pool.MarkDirty(uint32_t(s1), 0, 0, 64, 64, 2);
    Check(pool.DirtyCount() == 2 && pool.OccupiedCount() == 2, "T3: 2 dirty tiles before cancel");

    // Cancel stroke -> DiscardAllDirty must drop both tiles WITHOUT touching host RAM.
    pool.DiscardAllDirty();
    Check(pool.DirtyCount() == 0 && pool.OccupiedCount() == 0, "T3: DiscardAllDirty clears dirty & occupied");
    Check(pool.Stats().abortedDiscards == 2, "T3: abortedDiscards == 2");
    Check(t0.alpha[0] == 1234u && t0.color[0] == 0x11223344u &&
          t1.alpha[0] == 5678u && t1.color[0] == 0x55667788u,
          "T3: cancelled stroke never mutates host RAM canvas tiles");

    // Same cancellation check on 16-bit VramWetTilePool.
    std::vector<uint16_t> wAlpha(64 * 64, 999u);
    std::vector<uint16_t> wColor(64 * 64 * 4, 777u);
    WetHostTileView wv{};
    wv.alphaData = reinterpret_cast<uint8_t*>(wAlpha.data());
    wv.alphaPitch = int32_t(64 * sizeof(uint16_t));
    wv.colorData = reinterpret_cast<uint8_t*>(wColor.data());
    wv.colorPitch = int32_t(64 * 4 * sizeof(uint16_t));
    wv.wetBlock = 0xD100u;
    int32_t ws = wetPool.Acquire({0x7000u, 0x7001u, 0, 0, 64, 64}, wv, miss, neverFlush);
    Check(ws == 0 && miss, "T3: wet tile acquired");
    wetPool.MarkDirty(0, 0, 0, 64, 64, 1);
    wetPool.DiscardAllDirty();
    Check(wetPool.DirtyCount() == 0 && wetPool.OccupiedCount() == 0 && wetPool.Stats().abortedDiscards == 1,
          "T3: VramWetTilePool DiscardAllDirty clears dirty state cleanly");
    Check(wAlpha[0] == 999u && wColor[0] == 777u, "T3: wet host RAM preserved on cancel");

    std::printf("[PASS] T3 Stroke cancellation DiscardAllDirty (8-bit + 16-bit wet pools, RAM intact)\n");
}

// Test 4: Device Rebuild state reset (ResetAll) & SSE2 Pack/Unpack 0-LSB round-trip.
void TestDeviceRebuildResetAndSse2RoundTrip() {
    PoolConfig cfg{};
    cfg.maxTileWidth = 64;
    cfg.maxTileHeight = 64;
    cfg.maxSlots = 4;
    VramTilePool pool(cfg);

    MockTileBacking tile(64, 64, 0xE100u, 0xE101u, 1u);
    auto noop = [](uint32_t) {};
    bool miss = false;
    const TileKey k{0x8000u, 0x8001u, 0, 0, 64, 64};
    Check(pool.Acquire(k, tile.View(), miss, noop) == 0, "T4: acquire before reset");
    pool.MarkDirty(0, 4, 4, 20, 20, 1);

    // Simulate device-lost / device-rebuild ResetAll.
    pool.ResetAll();
    Check(pool.OccupiedCount() == 0 && pool.DirtyCount() == 0 &&
          pool.Find(k) == -1 && pool.FindByBlock(tile.alphaBlock) == -1,
          "T4: ResetAll clears all slot/key/block/dirty state cleanly");
    // Re-acquiring after rebuild must report miss so fresh VRAM upload happens.
    Check(pool.Acquire(k, tile.View(), miss, noop) == 0 && miss,
          "T4: post-rebuild Acquire cleanly re-uploads tile");

    // SSE2 PackHostTileToPixels blank-tile zero-upload fast path + non-blank 0-LSB round-trip.
    MockTileBacking blank(32, 16, 0xE200u, 0xE201u, 1u);
    std::vector<Pixel> packed;
    Check(PackHostTileToPixels(blank.View(), 32, 16, packed), "T4: all-zero tile uses blank fast path");

    // Populate edge alpha values including >=32768 (SSE2 sign-extension test) & high RGB byte!
    MockTileBacking src(32, 16, 0xE300u, 0xE301u, 1u);
    const uint16_t edgeAlphas[8] = {0u, 1u, 255u, 32767u, 32768u, 49152u, 65534u, 65535u};
    for (size_t i = 0; i < 32u * 16u; ++i) {
        src.alpha[i] = edgeAlphas[i & 7u];
        src.color[i] = (static_cast<uint32_t>((i * 37u) & 0xFFu) << 24) |
                       static_cast<uint32_t>((i * 2654435761u) & 0x00FFFFFFu);
    }
    Check(!PackHostTileToPixels(src.View(), 32, 16, packed), "T4: non-blank tile packs via SSE2");
    Check(packed.size() == 32u * 16u, "T4: packed pixel count exact");

    MockTileBacking dst(32, 16, 0xE400u, 0xE401u, 1u);
    DirtyRect dirty{};
    dirty.Expand(0, 0, 32, 16);
    UnpackRowBandToHostTile(packed.data(), 0, 32, 16, dirty, dst.View());
    Check(dst.alpha == src.alpha && dst.color == src.color,
          "T4: SSE2 Pack/Unpack round-trip is 0-LSB bit-exact across [0..65535] alpha & high RGB byte");

    std::printf("[PASS] T4 Device rebuild ResetAll & SSE2 Pack/Unpack 0-LSB round-trip verified\n");
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--assert-negative-control") == 0) {
        // Suppress CRT/Windows crash dialogs so headless CI receives immediate non-zero exit.
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        assert(false && "B07_NEGATIVE_CONTROL_ASSERT_ACTIVE");
        std::fprintf(stderr, "[ERROR] NDEBUG stripped assert() in negative control!\n");
        return 0; // If we reach here, assert was stripped! Caller expects non-zero!
    }

    TestVramPressureAndLruEviction();
    TestUndoCowBackingChange();
    TestStrokeCancellationDiscard();
    TestDeviceRebuildResetAndSse2RoundTrip();
    std::printf("{\"passed\":true,\"suite\":\"vram_lifecycle_pressure_tests\",\"checks\":%llu,\"gpu_required\":false,\"assert_active\":true}\n",
                static_cast<unsigned long long>(gChecks));
    return 0;
}
