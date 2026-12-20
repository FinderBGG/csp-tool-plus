#include "HistoryMath.h"
#include "TestAssert.h"
#include <cstdio>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

// Exact D4 dihedral group representation for canvas orientation (8 states):
// state = (flip ? 4 : 0) | (rotQuarter & 3), where applying op means:
// first apply flip/rot in canvas coordinates.
struct D4 {
    int rot = 0;  // 0, 1 (90 CW), 2 (180), 3 (270 CW)
    bool flip = false;

    int Code() const noexcept { return (flip ? 4 : 0) | (rot & 3); }
    bool operator==(const D4& o) const noexcept { return rot == o.rot && flip == o.flip; }
    bool operator!=(const D4& o) const noexcept { return !(*this == o); }
};

// CSP mode: 0=CW90, 1=180, 2=CCW90, 3=FlipH, 4=FlipV
D4 ApplyMode(D4 s, int mode) noexcept {
    switch (mode) {
    case 0: s.rot = (s.rot + 1) & 3; break;               // CW 90
    case 1: s.rot = (s.rot + 2) & 3; break;               // 180
    case 2: s.rot = (s.rot + 3) & 3; break;               // CCW 90
    case 3: s.flip = !s.flip; s.rot = (4 - s.rot) & 3; break; // FlipH
    case 4: s.flip = !s.flip; s.rot = (6 - s.rot) & 3; break; // FlipV
    default: break;
    }
    return s;
}

D4 UndoMode(D4 s, int mode) noexcept {
    // Inverse of each D4 generator: CW90 <-> CCW90, others self-inverse!
    int inv = mode;
    if (mode == 0) inv = 2;
    else if (mode == 2) inv = 0;
    return ApplyMode(s, inv);
}

struct SimCommand {
    bool isRotateFlip = false;
    bool taggedHidden = false;
    int mode = -1;
    int strokeId = 0;
    D4 expectedOrient{}; // Orientation required to Undo/Redo this stroke!
    std::string name;
};

// Exact faithful simulator of CSP 5.1.5 PWUndoStack + HistoryOptimize hooks.
struct SimUndoSystem {
    std::vector<SimCommand> stack;
    size_t cursor = 0; // [0..cursor) undoable, [cursor..size) redoable
    int32_t maxUndoCount = 5;
    std::string baseLabel = "NEW";
    bool featureEnabled = true;
    size_t maxHiddenCap = HistoryMath::kDefaultMaxHiddenCap;

    D4 canvasOrient{};
    std::vector<int> appliedStrokes;
    int nextStrokeId = 1;

    std::vector<bool> ActiveHidden() const {
        std::vector<bool> out;
        out.reserve(cursor);
        for (size_t i = 0; i < cursor; ++i) {
            out.push_back(featureEnabled && stack[i].taggedHidden);
        }
        return out;
    }

    std::vector<bool> RedoHidden() const {
        std::vector<bool> out;
        out.reserve(stack.size() - cursor);
        for (size_t i = cursor; i < stack.size(); ++i) {
            out.push_back(featureEnabled && stack[i].taggedHidden);
        }
        return out;
    }

    // Faithful replica of stock CSP 5.1.5 PWUndoStack::Push (0x1d4ea20)
    void StockPush(const SimCommand& cmd) {
        if (maxUndoCount == 0) return;
        stack.resize(cursor); // EraseRedo [cur .. head)
        if (maxUndoCount > 0) {
            while (static_cast<int32_t>(stack.size()) >= maxUndoCount) {
                if (static_cast<int32_t>(stack.size()) == maxUndoCount) {
                    baseLabel = stack.front().name;
                }
                stack.erase(stack.begin());
            }
        }
        stack.push_back(cmd);
        cursor = stack.size();
    }

    void HookedPush(SimCommand cmd) {
        const bool incomingHidden = featureEnabled && cmd.isRotateFlip;
        cmd.taggedHidden = incomingHidden;

        const int32_t baseMax = maxUndoCount;
        bool hasTagged = false;
        for (const auto& c : stack) if (c.taggedHidden) { hasTagged = true; break; }

        if (!incomingHidden && (!featureEnabled || !hasTagged)) {
            StockPush(cmd);
            return;
        }
        if (baseMax == 0) {
            StockPush(cmd);
            return;
        }
        HistoryMath::PushEvictionPlan plan{};
        if (baseMax > 0) {
            plan = HistoryMath::PlanPushEviction(ActiveHidden(), baseMax, incomingHidden, maxHiddenCap);
        }
        if (plan.overrideMaxUndo && plan.tempMaxUndo > 0) {
            maxUndoCount = plan.tempMaxUndo;
        }
        const size_t beforeActive = cursor;
        StockPush(cmd);
        if (plan.overrideMaxUndo) {
            maxUndoCount = baseMax;
            CSPPLUS_REQUIRE(beforeActive - plan.frontEvictCount + 1 == stack.size());
        }
    }

    void DrawStroke() {
        SimCommand cmd{};
        cmd.isRotateFlip = false;
        cmd.strokeId = nextStrokeId++;
        cmd.expectedOrient = canvasOrient;
        cmd.name = "Stroke_" + std::to_string(cmd.strokeId);
        appliedStrokes.push_back(cmd.strokeId);
        HookedPush(cmd);
    }

    void EditRotateFlip(int mode) {
        canvasOrient = ApplyMode(canvasOrient, mode);
        SimCommand cmd{};
        cmd.isRotateFlip = true;
        cmd.mode = mode;
        cmd.name = (featureEnabled ? "HiddenFlip_" : "VisibleFlip_") + std::to_string(mode);
        HookedPush(cmd);
    }

    bool CanUndo() const {
        if (cursor == 0) return false;
        if (!featureEnabled) return true;
        return HistoryMath::HasVisibleEntry(ActiveHidden());
    }

    bool CanRedo() const {
        if (cursor >= stack.size()) return false;
        if (!featureEnabled) return true;
        return HistoryMath::HasVisibleEntry(RedoHidden());
    }

    std::vector<std::string> VisibleHistoryRows(int& activeRowOut) const {
        std::vector<std::string> rows;
        rows.push_back(baseLabel);
        std::vector<std::string> undoNames;
        const auto ah = ActiveHidden();
        for (int k = 1;; ++k) {
            int idx = featureEnabled ? HistoryMath::ResolveVisibleUndoIndex(ah, k)
                                     : (k <= static_cast<int>(cursor) ? static_cast<int>(cursor) - k : -1);
            if (idx < 0) break;
            undoNames.push_back(stack[static_cast<size_t>(idx)].name);
        }
        for (auto it = undoNames.rbegin(); it != undoNames.rend(); ++it) {
            rows.push_back(*it);
        }
        activeRowOut = static_cast<int>(undoNames.size());
        const auto rh = RedoHidden();
        for (int k = 1;; ++k) {
            int idx = featureEnabled ? HistoryMath::ResolveVisibleRedoIndex(rh, k)
                                     : (k <= static_cast<int>(stack.size() - cursor) ? k - 1 : -1);
            if (idx < 0) break;
            rows.push_back(stack[cursor + static_cast<size_t>(idx)].name);
        }
        return rows;
    }

    void ExecRawUndoOne() {
        CSPPLUS_REQUIRE(cursor > 0);
        --cursor;
        const SimCommand& cmd = stack[cursor];
        if (cmd.isRotateFlip) {
            canvasOrient = UndoMode(canvasOrient, cmd.mode);
        } else {
            // CRITICAL INTEGRITY ASSERTION:
            // Stroke Undo MUST run in the EXACT D4 canvas orientation in which it was drawn!
            CSPPLUS_REQUIRE(canvasOrient == cmd.expectedOrient);
            CSPPLUS_REQUIRE(!appliedStrokes.empty() && appliedStrokes.back() == cmd.strokeId);
            appliedStrokes.pop_back();
        }
    }

    void ExecRawRedoOne() {
        CSPPLUS_REQUIRE(cursor < stack.size());
        const SimCommand& cmd = stack[cursor];
        ++cursor;
        if (cmd.isRotateFlip) {
            canvasOrient = ApplyMode(canvasOrient, cmd.mode);
        } else {
            // CRITICAL INTEGRITY ASSERTION:
            // Stroke Redo MUST run in the EXACT D4 canvas orientation in which it was drawn!
            CSPPLUS_REQUIRE(canvasOrient == cmd.expectedOrient);
            appliedStrokes.push_back(cmd.strokeId);
        }
    }

    void UndoN(int visibleN) {
        if (visibleN <= 0) return;
        int raw = featureEnabled ? HistoryMath::PlanUndoRawSteps(ActiveHidden(), visibleN)
                                 : (std::min)(visibleN, static_cast<int>(cursor));
        for (int i = 0; i < raw; ++i) ExecRawUndoOne();
    }

    void RedoN(int visibleN) {
        if (visibleN <= 0) return;
        int raw = featureEnabled ? HistoryMath::PlanRedoRawSteps(RedoHidden(), visibleN)
                                 : (std::min)(visibleN, static_cast<int>(stack.size() - cursor));
        for (int i = 0; i < raw; ++i) ExecRawRedoOne();
    }

    void ClickHistoryRow(int targetRow) {
        int curRow = 0;
        auto rows = VisibleHistoryRows(curRow);
        CSPPLUS_REQUIRE(targetRow >= 0 && targetRow < static_cast<int>(rows.size()));
        if (targetRow < curRow) UndoN(curRow - targetRow);
        else if (targetRow > curRow) RedoN(targetRow - curRow);
        int afterRow = 0;
        VisibleHistoryRows(afterRow);
        CSPPLUS_REQUIRE(afterRow == targetRow);
    }

    void AssertInvariants(bool strictNeverToggledOff = false) const {
        int activeRow = 0;
        auto rows = VisibleHistoryRows(activeRow);
        CSPPLUS_REQUIRE(CanUndo() == (activeRow > 0));
        CSPPLUS_REQUIRE(CanRedo() == (activeRow + 1 < static_cast<int>(rows.size())));
        if (featureEnabled) {
            // No hidden rotate/flip command may ever appear in visible rows!
            for (size_t i = 1; i < rows.size(); ++i) {
                CSPPLUS_REQUIRE(rows[i].rfind("HiddenFlip_", 0) != 0);
                if (strictNeverToggledOff) {
                    CSPPLUS_REQUIRE(rows[i].rfind("VisibleFlip_", 0) != 0);
                }
            }
            if (strictNeverToggledOff) {
                // When continuously enabled, baseLabel must never be a rotate/flip!
                CSPPLUS_REQUIRE(baseLabel.rfind("HiddenFlip_", 0) != 0);
                CSPPLUS_REQUIRE(baseLabel.rfind("VisibleFlip_", 0) != 0);
            }
        }
    }
};

void TestPureMathEdgeCases() {
    // baseMaxUndo <= 0 -> no override
    CSPPLUS_REQUIRE(!HistoryMath::PlanPushEviction({true, false}, 0, true).overrideMaxUndo);
    CSPPLUS_REQUIRE(!HistoryMath::PlanPushEviction({true, false}, -1, false).overrideMaxUndo);

    // maxUndo = 3, [R1, R2, R3], push hidden F1 -> no eviction, tempMax = 4
    {
        auto p = HistoryMath::PlanPushEviction({false, false, false}, 3, true);
        CSPPLUS_REQUIRE(p.overrideMaxUndo && p.frontEvictCount == 0 && p.tempMaxUndo == 4);
    }
    // maxUndo = 3, [F0, R1, F1, R2, R3], push real R4 -> evict F0 + R1 (2 nodes), tempMax = 4
    {
        auto p = HistoryMath::PlanPushEviction({true, false, true, false, false}, 3, false);
        CSPPLUS_REQUIRE(p.overrideMaxUndo && p.frontEvictCount == 2 && p.tempMaxUndo == 4);
    }
    // maxUndo = 1, [F0, R1], push real R2 -> evict F0 + R1 (2 nodes), tempMax = 1
    {
        auto p = HistoryMath::PlanPushEviction({true, false}, 1, false);
        CSPPLUS_REQUIRE(p.overrideMaxUndo && p.frontEvictCount == 2 && p.tempMaxUndo == 1);
    }
    // Safety cap: maxHiddenCap = 2, [R1, F1, F2], push F3 -> evict R1 + F1 (2 nodes) so cap holds
    {
        auto p = HistoryMath::PlanPushEviction({false, true, true}, 5, true, 2);
        CSPPLUS_REQUIRE(p.overrideMaxUndo && p.frontEvictCount == 2 && p.tempMaxUndo == 2);
    }
    // Resolve indices & Undo/Redo plans
    {
        std::vector<bool> active{true, false, true, true, false, true}; // F, R1, F, F, R2, F
        CSPPLUS_REQUIRE(HistoryMath::HasVisibleEntry(active));
        CSPPLUS_REQUIRE(HistoryMath::CountVisibleEntries(active) == 2);
        CSPPLUS_REQUIRE(HistoryMath::ResolveVisibleUndoIndex(active, 1) == 4); // R2
        CSPPLUS_REQUIRE(HistoryMath::ResolveVisibleUndoIndex(active, 2) == 1); // R1
        CSPPLUS_REQUIRE(HistoryMath::ResolveVisibleUndoIndex(active, 3) == -1);
        CSPPLUS_REQUIRE(HistoryMath::PlanUndoRawSteps(active, 1) == 2); // F + R2
        CSPPLUS_REQUIRE(HistoryMath::PlanUndoRawSteps(active, 2) == 5); // F + R2 + F + F + R1 (stops before leading F!)
        CSPPLUS_REQUIRE(HistoryMath::PlanUndoRawSteps(active, 99) == 5);
        CSPPLUS_REQUIRE(HistoryMath::PlanUndoRawSteps({true, true}, 1) == 0); // Only hidden flips -> 0!
    }
    {
        std::vector<bool> redo{true, false, true, false, true}; // F, R1, F, R2, F
        CSPPLUS_REQUIRE(HistoryMath::ResolveVisibleRedoIndex(redo, 1) == 1); // R1
        CSPPLUS_REQUIRE(HistoryMath::ResolveVisibleRedoIndex(redo, 2) == 3); // R2
        CSPPLUS_REQUIRE(HistoryMath::ResolveVisibleRedoIndex(redo, 3) == -1);
        CSPPLUS_REQUIRE(HistoryMath::PlanRedoRawSteps(redo, 1) == 2); // F + R1
        CSPPLUS_REQUIRE(HistoryMath::PlanRedoRawSteps(redo, 2) == 4); // F + R1 + F + R2 (stops before trailing F!)
        CSPPLUS_REQUIRE(HistoryMath::PlanRedoRawSteps({true, true}, 1) == 0);
    }
    puts("PASS HistoryMath pure edge cases: eviction math, baseLabel protection, safety cap, undo/redo index resolution");
}

void TestTargetedScenarios() {
    // Scenario A: Empty canvas -> Flip H -> Ctrl+Z is no-op -> Draw -> Ctrl+Z keeps canvas flipped -> Ctrl+Y
    {
        SimUndoSystem sim;
        sim.maxUndoCount = 5;
        sim.EditRotateFlip(3); // FlipH
        sim.AssertInvariants();
        CSPPLUS_REQUIRE(!sim.CanUndo() && !sim.CanRedo());
        sim.UndoN(1); // Must be no-op!
        { const bool _csp_ok = static_cast<bool>(sim.canvasOrient == ApplyMode({}, 3)); CSPPLUS_REQUIRE_MSG(_csp_ok, "sim.canvasOrient == ApplyMode({}, 3)"); }

        sim.DrawStroke(); // Stroke 1 on flipped canvas
        sim.AssertInvariants();
        CSPPLUS_REQUIRE(sim.CanUndo());
        sim.UndoN(1); // Undoes ONLY Stroke 1; canvas STAYS flipped!
        sim.AssertInvariants();
        { const bool _csp_ok = static_cast<bool>(sim.canvasOrient == ApplyMode({}, 3)); CSPPLUS_REQUIRE_MSG(_csp_ok, "sim.canvasOrient == ApplyMode({}, 3)"); }
        CSPPLUS_REQUIRE(sim.appliedStrokes.empty() && !sim.CanUndo() && sim.CanRedo());

        sim.RedoN(1);
        sim.AssertInvariants();
        { const bool _csp_ok = static_cast<bool>(sim.canvasOrient == ApplyMode({}, 3)); CSPPLUS_REQUIRE_MSG(_csp_ok, "sim.canvasOrient == ApplyMode({}, 3)"); }
        CSPPLUS_REQUIRE(sim.appliedStrokes.size() == 1 && sim.appliedStrokes[0] == 1);
    }

    // Scenario B: Undo limit preservation — 200 canvas rotate/flips never evict ANY of the 5 real strokes!
    {
        SimUndoSystem sim;
        sim.maxUndoCount = 5;
        for (int s = 1; s <= 5; ++s) {
            sim.DrawStroke();
            for (int f = 0; f < 40; ++f) {
                sim.EditRotateFlip(f % 5);
            }
        }
        sim.AssertInvariants();
        int activeRow = 0;
        auto rows = sim.VisibleHistoryRows(activeRow);
        CSPPLUS_REQUIRE(activeRow == 5 && rows.size() == 6);
        CSPPLUS_REQUIRE(rows[0] == "NEW");
        CSPPLUS_REQUIRE(rows[1] == "Stroke_1" && rows[5] == "Stroke_5");

        // Click back to row 0 (NEW), then forward to row 5, then every row in between!
        sim.ClickHistoryRow(0);
        CSPPLUS_REQUIRE(sim.appliedStrokes.empty());
        sim.ClickHistoryRow(5);
        CSPPLUS_REQUIRE(sim.appliedStrokes.size() == 5);
        sim.ClickHistoryRow(2);
        CSPPLUS_REQUIRE(sim.appliedStrokes.size() == 2 && sim.appliedStrokes[1] == 2);
        sim.ClickHistoryRow(4);
        CSPPLUS_REQUIRE(sim.appliedStrokes.size() == 4 && sim.appliedStrokes[3] == 4);
        sim.AssertInvariants();

        // Push Stroke 6 & Stroke 7 -> baseLabel becomes Stroke_1, then Stroke_2 (NEVER RotateFlip_*)!
        sim.ClickHistoryRow(5);
        sim.DrawStroke(); // Stroke 6
        sim.AssertInvariants();
        CSPPLUS_REQUIRE(sim.baseLabel == "Stroke_1");
        sim.DrawStroke(); // Stroke 7
        sim.AssertInvariants();
        CSPPLUS_REQUIRE(sim.baseLabel == "Stroke_2");
    }

    // Scenario C: maxUndoCount == 1 extreme boundary
    {
        SimUndoSystem sim;
        sim.maxUndoCount = 1;
        sim.EditRotateFlip(0);
        sim.DrawStroke(); // Stroke 1
        sim.EditRotateFlip(3);
        sim.DrawStroke(); // Stroke 2 -> evicts F0 + Stroke 1, baseLabel = Stroke_1
        sim.AssertInvariants();
        CSPPLUS_REQUIRE(sim.baseLabel == "Stroke_1");
        sim.DrawStroke(); // Stroke 3 -> evicts F1 + Stroke 2, baseLabel = Stroke_2
        sim.AssertInvariants();
        CSPPLUS_REQUIRE(sim.baseLabel == "Stroke_2");
        sim.UndoN(1);
        sim.AssertInvariants();
        sim.RedoN(1);
        sim.AssertInvariants();
    }

    // Scenario D: Preferences maxUndo shrink mid-session (10 -> 3)
    {
        SimUndoSystem sim;
        sim.maxUndoCount = 10;
        for (int i = 0; i < 8; ++i) {
            sim.DrawStroke();
            sim.EditRotateFlip(i % 5);
        }
        sim.maxUndoCount = 3; // User lowered Preferences -> Undo Count to 3
        sim.DrawStroke();     // Stroke 9 -> keeps Stroke 7, 8, 9; baseLabel = Stroke_6!
        sim.AssertInvariants();
        int activeRow = 0;
        auto rows = sim.VisibleHistoryRows(activeRow);
        CSPPLUS_REQUIRE(activeRow == 3 && sim.baseLabel == "Stroke_6");
        CSPPLUS_REQUIRE(rows[1] == "Stroke_7" && rows[2] == "Stroke_8" && rows[3] == "Stroke_9");
        sim.ClickHistoryRow(0);
        sim.ClickHistoryRow(3);
        sim.AssertInvariants();
    }

    puts("PASS targeted scenarios: empty flip, 200-flip undo-limit preservation, History clicks, maxUndo=1, live maxUndo shrink");
}

void TestRandomizedFuzz() {
    // 1. 5000-step continuously-enabled fuzz: ZERO flip entries visible, ZERO flip baseLabels,
    //    ZERO D4 orientation corruption, and full undo/redo sweep!
    {
        std::mt19937 rng(0xC5B51501u);
        SimUndoSystem sim;
        sim.maxUndoCount = 8;
        sim.featureEnabled = true;

        for (int step = 0; step < 5000; ++step) {
            const int op = static_cast<int>(rng() % 100);
            if (op < 30) {
                sim.DrawStroke();
            } else if (op < 62) {
                sim.EditRotateFlip(static_cast<int>(rng() % 5));
            } else if (op < 77) {
                if (sim.CanUndo()) sim.UndoN(1);
            } else if (op < 87) {
                if (sim.CanRedo()) sim.RedoN(1);
            } else if (op < 96) {
                int curRow = 0;
                auto rows = sim.VisibleHistoryRows(curRow);
                if (!rows.empty()) {
                    int target = static_cast<int>(rng() % rows.size());
                    sim.ClickHistoryRow(target);
                }
            } else {
                static constexpr int32_t kLimits[] = {1, 3, 5, 8, 15};
                sim.maxUndoCount = kLimits[rng() % 5];
            }
            sim.AssertInvariants(true);
        }
        int curRow = 0;
        auto rows = sim.VisibleHistoryRows(curRow);
        sim.ClickHistoryRow(0);
        sim.ClickHistoryRow(static_cast<int>(rows.size()) - 1);
        sim.AssertInvariants(true);
    }

    // 2. 5000-step dynamic ON/OFF toggle fuzz: ZERO D4 orientation corruption even across toggles!
    {
        std::mt19937 rng(0xC5B51502u);
        SimUndoSystem sim;
        sim.maxUndoCount = 8;

        for (int step = 0; step < 5000; ++step) {
            const int op = static_cast<int>(rng() % 100);
            if (op < 30) {
                sim.DrawStroke();
            } else if (op < 60) {
                sim.EditRotateFlip(static_cast<int>(rng() % 5));
            } else if (op < 75) {
                if (sim.CanUndo()) sim.UndoN(1);
            } else if (op < 85) {
                if (sim.CanRedo()) sim.RedoN(1);
            } else if (op < 94) {
                int curRow = 0;
                auto rows = sim.VisibleHistoryRows(curRow);
                if (!rows.empty()) {
                    int target = static_cast<int>(rng() % rows.size());
                    sim.ClickHistoryRow(target);
                }
            } else if (op < 97) {
                static constexpr int32_t kLimits[] = {1, 3, 5, 8, 15};
                sim.maxUndoCount = kLimits[rng() % 5];
            } else {
                sim.featureEnabled = !sim.featureEnabled;
            }
            sim.AssertInvariants(false);
        }
        sim.featureEnabled = true;
        sim.AssertInvariants(false);
        int curRow = 0;
        auto rows = sim.VisibleHistoryRows(curRow);
        sim.ClickHistoryRow(0);
        sim.ClickHistoryRow(static_cast<int>(rows.size()) - 1);
        sim.AssertInvariants(false);
    }
    puts("PASS 10000-step randomized D4 canvas + History fuzz (5k always-on + 5k live ON/OFF toggle): zero orientation corruption, zero hidden leaks");
}

} // namespace

int main() {
    TestPureMathEdgeCases();
    TestTargetedScenarios();
    TestRandomizedFuzz();
    return 0;
}
