#include "LayerDigest.h"
#include <string>
static void ExerciseSiteEditor() {
    // The existing panel fixture supplies an isolated runtime and a hidden owner.
    auto owner = CreateWindowExW(0,L"STATIC",L"",WS_OVERLAPPED,0,0,16,16,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner && !IsWindowVisible(owner));
    snapshot = {};
    using namespace BrushLabLayerDigest;
    assert(BrushLabPanel::Show(owner,false));
    auto w = FindOwnPanel();
    assert(w && !IsWindowVisible(w) && !(GetWindowLongPtrW(GetDlgItem(w,128),GWL_STYLE) & WS_VISIBLE));
    SendDlgItemMessageW(w,126,BM_CLICK,0,0);
    assert(GetWindowLongPtrW(GetDlgItem(w,128),GWL_STYLE) & WS_VISIBLE);
    auto arm = [&](){ SendDlgItemMessageW(w,124,BM_CLICK,0,0); };
    SetDlgItemTextW(w,128,L"1,2x");
    arm();
    assert(IsWindow(w) && !request.owner);
    std::wstring longText = L"1,2" + std::wstring(MaxSiteText,L' ');
    SetDlgItemTextW(w,128,longText.c_str()); arm();
    assert(IsWindow(w) && !request.owner);
    SetDlgItemTextW(w,128,L"-2,5\r\n0,7"); arm();
    assert(!FindOwnPanel() && request.owner == owner && request.sites.count == 2);
    assert(!Take(owner,request.expires) && !request.sites.count);
    assert(BrushLabPanel::Show(owner,false)); w = FindOwnPanel();
    arm();
    assert(!request.sites.count && Take(owner,GetTickCount64()));
    assert(BrushLabPanel::Show(owner,false)); w = FindOwnPanel();
    SendDlgItemMessageW(w,126,BM_CLICK,0,0);
    std::wstring full;
    for (int i=0;i<64;++i) {
        if (i) full += L"\r\n";
        full += std::to_wstring(-2147483648LL+i) + L", " + std::to_wstring(2147483647L-i);
    }
    auto edit = GetDlgItem(w,128);
    SetWindowTextW(edit,(full + L"\r\n1,2").c_str());
    arm();
    assert(IsWindow(w) && !request.owner);
    SetWindowTextW(edit,full.c_str());
    assert(GetWindowTextLengthW(edit) == int(full.size()) && SendMessageW(edit,EM_GETLINECOUNT,0,0)==64);
    SendMessageW(edit,EM_LINESCROLL,0,63);
    assert(SendMessageW(edit,EM_GETFIRSTVISIBLELINE,0,0)>0);
    arm();
    assert(!FindOwnPanel() && request.sites.count == 64 && Take(owner,GetTickCount64()));
    for (size_t i=0;i<64;++i)
        assert(request.sites.points[i].x==(-2147483648LL+int(i)) && request.sites.points[i].y==2147483647L-int(i));
    request.sites = {};
    std::wstring results=L"校验 1\r\nSHA-256 fixture";
    for (int i=0;i<64;++i) {
        results += L"\r\n(" + std::to_wstring(-2147483648LL+i) + L",2147483647) 中心A 范围外  3×3有墨/有效 0/0  最高A 0";
    }
    wcscpy_s(request.status,results.c_str());
    assert(BrushLabPanel::Show(owner,false)); w = FindOwnPanel();
    auto output = GetDlgItem(w,125);
    assert((GetWindowLongPtrW(output,GWL_STYLE) & ES_READONLY) && GetWindowTextLengthW(output)==int(results.size()));
    assert(SendMessageW(output,EM_GETLINECOUNT,0,0)==66);
    SendMessageW(output,EM_LINESCROLL,0,65);
    assert(SendMessageW(output,EM_GETFIRSTVISIBLELINE,0,0)>0);
    std::wstring captured(results.size()+1,L'\0');
    assert(GetWindowTextW(output,captured.data(),int(captured.size()))==int(results.size()));
    captured.resize(results.size());
    assert(captured==results);
    BrushLabPanel::Close();
    assert(DestroyWindow(owner));
    puts("PASS hidden filter panel: opt-in editor, invalid and oversized input, arm/close, expiry, and default whole-layer mode.");
    puts("PASS hidden panel: 65 rows refused, 64 extreme coordinates entered and scrolled, complete 66-line result read after scrolling.");
}
