#include "ui/picker_window.h"
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <string>
#include <stdexcept>
#include <xmmintrin.h>

namespace vhsv::ui {
namespace {
struct MathScope {unsigned saved=_mm_getcsr();MathScope(){_mm_setcsr(0x1f80);}~MathScope(){_mm_setcsr(saved);}};
struct FontGuard {
    HFONT handle=nullptr;
    explicit FontGuard(HFONT h)noexcept:handle(h){}
    ~FontGuard(){if(handle)DeleteObject(handle);}
    FontGuard(const FontGuard&)=delete;
    FontGuard& operator=(const FontGuard&)=delete;
    HFONT release()noexcept{auto h=handle;handle=nullptr;return h;}
};
constexpr wchar_t class_name[]=L"CSP_VHSV_Picker_0_1_11";
template<class T>bool read_memory(std::uintptr_t p,T& value){SIZE_T n=0;
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),&value,sizeof value,&n)&&n==sizeof value;}
int scale(double value,int dpi){return static_cast<int>(std::lround(value*dpi/96));}
COLORREF color(std::uint32_t p){return RGB((p>>16)&255,(p>>8)&255,p&255);}
void fill(HDC dc,RECT r,COLORREF c){auto b=CreateSolidBrush(c);FillRect(dc,&r,b);DeleteObject(b);}
void text(HDC dc,RECT r,const wchar_t* s,COLORREF c,UINT flags=DT_LEFT|DT_VCENTER|DT_SINGLELINE){
    SetTextColor(dc,c);SetBkMode(dc,TRANSPARENT);DrawTextW(dc,s,-1,&r,flags);
}
void marker(HDC dc,int x,int y,int radius){
    auto oldb=SelectObject(dc,GetStockObject(HOLLOW_BRUSH));
    auto pen=CreatePen(PS_SOLID,3,RGB(20,20,20));auto oldp=SelectObject(dc,pen);
    Ellipse(dc,x-radius,y-radius,x+radius+1,y+radius+1);SelectObject(dc,oldp);DeleteObject(pen);
    pen=CreatePen(PS_SOLID,1,RGB(255,255,255));SelectObject(dc,pen);
    Ellipse(dc,x-radius,y-radius,x+radius+1,y+radius+1);SelectObject(dc,oldp);DeleteObject(pen);SelectObject(dc,oldb);
}
}
PickerWindow::PickerWindow(void* owner,ReadState read,WriteColor write,Closed closed,std::uintptr_t base):owner_(owner),read_(read),write_(write),closed_(closed),host_base_(base){}
PickerWindow::~PickerWindow(){destroy();}
int PickerWindow::px(double dip)const{return scale(dip,dpi_);}
void PickerWindow::theme(){
    // Read-only native palette access, pinned to the checked 5.1.5 host.
    // 1a67820 -> [base+556a7e0], 1a678b0(index) -> [object+8]+12*index.
    std::uintptr_t object=0,table=0,again=0,table_again=0;
    std::array<std::uint32_t,78*3> first{},second{};
    if(host_base_&&read_memory(host_base_+0x556a7e0,object)&&object&&read_memory(object+8,table)&&table
        &&read_memory(table,first)&&read_memory(table,second)&&first==second
        &&read_memory(host_base_+0x556a7e0,again)&&again==object
        &&read_memory(object+8,table_again)&&table_again==table){
        colors_.background=RGB(first[18]>>24,first[19]>>24,first[20]>>24);
    }
    const auto r=GetRValue(colors_.background),g=GetGValue(colors_.background),b=GetBValue(colors_.background);
    const bool light=(r*.2126+g*.7152+b*.0722)>145;
    colors_.text=light?RGB(25,25,25):RGB(229,229,229);
    const auto line=[light](BYTE n){return light?std::max(0,int(n)-50):std::min(255,int(n)+55);};
    colors_.border=RGB(line(r),line(g),line(b));
    if(background_)DeleteObject(background_);background_=CreateSolidBrush(colors_.background);
}
void PickerWindow::texts(){
    updating_=true;
    for(int i=0;i<3;++i){
        wchar_t value[48]{};swprintf_s(value,L"%.3f",component(draft_,i));
        SetWindowTextW(edits_[i],value);dirty_[i]=false;edit_revision_[i]=state_.revision;
        EnableWindow(edits_[i],state_.active);
    }
    updating_=false;
}
void PickerWindow::refresh(bool force){
    const auto next=read_(owner_);
    if(!force&&next.revision==state_.revision&&next.active==state_.active)return;
    if(drag_!=Part::None){drag_=Part::None;if(GetCapture()==hwnd_)ReleaseCapture();}
    state_=next;draft_=state_.value;
    if(!state_.active)status_=L"颜色目标已改变或会话结束。选主色后重新打开。";
    else status_=nullptr;
    texts();InvalidateRect(hwnd_,nullptr,FALSE);
}
void PickerWindow::setup_controls(){
    FontGuard font(CreateFontW(-px(13),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI"));
    for(int i=0;i<3;++i){
        if(!edits_[i]){
            edits_[i]=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_BORDER|WS_TABSTOP|ES_RIGHT|ES_AUTOHSCROLL,
                0,0,0,0,hwnd_,reinterpret_cast<HMENU>(INT_PTR(100+i)),nullptr,nullptr);
            if(!edits_[i])throw std::runtime_error("edit creation failed");
            SendMessageW(edits_[i],EM_SETLIMITTEXT,32,0);
            if(!SetWindowSubclass(edits_[i],edit_proc,i,reinterpret_cast<DWORD_PTR>(this)))throw std::runtime_error("edit subclass failed");
        }
    }
    for(int i=0;i<3;++i){
        SetWindowPos(edits_[i],nullptr,px(238),px(row_y(i)-13),px(68),px(26),SWP_NOZORDER|SWP_NOACTIVATE);
        SendMessageW(edits_[i],WM_SETFONT,reinterpret_cast<WPARAM>(font.handle),TRUE);
    }
    if(font_)DeleteObject(font_);
    font_=font.release();
}
bool PickerWindow::show(HWND host,HINSTANCE module){
    if(hwnd_){ShowWindow(hwnd_,SW_SHOWNORMAL);SetForegroundWindow(hwnd_);return true;}
    DWORD pid=0;if(!host||GetWindowThreadProcessId(host,&pid)!=GetCurrentThreadId()||pid!=GetCurrentProcessId())return false;
    WNDCLASSEXW wc{sizeof wc};wc.lpfnWndProc=proc;wc.hInstance=module;wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));wc.lpszClassName=class_name;
    if(!RegisterClassExW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
    module_=module;
    dpi_=static_cast<int>(GetDpiForWindow(host));if(dpi_<=0)dpi_=96;
    RECT bounds{0,0,px(width),px(height)};constexpr DWORD style=WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_TOOLWINDOW,dpi_);
    RECT parent{};GetWindowRect(host,&parent);
    MONITORINFO monitor{sizeof monitor};GetMonitorInfoW(MonitorFromWindow(host,MONITOR_DEFAULTTONEAREST),&monitor);
    const auto w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
    const auto x=std::max(monitor.rcWork.left,std::min(parent.right-w-px(24),monitor.rcWork.right-w));
    const auto y=std::max(monitor.rcWork.top,std::min(parent.top+px(90),monitor.rcWork.bottom-h));
    destroying_=false;
    const auto window=CreateWindowExW(WS_EX_TOOLWINDOW,class_name,L"CSP V-HSV · 浮动选色 [0.1.11]",style,
        x,y,w,h,host,nullptr,module,this);
    if(!window)return false;
    ShowWindow(window,SW_SHOWNORMAL);UpdateWindow(window);return true;
}
void PickerWindow::destroy()noexcept{
    destroying_=true;
    if(hwnd_)DestroyWindow(hwnd_);
    if(font_){DeleteObject(font_);font_=nullptr;}
    if(background_){DeleteObject(background_);background_=nullptr;}
    if(module_){UnregisterClassW(class_name,module_);module_=nullptr;}
}
void PickerWindow::notify()noexcept{
    HWND w=hwnd_;
    if(!w)return;
    bool expected=false;
    if(notify_pending_.compare_exchange_strong(expected,true,std::memory_order_acq_rel)){
        if(!PostMessageW(w,refresh_message,0,0))
            notify_pending_.store(false,std::memory_order_release);
    }
}
void PickerWindow::commit(VHsv value,std::uint64_t revision){
    if(committing_||destroying_)return;
    committing_=true;const bool ok=write_(owner_,value,revision);committing_=false;
    refresh(true);
    if(!ok){status_=L"未应用：颜色会话已变化。请选主色后重新打开。";InvalidateRect(hwnd_,nullptr,FALSE);}
}
void PickerWindow::commit_edit(int i){
    if(updating_||destroying_||committing_||!dirty_[i])return;
    wchar_t buffer[40]{};GetWindowTextW(edits_[i],buffer,40);
    const auto n=decimal(buffer,i?100:360);
    const auto value=n?with_component(state_.value,i,*n):std::optional<VHsv>{};
    if(!value){texts();status_=L"请输入有效小数：H 0–360，S / V 0–100。";InvalidateRect(hwnd_,nullptr,FALSE);return;}
    commit(*value,edit_revision_[i]);
}
LRESULT CALLBACK PickerWindow::edit_proc(HWND window,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR owner)noexcept{
    auto self=reinterpret_cast<PickerWindow*>(owner);
    try{
        if(msg==WM_KEYDOWN){
            if(wp==VK_RETURN){self->commit_edit(static_cast<int>(id));SendMessageW(window,EM_SETSEL,0,-1);return 0;}
            if(wp==VK_ESCAPE){self->draft_=self->state_.value;self->texts();SendMessageW(window,EM_SETSEL,0,-1);return 0;}
            if(wp==VK_TAB){const int direction=(GetKeyState(VK_SHIFT)&0x8000)?-1:1;
                SetFocus(self->edits_[(static_cast<int>(id)+3+direction)%3]);return 0;}
        }
        if(msg==WM_CHAR&&(wp==VK_RETURN||wp==VK_ESCAPE||wp==VK_TAB))return 0;
        if(msg==WM_NCDESTROY)RemoveWindowSubclass(window,edit_proc,id);
    }catch(...){return 0;}
    return DefSubclassProc(window,msg,wp,lp);
}
LRESULT CALLBACK PickerWindow::proc(HWND window,UINT msg,WPARAM wp,LPARAM lp)noexcept{
    auto self=reinterpret_cast<PickerWindow*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(msg==WM_NCCREATE){self=static_cast<PickerWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_=window;SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
    if(!self)return DefWindowProcW(window,msg,wp,lp);
    try{return self->message(msg,wp,lp);}catch(...){
        if(msg==WM_CREATE)return -1;
        self->status_=L"界面操作失败。请关闭后重新打开。";return 0;
    }
}
LRESULT PickerWindow::message(UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CREATE:theme();setup_controls();refresh(true);return 0;
    case refresh_message:notify_pending_.store(false,std::memory_order_release);refresh();return 0;
    case WM_ACTIVATE:if(LOWORD(wp)!=WA_INACTIVE){theme();InvalidateRect(hwnd_,nullptr,FALSE);}break;
    case WM_SETTINGCHANGE:case WM_THEMECHANGED:theme();InvalidateRect(hwnd_,nullptr,FALSE);return 0;
    case WM_DPICHANGED:{
        const int next_dpi=static_cast<int>(HIWORD(wp));
        if(next_dpi>0)dpi_=next_dpi;
        setup_controls();
        if(auto* r=reinterpret_cast<RECT*>(lp))
            SetWindowPos(hwnd_,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOACTIVATE|SWP_NOZORDER);
        InvalidateRect(hwnd_,nullptr,FALSE);return 0;
    }
    case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:{auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,colors_.text);
        SetBkColor(dc,colors_.background);return reinterpret_cast<LRESULT>(background_);}
    case WM_COMMAND:{const int i=LOWORD(wp)-100;if(i>=0&&i<3){
        if(HIWORD(wp)==EN_SETFOCUS)edit_revision_[i]=state_.revision;
        if(HIWORD(wp)==EN_CHANGE&&!updating_)dirty_[i]=true;
        if(HIWORD(wp)==EN_KILLFOCUS)commit_edit(i);
    }return 0;}
    case WM_KEYDOWN:if(wp==VK_TAB){SetFocus(edits_[0]);return 0;}
        if(wp==VK_ESCAPE&&drag_!=Part::None){drag_=Part::None;ReleaseCapture();draft_=state_.value;texts();InvalidateRect(hwnd_,nullptr,FALSE);return 0;}break;
    case WM_LBUTTONDOWN:{SetFocus(hwnd_);refresh();if(!state_.active)return 0;
        const Point point{GET_X_LPARAM(lp)*96.0/dpi_,GET_Y_LPARAM(lp)*96.0/dpi_};drag_=hit(point);
        if(drag_!=Part::None){drag_revision_=state_.revision;draft_=moved(state_.value,drag_,point);SetCapture(hwnd_);texts();InvalidateRect(hwnd_,nullptr,FALSE);}return 0;}
    case WM_MOUSEMOVE:if(drag_!=Part::None){
        draft_=moved(draft_,drag_,{GET_X_LPARAM(lp)*96.0/dpi_,GET_Y_LPARAM(lp)*96.0/dpi_});texts();InvalidateRect(hwnd_,nullptr,FALSE);
    }return 0;
    case WM_LBUTTONUP:if(drag_!=Part::None){const auto value=moved(draft_,drag_,{GET_X_LPARAM(lp)*96.0/dpi_,GET_Y_LPARAM(lp)*96.0/dpi_});
        const auto revision=drag_revision_;drag_=Part::None;ReleaseCapture();commit(value,revision);}return 0;
    case WM_CAPTURECHANGED:if(drag_!=Part::None){drag_=Part::None;draft_=state_.value;texts();InvalidateRect(hwnd_,nullptr,FALSE);}return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{PAINTSTRUCT ps{};auto dc=BeginPaint(hwnd_,&ps);RECT bounds{};GetClientRect(hwnd_,&bounds);
        auto memory=CreateCompatibleDC(dc);auto bitmap=CreateCompatibleBitmap(dc,bounds.right,bounds.bottom);auto old=SelectObject(memory,bitmap);
        try{paint(memory,dpi_,draft_,state_.active,colors_,false,status_);BitBlt(dc,0,0,bounds.right,bounds.bottom,memory,0,0,SRCCOPY);}
        catch(...){SelectObject(memory,old);DeleteObject(bitmap);DeleteDC(memory);EndPaint(hwnd_,&ps);throw;}
        SelectObject(memory,old);DeleteObject(bitmap);DeleteDC(memory);EndPaint(hwnd_,&ps);return 0;}
    case WM_CLOSE:destroy();if(closed_)closed_(owner_);return 0; // Keep the selected native color; no rollback.
    case WM_NCDESTROY:{auto window=hwnd_;SetWindowLongPtrW(window,GWLP_USERDATA,0);hwnd_=nullptr;edits_.fill(nullptr);notify_pending_.store(false,std::memory_order_release);
        return DefWindowProcW(window,msg,wp,lp);}
    }
    return DefWindowProcW(hwnd_,msg,wp,lp);
}
void PickerWindow::paint(HDC dc,int dpi,VHsv value,bool active,Palette colors,bool inputs,const wchar_t* status){
    if(!dc||dpi<=0)return;
    MathScope math;
    const auto s=[dpi](double n){return scale(n,dpi);};
    const int w=s(width),h=s(height);
    if(w<=0||h<=0)return;
    const auto bg=std::uint32_t(GetRValue(colors.background))<<16|
        std::uint32_t(GetGValue(colors.background))<<8|GetBValue(colors.background);
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(w)*h,bg);
    const int wheel_y0=std::clamp(s(29),0,h),wheel_y1=std::clamp(s(278),0,h);
    const int wheel_x0=std::clamp(s(35),0,w),wheel_x1=std::clamp(s(285),0,w);
    for(int y=wheel_y0;y<wheel_y1;++y)for(int x=wheel_x0;x<wheel_x1;++x){
        const Point p{x*96.0/dpi,y*96.0/dpi};const auto part=hit(p);
        if(part==Part::Ring){auto hue=moved(value,part,p);hue.s=hue.v=1;pixels[static_cast<std::size_t>(y)*w+x]=model_pixel(hue);}
        else if(part==Part::SV)pixels[static_cast<std::size_t>(y)*w+x]=model_pixel(moved(value,part,p));
    }
    const int sl_x0=std::clamp(s(slider_left),0,w-1),sl_x1=std::clamp(s(slider_right),0,w-1);
    for(int i=0;i<3;++i){
        const int sy0=std::clamp(s(row_y(i)-5),0,h-1),sy1=std::clamp(s(row_y(i)+5),0,h-1);
        for(int x=sl_x0;x<=sl_x1;++x){
            auto sample=moved(value,static_cast<Part>(static_cast<int>(Part::H)+i),{x*96.0/dpi,row_y(i)});
            if(i==0)sample.s=sample.v=1;
            const auto c=model_pixel(sample);
            for(int y=sy0;y<=sy1;++y)pixels[static_cast<std::size_t>(y)*w+x]=c;
        }
    }
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=w;
    info.bmiHeader.biHeight=-h;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    SetDIBitsToDevice(dc,0,0,w,h,0,0,0,h,pixels.data(),&info,DIB_RGB_COLORS);
    FontGuard font(CreateFontW(-s(13),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI"));
    const auto old_font=SelectObject(dc,font.handle);
    text(dc,{s(14),s(6),s(306),s(28)},L"V-HSV                       主色 · 浮动原型",colors.text);
    const double angle=value.h6*std::numbers::pi/3,radius=(inner_radius+outer_radius)/2;
    marker(dc,s(center.x+std::cos(angle)*radius),s(center.y-std::sin(angle)*radius),s(5));
    marker(dc,s(sv_rect.left+value.s*(sv_rect.right-sv_rect.left)),s(sv_rect.bottom-value.v*(sv_rect.bottom-sv_rect.top)),s(4));
    fill(dc,{s(14),s(284),s(42),s(312)},color(model_pixel(value)));
    wchar_t rgb[64]{};swprintf_s(rgb,L"#%06X    RGB 预览",model_pixel(value));
    text(dc,{s(52),s(284),s(306),s(312)},rgb,colors.text);
    for(int i=0;i<3;++i){
        wchar_t label[2]{L"HSV"[i],0};text(dc,{s(16),s(row_y(i)-13),s(36),s(row_y(i)+13)},label,colors.text);
        const auto x=slider_left+component(value,i)/(i?100:360)*(slider_right-slider_left);
        marker(dc,s(x),s(row_y(i)),s(5));
        if(inputs){RECT r{s(238),s(row_y(i)-13),s(306),s(row_y(i)+13)};auto brush=CreateSolidBrush(colors.border);FrameRect(dc,&r,brush);DeleteObject(brush);
            wchar_t number[48]{};swprintf_s(number,L"%.3f",component(value,i));r.right-=s(4);text(dc,r,number,colors.text,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);}
    }
    const wchar_t* footer=status?status:active?L"释放鼠标后应用 · Enter 确认数值\n吸管重算坐标 · 关闭保留当前颜色":L"颜色会话已结束，请选主色后重新打开。";
    text(dc,{s(14),s(448),s(306),s(483)},footer,colors.text,DT_LEFT|DT_WORDBREAK);
    SelectObject(dc,old_font);
}
}
