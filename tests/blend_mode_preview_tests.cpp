#include "BlendModePreviewMath.h"
#include "TestAssert.h"
#include <cstdio>

int main() {
    using namespace BlendModePreviewMath;

    // 1. Folder Through (0x1e) render-tree rebuild predicate
    CSPPLUS_REQUIRE(!NeedsFolderTreeRebuild(false, 0, kModeThrough));
    CSPPLUS_REQUIRE(!NeedsFolderTreeRebuild(false, kModeThrough, 0));
    CSPPLUS_REQUIRE(!NeedsFolderTreeRebuild(true, 0, 1));
    CSPPLUS_REQUIRE(!NeedsFolderTreeRebuild(true, kModeThrough, kModeThrough));
    CSPPLUS_REQUIRE(NeedsFolderTreeRebuild(true, 0, kModeThrough));
    CSPPLUS_REQUIRE(NeedsFolderTreeRebuild(true, kModeThrough, 4));

    // 2. Exact compositor return-PC whitelist (rejects Save/Undo/Export/UI)
    const uintptr_t base = 0x00007FF700000000ull;
    const uint32_t pcs[] = {
        0x25104fd, 0x2510771, 0x2510873, 0x2510cad, 0x2510e4b,
        0x25164c4, 0x25168e0, 0x251a1ff,
    };
    for (uint32_t pc : pcs) {
        CSPPLUS_REQUIRE(IsCompositorReturnAddress(base + pc, base, pcs, sizeof(pcs) / sizeof(pcs[0])));
    }
    CSPPLUS_REQUIRE(!IsCompositorReturnAddress(base + 0x0628343, base, pcs, sizeof(pcs) / sizeof(pcs[0]))); // SetCompositeMode Undo
    CSPPLUS_REQUIRE(!IsCompositorReturnAddress(base + 0x250f35f, base, pcs, sizeof(pcs) / sizeof(pcs[0]))); // Export/non-preview
    CSPPLUS_REQUIRE(!IsCompositorReturnAddress(base - 0x10, base, pcs, sizeof(pcs) / sizeof(pcs[0])));      // Underflow
    CSPPLUS_REQUIRE(!IsCompositorReturnAddress(base + 0x100000000ull, base, pcs, sizeof(pcs) / sizeof(pcs[0]))); // >32-bit delta
    CSPPLUS_REQUIRE(!IsCompositorReturnAddress(base + pcs[0], base, nullptr, 0));

    // 3. PreviewTable multi-layer lookup & generation tracking
    PreviewTable tbl;
    CSPPLUS_REQUIRE(tbl.Empty() && tbl.Generation() == 0);
    int fakeLayerA = 0, fakeLayerB = 0, fakeLayerC = 0;
    int32_t out = -1;
    CSPPLUS_REQUIRE(!tbl.Lookup(&fakeLayerA, out));
    tbl.Set({
        {&fakeLayerA, 4, 0, false},
        {&fakeLayerB, 4, kModeThrough, true},
    });
    CSPPLUS_REQUIRE(!tbl.Empty() && tbl.Size() == 2 && tbl.Generation() == 1);
    CSPPLUS_REQUIRE(tbl.Lookup(&fakeLayerA, out) && out == 4);
    CSPPLUS_REQUIRE(tbl.Lookup(&fakeLayerB, out) && out == 4);
    CSPPLUS_REQUIRE(!tbl.Lookup(&fakeLayerC, out));
    tbl.Clear();
    CSPPLUS_REQUIRE(tbl.Empty() && tbl.Generation() == 2);
    CSPPLUS_REQUIRE(!tbl.Lookup(&fakeLayerA, out));

    // 4. HoverStateMachine: hover -> dedup -> move -> mouse-leave restore -> re-hover -> Esc cancel
    const int32_t modes[] = {0, 1, 4, 8, kModeThrough};
    HoverStateMachine sm;
    CSPPLUS_REQUIRE(!sm.SessionOpen() && !sm.IsPreviewing());
    { const bool _csp_ok = static_cast<bool>(sm.OnHoverIndex(2, modes, 5).action == HoverAction::NoOp); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnHoverIndex(2, modes, 5).action == HoverAction::NoOp"); } // ignored when closed

    sm.BeginSession();
    CSPPLUS_REQUIRE(sm.SessionOpen() && !sm.IsPreviewing());

    // First hover over index 2 (mode 4)
    auto d1 = sm.OnHoverIndex(2, modes, 5);
    CSPPLUS_REQUIRE(d1.action == HoverAction::ApplyPreview && d1.targetMode == 4 && d1.previousEffectiveMode == -1);
    CSPPLUS_REQUIRE(sm.IsPreviewing() && sm.LastAppliedMode() == 4 && sm.LastAppliedIndex() == 2);

    // Same index hovered again -> NoOp (zero redundant redraws)
    auto d2 = sm.OnHoverIndex(2, modes, 5);
    CSPPLUS_REQUIRE(d2.action == HoverAction::NoOp);

    // Out-of-bounds index -> NoOp
    auto dOob = sm.OnHoverIndex(99, modes, 5);
    CSPPLUS_REQUIRE(dOob.action == HoverAction::NoOp && sm.LastAppliedMode() == 4);

    // Move to index 4 (Through 0x1e)
    auto d3 = sm.OnHoverIndex(4, modes, 5);
    CSPPLUS_REQUIRE(d3.action == HoverAction::ApplyPreview && d3.targetMode == kModeThrough && d3.previousEffectiveMode == 4);

    // Cursor leaves popup list (idx == -1) -> RestoreOriginal while keeping session open
    auto dLeave = sm.OnHoverIndex(-1, modes, 5);
    CSPPLUS_REQUIRE(dLeave.action == HoverAction::RestoreOriginal && dLeave.previousEffectiveMode == kModeThrough);
    CSPPLUS_REQUIRE(sm.SessionOpen() && !sm.IsPreviewing());
    { const bool _csp_ok = static_cast<bool>(sm.OnHoverIndex(-1, modes, 5).action == HoverAction::NoOp); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnHoverIndex(-1, modes, 5).action == HoverAction::NoOp"); } // repeated leave is NoOp

    // Re-enter at index 1 (mode 1), then Esc / click-outside close -> must request cancel redraw
    auto dReenter = sm.OnHoverIndex(1, modes, 5);
    CSPPLUS_REQUIRE(dReenter.action == HoverAction::ApplyPreview && dReenter.targetMode == 1 && dReenter.previousEffectiveMode == -1);
    int32_t prevMode = -1;
    { const bool _csp_ok = static_cast<bool>(sm.OnPopupClosed(&prevMode) == true && prevMode == 1); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnPopupClosed(&prevMode) == true && prevMode == 1"); }
    CSPPLUS_REQUIRE(!sm.SessionOpen() && !sm.IsPreviewing());
    { const bool _csp_ok = static_cast<bool>(sm.OnPopupClosed(&prevMode) == false); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnPopupClosed(&prevMode) == false"); } // idempotent double-close

    // 5. HoverStateMachine: hover -> native commit -> popup close (NO redundant cancel redraw!)
    sm.BeginSession();
    auto dc1 = sm.OnHoverIndex(3, modes, 5);
    CSPPLUS_REQUIRE(dc1.action == HoverAction::ApplyPreview && dc1.targetMode == 8);
    int32_t commitPrev = -1;
    { const bool _csp_ok = static_cast<bool>(sm.OnNativeCommitBegin(&commitPrev) == true && commitPrev == 8); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnNativeCommitBegin(&commitPrev) == true && commitPrev == 8"); }
    CSPPLUS_REQUIRE(sm.CommittedByNative() && !sm.IsPreviewing());
    { const bool _csp_ok = static_cast<bool>(sm.OnPopupClosed(&prevMode) == false); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnPopupClosed(&prevMode) == false"); } // commit already handled canvas!
    CSPPLUS_REQUIRE(!sm.SessionOpen());

    // 6. Session opened and immediately closed with zero hovers -> no redraw
    sm.BeginSession();
    { const bool _csp_ok = static_cast<bool>(sm.OnPopupClosed(&prevMode) == false); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnPopupClosed(&prevMode) == false"); }

    // 7. PWScrollView -> viewport -> PWListBox subtree unwrapping (regression for popup wrapper)
    {
        struct FakeListNode {
            FakeListNode* next = nullptr;
            FakeListNode* prev = nullptr;
            void* childObj = nullptr;
            void* childCtrl = nullptr;
        };
        struct alignas(8) FakePWView {
            uintptr_t vtable = 0;
            unsigned char pad[kPwViewChildrenHeadOffset - sizeof(uintptr_t)]{};
            FakeListNode* childrenHead = nullptr;
            size_t childrenSize = 0;
        };
        static_assert(offsetof(FakePWView, childrenHead) == kPwViewChildrenHeadOffset, "head offset");
        static_assert(offsetof(FakePWView, childrenSize) == kPwViewChildrenSizeOffset, "size offset");

        constexpr uintptr_t kVtScrollView = 0x11110000ull;
        constexpr uintptr_t kVtViewport   = 0x22220000ull;
        constexpr uintptr_t kVtScrollBar  = 0x33330000ull;
        constexpr uintptr_t kVtListBox    = 0x44440000ull;
        auto alwaysReadable = [](const void* p, size_t) noexcept { return p != nullptr; };

        FakePWView scrollView{kVtScrollView};
        FakePWView scrollBar{kVtScrollBar};
        FakePWView viewport{kVtViewport};
        FakePWView listBox{kVtListBox};

        // scrollView children: [scrollBar, viewport]
        FakeListNode svHead{}, svN1{}, svN2{};
        svHead.next = &svN1; svHead.prev = &svN2;
        svN1.next = &svN2; svN1.prev = &svHead; svN1.childObj = &scrollBar;
        svN2.next = &svHead; svN2.prev = &svN1; svN2.childObj = &viewport;
        scrollView.childrenHead = &svHead;
        scrollView.childrenSize = 2;

        // viewport children: [listBox]
        FakeListNode vpHead{}, vpN1{};
        vpHead.next = &vpN1; vpHead.prev = &vpN1;
        vpN1.next = &vpHead; vpN1.prev = &vpHead; vpN1.childObj = &listBox;
        viewport.childrenHead = &vpHead;
        viewport.childrenSize = 1;

        CSPPLUS_REQUIRE(FindViewByVtable(&listBox, kVtListBox, alwaysReadable) == &listBox);
        CSPPLUS_REQUIRE(FindViewByVtable(&scrollView, kVtListBox, alwaysReadable) == &listBox);
        CSPPLUS_REQUIRE(FindViewByVtable(&scrollView, 0x99990000ull, alwaysReadable) == nullptr);
        { const bool _csp_ok = static_cast<bool>(FindViewByVtable(&scrollView, kVtListBox, alwaysReadable, /*maxDepth=*/1) == nullptr); CSPPLUS_REQUIRE_MSG(_csp_ok, "FindViewByVtable(&scrollView, kVtListBox, alwaysReadable, /*maxDepth=*/1) == nullptr"); }
        CSPPLUS_REQUIRE(FindViewByVtable(nullptr, kVtListBox, alwaysReadable) == nullptr);
    }

    std::puts("PASS blend mode hover preview: folder Through predicate, compositor return-PC whitelist, side-table, hover/leave/commit/cancel state machine, PWScrollView subtree unwrap");
    return 0;
}
