// Isolated unit test for 清漆层 menu separators & mutually exclusive smart-flip quick options.
#include "NativeBridge.h"
#include "TestAssert.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static void* MenuTestAddress(uintptr_t rva);
template<class T> static T MenuTestNative(void*, uintptr_t rva) { return reinterpret_cast<T>(MenuTestAddress(rva)); }
static void MenuTestString(void*, void*, const wchar_t*);

#define CspNative MenuTestNative
#define NativeWideString MenuTestString
#include "CspPlusMenu.cpp"
#undef CspNative
#undef NativeWideString

void CspIdleLog(const char*) {}
void ShowFunctionSettings() {}
void ShowWorkTimeStyle() {}
void ShowLayerLabelStyle() {}
static int gAboutCalls = 0;
bool ShowAboutDialog() { ++gAboutCalls; return true; }
void TestNativeSkin() {}
namespace VhsvModule { void OnNativeMenu() noexcept {} }
extern "C" BOOL WINAPI CspVirtualProtect(LPVOID p, SIZE_T n, DWORD v, PDWORD old) { return VirtualProtect(p, n, v, old); }

namespace CanvasFlipModule {
static bool gAvail = true, gEnabled = true;
static PivotMode gMode = PivotMode::SmartCenter;
static uint32_t gHoldMs = kDefaultHoldIntervalMs;
void Prepare(const wchar_t*, bool) noexcept {}
bool InitializeHooks(void*) noexcept { return false; }
bool Available() noexcept { return gAvail; }
bool Requested() noexcept { return gEnabled; }
bool Active() noexcept { return gAvail && gEnabled; }
Settings GetSettings() noexcept { return Settings{gEnabled, gMode, gHoldMs}; }
PivotMode GetPivotMode() noexcept { return gMode; }
uint32_t GetHoldIntervalMs() noexcept { return gHoldMs; }
bool SetEnabled(bool v) noexcept { gEnabled = v; return true; }
bool SetPivotMode(PivotMode m) noexcept { gMode = m; return true; }
bool SetHoldIntervalMs(uint32_t ms) noexcept { gHoldMs = ms; return true; }
void CommitPreference(bool v) noexcept { gEnabled = v; }
void CommitPivotMode(PivotMode m) noexcept { gMode = m; }
void CommitHoldIntervalMs(uint32_t ms) noexcept { gHoldMs = ms; }
void BeginEditRotateFlip(const NativeShared*, int) noexcept {}
void EndEditRotateFlip() noexcept {}
bool AllowShortcutFlip() noexcept { return true; }
void Shutdown() noexcept { gEnabled = false; }
}

namespace MixPaletteModule {
static bool gInterceptExec = false;
static bool gInterceptDispatch = false;
static bool gDispatchEnabled = false;
static int gExecCalls = 0;
static int gDispatchCalls = 0;
static uint32_t gLastExecId = 0;
static uint32_t gLastDispatchId = 0;
static bool gLastDispatchQuery = false;
void Prepare(const wchar_t*, bool) noexcept {}
bool InitializeHooks(void*) noexcept { return false; }
bool Available() noexcept { return true; }
bool Requested() noexcept { return true; }
bool Active() noexcept { return true; }
bool SetEnabled(bool) noexcept { return true; }
void CommitPreference(bool) noexcept {}
bool TryHandleExecute(std::uint32_t id) noexcept {
    ++gExecCalls;
    gLastExecId = id;
    return gInterceptExec;
}
bool TryHandleDispatch(std::uint32_t id, bool isQuery, bool* enabledOut) noexcept {
    ++gDispatchCalls;
    gLastDispatchId = id;
    gLastDispatchQuery = isQuery;
    if (gInterceptDispatch && enabledOut) *enabledOut = gDispatchEnabled;
    return gInterceptDispatch;
}
void Shutdown() noexcept {}
}

namespace BrushSizeHudModule {
static bool gHudAvail = true;
static int gHudToggleCalls = 0;
static BrushSizeHudMath::Config gHudCfg = BrushSizeHudMath::DefaultConfig();
void Prepare(const wchar_t*, bool) noexcept {}
bool InitializeHooks(void*, const CspProfileV2::BrushSizeHudBinding*) noexcept { return false; }
bool Available() noexcept { return gHudAvail; }
bool ToggleFromShortcut() noexcept { ++gHudToggleCalls; return gHudAvail; }
BrushSizeHudMath::Config GetConfig() noexcept { return gHudCfg; }
bool SetConfig(const BrushSizeHudMath::Config& c, bool) noexcept { gHudCfg = BrushSizeHudMath::SanitizeConfig(c); return true; }
bool SaveConfigToIni(const BrushSizeHudMath::Config&) noexcept { return true; }
void Shutdown() noexcept {}
}

namespace UpdateChecker {
static bool gDialogOpenMock = false;
static int gShowDialogCalls = 0;
static int gShutdownCalls = 0;
bool IsDialogOpen() noexcept { return gDialogOpenMock; }
void ShowUpdateDialog(HWND) noexcept { ++gShowDialogCalls; }
void Shutdown() noexcept { ++gShutdownCalls; }
}

static int gSaveCalls = 0;
bool SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode mode) {
    ++gSaveCalls;
    CanvasFlipModule::SetPivotMode(mode);
    CanvasFlipModule::CommitPivotMode(mode);
    return true;
}

struct Control { void** vtbl; LONG strong = 1, weak = 1; void* object; bool menu; };
static int gLiveControls = 0;
static void ReleaseObj(NativeShared p);
static wchar_t*& StrPtr(void* s) { return *reinterpret_cast<wchar_t**>(Bytes(s) + 8); }
static void DestroyStr(void* s) { delete[] StrPtr(s); StrPtr(s) = nullptr; }
static void MenuTestString(void*, void* s, const wchar_t* text) {
    auto n = wcslen(text);
    StrPtr(s) = new wchar_t[n + 1];
    wcscpy_s(StrPtr(s), n + 1, text);
    *reinterpret_cast<int*>(Bytes(s) + 0x18) = static_cast<int>(n);
}
static void DestroyData(Control* c) {
    if (c->menu) {
        for (int i = 0; i < Count(c->object); ++i) ReleaseObj(Begin(c->object)[i]);
        delete[] Begin(c->object);
    } else {
        DestroyStr(Bytes(c->object) + 0x10);
        ReleaseObj(*reinterpret_cast<NativeShared*>(Bytes(c->object) + 0xb0));
    }
    free(c->object);
}
static void DestroyCtrl(Control* c) { --gLiveControls; delete c; }
static void* gCtrlVtbl[] = {nullptr, reinterpret_cast<void*>(DestroyData), reinterpret_cast<void*>(DestroyCtrl)};
static void** CreateCtrl(void** out, void* object) {
    *out = new Control{gCtrlVtbl, 1, 1, object, true};
    ++gLiveControls;
    return out;
}
static void ReleaseObj(NativeShared p) {
    if (!p.control) return;
    auto* c = static_cast<Control*>(p.control);
    CSPPLUS_REQUIRE(c->strong > 0);
    if (--c->strong == 0) {
        DestroyData(c);
        if (--c->weak == 0) DestroyCtrl(c);
    }
}
static void* AllocMem(size_t n) { auto p = calloc(1, n); CSPPLUS_REQUIRE(p); return p; }
static void* InitMenu(void* p) { return p; }
static void InsertItem(void* menu, int index, NativeShared* item) {
    int n = Count(menu);
    CSPPLUS_REQUIRE(index >= 0 && index <= n);
    auto* old = Begin(menu);
    auto* next = new NativeShared[n + 1];
    for (int i = 0; i < index; ++i) next[i] = old[i];
    next[index] = *item;
    for (int i = index; i < n; ++i) next[i + 1] = old[i];
    delete[] old;
    *reinterpret_cast<NativeShared**>(Bytes(menu) + 8) = next;
    *reinterpret_cast<NativeShared**>(Bytes(menu) + 16) = next + n + 1;
    *item = {};
}
static void SetSubmenu(void* item, NativeShared* sub) {
    auto* slot = reinterpret_cast<NativeShared*>(Bytes(item) + 0xb0);
    ReleaseObj(*slot);
    *slot = *sub;
    *sub = {};
}
struct FakeShortcutRow {
    int assignable;
    int depth;
    int isRoot;
    unsigned cmdId;
    std::wstring title;
};
struct FakeCatalog {
    unsigned char* first = nullptr;
    unsigned char* last = nullptr;
    std::vector<unsigned char> raw;
    std::vector<FakeShortcutRow> rows;
};
static void FakeShortcutAppendRoot(void* catPtr, int assignable, int depth, int isRoot, unsigned id, void* str) {
    auto* cat = static_cast<FakeCatalog*>(catPtr);
    const wchar_t* txt = StrPtr(str) ? StrPtr(str) : L"";
    cat->rows.push_back({assignable, depth, isRoot, id, txt});
    const size_t oldSize = cat->raw.size();
    cat->raw.resize(oldSize + 32, 0);
    memcpy(cat->raw.data() + oldSize + 12, &id, sizeof(id));
    cat->first = cat->raw.data();
    cat->last = cat->raw.data() + cat->raw.size();
}
static void FakeShortcutTraverse(void* catPtr, NativeShared* menuPtr, int depth) {
    if (!menuPtr || !menuPtr->object) return;
    void* menu = menuPtr->object;
    const int n = Count(menu);
    for (int i = 0; i < n; ++i) {
        void* obj = Begin(menu)[i].object;
        if (!obj) continue;
        auto* sub = reinterpret_cast<NativeShared*>(Bytes(obj) + 0xb0);
        if (sub && sub->object) {
            FakeShortcutAppendRoot(catPtr, 0, depth, 0, 0, Bytes(obj) + 0x10);
            NativeShared subCopy = RetainShared(*sub);
            FakeShortcutTraverse(catPtr, &subCopy, depth + 1);
        } else {
            const unsigned cmd = *reinterpret_cast<unsigned*>(Bytes(obj) + 0x48);
            FakeShortcutAppendRoot(catPtr, 1, depth, 0, cmd, Bytes(obj) + 0x10);
        }
    }
    ReleaseObj(*menuPtr);
    *menuPtr = {};
}
static NativeShared* FakeOrigBuildFilterPluginMenu(void*, NativeShared* outMenu, int) {
    return outMenu;
}
static void FakeOrigBuildShortcutCatalog(void*, void*, NativeShared*, NativeShared*, int) {}
static NativeShared* CreateMenuItem(NativeShared* out, unsigned id, void* str, int command) {
    out->object = AllocMem(0xc0);
    CreateCtrl(&out->control, out->object);
    static_cast<Control*>(out->control)->menu = false;
    *reinterpret_cast<unsigned*>(Bytes(out->object) + 8) = id;
    *reinterpret_cast<unsigned*>(Bytes(out->object) + 0x48) = static_cast<unsigned>(command);
    MenuTestString(nullptr, Bytes(out->object) + 0x10, StrPtr(str));
    return out;
}
static NativeShared* CreateSepItem(NativeShared* out) {
    out->object = AllocMem(0xc0);
    CreateCtrl(&out->control, out->object);
    static_cast<Control*>(out->control)->menu = false;
    *reinterpret_cast<unsigned*>(Bytes(out->object) + 0x70) = 1;
    return out;
}
static std::map<std::string, unsigned> gNamed;
static unsigned RegisterCmd(const char* space, const char* name, unsigned, int) {
    CSPPLUS_REQUIRE(std::string(space) == "742DEA58-ED6B-4402-BC11-20DFC6D08040");
    auto res = gNamed.emplace(name, static_cast<unsigned>(2000 + gNamed.size()));
    return res.first->second;
}

static int gOrigExecuteCalls = 0;
static int gOrigDispatchCalls = 0;
static bool gOrigDispatchRecurse = false;
static int gSetEnabledCalls = 0;
static int gLastSetEnabledVal = -1;
static int gPackParamCalls = 0;
static int gDtorParamCalls = 0;

struct FakeCmdEvent {
    unsigned type = 0;
    unsigned cmdId = 0;
};
static constexpr unsigned kFakeQueryType = 0x9001u;
static constexpr unsigned kFakeExecType  = 0x9002u;

static int FakeOrigExecute(void*, unsigned, unsigned, unsigned) { ++gOrigExecuteCalls; return 77; }
static int FakeOrigDispatch(void* self, void* ev, unsigned flag) {
    ++gOrigDispatchCalls;
    if (gOrigDispatchRecurse) {
        gOrigDispatchRecurse = false;
        return HookDispatch(self, ev, flag);
    }
    return 88;
}
static unsigned FakeGetEventType(void* ev) { return static_cast<FakeCmdEvent*>(ev)->type; }
static int FakeIsCmdEventType(unsigned t) { return (t == kFakeQueryType || t == kFakeExecType) ? 1 : 0; }
static void FakeUnpackParam(void* param, void* ev) {
    memset(param, 0, 0x70);
    *reinterpret_cast<unsigned*>(Bytes(param) + 8) = static_cast<FakeCmdEvent*>(ev)->cmdId;
}
static unsigned FakeGetQueryAtomId(void*) { return kFakeQueryType; }
static void FakeSetEnabled(void*, int v) { ++gSetEnabledCalls; gLastSetEnabledVal = v; }
static void FakePackParam(void*, void*) { ++gPackParamCalls; }
static void FakeDtorParam(void*) { ++gDtorParamCalls; }

static void* MenuTestAddress(uintptr_t rva) {
    switch (rva) {
    case 0x39cc738: return reinterpret_cast<void*>(AllocMem);
    case 0x1a3c150: return reinterpret_cast<void*>(InitMenu);
    case 0x225d80: return reinterpret_cast<void*>(CreateCtrl);
    case 0x1a76440: return reinterpret_cast<void*>(CreateMenuItem);
    case 0x1a76920: return reinterpret_cast<void*>(SetSubmenu);
    case 0x1a3c9b0: return reinterpret_cast<void*>(InsertItem);
    case 0x20e61b0: return reinterpret_cast<void*>(DestroyStr);
    case 0x1b40220: return reinterpret_cast<void*>(RegisterCmd);
    case 0x183050: return reinterpret_cast<void*>(ReleaseObj);
    case 0xf81f80: return reinterpret_cast<void*>(FakeShortcutAppendRoot);
    case 0xf81dd0: return reinterpret_cast<void*>(FakeShortcutTraverse);
    case 0x6d2ba0: return reinterpret_cast<void*>(FakeGetEventType);
    case 0x1a3be80: return reinterpret_cast<void*>(FakeIsCmdEventType);
    case 0x1a3ba90: return reinterpret_cast<void*>(FakeUnpackParam);
    case 0x19e66a0: return reinterpret_cast<void*>(FakeGetQueryAtomId);
    case 0x1a3bf30: return reinterpret_cast<void*>(FakeSetEnabled);
    case 0x1a3bdf0: return reinterpret_cast<void*>(FakePackParam);
    case 0x1a3bcb0: return reinterpret_cast<void*>(FakeDtorParam);
    default: CSPPLUS_REQUIRE(!"Unexpected native RVA in cspplus_menu_flip_tests"); abort();
    }
}

int main() {
    CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
    { const bool _csp_ok = static_cast<bool>(CspHost::Select(Csp515::Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(Csp515::Hash)"); }
    RegisterCommands();
    CSPPLUS_REQUIRE(commandsRegistered);
    CSPPLUS_REQUIRE(gNamed.size() == 14);
    CSPPLUS_REQUIRE(gNamed.at("cspplusfilterplusparent") == FILTER_PLUS_ROOT_ID);
    CSPPLUS_REQUIRE(gNamed.at("cspplusfilterblurparent") == FILTER_BLUR_GROUP_ID);
    CSPPLUS_REQUIRE(gNamed.at("csppluscheckupdate") == CHECK_UPDATE_ID);
    CSPPLUS_REQUIRE(gNamed.find("cspplusoklabcurves") == gNamed.end());
    CSPPLUS_REQUIRE(gNamed.find("cspplusoklabhuesat") == gNamed.end());
    CSPPLUS_REQUIRE(gNamed.at("cspplusbrushsizehud") == BRUSH_HUD_ID);
    CSPPLUS_REQUIRE(gNamed.at("cspplusflipcanvascenter") == FLIP_CANVAS_CENTER_ID);
    CSPPLUS_REQUIRE(gNamed.at("cspplusflipbrushtip") == FLIP_BRUSH_TIP_ID);
    CSPPLUS_REQUIRE(gNamed.at("cspplusflipwindowcenter") == FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(FLIP_CANVAS_CENTER_ID != FLIP_BRUSH_TIP_ID);
    CSPPLUS_REQUIRE(FLIP_CANVAS_CENTER_ID != FLIP_WINDOW_CENTER_ID && FLIP_BRUSH_TIP_ID != FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(BRUSH_HUD_ID != FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(IsCommand(CHECK_UPDATE_ID) && CHECK_UPDATE_ID != ABOUT_ID);
    CSPPLUS_REQUIRE(IsCommand(BRUSH_HUD_ID) && IsCommand(FLIP_CANVAS_CENTER_ID) &&
           IsCommand(FLIP_BRUSH_TIP_ID) && IsCommand(FLIP_WINDOW_CENTER_ID));

    // Exercise the REAL MakeSeparator() and SetMenuParamChecked() code paths via a sparse
    // virtual reservation matching CSP 5.1.5 offsets 0x1a75730 and 0x1a3b120!
    {
        auto* fakeBase = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x1b00000, MEM_RESERVE, PAGE_NOACCESS));
        CSPPLUS_REQUIRE(fakeBase != nullptr);
        void* pSepPage = VirtualAlloc(fakeBase + (RVA_MAKE_SEPARATOR_515 & ~0xfffULL), 0x2000, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        void* pChkPage = VirtualAlloc(fakeBase + (RVA_SET_CHECKED_515 & ~0xfffULL), 0x2000, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        CSPPLUS_REQUIRE(pSepPage && pChkPage);

        // Put a 12-byte jump at RVA_MAKE_SEPARATOR_515 to CreateSepItem.
        unsigned char* sepStub = fakeBase + RVA_MAKE_SEPARATOR_515;
        void* sepTarget = reinterpret_cast<void*>(CreateSepItem);
        sepStub[0] = 0x48; sepStub[1] = 0xb8;
        memcpy(sepStub + 2, &sepTarget, 8);
        sepStub[10] = 0xff; sepStub[11] = 0xe0;

        // Put the exact 11-byte CSP 5.1.5 SetChecked machine code at RVA_SET_CHECKED_515.
        const unsigned char setCheckedCode[11] = {0x89, 0x51, 0x18, 0xc7, 0x41, 0x1c, 0x01, 0x00, 0x00, 0x00, 0xc3};
        memcpy(fakeBase + RVA_SET_CHECKED_515, setCheckedCode, sizeof(setCheckedCode));
        FlushInstructionCache(GetCurrentProcess(), sepStub, 16);
        FlushInstructionCache(GetCurrentProcess(), fakeBase + RVA_SET_CHECKED_515, sizeof(setCheckedCode));

        host = fakeBase;
        separatorReady = true;
        setCheckedReady = true;
        CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);

        // Live menu bar (includeSeparators=true): 10 items with separators at index 2 and 6.
        auto menuWithSep = MakePlusMenu(true);
        CSPPLUS_REQUIRE(menuWithSep.object && Count(menuWithSep.object) == 10);
        auto* sItems = Begin(menuWithSep.object);
        CSPPLUS_REQUIRE(Title(sItems[0].object) == L"应用后期组");
        CSPPLUS_REQUIRE(Title(sItems[1].object) == L"画笔浮窗" && *reinterpret_cast<unsigned*>(Bytes(sItems[1].object) + 0x70) == 0);
        CSPPLUS_REQUIRE(*reinterpret_cast<wchar_t*>(Bytes(sItems[1].object) + 0x40) == L'H');
        CSPPLUS_REQUIRE(*reinterpret_cast<unsigned*>(Bytes(sItems[2].object) + 0x70) == 1); // separator before flip group
        CSPPLUS_REQUIRE(Title(sItems[3].object) == L"以画布中心翻转" && *reinterpret_cast<unsigned*>(Bytes(sItems[3].object) + 0x70) == 0);
        CSPPLUS_REQUIRE(*reinterpret_cast<wchar_t*>(Bytes(sItems[3].object) + 0x40) == L'M');
        CSPPLUS_REQUIRE(Title(sItems[4].object) == L"以笔尖位置翻转" && *reinterpret_cast<unsigned*>(Bytes(sItems[4].object) + 0x70) == 0);
        CSPPLUS_REQUIRE(*reinterpret_cast<wchar_t*>(Bytes(sItems[4].object) + 0x40) == L'B');
        CSPPLUS_REQUIRE(Title(sItems[5].object) == L"以窗口中心翻转" && *reinterpret_cast<unsigned*>(Bytes(sItems[5].object) + 0x70) == 0);
        CSPPLUS_REQUIRE(*reinterpret_cast<wchar_t*>(Bytes(sItems[5].object) + 0x40) == L'W');
        CSPPLUS_REQUIRE(*reinterpret_cast<unsigned*>(Bytes(sItems[6].object) + 0x70) == 1); // separator after flip group
        CSPPLUS_REQUIRE(Title(sItems[7].object) == L"工具设置" && *reinterpret_cast<wchar_t*>(Bytes(sItems[7].object) + 0x40) == L'S');
        CSPPLUS_REQUIRE(Title(sItems[8].object) == L"检查更新" && *reinterpret_cast<wchar_t*>(Bytes(sItems[8].object) + 0x40) == L'U');
        CSPPLUS_REQUIRE(*reinterpret_cast<unsigned*>(Bytes(sItems[8].object) + 0x78) == 1);
        CSPPLUS_REQUIRE(Title(sItems[9].object) == L"关于清漆层" && *reinterpret_cast<wchar_t*>(Bytes(sItems[9].object) + 0x40) == 0);
        ReleaseObj(menuWithSep);
        CSPPLUS_REQUIRE(gLiveControls == 0);

        // Shortcut catalog (includeSeparators=false): 8 items, zero separators, distinct mnemonics.
        auto menuNoSep = MakePlusMenu(false);
        CSPPLUS_REQUIRE(menuNoSep.object && Count(menuNoSep.object) == 8);
        auto* items = Begin(menuNoSep.object);
        CSPPLUS_REQUIRE(Title(items[0].object) == L"应用后期组" && *reinterpret_cast<wchar_t*>(Bytes(items[0].object) + 0x40) == L'A');
        CSPPLUS_REQUIRE(Title(items[1].object) == L"画笔浮窗" && *reinterpret_cast<wchar_t*>(Bytes(items[1].object) + 0x40) == L'H');
        CSPPLUS_REQUIRE(Title(items[2].object) == L"以画布中心翻转" && *reinterpret_cast<wchar_t*>(Bytes(items[2].object) + 0x40) == L'M');
        CSPPLUS_REQUIRE(Title(items[3].object) == L"以笔尖位置翻转" && *reinterpret_cast<wchar_t*>(Bytes(items[3].object) + 0x40) == L'B');
        CSPPLUS_REQUIRE(Title(items[4].object) == L"以窗口中心翻转" && *reinterpret_cast<wchar_t*>(Bytes(items[4].object) + 0x40) == L'W');
        CSPPLUS_REQUIRE(Title(items[5].object) == L"工具设置" && *reinterpret_cast<wchar_t*>(Bytes(items[5].object) + 0x40) == L'S');
        CSPPLUS_REQUIRE(Title(items[6].object) == L"检查更新" && *reinterpret_cast<wchar_t*>(Bytes(items[6].object) + 0x40) == L'U');
        CSPPLUS_REQUIRE(Title(items[7].object) == L"关于清漆层" && *reinterpret_cast<wchar_t*>(Bytes(items[7].object) + 0x40) == 0);
        for (int i = 0; i < 8; ++i) {
            const wchar_t mi = *reinterpret_cast<wchar_t*>(Bytes(items[i].object) + 0x40);
            for (int j = 0; j < i; ++j) {
                const wchar_t mj = *reinterpret_cast<wchar_t*>(Bytes(items[j].object) + 0x40);
                if (mi && mj) CSPPLUS_REQUIRE(mi != mj);
            }
        }
        // English menu verification (global UI language = EnUS)
        {
            CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
            auto menuEn = MakePlusMenu(true);
            CSPPLUS_REQUIRE(menuEn.object && Count(menuEn.object) == 10);
            auto* eItems = Begin(menuEn.object);
            CSPPLUS_REQUIRE(Title(eItems[0].object) == L"Apply Effects Group");
            CSPPLUS_REQUIRE(Title(eItems[1].object) == L"Brush Quick HUD");
            CSPPLUS_REQUIRE(Title(eItems[3].object) == L"Flip Around Canvas Center");
            CSPPLUS_REQUIRE(Title(eItems[4].object) == L"Flip Around Brush Tip");
            CSPPLUS_REQUIRE(Title(eItems[5].object) == L"Flip Around Window Center");
            CSPPLUS_REQUIRE(Title(eItems[7].object) == L"Tool Settings");
            CSPPLUS_REQUIRE(Title(eItems[8].object) == L"Check for Updates");
            CSPPLUS_REQUIRE(Title(eItems[9].object) == L"About CSP Tool PLUS");
            ReleaseObj(menuEn);
            CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
        }

        // Clicking Check Update dispatches through UpdateChecker::ShowUpdateDialog() and guards re-entry.
        UpdateChecker::gDialogOpenMock = false;
        UpdateChecker::gShowDialogCalls = 0;
        CSPPLUS_REQUIRE(CommandEnabled(CHECK_UPDATE_ID));
        RunCommand(CHECK_UPDATE_ID);
        CSPPLUS_REQUIRE(UpdateChecker::gShowDialogCalls == 1);
        UpdateChecker::gDialogOpenMock = true;
        CSPPLUS_REQUIRE(!CommandEnabled(CHECK_UPDATE_ID));
        UpdateChecker::gDialogOpenMock = false;
        // Clicking About dispatches through Channel B ShowAboutDialog().
        gAboutCalls = 0;
        RunCommand(ABOUT_ID);
        CSPPLUS_REQUIRE(gAboutCalls == 1);
        // Clicking / shortcut-triggering 画笔浮窗 dispatches through BrushSizeHudModule::ToggleFromShortcut().
        BrushSizeHudModule::gHudAvail = true;
        BrushSizeHudModule::gHudToggleCalls = 0;
        CSPPLUS_REQUIRE(CommandEnabled(BRUSH_HUD_ID));
        RunCommand(BRUSH_HUD_ID);
        CSPPLUS_REQUIRE(BrushSizeHudModule::gHudToggleCalls == 1);
        BrushSizeHudModule::gHudAvail = false;
        CSPPLUS_REQUIRE(!CommandEnabled(BRUSH_HUD_ID));
        BrushSizeHudModule::gHudAvail = true;
        for (int i = 0; i < 8; ++i) {
            CSPPLUS_REQUIRE(*reinterpret_cast<unsigned*>(Bytes(items[i].object) + 0x70) == 0);
        }
        ReleaseObj(menuNoSep);
        CSPPLUS_REQUIRE(gLiveControls == 0);

        // Exercise real SetMenuParamChecked(param, true/false) writing +0x18/+0x1c.
        alignas(16) unsigned char param[0x70]{};
        SetMenuParamChecked(param, true);
        CSPPLUS_REQUIRE(*reinterpret_cast<int*>(param + 0x18) == 1 && *reinterpret_cast<int*>(param + 0x1c) == 1);
        SetMenuParamChecked(param, false);
        CSPPLUS_REQUIRE(*reinterpret_cast<int*>(param + 0x18) == 0 && *reinterpret_cast<int*>(param + 0x1c) == 1);

        host = nullptr;
        separatorReady = false;
        setCheckedReady = false;
        VirtualFree(fakeBase, 0, MEM_RELEASE);
    }

    // Verify 3-way mutual exclusion & global master-switch coupling.
    CanvasFlipModule::gAvail = true;
    CanvasFlipModule::gEnabled = true;
    CanvasFlipModule::gMode = CanvasFlipModule::PivotMode::SmartCenter;
    gSaveCalls = 0;

    CSPPLUS_REQUIRE(CommandEnabled(FLIP_CANVAS_CENTER_ID) && CommandEnabled(FLIP_BRUSH_TIP_ID) && CommandEnabled(FLIP_WINDOW_CENTER_ID));
    CSPPLUS_REQUIRE(CommandChecked(FLIP_CANVAS_CENTER_ID) && !CommandChecked(FLIP_BRUSH_TIP_ID) && !CommandChecked(FLIP_WINDOW_CENTER_ID));

    // Clicking "以笔尖位置翻转" turns it ON and automatically turns the other two OFF.
    RunCommand(FLIP_BRUSH_TIP_ID);
    CSPPLUS_REQUIRE(gSaveCalls == 1);
    CSPPLUS_REQUIRE(!CommandChecked(FLIP_CANVAS_CENTER_ID) && CommandChecked(FLIP_BRUSH_TIP_ID) && !CommandChecked(FLIP_WINDOW_CENTER_ID));
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode() == CanvasFlipModule::PivotMode::BrushCursor);

    // Clicking "以窗口中心翻转" turns it ON (native CSP flip) and unchecks both canvas-center & brush-tip!
    RunCommand(FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(gSaveCalls == 2);
    CSPPLUS_REQUIRE(!CommandChecked(FLIP_CANVAS_CENTER_ID) && !CommandChecked(FLIP_BRUSH_TIP_ID) && CommandChecked(FLIP_WINDOW_CENTER_ID));
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode() == CanvasFlipModule::PivotMode::WindowCenter);

    // Clicking "以窗口中心翻转" again stays checked (radio behavior).
    RunCommand(FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(!CommandChecked(FLIP_CANVAS_CENTER_ID) && !CommandChecked(FLIP_BRUSH_TIP_ID) && CommandChecked(FLIP_WINDOW_CENTER_ID));

    // Clicking "以画布中心翻转" turns it ON and automatically turns both others OFF.
    RunCommand(FLIP_CANVAS_CENTER_ID);
    CSPPLUS_REQUIRE(CommandChecked(FLIP_CANVAS_CENTER_ID) && !CommandChecked(FLIP_BRUSH_TIP_ID) && !CommandChecked(FLIP_WINDOW_CENTER_ID));
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode() == CanvasFlipModule::PivotMode::SmartCenter);

    // Turning OFF global master switch disables & unchecks all 3 items, and ignores commands.
    RunCommand(FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode() == CanvasFlipModule::PivotMode::WindowCenter);
    CanvasFlipModule::SetEnabled(false);
    const int callsBeforeDisabled = gSaveCalls;
    CSPPLUS_REQUIRE(!CommandEnabled(FLIP_CANVAS_CENTER_ID) && !CommandEnabled(FLIP_BRUSH_TIP_ID) && !CommandEnabled(FLIP_WINDOW_CENTER_ID));
    CSPPLUS_REQUIRE(!CommandChecked(FLIP_CANVAS_CENTER_ID) && !CommandChecked(FLIP_BRUSH_TIP_ID) && !CommandChecked(FLIP_WINDOW_CENTER_ID));
    RunCommand(FLIP_CANVAS_CENTER_ID);
    RunCommand(FLIP_BRUSH_TIP_ID);
    RunCommand(FLIP_WINDOW_CENTER_ID);
    CSPPLUS_REQUIRE(gSaveCalls == callsBeforeDisabled);
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode() == CanvasFlipModule::PivotMode::WindowCenter);

    // Turning global master switch back ON restores the remembered WindowCenter checkmark!
    CanvasFlipModule::SetEnabled(true);
    CSPPLUS_REQUIRE(CommandEnabled(FLIP_CANVAS_CENTER_ID) && CommandEnabled(FLIP_BRUSH_TIP_ID) && CommandEnabled(FLIP_WINDOW_CENTER_ID));
    CSPPLUS_REQUIRE(!CommandChecked(FLIP_CANVAS_CENTER_ID) && !CommandChecked(FLIP_BRUSH_TIP_ID) && CommandChecked(FLIP_WINDOW_CENTER_ID));

    // Verify MixPaletteModule central router bridge in HookExecute & HookDispatch
    // (including query enabled/disabled packing, execute interception, pass-through,
    // and s_dispatchDepth recursive-chain guard).
    {
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(Csp515::Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(Csp515::Hash)"); }
        execute = FakeOrigExecute;
        dispatch = FakeOrigDispatch;
        coreSubclassLatched.store(true);
        nativeCallbacksActive.store(true);

        // 1) HookExecute intercepts when MixPaletteModule::TryHandleExecute returns true.
        MixPaletteModule::gExecCalls = 0;
        MixPaletteModule::gInterceptExec = true;
        gOrigExecuteCalls = 0;
        { const bool _csp_ok = static_cast<bool>(HookExecute(nullptr, 0x5555u, 0, 0) == 1); CSPPLUS_REQUIRE_MSG(_csp_ok, "HookExecute(nullptr, 0x5555u, 0, 0) == 1"); }
        CSPPLUS_REQUIRE(MixPaletteModule::gExecCalls == 1 && MixPaletteModule::gLastExecId == 0x5555u);
        CSPPLUS_REQUIRE(gOrigExecuteCalls == 0);

        // 2) HookExecute passes through to original execute when not intercepted.
        MixPaletteModule::gInterceptExec = false;
        { const bool _csp_ok = static_cast<bool>(HookExecute(nullptr, 0x5556u, 0, 0) == 77); CSPPLUS_REQUIRE_MSG(_csp_ok, "HookExecute(nullptr, 0x5556u, 0, 0) == 77"); }
        CSPPLUS_REQUIRE(MixPaletteModule::gExecCalls == 2 && MixPaletteModule::gLastExecId == 0x5556u);
        CSPPLUS_REQUIRE(gOrigExecuteCalls == 1);

        // 3) HookDispatch query intercepted (disabled -> packs 0, consumes without calling dispatch).
        FakeCmdEvent evQuery{kFakeQueryType, 0x6001u};
        MixPaletteModule::gDispatchCalls = 0;
        MixPaletteModule::gInterceptDispatch = true;
        MixPaletteModule::gDispatchEnabled = false;
        gSetEnabledCalls = gPackParamCalls = gDtorParamCalls = gOrigDispatchCalls = 0;
        { const bool _csp_ok = static_cast<bool>(HookDispatch(nullptr, &evQuery, 0) == 1); CSPPLUS_REQUIRE_MSG(_csp_ok, "HookDispatch(nullptr, &evQuery, 0) == 1"); }
        CSPPLUS_REQUIRE(MixPaletteModule::gDispatchCalls == 1 && MixPaletteModule::gLastDispatchId == 0x6001u && MixPaletteModule::gLastDispatchQuery);
        CSPPLUS_REQUIRE(gSetEnabledCalls == 1 && gLastSetEnabledVal == 0 && gPackParamCalls == 1 && gDtorParamCalls == 1 && gOrigDispatchCalls == 0);

        // 4) HookDispatch query intercepted (enabled -> packs 1).
        MixPaletteModule::gDispatchEnabled = true;
        { const bool _csp_ok = static_cast<bool>(HookDispatch(nullptr, &evQuery, 0) == 1); CSPPLUS_REQUIRE_MSG(_csp_ok, "HookDispatch(nullptr, &evQuery, 0) == 1"); }
        CSPPLUS_REQUIRE(gSetEnabledCalls == 2 && gLastSetEnabledVal == 1 && gPackParamCalls == 2 && gDtorParamCalls == 2 && gOrigDispatchCalls == 0);

        // 5) HookDispatch execute intercepted -> no SetEnabled/PackParam, consumes cleanly.
        FakeCmdEvent evExec{kFakeExecType, 0x6002u};
        { const bool _csp_ok = static_cast<bool>(HookDispatch(nullptr, &evExec, 0) == 1); CSPPLUS_REQUIRE_MSG(_csp_ok, "HookDispatch(nullptr, &evExec, 0) == 1"); }
        CSPPLUS_REQUIRE(MixPaletteModule::gLastDispatchId == 0x6002u && !MixPaletteModule::gLastDispatchQuery);
        CSPPLUS_REQUIRE(gSetEnabledCalls == 2 && gPackParamCalls == 2 && gDtorParamCalls == 3 && gOrigDispatchCalls == 0);

        // 6) HookDispatch pass-through with nested responder recursion: TryHandleDispatch called ONLY once (depth 0)!
        MixPaletteModule::gInterceptDispatch = false;
        MixPaletteModule::gDispatchCalls = 0;
        gOrigDispatchCalls = 0;
        gOrigDispatchRecurse = true;
        { const bool _csp_ok = static_cast<bool>(HookDispatch(nullptr, &evExec, 0) == 88); CSPPLUS_REQUIRE_MSG(_csp_ok, "HookDispatch(nullptr, &evExec, 0) == 88"); }
        CSPPLUS_REQUIRE(gOrigDispatchCalls == 2);
        CSPPLUS_REQUIRE(MixPaletteModule::gDispatchCalls == 1);
        CSPPLUS_REQUIRE(s_dispatchDepth == 0);

        nativeCallbacksActive.store(false);
        execute = nullptr;
        dispatch = nullptr;
    }

    // Verify non-5.1.5 host omits CSP 5.1.5 flip menu entries cleanly while keeping 画笔浮窗.
    { const bool _csp_ok = static_cast<bool>(CspHost::Select(CspHost::Csp510Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(CspHost::Csp510Hash)"); }
    CSPPLUS_REQUIRE(!IsFlipPivotCommand(FLIP_CANVAS_CENTER_ID) && !IsFlipPivotCommand(FLIP_BRUSH_TIP_ID) && !IsFlipPivotCommand(FLIP_WINDOW_CENTER_ID));
    {
        auto menu510 = MakePlusMenu(true);
        CSPPLUS_REQUIRE(menu510.object && Count(menu510.object) == 5);
        ReleaseObj(menu510);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    // Verify Profile v2 explicit capability flags (e.g., CSP 5.2.0 with flip enabled, layerLabel disabled)
    // work completely independently of CspHost::selected!
    {
        CspHost::selected.store(CspHost::Kind::Unknown);
        menuBinding = CspProfileV2::MenuBinding{};
        menuBinding.present = true;
        menuBinding.capLayerLabelCommand = false;
        menuBinding.capFlipPivotCommands = true;
        menuBinding.helpItemId = 0x000d0164u;
        // Temporarily keep menuBindingExplicit=false only for mocked CspNative dispatch,
        // while verifying CapFlipPivot/CapLayerLabel behavior when menuBindingExplicit=true:
        menuBindingExplicit = true;
        CSPPLUS_REQUIRE(!CapLayerLabel() && CapFlipPivot());
        CSPPLUS_REQUIRE(!IsCommand(0x7cf00106u) && !IsCommand(0x7cf00107u));
        CSPPLUS_REQUIRE(IsFlipPivotCommand(FLIP_CANVAS_CENTER_ID) && IsFlipPivotCommand(FLIP_BRUSH_TIP_ID) && IsFlipPivotCommand(FLIP_WINDOW_CENTER_ID));
        menuBinding.capFlipPivotCommands = false;
        CSPPLUS_REQUIRE(!IsFlipPivotCommand(FLIP_CANVAS_CENTER_ID) && !IsFlipPivotCommand(FLIP_WINDOW_CENTER_ID));
        menuBindingExplicit = false;
    }

    // Verify 滤镜++ top-level menu placement (immediately right of 滤镜), 模糊 secondary submenu
    // with all 5 sorted smooth blur filters, preservation of non-blur items & 3rd-party plugin
    // categories, removal of 流畅调色 from 滤镜, and native Shortcut Catalog traversal with 0 leaks.
    {
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(Csp515::Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(Csp515::Hash)"); }
        g_dualFilterMenuMode.store(true);
        menuBinding = CspProfileV2::MenuBinding{};
        menuBindingExplicit = false;
        filterPluginBinding = CspProfileV2::FilterPluginMenuBinding{};
        filterPluginBinding.present = true;
        filterPluginBinding.filterItemId = 0x000f015au;
        filterPluginHookReady = true;
        buildFilterPluginMenu = FakeOrigBuildFilterPluginMenu;
        buildShortcutCatalog = FakeOrigBuildShortcutCatalog;
        nativeCallbacksActive.store(true);
        host = reinterpret_cast<void*>(1);

        // Build mock native main menu bar: 文件 | 滤镜 | 窗口 | 帮助
        auto mainBar = MakeMenu();
        auto makeTop = [&](unsigned id, const wchar_t* title) {
            auto sub = MakeMenu();
            auto it = MakeItem(id, title, 0);
            SetSubmenu(it.object, &sub);
            Append(mainBar.object, it);
        };
        makeTop(0x000f0101u, L"文件");
        makeTop(0x000f015au, L"滤镜");
        makeTop(0x000f0160u, L"窗口");
        makeTop(0x000d0164u, L"帮助");

        // HookLoad -> AddMenu mounts 滤镜++ immediately right of 滤镜 AND appends 清漆层!
        AddMenu(mainBar.object);
        CSPPLUS_REQUIRE(Count(mainBar.object) == 6);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[1].object) == L"滤镜"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[1].object) == L\"滤镜\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[2].object) == L"滤镜++"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[2].object) == L\"滤镜++\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[3].object) == L"窗口"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[3].object) == L\"窗口\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[4].object) == L"帮助"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[4].object) == L\"帮助\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[5].object) == L"清漆层"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[5].object) == L\"清漆层\""); }

        // Build mock Triglav plugin menu returned by buildFilterPluginMenu:
        //   流畅调色 -> {镜头模糊, 旋转模糊, 替换颜色, 移动模糊, 径向模糊, 高斯模糊}
        //   ThirdParty -> {CustomFX}
        auto pluginMenu = MakeMenu();
        auto smoothSub = MakeMenu();
        auto addPluginLeaf = [&](void* m, unsigned cmdId, const wchar_t* title) {
            auto it = MakeItem(cmdId, title, 0);
            *reinterpret_cast<unsigned*>(Bytes(it.object) + 0x48) = cmdId;
            Append(m, it);
        };
        addPluginLeaf(smoothSub.object, 0x91005u, L"镜头模糊");
        addPluginLeaf(smoothSub.object, 0x91004u, L"旋转模糊");
        addPluginLeaf(smoothSub.object, 0x91099u, L"替换颜色");
        addPluginLeaf(smoothSub.object, 0x91002u, L"移动模糊");
        addPluginLeaf(smoothSub.object, 0x91003u, L"径向模糊");
        addPluginLeaf(smoothSub.object, 0x91001u, L"高斯模糊");
        auto smoothCat = MakeItem(0, L"流畅调色", 0);
        SetSubmenu(smoothCat.object, &smoothSub);
        Append(pluginMenu.object, smoothCat);

        auto otherSub = MakeMenu();
        addPluginLeaf(otherSub.object, 0x92001u, L"CustomFX");
        auto otherCat = MakeItem(0, L"ThirdParty", 0);
        SetSubmenu(otherCat.object, &otherSub);
        Append(pluginMenu.object, otherCat);

        // Invoke HookBuildFilterPluginMenu!
        HookBuildFilterPluginMenu(nullptr, &pluginMenu, 1);

        // 1) 流畅调色 MUST be removed from pluginMenu, while ThirdParty remains intact!
        CSPPLUS_REQUIRE(Count(pluginMenu.object) == 1);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(pluginMenu.object)[0].object) == L"ThirdParty"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(pluginMenu.object)[0].object) == L\"ThirdParty\""); }

        // 2) Main menu bar MUST now be: 文件 | 滤镜 | 滤镜++ | 窗口 | 帮助 | 清漆层
        CSPPLUS_REQUIRE(Count(mainBar.object) == 6);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[0].object) == L"文件"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[0].object) == L\"文件\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[1].object) == L"滤镜"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[1].object) == L\"滤镜\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[2].object) == L"滤镜++"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[2].object) == L\"滤镜++\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[3].object) == L"窗口"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[3].object) == L\"窗口\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[4].object) == L"帮助"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[4].object) == L\"帮助\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(mainBar.object)[5].object) == L"清漆层"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(mainBar.object)[5].object) == L\"清漆层\""); }

        // 3) Inside 滤镜++: [0] = 模糊 submenu (5 sorted blur filters), [1] = 替换颜色!
        void* fpSub = *reinterpret_cast<void**>(Bytes(Begin(mainBar.object)[2].object) + 0xb0);
        CSPPLUS_REQUIRE(fpSub && Count(fpSub) == 2);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[0].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[0].object) == L\"模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[1].object) == L"替换颜色"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[1].object) == L\"替换颜色\""); }
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(fpSub)[1].object) + 0x48) == 0x91099u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(fpSub)[1].object) + 0x48) == 0x91099u"); }

        void* blurSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[0].object) + 0xb0);
        CSPPLUS_REQUIRE(blurSub && Count(blurSub) == 5);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[0].object) == L"高斯模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[0].object) == L\"高斯模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[1].object) == L"移动模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[1].object) == L\"移动模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[2].object) == L"径向模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[2].object) == L\"径向模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[3].object) == L"旋转模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[3].object) == L\"旋转模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[4].object) == L"镜头模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[4].object) == L\"镜头模糊\""); }
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(blurSub)[0].object) + 0x48) == 0x91001u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(blurSub)[0].object) + 0x48) == 0x91001u"); }
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(blurSub)[4].object) + 0x48) == 0x91005u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(blurSub)[4].object) + 0x48) == 0x91005u"); }

        // 4) Shortcut Catalog MUST contain top-level 滤镜++ -> 模糊 -> 5 blur items + 替换颜色, and 清漆层!
        FakeCatalog cat{};
        cat.raw.resize(32, 0);
        cat.first = cat.raw.data();
        cat.last = cat.raw.data() + cat.raw.size();
        HookShortcutCatalog(&cat, nullptr, nullptr, nullptr, 0);
        bool sawFpRoot = false, sawBlurSub = false, sawLensLeaf = false, sawPlusRoot = false;
        for (const auto& r : cat.rows) {
            if (r.depth == 0 && r.isRoot == 1 && r.cmdId == FILTER_PLUS_ROOT_ID && r.title == L"滤镜++") sawFpRoot = true;
            if (r.depth == 1 && r.assignable == 0 && r.title == L"模糊") sawBlurSub = true;
            if (r.depth == 2 && r.assignable == 1 && r.cmdId == 0x91005u && r.title == L"镜头模糊") sawLensLeaf = true;
            if (r.depth == 0 && r.isRoot == 1 && r.cmdId == ROOT_ID && r.title == L"清漆层") sawPlusRoot = true;
        }
        CSPPLUS_REQUIRE(sawFpRoot && sawBlurSub && sawLensLeaf && sawPlusRoot);

        // 5) Full cleanup leaks zero NativeShared controls!
        ReleaseObj(pluginMenu);
        ReleaseObj(mainBar);
        ShutdownCspPlusMenu();
        nativeCallbacksActive.store(false);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    // Also verify real CSP/UDM 1-item chunked loadMenu behavior:
    // 滤镜 (0x000d0151) arrives in its own 1-item chunk, 帮助 (0x000d0160) in another!
    {
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(CspHost::Udm405Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(CspHost::Udm405Hash)"); }
        g_dualFilterMenuMode.store(true);
        menuBinding = CspProfileV2::MenuBinding{};
        menuBindingExplicit = false;
        filterPluginBinding = CspProfileV2::FilterPluginMenuBinding{};
        filterPluginBinding.present = true;
        filterPluginBinding.filterItemId = 0x000d0151u;
        filterPluginHookReady = true;
        buildFilterPluginMenu = FakeOrigBuildFilterPluginMenu;
        nativeCallbacksActive.store(true);
        host = reinterpret_cast<void*>(1);

        auto filterChunk = MakeMenu();
        {
            auto sub = MakeMenu();
            auto it = MakeItem(0x000d0151u, L"滤镜", 0);
            SetSubmenu(it.object, &sub);
            Append(filterChunk.object, it);
        }
        AddMenu(filterChunk.object);
        CSPPLUS_REQUIRE(Count(filterChunk.object) == 2);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(filterChunk.object)[0].object) == L"滤镜"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(filterChunk.object)[0].object) == L\"滤镜\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(filterChunk.object)[1].object) == L"滤镜++"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(filterChunk.object)[1].object) == L\"滤镜++\""); }

        auto helpChunk = MakeMenu();
        {
            auto sub = MakeMenu();
            auto it = MakeItem(0x000d0160u, L"帮助", 0);
            SetSubmenu(it.object, &sub);
            Append(helpChunk.object, it);
        }
        AddMenu(helpChunk.object);
        CSPPLUS_REQUIRE(Count(helpChunk.object) == 2);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(helpChunk.object)[0].object) == L"帮助"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(helpChunk.object)[0].object) == L\"帮助\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(helpChunk.object)[1].object) == L"清漆层"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(helpChunk.object)[1].object) == L\"清漆层\""); }

        // Build plugin menu with 流畅调色 -> {镜头模糊, 高斯模糊}
        auto pluginMenu = MakeMenu();
        auto smoothSub = MakeMenu();
        auto mkLeaf = [&](unsigned id, const wchar_t* title) {
            auto it = MakeItem(id, title, 0);
            *reinterpret_cast<unsigned*>(Bytes(it.object) + 0x48) = id;
            Append(smoothSub.object, it);
        };
        mkLeaf(0x91005u, L"镜头模糊");
        mkLeaf(0x91001u, L"高斯模糊");
        auto smoothCat = MakeItem(0, L"流畅调色", 0);
        SetSubmenu(smoothCat.object, &smoothSub);
        Append(pluginMenu.object, smoothCat);

        HookBuildFilterPluginMenu(nullptr, &pluginMenu, 0);
        CSPPLUS_REQUIRE(Count(pluginMenu.object) == 0);
        void* fpSub = *reinterpret_cast<void**>(Bytes(Begin(filterChunk.object)[1].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(fpSub && Count(fpSub) == 1 && Title(Begin(fpSub)[0].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "fpSub && Count(fpSub) == 1 && Title(Begin(fpSub)[0].object) == L\"模糊\""); }
        void* blurSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[0].object) + 0xb0);
        CSPPLUS_REQUIRE(blurSub && Count(blurSub) == 2);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[0].object) == L"高斯模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[0].object) == L\"高斯模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(blurSub)[1].object) == L"镜头模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(blurSub)[1].object) == L\"镜头模糊\""); }

        ReleaseObj(pluginMenu);
        ReleaseObj(filterChunk);
        ReleaseObj(helpChunk);
        ShutdownCspPlusMenu();
        nativeCallbacksActive.store(false);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    // Verify native 滤镜 dangling separator cleanup + ALL 6 native filter categories in exact native order
    // + GetLoadedSmoothFilterCategories() parent-only snapshot for Settings UI!
    {
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(Csp515::Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(Csp515::Hash)"); }
        g_dualFilterMenuMode.store(true);
        menuBinding = CspProfileV2::MenuBinding{};
        menuBindingExplicit = false;
        filterPluginBinding = CspProfileV2::FilterPluginMenuBinding{};
        filterPluginBinding.present = true;
        filterPluginBinding.filterItemId = 0x000f015au;
        filterPluginHookReady = true;
        buildFilterPluginMenu = FakeOrigBuildFilterPluginMenu;
        nativeCallbacksActive.store(true);
        host = reinterpret_cast<void*>(1);

        auto filterChunk = MakeMenu();
        {
            auto sub = MakeMenu();
            auto it = MakeItem(0x000f015au, L"滤镜", 0);
            SetSubmenu(it.object, &sub);
            Append(filterChunk.object, it);
        }
        AddMenu(filterChunk.object);
        { const bool _csp_ok = static_cast<bool>(Count(filterChunk.object) == 2 && Title(Begin(filterChunk.object)[1].object) == L"滤镜++"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(filterChunk.object) == 2 && Title(Begin(filterChunk.object)[1].object) == L\"滤镜++\""); }

        auto addLeaf = [&](void* m, unsigned id, const wchar_t* title) {
            auto it = MakeItem(id, title, 0);
            *reinterpret_cast<unsigned*>(Bytes(it.object) + 0x48) = id;
            Append(m, it);
        };
        auto addNativeCat = [&](void* rootMenu, const wchar_t* catTitle, std::initializer_list<const wchar_t*> items) {
            auto sub = MakeMenu();
            unsigned id = 0x80000u;
            for (const wchar_t* s : items) addLeaf(sub.object, id++, s);
            auto cat = MakeItem(0, catTitle, 0);
            SetSubmenu(cat.object, &sub);
            Append(rootMenu, cat);
        };

        auto makeTestSep = [&]() {
            NativeShared s{};
            CreateSepItem(&s);
            return s;
        };

        // Case A: 6 official CSP categories + trailing separator + 流畅调色 + 流畅变换 + nested 滤镜++
        auto pluginMenu = MakeMenu();
        addNativeCat(pluginMenu.object, L"模糊", {L"模糊", L"模糊（强）", L"高斯模糊", L"移动模糊", L"径向模糊", L"旋转模糊", L"平滑"});
        addNativeCat(pluginMenu.object, L"变换", {L"失真修正", L"全景转换", L"鱼眼镜头", L"拉伸", L"极坐标转换", L"波"});
        addNativeCat(pluginMenu.object, L"锐化", {L"锐化", L"锐化（强）", L"取消锐化蒙版"});
        addNativeCat(pluginMenu.object, L"效果", {L"插画风格", L"马赛克", L"铅笔画风格", L"杂色", L"色差（色偏）"});
        addNativeCat(pluginMenu.object, L"描画", {L"柏林噪声"});
        addNativeCat(pluginMenu.object, L"修正线条绘制", {L"清理杂点", L"修正线宽"});
        Append(pluginMenu.object, makeTestSep()); // Native separator before 3rd-party plugins!

        // Smooth plugins placed in shuffled order across flat 流畅调色, category-named 流畅变换, and nested 滤镜++
        {
            auto smoothSub = MakeMenu();
            addLeaf(smoothSub.object, 0x93001u, L"镜头模糊");
            addLeaf(smoothSub.object, 0x93002u, L"移动模糊");
            addLeaf(smoothSub.object, 0x93003u, L"高斯模糊");
            addLeaf(smoothSub.object, 0x93004u, L"取消锐化蒙版");
            addLeaf(smoothSub.object, 0x93005u, L"锐化");
            addLeaf(smoothSub.object, 0x93006u, L"柏林噪声");
            addLeaf(smoothSub.object, 0x93007u, L"修正线宽");
            addLeaf(smoothSub.object, 0x93008u, L"清理杂点");
            addLeaf(smoothSub.object, 0x93009u, L"替换颜色");
            auto smoothCat = MakeItem(0, L"流畅调色", 0);
            SetSubmenu(smoothCat.object, &smoothSub);
            Append(pluginMenu.object, smoothCat);
        }
        {
            auto smoothDistort = MakeMenu();
            addLeaf(smoothDistort.object, 0x93101u, L"极坐标转换");
            addLeaf(smoothDistort.object, 0x93102u, L"鱼眼镜头");
            addLeaf(smoothDistort.object, 0x93103u, L"失真修正");
            auto cat = MakeItem(0, L"流畅变换", 0);
            SetSubmenu(cat.object, &smoothDistort);
            Append(pluginMenu.object, cat);
        }
        {
            auto nestedRoot = MakeMenu();
            auto nestedEff = MakeMenu();
            addLeaf(nestedEff.object, 0x93201u, L"色差（色偏）");
            addLeaf(nestedEff.object, 0x93202u, L"马赛克");
            auto effItem = MakeItem(0, L"效果", 0);
            SetSubmenu(effItem.object, &nestedEff);
            Append(nestedRoot.object, effItem);
            auto fpCat = MakeItem(0, L"滤镜++", 0);
            SetSubmenu(fpCat.object, &nestedRoot);
            Append(pluginMenu.object, fpCat);
        }

        CSPPLUS_REQUIRE(Count(pluginMenu.object) == 10);
        { const bool _csp_ok = static_cast<bool>(IsSeparatorItem(Begin(pluginMenu.object)[6].object)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IsSeparatorItem(Begin(pluginMenu.object)[6].object)"); }
        HookBuildFilterPluginMenu(nullptr, &pluginMenu, 1);

        // Native 滤镜 MUST have ZERO dangling bottom separator and ONLY the 6 official categories!
        CSPPLUS_REQUIRE(Count(pluginMenu.object) == 6);
        { const bool _csp_ok = static_cast<bool>(!IsSeparatorItem(Begin(pluginMenu.object)[Count(pluginMenu.object) - 1].object)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!IsSeparatorItem(Begin(pluginMenu.object)[Count(pluginMenu.object) - 1].object)"); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(pluginMenu.object)[0].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(pluginMenu.object)[0].object) == L\"模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(pluginMenu.object)[5].object) == L"修正线条绘制"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(pluginMenu.object)[5].object) == L\"修正线条绘制\""); }

        // 滤镜++ MUST contain all 6 submenus strictly in native 滤镜 order, followed by top-level 替换颜色!
        void* fpSub = *reinterpret_cast<void**>(Bytes(Begin(filterChunk.object)[1].object) + 0xb0);
        CSPPLUS_REQUIRE(fpSub && Count(fpSub) == 7);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[0].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[0].object) == L\"模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[1].object) == L"变换"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[1].object) == L\"变换\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[2].object) == L"锐化"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[2].object) == L\"锐化\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[3].object) == L"效果"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[3].object) == L\"效果\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[4].object) == L"描画"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[4].object) == L\"描画\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[5].object) == L"修正线条绘制"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[5].object) == L\"修正线条绘制\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[6].object) == L"替换颜色"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[6].object) == L\"替换颜色\""); }

        // Verify per-submenu item order strictly matches native 滤镜!
        void* blurSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[0].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(Count(blurSub) == 3 && Title(Begin(blurSub)[0].object) == L"高斯模糊" &&
               Title(Begin(blurSub)[1].object) == L"移动模糊" && Title(Begin(blurSub)[2].object) == L"镜头模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(blurSub) == 3 && Title(Begin(blurSub)[0].object) == L\"高斯模糊\" && Title(Begin(blurSub)[1].object) == L\"移动模糊\" && Title(Begin(blurSub)[2].object) == L\"镜头模糊\""); }
        void* distortSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[1].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(Count(distortSub) == 3 && Title(Begin(distortSub)[0].object) == L"失真修正" &&
               Title(Begin(distortSub)[1].object) == L"鱼眼镜头" && Title(Begin(distortSub)[2].object) == L"极坐标转换"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(distortSub) == 3 && Title(Begin(distortSub)[0].object) == L\"失真修正\" && Title(Begin(distortSub)[1].object) == L\"鱼眼镜头\" && Title(Begin(distortSub)[2].object) == L\"极坐标转换\""); }
        void* sharpSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[2].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(Count(sharpSub) == 2 && Title(Begin(sharpSub)[0].object) == L"锐化" &&
               Title(Begin(sharpSub)[1].object) == L"取消锐化蒙版"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(sharpSub) == 2 && Title(Begin(sharpSub)[0].object) == L\"锐化\" && Title(Begin(sharpSub)[1].object) == L\"取消锐化蒙版\""); }
        void* effSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[3].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(Count(effSub) == 2 && Title(Begin(effSub)[0].object) == L"马赛克" &&
               Title(Begin(effSub)[1].object) == L"色差（色偏）"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(effSub) == 2 && Title(Begin(effSub)[0].object) == L\"马赛克\" && Title(Begin(effSub)[1].object) == L\"色差（色偏）\""); }
        void* renderSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[4].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(Count(renderSub) == 1 && Title(Begin(renderSub)[0].object) == L"柏林噪声"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(renderSub) == 1 && Title(Begin(renderSub)[0].object) == L\"柏林噪声\""); }
        void* lineSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[5].object) + 0xb0);
        { const bool _csp_ok = static_cast<bool>(Count(lineSub) == 2 && Title(Begin(lineSub)[0].object) == L"清理杂点" &&
               Title(Begin(lineSub)[1].object) == L"修正线宽"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(lineSub) == 2 && Title(Begin(lineSub)[0].object) == L\"清理杂点\" && Title(Begin(lineSub)[1].object) == L\"修正线宽\""); }

        // Verify Settings parent-category snapshot!
        const auto cats = GetLoadedSmoothFilterCategories();
        CSPPLUS_REQUIRE(cats.size() == 6);
        CSPPLUS_REQUIRE(cats[0].categoryName == L"模糊" && cats[0].itemNames.size() == 3);
        CSPPLUS_REQUIRE(cats[1].categoryName == L"变换" && cats[1].itemNames.size() == 3);
        CSPPLUS_REQUIRE(cats[2].categoryName == L"锐化" && cats[2].itemNames.size() == 2);
        CSPPLUS_REQUIRE(cats[3].categoryName == L"效果" && cats[3].itemNames.size() == 2);
        CSPPLUS_REQUIRE(cats[4].categoryName == L"描画" && cats[4].itemNames.size() == 1);
        CSPPLUS_REQUIRE(cats[5].categoryName == L"修正线条绘制" && cats[5].itemNames.size() == 2);

        // Case B: When a real non-smooth 3rd-party plugin exists alongside 流畅调色, separator MUST be preserved!
        auto pluginMenuB = MakeMenu();
        addNativeCat(pluginMenuB.object, L"修正线条绘制", {L"修正线宽"});
        addNativeCat(pluginMenuB.object, L"模糊", {L"高斯模糊"});
        Append(pluginMenuB.object, makeTestSep());
        {
            auto s = MakeMenu();
            addLeaf(s.object, 0x94001u, L"高斯模糊");
            addLeaf(s.object, 0x94002u, L"修正线宽");
            auto c = MakeItem(0, L"流畅调色", 0);
            SetSubmenu(c.object, &s);
            Append(pluginMenuB.object, c);
        }
        addNativeCat(pluginMenuB.object, L"ThirdPartyFX", {L"CustomShader"});
        CSPPLUS_REQUIRE(Count(pluginMenuB.object) == 5);
        { const bool _csp_ok = static_cast<bool>(IsSeparatorItem(Begin(pluginMenuB.object)[2].object)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IsSeparatorItem(Begin(pluginMenuB.object)[2].object)"); }
        HookBuildFilterPluginMenu(nullptr, &pluginMenuB, 1);
        CSPPLUS_REQUIRE(Count(pluginMenuB.object) == 4);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(pluginMenuB.object)[0].object) == L"修正线条绘制"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(pluginMenuB.object)[0].object) == L\"修正线条绘制\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(pluginMenuB.object)[1].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(pluginMenuB.object)[1].object) == L\"模糊\""); }
        { const bool _csp_ok = static_cast<bool>(IsSeparatorItem(Begin(pluginMenuB.object)[2].object)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IsSeparatorItem(Begin(pluginMenuB.object)[2].object)"); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(pluginMenuB.object)[3].object) == L"ThirdPartyFX"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(pluginMenuB.object)[3].object) == L\"ThirdPartyFX\""); }
        // And 滤镜++ adopts the new native order [修正线条绘制, 模糊]!
        CSPPLUS_REQUIRE(Count(fpSub) == 2);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[0].object) == L"修正线条绘制"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[0].object) == L\"修正线条绘制\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[1].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[1].object) == L\"模糊\""); }

        ReleaseObj(pluginMenuB);
        ReleaseObj(pluginMenu);
        ReleaseObj(filterChunk);
        ShutdownCspPlusMenu();
        CSPPLUS_REQUIRE(GetLoadedSmoothFilterCategories().empty());
        nativeCallbacksActive.store(false);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    // Verify 滤镜++ mirrors 颜色滤镜/彩色滤镜 & 滤镜库 & separators & built-in effects in EXACT native 滤镜 position!
    {
        auto* fakeBase = static_cast<unsigned char*>(VirtualAlloc(nullptr, 0x1b00000, MEM_RESERVE, PAGE_NOACCESS));
        CSPPLUS_REQUIRE(fakeBase != nullptr);
        void* pSepPage = VirtualAlloc(fakeBase + (RVA_MAKE_SEPARATOR_515 & ~0xfffULL), 0x2000, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        CSPPLUS_REQUIRE(pSepPage != nullptr);
        unsigned char* sepStub = fakeBase + RVA_MAKE_SEPARATOR_515;
        void* sepTarget = reinterpret_cast<void*>(CreateSepItem);
        sepStub[0] = 0x48; sepStub[1] = 0xb8;
        memcpy(sepStub + 2, &sepTarget, 8);
        sepStub[10] = 0xff; sepStub[11] = 0xe0;
        FlushInstructionCache(GetCurrentProcess(), sepStub, 16);

        { const bool _csp_ok = static_cast<bool>(CspHost::Select(Csp515::Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(Csp515::Hash)"); }
        g_dualFilterMenuMode.store(true);
        menuBinding = CspProfileV2::MenuBinding{};
        menuBindingExplicit = false;
        filterPluginBinding = CspProfileV2::FilterPluginMenuBinding{};
        filterPluginBinding.present = true;
        filterPluginBinding.filterItemId = 0x000f015au;
        filterPluginHookReady = true;
        separatorReady = true;
        buildFilterPluginMenu = FakeOrigBuildFilterPluginMenu;
        buildShortcutCatalog = FakeOrigBuildShortcutCatalog;
        nativeCallbacksActive.store(true);
        host = fakeBase;

        auto addLeaf = [&](void* m, unsigned id, const wchar_t* title) {
            auto it = MakeItem(id, title, 0);
            *reinterpret_cast<unsigned*>(Bytes(it.object) + 0x48) = id;
            Append(m, it);
        };
        auto addSub = [&](void* rootMenu, const wchar_t* catTitle, std::initializer_list<const wchar_t*> items) {
            auto sub = MakeMenu();
            unsigned id = 0x85000u;
            for (const wchar_t* s : items) addLeaf(sub.object, id++, s);
            auto cat = MakeItem(0, catTitle, 0);
            SetSubmenu(cat.object, &sub);
            Append(rootMenu, cat);
        };
        auto makeTestSep = [&]() {
            NativeShared s{};
            CreateSepItem(&s);
            return s;
        };

        // Case C: Native 滤镜 has [颜色滤镜, 滤镜库, ---, 无, ---, 获取滤镜] before merge ->
        // then post-merge has [颜色滤镜, 滤镜库, ---, 模糊(高斯模糊,镜头模糊), 变换(鱼眼镜头), 效果(马赛克,水晶), ---, 获取滤镜]!
        auto filterChunk = MakeMenu();
        void* nativeFilterSub = nullptr;
        {
            auto sub = MakeMenu();
            nativeFilterSub = sub.object;
            addSub(sub.object, L"颜色滤镜", {L"应用于所选图层", L"应用于整体"});
            addSub(sub.object, L"滤镜库", {L"应用于所选图层", L"应用于整体"});
            Append(sub.object, makeTestSep());
            addLeaf(sub.object, 0x88001u, L"无");
            Append(sub.object, makeTestSep());
            addLeaf(sub.object, 0x88002u, L"获取滤镜");
            auto it = MakeItem(0x000f015au, L"滤镜", 0);
            SetSubmenu(it.object, &sub);
            Append(filterChunk.object, it);
        }
        AddMenu(filterChunk.object);
        { const bool _csp_ok = static_cast<bool>(Count(filterChunk.object) == 2 && Title(Begin(filterChunk.object)[1].object) == L"滤镜++"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Count(filterChunk.object) == 2 && Title(Begin(filterChunk.object)[1].object) == L\"滤镜++\""); }

        auto pluginMenu = MakeMenu();
        addSub(pluginMenu.object, L"模糊", {L"高斯模糊"});
        addSub(pluginMenu.object, L"变换", {L"鱼眼镜头"});
        addSub(pluginMenu.object, L"效果", {L"马赛克"});
        {
            auto s = MakeMenu();
            addLeaf(s.object, 0x95001u, L"高斯模糊");
            addLeaf(s.object, 0x95002u, L"镜头模糊");
            addLeaf(s.object, 0x95003u, L"鱼眼镜头");
            addLeaf(s.object, 0x95004u, L"马赛克");
            auto c = MakeItem(0, L"流畅调色", 0);
            SetSubmenu(c.object, &s);
            Append(pluginMenu.object, c);
        }
        HookBuildFilterPluginMenu(nullptr, &pluginMenu, 1);

        // Even pre-merge, 滤镜++ MUST already place [颜色滤镜, 滤镜库, ---, 模糊, 变换, 效果] with NO 获取滤镜 and NO trailing sep!
        void* fpSub = *reinterpret_cast<void**>(Bytes(Begin(filterChunk.object)[1].object) + 0xb0);
        CSPPLUS_REQUIRE(fpSub && Count(fpSub) == 6);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[0].object) == L"颜色滤镜"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[0].object) == L\"颜色滤镜\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[1].object) == L"滤镜库"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[1].object) == L\"滤镜库\""); }
        { const bool _csp_ok = static_cast<bool>(IsSeparatorItem(Begin(fpSub)[2].object)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IsSeparatorItem(Begin(fpSub)[2].object)"); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[3].object) == L"模糊"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[3].object) == L\"模糊\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[4].object) == L"变换"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[4].object) == L\"变换\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[5].object) == L"效果"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[5].object) == L\"效果\""); }

        // Now simulate CSP merging built-in 效果->水晶 & 模糊->镜头模糊 into nativeFilterSub (replacing 无):
        ClearMenuItems(nativeFilterSub);
        addSub(nativeFilterSub, L"颜色滤镜", {L"应用于所选图层", L"应用于整体"});
        addSub(nativeFilterSub, L"滤镜库", {L"应用于所选图层", L"应用于整体"});
        Append(nativeFilterSub, makeTestSep());
        addSub(nativeFilterSub, L"模糊", {L"高斯模糊", L"镜头模糊"});
        addSub(nativeFilterSub, L"变换", {L"鱼眼镜头"});
        addSub(nativeFilterSub, L"效果", {L"水晶", L"马赛克"});
        Append(nativeFilterSub, makeTestSep());
        addLeaf(nativeFilterSub, 0x88002u, L"获取滤镜");

        FakeCatalog cat{};
        cat.raw.resize(32, 0);
        cat.first = cat.raw.data();
        cat.last = cat.raw.data() + cat.raw.size();
        HookShortcutCatalog(&cat, nullptr, nullptr, nullptr, 0);

        // 滤镜++ MUST now also include 水晶 inside 效果 in exact native order (水晶 before 马赛克)!
        CSPPLUS_REQUIRE(Count(fpSub) == 6);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[0].object) == L"颜色滤镜"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[0].object) == L\"颜色滤镜\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[1].object) == L"滤镜库"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[1].object) == L\"滤镜库\""); }
        { const bool _csp_ok = static_cast<bool>(IsSeparatorItem(Begin(fpSub)[2].object)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IsSeparatorItem(Begin(fpSub)[2].object)"); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(fpSub)[5].object) == L"效果"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(fpSub)[5].object) == L\"效果\""); }
        void* effSub = *reinterpret_cast<void**>(Bytes(Begin(fpSub)[5].object) + 0xb0);
        CSPPLUS_REQUIRE(effSub && Count(effSub) == 2);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(effSub)[0].object) == L"水晶"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(effSub)[0].object) == L\"水晶\""); }
        { const bool _csp_ok = static_cast<bool>(Title(Begin(effSub)[1].object) == L"马赛克"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(effSub)[1].object) == L\"马赛克\""); }

        ReleaseObj(pluginMenu);
        ReleaseObj(filterChunk);
        ShutdownCspPlusMenu();
        nativeCallbacksActive.store(false);
        VirtualFree(fakeBase, 0, MEM_RELEASE);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    // Verify Plan A (Distribution Single-Menu In-Place Replacement mode):
    // - No 滤镜++ top-level menu added;
    // - Matching official plugin filters (incl. UDM synonyms 动感模糊<->动态模糊, 歪曲像差修正<->失真修正)
    //   are swapped IN-PLACE inside native 滤镜 while unaccelerated items (去除Jpeg噪声) stay intact;
    // - Built-in 镜头模糊 inside g_nativeFilterSubmenu->模糊 is swapped IN-PLACE before ShortcutCatalog;
    // - No 滤镜++ root added to ShortcutCatalog; Settings snapshot populated; 0 control leaks!
    {
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(CspHost::Udm405Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(CspHost::Udm405Hash)"); }
        g_dualFilterMenuMode.store(false);
        menuBinding = CspProfileV2::MenuBinding{};
        menuBindingExplicit = false;
        filterPluginBinding = CspProfileV2::FilterPluginMenuBinding{};
        filterPluginBinding.present = true;
        filterPluginBinding.filterItemId = 0x000d0151u;
        filterPluginHookReady = true;
        separatorReady = false;
        buildFilterPluginMenu = FakeOrigBuildFilterPluginMenu;
        buildShortcutCatalog = FakeOrigBuildShortcutCatalog;
        nativeCallbacksActive.store(true);
        host = reinterpret_cast<void*>(1);

        auto addLeaf = [&](void* m, unsigned itemId, unsigned cmdId, const wchar_t* title) {
            auto it = MakeItem(itemId, title, 0);
            *reinterpret_cast<unsigned*>(Bytes(it.object) + 0x48) = cmdId;
            Append(m, it);
        };
        auto addSub = [&](void* rootMenu, const wchar_t* catTitle, std::initializer_list<std::pair<unsigned, const wchar_t*>> items, unsigned sharedCmdId = 0x55555u) {
            auto sub = MakeMenu();
            for (const auto& kv : items) addLeaf(sub.object, kv.first, sharedCmdId, kv.second);
            auto cat = MakeItem(0, catTitle, 0);
            SetSubmenu(cat.object, &sub);
            Append(rootMenu, cat);
        };
        auto makeTestSep = [&]() {
            NativeShared s{};
            CreateSepItem(&s);
            return s;
        };

        auto filterChunk = MakeMenu();
        void* nativeFilterSub = nullptr;
        {
            auto sub = MakeMenu();
            nativeFilterSub = sub.object;
            addSub(sub.object, L"颜色滤镜", {{0x81001u, L"应用于所选图层"}}, 0x81001u);
            addSub(sub.object, L"滤镜库", {{0x81002u, L"应用于所选图层"}}, 0x81002u);
            auto it = MakeItem(0x000d0151u, L"滤镜", 0);
            SetSubmenu(it.object, &sub);
            Append(filterChunk.object, it);
        }
        AddMenu(filterChunk.object);
        // Distribution mode MUST NOT add 滤镜++ to main menu bar!
        CSPPLUS_REQUIRE(Count(filterChunk.object) == 1);
        { const bool _csp_ok = static_cast<bool>(Title(Begin(filterChunk.object)[0].object) == L"滤镜"); CSPPLUS_REQUIRE_MSG(_csp_ok, "Title(Begin(filterChunk.object)[0].object) == L\"滤镜\""); }

        // Native pluginRoot with official UDM names + dangling sep + smooth categories.
        // Intentionally give ALL Triglav plugin items the SAME shared +0x48 command ID (0x55555u)
        // matching real CSP/UDM behavior!
        auto pluginMenu = MakeMenu();
        addSub(pluginMenu.object, L"模糊", {{0x70001u, L"高斯模糊"}, {0x70002u, L"动感模糊"}});
        addSub(pluginMenu.object, L"扭曲", {{0x70003u, L"歪曲像差修正"}});
        addSub(pluginMenu.object, L"效果", {{0x70004u, L"去除Jpeg噪声"}, {0x70005u, L"马赛克"}});
        Append(pluginMenu.object, makeTestSep());
        addSub(pluginMenu.object, L"流畅调色", {{0x96001u, L"高斯模糊"}, {0x96002u, L"动态模糊"}, {0x96009u, L"镜头模糊"}});
        addSub(pluginMenu.object, L"流畅变换", {{0x96003u, L"失真修正"}});
        addSub(pluginMenu.object, L"流畅效果", {{0x96005u, L"马赛克"}});

        HookBuildFilterPluginMenu(nullptr, &pluginMenu, 1);

        // Smooth categories & dangling separator MUST be stripped, leaving ONLY the 3 official categories
        // with ZERO duplicated items!
        CSPPLUS_REQUIRE(Count(pluginMenu.object) == 3);
        void* pBlur = *reinterpret_cast<void**>(Bytes(Begin(pluginMenu.object)[0].object) + 0xb0);
        void* pDist = *reinterpret_cast<void**>(Bytes(Begin(pluginMenu.object)[1].object) + 0xb0);
        void* pEff  = *reinterpret_cast<void**>(Bytes(Begin(pluginMenu.object)[2].object) + 0xb0);
        CSPPLUS_REQUIRE(Count(pBlur) == 2);
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(pBlur)[0].object) + 8) == 0x96001u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(pBlur)[0].object) + 8) == 0x96001u"); } // smooth 高斯模糊
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(pBlur)[1].object) + 8) == 0x96002u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(pBlur)[1].object) + 8) == 0x96002u"); } // smooth 动态模糊 replaced 动感模糊
        CSPPLUS_REQUIRE(Count(pDist) == 1);
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(pDist)[0].object) + 8) == 0x96003u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(pDist)[0].object) + 8) == 0x96003u"); } // smooth 失真修正 replaced 歪曲像差修正
        CSPPLUS_REQUIRE(Count(pEff) == 2);
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(pEff)[0].object) + 8) == 0x70004u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(pEff)[0].object) + 8) == 0x70004u"); }  // native 去除Jpeg噪声 preserved!
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(pEff)[1].object) + 8) == 0x96005u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(pEff)[1].object) + 8) == 0x96005u"); }  // smooth 马赛克 replaced in-place!

        // Simulate CSP merging pluginMenu's smooth items + built-in 镜头模糊 (0x70009u) into nativeFilterSub -> 模糊!
        {
            auto mergedBlurSub = MakeMenu();
            Append(mergedBlurSub.object, RetainShared(Begin(pBlur)[0]));
            Append(mergedBlurSub.object, RetainShared(Begin(pBlur)[1]));
            addLeaf(mergedBlurSub.object, 0x70009u, 0x70009u, L"镜头模糊");
            auto blurCat = MakeItem(0, L"模糊", 0);
            SetSubmenu(blurCat.object, &mergedBlurSub);
            Append(nativeFilterSub, blurCat);
        }
        FakeCatalog cat{};
        cat.raw.resize(32, 0);
        cat.first = cat.raw.data();
        cat.last = cat.raw.data() + cat.raw.size();
        HookShortcutCatalog(&cat, nullptr, nullptr, nullptr, 0);

        // Built-in 镜头模糊 MUST now be swapped to SmoothFilter_LensBlur (0x96009u) with ZERO duplicates!
        void* mergedBlur = *reinterpret_cast<void**>(Bytes(Begin(nativeFilterSub)[2].object) + 0xb0);
        CSPPLUS_REQUIRE(Count(mergedBlur) == 3);
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(mergedBlur)[0].object) + 8) == 0x96001u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(mergedBlur)[0].object) + 8) == 0x96001u"); }
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(mergedBlur)[1].object) + 8) == 0x96002u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(mergedBlur)[1].object) + 8) == 0x96002u"); }
        { const bool _csp_ok = static_cast<bool>(*reinterpret_cast<unsigned*>(Bytes(Begin(mergedBlur)[2].object) + 8) == 0x96009u); CSPPLUS_REQUIRE_MSG(_csp_ok, "*reinterpret_cast<unsigned*>(Bytes(Begin(mergedBlur)[2].object) + 8) == 0x96009u"); }
        // ShortcutCatalog MUST NOT contain FILTER_PLUS_ROOT_ID in single-menu distribution mode!
        for (const auto& r : cat.rows) {
            CSPPLUS_REQUIRE(r.cmdId != FILTER_PLUS_ROOT_ID);
        }
        // Settings snapshot MUST still report loaded smooth filter categories!
        CSPPLUS_REQUIRE(!GetLoadedSmoothFilterCategories().empty());

        // Verify env var override (CSPPLUS_DUAL_FILTER_MENU=0 / 1)
        SetEnvironmentVariableW(L"CSPPLUS_DUAL_FILTER_MENU", L"0");
        CSPPLUS_REQUIRE(!DetectDualFilterMenuMode(nullptr));
        SetEnvironmentVariableW(L"CSPPLUS_DUAL_FILTER_MENU", L"1");
        CSPPLUS_REQUIRE(DetectDualFilterMenuMode(nullptr));
        SetEnvironmentVariableW(L"CSPPLUS_DUAL_FILTER_MENU", nullptr);

        ReleaseObj(pluginMenu);
        ReleaseObj(filterChunk);
        ShutdownCspPlusMenu();
        nativeCallbacksActive.store(false);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    // Verify plugin menu language automatically follows CSP's live menu bar language (English / Japanese / Chinese).
    {
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(CspHost::Csp510Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(CspHost::Csp510Hash)"); }
        CspPlus::UiLanguage::ResetForTests();
        menuBinding = CspProfileV2::MenuBinding{};
        menuBindingExplicit = false;
        nativeCallbacksActive.store(true);
        g_dualFilterMenuMode.store(false, std::memory_order_release);
        filterPluginHookReady = false;
        commandsRegistered = true;
        host = reinterpret_cast<void*>(1);

        auto enBar = MakeMenu();
        auto enHelpSub = MakeMenu();
        auto enHelp = MakeItem(0x000d0164u, L"Help", 0);
        SetSubmenu(enHelp.object, &enHelpSub);
        Append(enBar.object, enHelp);
        AddMenu(enBar.object);
        CSPPLUS_REQUIRE(Count(enBar.object) == 2);
        CSPPLUS_REQUIRE(Title(Begin(enBar.object)[1].object) == L"CSP Tool PLUS");
        CSPPLUS_REQUIRE(CspPlus::UiLanguage::IsEnglish(false));
        ReleaseObj(enBar);

        auto jpBar = MakeMenu();
        auto jpHelpSub = MakeMenu();
        auto jpHelp = MakeItem(0x000d0164u, L"ヘルプ", 0);
        SetSubmenu(jpHelp.object, &jpHelpSub);
        Append(jpBar.object, jpHelp);
        AddMenu(jpBar.object);
        CSPPLUS_REQUIRE(Count(jpBar.object) == 2);
        CSPPLUS_REQUIRE(Title(Begin(jpBar.object)[1].object) == L"CSP Tool PLUS");
        CSPPLUS_REQUIRE(CspPlus::UiLanguage::IsEnglish(false));
        ReleaseObj(jpBar);

        auto zhBar = MakeMenu();
        auto zhHelpSub = MakeMenu();
        auto zhHelp = MakeItem(0x000d0164u, L"帮助", 0);
        SetSubmenu(zhHelp.object, &zhHelpSub);
        Append(zhBar.object, zhHelp);
        AddMenu(zhBar.object);
        CSPPLUS_REQUIRE(Count(zhBar.object) == 2);
        CSPPLUS_REQUIRE(Title(Begin(zhBar.object)[1].object) == L"清漆层");
        CSPPLUS_REQUIRE(!CspPlus::UiLanguage::IsEnglish(false));
        ReleaseObj(zhBar);

        CspPlus::UiLanguage::ResetForTests();
        ShutdownCspPlusMenu();
        nativeCallbacksActive.store(false);
        CSPPLUS_REQUIRE(gLiveControls == 0);
    }

    puts("PASS cspplus_menu_flip_tests: Plan A single-menu in-place replacement + dev dual-menu 滤镜++ 1:1 native order + host menu auto-language + sentinel env override + zero leaks + flip/MixPalette/Profile v2");
    return 0;
}
