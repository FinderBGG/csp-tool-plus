#include "LayerDigestSdk.h"
#include "Panel.h"
#include "HostIdentity.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <string>

using namespace BrushLabLayerDigest;
namespace {
using I = TriglavPlugInInt;
constexpr int Stride = 16;
constexpr BYTE Pattern[9] = {0,1,0,8,0,128,0,255,64};
std::array<BYTE, Stride * 3> layer{}, bitmap{};
int liveBitmaps = 0, copies = 0;
I alpha = 0;
bool failCopy = false;
HWND privateOwner{};
bool allowExit = true;
int shown = 0;
auto source = reinterpret_cast<TriglavPlugInOffscreenObject>(&layer);
auto scratch = reinterpret_cast<TriglavPlugInBitmapObject>(&bitmap);
auto host = reinterpret_cast<TriglavPlugInHostObject>(&source);
TriglavPlugInRect rect{-2,5,1,8};

void Fixture() {
    layer.fill(241);
    for (unsigned y = 0; y < 3; ++y) {
        for (unsigned x = 0; x < 3; ++x) {
            auto* pixel = &layer[y * Stride + x * 4];
            for (int c = 0; c < 4; ++c) pixel[c] = BYTE(200 + c);
            pixel[alpha] = Pattern[y * 3 + x];
        }
    }
}
void Check(const AlphaWindow& a, int center, unsigned valid, unsigned ink, unsigned peak) {
    assert(a.center == center && a.valid == valid && a.ink == ink && a.peak == peak);
}
// Generate expected text independently from the sampler and SDK formatter.
std::wstring CheckOrderedRows(TriglavPlugInServer& server, size_t count, const std::wstring& prefix,
                              Sites& parsed) {
    std::wstring input, expected = prefix;
    for (size_t i = 0; i < count; ++i) {
        const int slot = int(i % 6);
        LONG x = LONG(-2147483648LL + int(i)), y = LONG(2147483647LL - int(i));
        const wchar_t* row = L"中心A 范围外  3×3有墨/有效 0/0  最高A 0";
        if (i < 60 && slot == 0) { x=-1; y=6; row=L"中心A 0  3×3有墨/有效 5/9  最高A 255"; }
        if (i < 60 && slot == 1) { x=-2; y=5; row=L"中心A 0  3×3有墨/有效 2/4  最高A 8"; }
        if (i < 60 && slot == 2) { x=0; y=7; row=L"中心A 64  3×3有墨/有效 3/4  最高A 255"; }
        const std::wstring xy = std::to_wstring(x) + L"," + std::to_wstring(y);
        input += xy + L"\r\n";
        expected += L"\r\n(" + xy + L") " + row;
    }
    assert(ParseSites(input.c_str(), parsed) && parsed.count == count);
    const auto original = layer;
    const int previousCopies = copies;
    request.sites = parsed;
    Capture(server);
    assert(std::wstring(request.status) == expected && !request.sites.count && !liveBitmaps);
    assert(copies == previousCopies + 1 && original == layer);
    return expected;
}
}
namespace BrushLabHost { bool Allowed() noexcept { return true; } }
namespace BrushLabSdkTest { HWND Owner() noexcept { return privateOwner; } }
namespace BrushLabPanel {
bool Show(HWND owner,bool) noexcept {
    assert(owner == privateOwner && allowExit && !liveBitmaps);
    ++shown;
    return true;
}
void Close() noexcept {}
}
namespace BrushLabSdk {
bool RegisterModule(TriglavPlugInServer&) noexcept { return true; }
bool RegisterFilter(TriglavPlugInServer&) noexcept { return true; }
bool AbortPixelTransaction(TriglavPlugInServer&) noexcept {
    assert(liveBitmaps == 0);
    return allowExit;
}
}
int main() {
    Sites sites{};
    const wchar_t* valid = L"-1,6\r\n -2, 5\n-3,5\n2147483647,-2147483648\n0,7\n-4,5\n1,8\n+0,+5\n";
    for (auto bad : {L"", L"1", L"1.0,2", L"1,", L"1,2 3,4", L"1,2z", L"-,1",
                     L"2147483648,1", L"-2147483649,0"}) {
        assert(!ParseSites(bad, sites) && !sites.count);
    }
    std::wstring many;
    for (size_t i=0; i<65; ++i) many += L"-2147483648,2147483647\r\n";
    assert(!ParseSites(many.c_str(), sites) && sites.count == 0);
    assert(ParseSites(valid, sites) && sites.count == 8);
    TriglavPlugInFilterRunRecord run{};
    run.getSourceOffscreenProc = [](TriglavPlugInOffscreenObject* out, TriglavPlugInHostObject h) -> I {
        assert(h == host); *out = source; return 0;
    };
    TriglavPlugInOffscreenService off{};
    off.getRectProc = [](TriglavPlugInRect* out, TriglavPlugInOffscreenObject s) -> I {
        assert(s == source); *out = rect; return 0;
    };
    off.getChannelOrderProc = [](I* out, TriglavPlugInOffscreenObject s) -> I {
        assert(s == source); *out = kTriglavPlugInOffscreenChannelOrderRGBAlpha; return 0;
    };
    off.getBitmapProc = [](TriglavPlugInBitmapObject b, const TriglavPlugInPoint* to,
                          TriglavPlugInOffscreenObject s, const TriglavPlugInPoint* from,
                          I w, I h, I mode) -> I {
        assert(b == scratch && s == source && liveBitmaps == 1);
        assert(to->x == 0 && to->y == 0 && from->x == rect.left && from->y == rect.top);
        assert(w == 3 && h == 3 && mode == kTriglavPlugInOffscreenCopyModeNormal);
        if (failCopy) return -1;
        bitmap = layer; ++copies; return 0;
    };
    TriglavPlugInOffscreenService2 off2{};
    off2.getBitmapNormalAlphaChannelIndexProc = [](I* out, TriglavPlugInOffscreenObject s) -> I {
        assert(s == source); *out = alpha; return 0;
    };
    TriglavPlugInBitmapService bit{};
    bit.createProc = [](TriglavPlugInBitmapObject* out, I w, I h, I depth, I order) -> I {
        assert(!liveBitmaps && w == 3 && h == 3 && depth == 4 && order == kTriglavPlugInBitmapScanlineHorizontalLeftTop);
        ++liveBitmaps; *out = scratch; return 0;
    };
    bit.releaseProc = [](TriglavPlugInBitmapObject b) -> I {
        assert(b == scratch && liveBitmaps == 1); --liveBitmaps; return 0;
    };
    bit.getAddressProc = [](TriglavPlugInPtr* p, TriglavPlugInBitmapObject b, const TriglavPlugInPoint* pos) -> I {
        assert(b == scratch && !pos->x && !pos->y); *p = bitmap.data(); return 0;
    };
    bit.getRowBytesProc = [](I* out, TriglavPlugInBitmapObject b) -> I { assert(b == scratch); *out = Stride; return 0; };
    bit.getPixelBytesProc = [](I* out, TriglavPlugInBitmapObject b) -> I { assert(b == scratch); *out = 4; return 0; };
    TriglavPlugInServer server{};
    server.hostObject = host; server.recordSuite.filterRunRecord = &run;
    server.serviceSuite.bitmapService = &bit; server.serviceSuite.offscreenService = &off; server.serviceSuite.offscreenService2 = &off2;
    for (alpha = 0; alpha < 4; ++alpha) {
        Fixture();
        const auto before = layer;
        Result result{}, legacy{};
        assert(!Read(server,result,sites) && !Read(server,legacy));
        assert(!memcmp(result.sha,legacy.sha,sizeof(result.sha)) && result.visible == 5 && legacy.visible == 5);
        Check(result.samples[0],0,9,5,255);
        Check(result.samples[1],0,4,2,8);
        Check(result.samples[2],-1,2,1,8);
        Check(result.samples[3],-1,0,0,0);
        Check(result.samples[4],64,4,3,255);
        Check(result.samples[5],-1,0,0,0);
        Check(result.samples[6],-1,1,1,64);
        Check(result.samples[7],0,4,2,128);
        assert(before == layer && !liveBitmaps);
    }
    alpha = 3;
    request.ordinal = 1;
    Capture(server);
    const std::wstring old = request.status;
    assert(old.find(L"校验 1  范围 (-2,5) 3×3  非透明像素 5  A3\r\nSHA-256 ") == 0);
    // Independently calculated over tightly packed, zero-alpha-canonicalized fixture pixels.
    assert(old.substr(old.find(L"SHA-256 ") + 8) == L"d8d542d5bb925ddef900dddd8a8e3b66038b634a2e1feb9d3bb6054261acd7a7");
    request.sites = sites;
    Capture(server);
    assert(std::wstring(request.status).find(old + L"\r\n(-1,6) 中心A 0  3×3有墨/有效 5/9  最高A 255") == 0);
    assert(wcsstr(request.status, L"(2147483647,-2147483648) 中心A 范围外  3×3有墨/有效 0/0") && !request.sites.count);
    Capture(server);
    assert(request.status == old);
    failCopy = true; request.sites = sites;
    Capture(server);
    assert(wcsstr(request.status,L"源像素复制失败") && !wcsstr(request.status,L"中心A") && !request.sites.count && !liveBitmaps);
    assert(copies == 11);
    failCopy = false;
    Sites ordered{};
    CheckOrderedRows(server,7,old,ordered);
    CheckOrderedRows(server,60,old,ordered);
    const auto expected64 = CheckOrderedRows(server,64,old,ordered);
    assert(expected64.size()>1024);
    Sites invalid = ordered;
    invalid.count = 65;
    Result unused{};
    assert(Read(server,unused,invalid)!=nullptr && copies==14 && !liveBitmaps);
    privateOwner = CreateWindowExW(0,L"STATIC",L"",WS_OVERLAPPED,0,0,16,16,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(privateOwner && !IsWindowVisible(privateOwner));
    TriglavPlugInPtr instance = nullptr;
    I code{};
    auto call = [&](I selector) { TriglavPluginCall(&code,&instance,selector,&server,nullptr); };
    call(kTriglavPlugInSelectorModuleInitialize);
    assert(instance && code == kTriglavPlugInCallResultSuccess);
    call(kTriglavPlugInSelectorFilterInitialize);
    assert(code == kTriglavPlugInCallResultSuccess);
    failCopy = false;
    assert(!Arm(privateOwner,GetTickCount64(),invalid) && !request.owner);
    assert(Arm(privateOwner,GetTickCount64(),ordered));
    call(kTriglavPlugInSelectorFilterRun);
    auto expectedCallback = expected64;
    expectedCallback.replace(0,4,L"校验 2");
    assert(shown == 1 && copies == 15 && !request.owner && !request.sites.count && request.status == expectedCallback);
    call(kTriglavPlugInSelectorFilterRun);
    assert(shown == 2 && copies == 15);
    assert(Arm(privateOwner,GetTickCount64(),sites));
    allowExit = false;
    call(kTriglavPlugInSelectorFilterRun);
    assert(shown == 2 && copies == 16 && !request.owner && !request.sites.count);
    assert(wcsstr(request.status,L"校验无效") && !wcsstr(request.status,L"中心A") && !wcsstr(request.status,L"SHA-256"));
    call(kTriglavPlugInSelectorModuleTerminate);
    assert(!instance && DestroyWindow(privateOwner));
    assert(!ParseSites(L"轨迹\r\n0,6",sites) && !sites.count);
    assert(!ParseSites(L"轨迹x\n0,6\n0,5",sites));
    assert(ParseSites(L"轨迹\r\n-2,5\n-1,6\n0,7\n0,7",sites) && sites.connected);
    assert(FitsPath(sites,rect.left,rect.top,3,3));
    allowExit=true;
    const int previousCopies=copies;
    privateOwner=CreateWindowExW(0,L"STATIC",L"",WS_OVERLAPPED,0,0,16,16,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(privateOwner && !IsWindowVisible(privateOwner));
    call(kTriglavPlugInSelectorModuleInitialize);
    call(kTriglavPlugInSelectorFilterInitialize);
    assert(Arm(privateOwner,GetTickCount64(),sites));
    call(kTriglavPlugInSelectorFilterRun);
    assert(copies==previousCopies+1 && !liveBitmaps && !request.owner);
    assert(wcsstr(request.status,L"段1 (-2,5)至(-1,6) 共2 中心有墨0 邻域全空0 最长连续空0 边缘1"));
    assert(wcsstr(request.status,L"段2 (-1,6)至(0,7) 共2 中心有墨1 邻域全空0 最长连续空0 边缘1"));
    assert(wcsstr(request.status,L"段3 (0,7)至(0,7) 共1 中心有墨1 邻域全空0 最长连续空0 边缘1"));
    assert(!wcsstr(request.status,L"3×3有墨/有效"));
    assert(!Read(server,unused)); // old digest remains accessible
    sites.points[0].x=LONG_MIN;
    assert(Read(server,unused,sites) && copies==previousCopies+2);
    sites.count=3;sites.points[0]={0,0};sites.points[1]={16383,0};sites.points[2]={0,0};
    assert(FitsPath(sites,0,0,16384,1)); // exactly 32768 visits, endpoints repeated
    sites.points[3]={0,0};sites.count=4;assert(!FitsPath(sites,0,0,16384,1));
    call(kTriglavPlugInSelectorModuleTerminate);
    assert(!instance && DestroyWindow(privateOwner));
    puts("PASS connected path uses one public SDK bitmap; duplicate endpoint, boundaries, origin, budget and legacy digest checked.");
    puts("PASS 7/60/64 ordered complete rows, 65 refused before bitmap creation, 64-site filter callback made exactly one bitmap copy.");
    puts("PASS SDK source-only readback: 4 alpha layouts, padded rows, 32 neighborhoods, clipping and extreme coordinates, independent legacy digest, single-use request, failed-copy cleanup and real callback with mock exit success/failure.");
}
