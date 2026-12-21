#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "VhsvModule.h"
#include "ChannelBBindings.h"
#include "CanvasFlipModule.h"
#include "ColorPreviewDebounce.h"
#include "CspPlus.h"
#include "UiLanguage.h"
#include <HostProfile.h>
#include "bridge/csp_host_table.h"
#include "loader/native_read_trial.h"
#include "loader/native_decimal_trial.h"
#include "loader/native_wheel_trial.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <streambuf>

namespace VhsvModule {
namespace {
using namespace vhsv;
using namespace csp_515_6a80;
// Keep diagnostic sampling bounded even during long painting sessions. A log
// failure must never escape through a native color/paint callback.
class LogBuffer final : public std::streambuf {
    std::ofstream file;
    std::size_t written=0;
    static constexpr std::size_t Limit=4*1024*1024;
    std::streamsize xsputn(const char* p,std::streamsize n) override {
        if(n<=0)return 0;
        if(written<Limit&&file){auto count=(std::min)(static_cast<std::size_t>(n),Limit-written);
            file.write(p,static_cast<std::streamsize>(count));written+=count;}
        return n;
    }
    int overflow(int ch) override {if(ch!=traits_type::eof()){char c=static_cast<char>(ch);xsputn(&c,1);}return traits_type::not_eof(ch);}
    int sync() override {if(file)file.flush();return 0;}
public:
    LogBuffer(){
        wchar_t path[32768]{};
        auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",path,_countof(path));
        if(!n||n>=_countof(path))return;
        std::error_code ec;auto root=std::filesystem::path(path)/L"CSPPlus"/L"logs";
        std::filesystem::create_directories(root,ec);if(ec)return;
        file.open(root/(L"vhsv-"+std::to_wstring(GetCurrentProcessId())+L".jsonl"),std::ios::binary|std::ios::app);
        if(file){auto pos=file.tellp();if(pos>=0)written=static_cast<std::size_t>(pos);}
    }
};
struct Context {
    LogBuffer buffer;
    std::ostream log{&buffer};
    std::unique_ptr<loader::NativeDecimalTrial> decimals;
    std::unique_ptr<loader::NativeWheelTrial> wheel;
    DWORD thread=0;
};
// Main-window destruction cleans this up on the UI thread. No destructor calls into
// CSP under the Windows loader lock. Native relay callbacks pin this module.
Context* context=nullptr;
bool supported=false,requested=false,stopped=false,automaticAttempted=false;
unsigned automaticAttempts=0;
ULONGLONG retryAt=0;
HWND startupWindow=nullptr;
const wchar_t* error=L"";
std::uint32_t boundMainHwndRva=0;
std::uintptr_t base(){return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));}
template<class T> bool read(std::uintptr_t p,T& value){SIZE_T n=0;return p&&ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),&value,sizeof value,&n)&&n==sizeof value;}
bool snapshot(SelectionSnapshot& out){
    const auto sRva=vhsv::host_table().rva_color_singleton;
    std::uintptr_t p=0,again=0;SelectionSnapshot a{},b{};
    if(!read(base()+sRva,p)||!vhsv::read_host_selection_snapshot(p,a)||!vhsv::read_host_selection_snapshot(p,b)||std::memcmp(&a,&b,sizeof a)||
       !read(base()+sRva,again)||again!=p||!decode_snapshot(a,base()))return false;
    out=a;return true;
}
bool ui_thread() noexcept {
    HWND mainHwnd=nullptr;
    if(boundMainHwndRva&&base()){
        read(base()+boundMainHwndRva,mainHwnd);
    }else if(CspHost::IsSelected()){
        try{
            const auto rva=CspHost::Rva(0x55651a0);
            if(rva&&base())read(base()+rva,mainHwnd);
        }catch(...){mainHwnd=nullptr;}
    }
    if(mainHwnd&&IsWindow(mainHwnd)){
        DWORD pid=0;
        const auto tid=GetWindowThreadProcessId(mainHwnd,&pid);
        return pid==GetCurrentProcessId()&&tid==GetCurrentThreadId();
    }
    // Safe fallback if the host main HWND has not been created yet.
    HWND fg=GetForegroundWindow();
    if(!fg||!IsWindow(fg))return false;
    DWORD pid=0;
    const auto tid=GetWindowThreadProcessId(fg,&pid);
    return pid==GetCurrentProcessId()&&tid==GetCurrentThreadId();
}
void emit(const char* kind,bool ok){
    CspIdleLog(ok?"V-HSV integrated operation succeeded.":"V-HSV integrated operation failed; see CSPPlus/logs/vhsv-PID.jsonl.");
    if(!context)return;
    context->log<<"{\"kind\":\""<<kind<<"\",\"module_version\":\"0.1.25\",\"integration\":\"26w42q\",\"ok\":"<<(ok?"true":"false")
        <<",\"pid\":"<<GetCurrentProcessId()<<",\"thread\":"<<GetCurrentThreadId()<<",\"canvas_accessed\":false";
    if(context->decimals){context->log<<',';context->decimals->log(context->log);}
    context->log<<"}\n"<<std::flush;
}
bool restore(){
    if(!context)return true;
    bool ok=true;
    if(context->wheel){ok=context->wheel->restore();context->wheel.reset();}
    if(context->decimals){context->decimals->set_color_link(nullptr);ok=context->decimals->restore()&&ok;}
    emit("integrated_restore",ok);
    context->decimals.reset();return ok;
}
void cancel_startup(){if(startupWindow){KillTimer(startupWindow,1);DestroyWindow(startupWindow);startupWindow=nullptr;}}
LRESULT CALLBACK StartupProc(HWND window,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_TIMER&&w==1){
        if(stopped||!requested||Active()||automaticAttempted){cancel_startup();return 0;}
        if(GetTickCount64()<retryAt)return 0;
        SelectionSnapshot state{};
        // Poll only the global color record, not the active document. Bounded
        // discovery is retried only for controls not yet created at startup;
        // real signature/installation failures are never automatically retried.
        if(ui_thread()&&snapshot(state)&&state.active==0&&state.opacity[0]==0xffffffffu){
            ++automaticAttempts;
            const bool ok=SetEnabled(true);
            if(!ok||Active()||automaticAttempts>=5){automaticAttempted=true;cancel_startup();}
            else{
                static constexpr ULONGLONG kRetryDelaysMs[]={3000,5000,10000,30000};
                const auto idx=(std::min)(static_cast<std::size_t>(automaticAttempts-1),_countof(kRetryDelaysMs)-1);
                retryAt=GetTickCount64()+kRetryDelaysMs[idx];
            }
        }
        return 0;
    }
    return DefWindowProcW(window,msg,w,l);
}
}
void SetBinding(const CspProfileV2::VhsvBinding* binding, std::uint32_t mainHwndRva) noexcept {
    boundMainHwndRva = mainHwndRva;
    if (!binding || !binding->present) {
        vhsv::set_host_table(vhsv::HostTable{});
        return;
    }
    vhsv::HostTable t{};
    t.is_profile_v2 = true;
    t.rva_color_singleton = binding->rvaColorSingleton;
    t.rva_color_dialog_singleton = binding->rvaColorDialogSingleton;
    t.rva_atom_mouse_enter = binding->rvaAtomMouseEnter;
    t.rva_atom_mouse_move = binding->rvaAtomMouseMove;
    t.rva_atom_mouse_leave = binding->rvaAtomMouseLeave;
    t.rva_atom_mouse_down = binding->rvaAtomMouseDown;
    t.rva_atom_mouse_dblclick = binding->rvaAtomMouseDblClick;
    t.rva_atom_mouse_up = binding->rvaAtomMouseUp;
    t.rva_atom_pen_down = binding->rvaAtomPenDown;
    t.rva_atom_pen_move = binding->rvaAtomPenMove;
    t.rva_atom_pen_up = binding->rvaAtomPenUp;
    t.rva_atom_focus_gain = binding->rvaAtomFocusGain;
    t.rva_atom_focus_loss = binding->rvaAtomFocusLoss;
    for (unsigned i = 0; i < 6; ++i) t.color_event_keys[i] = binding->colorEventKeys[i];
    for (unsigned i = 0; i < 3; ++i) t.row_config_tables[i] = binding->rowConfigTables[i];
    for (unsigned i = 0; i < 3; ++i) t.dialog_hsv_edit_ids[i] = binding->dialogHsvEditIds[i];
    t.dialog_sat_label_id = binding->dialogSatLabelId;
    t.vt_pw_view = binding->vtPWView;
    t.vt_pw_static_text = binding->vtPWStaticText;
    t.vt_pw_edit_box = binding->vtPWEditBox;
    t.vt_pw_color_saver = binding->vtPWColorSaver;
    t.vt_pw_color_selection_model = binding->vtPWColorSelectionModel;
    t.vt_pw_color_slider = binding->vtPWColorSlider;
    t.vt_pw_spin_button = binding->vtPWSpinButton;
    t.vt_pw_color_selection_view = binding->vtPWColorSelectionView;
    t.vt_pw_color_sliders_view = binding->vtPWColorSlidersView;
    t.vt_pw_color_slider_set = binding->vtPWColorSliderSet;
    t.vt_pw_color_picker_ctrl = binding->vtPWColorPickerCtrl;
    t.vt_pw_color_picker_impl = binding->vtPWColorPickerImpl;
    t.vt_pw_color_circle_view = binding->vtPWColorCircleView;
    t.slot_picker_render = binding->slotPickerRender;
    t.slot_picker_mouse = binding->slotPickerMouse;
    t.slot_picker_pen = binding->slotPickerPen;
    t.slot_picker_mousemove = binding->slotPickerMouseMove;
    t.slot_slider_draw = binding->slotSliderDraw;
    t.slot_edit_focus = binding->slotEditFocus;
    t.slot_edit_mouse = binding->slotEditMouse;
    t.slot_edit_key = binding->slotEditKey;
    t.slot_static_paint = binding->slotStaticPaint;
    t.off_selection_view_model = binding->offSelectionViewModel;
    t.off_selection_view_sliders = binding->offSelectionViewSliders;
    t.off_sliders_view_color = binding->offSlidersViewColor;
    t.off_sliders_view_vec = binding->offSlidersViewVec;
    t.off_sliders_view_flags = binding->offSlidersViewFlags;
    t.off_dialog_hsv = binding->offDialogHsv;
    t.off_dialog_hls = binding->offDialogHls;
    t.off_dialog_lch = binding->offDialogLch;
    t.off_dialog_mode = binding->offDialogMode;
    t.off_dialog_guard = binding->offDialogGuard;
    t.off_dialog_root = binding->offDialogRoot;
    t.off_color_singleton_marker = binding->offColorSingletonMarker;
    t.color_record_size = binding->colorRecordSize;
    for (unsigned i = 0; i < 4; ++i) t.main_dialog_return_pcs[i] = binding->mainDialogReturnPcs[i];
    for (unsigned i = 0; i < 10; ++i) t.dialog_commit_return_pcs[i] = binding->dialogCommitReturnPcs[i];
    for (unsigned i = 0; i < 2; ++i) t.eyedropper_return_pcs[i] = binding->eyedropperReturnPcs[i];
    for (unsigned i = 0; i < 2; ++i) t.own_write_return_pcs[i] = binding->ownWriteReturnPcs[i];
    for (unsigned i = 0; i < 4; ++i) t.wheel_redirects[i] = binding->wheelRedirects[i];
    for (unsigned i = 0; i < 3; ++i) t.slider_redirects[i] = binding->sliderRedirects[i];
    for (unsigned i = 0; i < 16; ++i) t.dec_redirects[i] = binding->decRedirects[i];
    t.fn_get_atom_id = binding->fnGetAtomId;
    t.fn_event_get_type = binding->fnEventGetType;
    t.fn_view_invalidate = binding->fnViewInvalidate;
    t.fn_view_get_scale = binding->fnViewGetScale;
    t.fn_view_get_dpi_metric = binding->fnViewGetDpiMetric;
    t.fn_view_get_rect = binding->fnViewGetRect;
    t.fn_view_find_child = binding->fnViewFindChild;
    t.fn_measure_text = binding->fnMeasureText;
    t.fn_static_set_text = binding->fnStaticSetText;
    t.fn_pw_string_init = binding->fnPwStringInit;
    t.fn_pw_string_destroy = binding->fnPwStringDestroy;
    t.fn_pw_string_resize = binding->fnPwStringResize;
    t.fn_pw_string_from_ascii = binding->fnPwStringFromAscii;
    t.fn_pw_string_copy = binding->fnPwStringCopy;
    t.fn_pw_string_char_at = binding->fnPwStringCharAt;
    t.fn_pw_rational_ctor = binding->fnPwRationalCtor;
    t.fn_pw_rational_assign = binding->fnPwRationalAssign;
    t.fn_pw_rational_parse = binding->fnPwRationalParse;
    t.fn_edit_box_set_max_len = binding->fnEditBoxSetMaxLen;
    t.fn_edit_box_set_text = binding->fnEditBoxSetText;
    t.fn_read_color_g = binding->fnReadColorG;
    t.fn_read_color_c = binding->fnReadColorC;
    t.fn_read_color_d = binding->fnReadColorD;
    t.fn_color_event_connect = binding->fnColorEventConnect;
    t.fn_clear_connections = binding->fnClearConnections;
    t.fn_wheel_mode_dispatch = binding->fnWheelModeDispatch;
    t.fn_wheel_paint_ring = binding->fnWheelPaintRing;
    t.fn_wheel_paint_square = binding->fnWheelPaintSquare;
    t.fn_wheel_paint_triangle = binding->fnWheelPaintTriangle;
    t.fn_wheel_hit_test = binding->fnWheelHitTest;
    t.fn_wheel_update_from_point = binding->fnWheelUpdateFromPoint;
    t.fn_wheel_on_draw = binding->fnWheelOnDraw;
    t.fn_wheel_calc_metrics = binding->fnWheelCalcMetrics;
    t.fn_wheel_calc_radius = binding->fnWheelCalcRadius;
    t.fn_wheel_calc_inner_radius = binding->fnWheelCalcInnerRadius;
    t.fn_color_model_set_hsv = binding->fnColorModelSetHsv;
    t.fn_color_model_apply_a = binding->fnColorModelApplyA;
    t.fn_color_model_apply_b = binding->fnColorModelApplyB;
    t.fn_color_model_get_rgb = binding->fnColorModelGetRgb;
    t.fn_color_model_notify = binding->fnColorModelNotify;
    t.fn_color_model_select_target = binding->fnColorModelSelectTarget;
    t.fn_image_surface_ctor = binding->fnImageSurfaceCtor;
    t.fn_image_surface_dtor = binding->fnImageSurfaceDtor;
    t.fn_image_surface_draw = binding->fnImageSurfaceDraw;
    t.fn_image_surface_alloc = binding->fnImageSurfaceAlloc;
    t.fn_image_surface_pixels = binding->fnImageSurfacePixels;
    t.fn_color_commit = binding->fnColorCommit;
    t.fn_theme_get_palette = binding->fnThemeGetPalette;
    t.fn_mouse_event_unpack = binding->fnMouseEventUnpack;
    t.fn_view_get_flags = binding->fnViewGetFlags;
    t.fn_mouse_event_pos = binding->fnMouseEventPos;
    t.fn_mouse_event_dtor = binding->fnMouseEventDtor;
    t.fn_pen_event_unpack = binding->fnPenEventUnpack;
    t.fn_pen_event_pos = binding->fnPenEventPos;
    t.fn_pen_event_dtor = binding->fnPenEventDtor;
    t.fn_view_set_tooltip = binding->fnViewSetTooltip;
    t.fn_view_clear_tooltip = binding->fnViewClearTooltip;
    t.fn_slider_on_draw = binding->fnSliderOnDraw;
    t.fn_slider_paint_bar = binding->fnSliderPaintBar;
    t.fn_slider_view_draw = binding->fnSliderViewDraw;
    t.fn_slider_helper1 = binding->fnSliderHelper1;
    t.fn_slider_color_sync = binding->fnSliderColorSync;
    t.fn_slider_get_value = binding->fnSliderGetValue;
    t.fn_slider_set_layout = binding->fnSliderSetLayout;
    t.fn_dec_slider_get_range = binding->fnDecSliderGetRange;
    t.fn_dec_slider_set_range = binding->fnDecSliderSetRange;
    t.fn_dec_slider_set_format = binding->fnDecSliderSetFormat;
    t.fn_dec_slider_get_val = binding->fnDecSliderGetVal;
    t.fn_dec_slider_set_val = binding->fnDecSliderSetVal;
    t.fn_dec_slider_set_scale = binding->fnDecSliderSetScale;
    t.fn_dec_slider_set_step = binding->fnDecSliderSetStep;
    t.fn_dec_slider_paint = binding->fnDecSliderPaint;
    t.fn_dec_slider_on_change = binding->fnDecSliderOnChange;
    t.fn_dec_slider_sync = binding->fnDecSliderSync;
    t.fn_dec_row_update = binding->fnDecRowUpdate;
    t.fn_dec_row_sync = binding->fnDecRowSync;
    t.fn_dec_row_set_label = binding->fnDecRowSetLabel;
    t.fn_dec_row_set_control = binding->fnDecRowSetControl;
    t.fn_dec_dialog_update = binding->fnDecDialogUpdate;
    t.fn_dec_dialog_init = binding->fnDecDialogInit;
    t.fn_dec_dialog_sync = binding->fnDecDialogSync;
    t.fn_dec_dialog_paint_h = binding->fnDecDialogPaintH;
    t.fn_dec_dialog_paint_s = binding->fnDecDialogPaintS;
    t.fn_dec_dialog_paint_v = binding->fnDecDialogPaintV;
    t.fn_dec_dialog_on_edit = binding->fnDecDialogOnEdit;
    t.fn_dec_dialog_color_set = binding->fnDecDialogColorSet;
    t.fn_dec_spin_get_text = binding->fnDecSpinGetText;
    t.fn_dec_spin_set_text = binding->fnDecSpinSetText;
    t.fn_dec_spin_set_range = binding->fnDecSpinSetRange;
    t.fn_dec_spin_format = binding->fnDecSpinFormat;
    t.fn_dec_edit_focus_a = binding->fnDecEditFocusA;
    t.fn_dec_edit_focus_b = binding->fnDecEditFocusB;
    t.fn_dec_edit_focus_c = binding->fnDecEditFocusC;
    t.fn_dec_numeric_paint_a = binding->fnDecNumericPaintA;
    t.fn_dec_numeric_paint_b = binding->fnDecNumericPaintB;
    t.fn_dec_numeric_paint_c = binding->fnDecNumericPaintC;
    t.fn_dec_view_dispatch = binding->fnDecViewDispatch;
    t.fn_dec_static_paint = binding->fnDecStaticPaint;
    t.fn_dec_static_get_font = binding->fnDecStaticGetFont;
    t.fn_dec_painter_init = binding->fnDecPainterInit;
    t.fn_dec_painter_dtor = binding->fnDecPainterDtor;
    t.fn_dec_painter_get_color = binding->fnDecPainterGetColor;
    t.fn_dec_color_init = binding->fnDecColorInit;
    t.fn_dec_view_check_flag = binding->fnDecViewCheckFlag;
    t.fn_sender_to_shared = binding->fnSenderToShared;
    t.fn_key_event_is_key = binding->fnKeyEventIsKey;
    t.fn_key_event_unpack = binding->fnKeyEventUnpack;
    t.fn_key_event_is_commit = binding->fnKeyEventIsCommit;
    t.fn_key_event_dtor = binding->fnKeyEventDtor;
    vhsv::set_host_table(t);
}
void Prepare(const wchar_t* ini,bool hostSupported) noexcept {
    supported=hostSupported;requested=hostSupported&&GetPrivateProfileIntW(L"VHSV",L"Enabled",1,ini)!=0;
    error=L"";stopped=false;automaticAttempted=false;automaticAttempts=0;retryAt=0;
    CspIdleLog(hostSupported?"V-HSV 0.1.25 integrated; native activation is controlled by Tool Settings.":"V-HSV unavailable for this exact host; existing features retained.");
}
bool Available() noexcept {return supported&&!stopped;}
bool Requested() noexcept {return requested;}
bool Active() noexcept {return context&&context->wheel;}
const wchar_t* LastError() noexcept {return error;}
bool SetEnabled(bool enabled) noexcept {
    using CspPlus::UiLanguage::Pick;
    error=L"";
    if(!enabled&&!Active())return true;
    if(!Available()){error=Pick(L"当前版本尚未适配 V-HSV。",L"V-HSV is not supported on this host build.");return false;}
    if(!ui_thread()||(context&&context->thread!=GetCurrentThreadId())){error=Pick(L"请在 CSP 主界面操作 V-HSV 开关。",L"Please toggle V-HSV from the host main UI.");return false;}
    if(enabled&&GetModuleHandleW(L"CSP_VHSV_Diagnostic.dll")){error=Pick(L"检测到旧独立 V-HSV 组件；请使用新版安装器迁移后重启。",L"Legacy standalone V-HSV module detected; please migrate using the new installer and restart.");return false;}
    try {
        if(!enabled){const bool ok=restore();if(!ok)error=Pick(L"V-HSV 恢复未完成，请保存作品并重启 CSP。",L"V-HSV restore did not finish cleanly; please save your work and restart the host.");return ok;}
        if(Active())return true;
        SelectionSnapshot before{},after{};
        if(!snapshot(before)||before.active!=0||before.opacity[0]!=0xffffffffu){
            // The preference can be enabled before any document is opened.
            // Wait for a supported native color record without changing the
            // user's main/sub/transparent-color selection.
            CspIdleLog("V-HSV enabled preference awaits native color controls; no document required.");return true;
        }
        const auto checked=loader::trial_current_rgb(base(),before,true);
        if(!checked.succeeded||!checked.selection_unchanged){error=Pick(L"原生颜色读取校验失败；当前颜色未修改。",L"Native color read verification failed; current color was not modified.");return false;}
        if(!context){context=new Context;context->thread=GetCurrentThreadId();}
        context->decimals=std::make_unique<loader::NativeDecimalTrial>();
        const bool decimalsOk=context->decimals->begin(base(),true);
        const bool decimalsMissing=!decimalsOk&&!std::strcmp(context->decimals->status,"native_HSV_panel_not_found");
        bool ok=false;
        if(decimalsOk||decimalsMissing){
            context->wheel=std::make_unique<loader::NativeWheelTrial>(&context->log);
            ok=context->wheel->begin(base(),decimalsOk?context->decimals->slider_root():0);
            if(ok){
                if(decimalsOk)context->decimals->set_color_link(context->wheel.get());
                ok=context->wheel->set_vhsv_mode(true);
            }
        }
        const bool unchanged=snapshot(after)&&!std::memcmp(&before,&after,sizeof before);
        const bool awaitingControls=!ok&&unchanged&&
            ((decimalsMissing&&(!context->wheel||!std::strcmp(context->wheel->status,"native_wheel_not_found")||
                                                  !std::strcmp(context->wheel->status,"native_HSV_square_required")))||
             (decimalsOk&&context->wheel&&(!std::strcmp(context->wheel->status,"native_wheel_not_found")||
                                           !std::strcmp(context->wheel->status,"native_HSV_square_required"))));
        ok=ok&&unchanged;emit(awaitingControls?"integrated_waiting_controls":"integrated_enable",ok||awaitingControls);
        if(!ok){
            const bool clean=restore();
            if(clean&&awaitingControls)return true;
            error=clean?Pick(L"V-HSV 控件检查未通过，已恢复。请显示 HSV 滑块与方形色环后重试；详见 V-HSV 日志。",
                             L"V-HSV control check failed and was reverted. Show the HSV sliders and square color wheel, then retry (see V-HSV log).")
                       :Pick(L"V-HSV 恢复未完成，请保存作品并重启 CSP，详见 V-HSV 日志。",
                             L"V-HSV restore did not complete; please save your work and restart the host (see V-HSV log).");return false;
        }
        return true;
    }catch(...){bool clean=false;try{clean=restore();}catch(...){}
        error=clean?Pick(L"V-HSV 初始化异常，已恢复。请查看 V-HSV 日志。",
                         L"V-HSV initialization error; reverted cleanly. See the V-HSV log.")
                   :Pick(L"V-HSV 初始化异常，请保存作品并重启 CSP。",
                         L"V-HSV initialization error; please save your work and restart the host.");return false;}
}
void CommitPreference(bool enabled) noexcept {
    requested=enabled;automaticAttempted=!enabled||Active();automaticAttempts=0;retryAt=0;
    cancel_startup();if(enabled)OnNativeMenu();
}
void OnNativeMenu() noexcept {
    if(!Available()||!requested||Active()||automaticAttempted||startupWindow||!ui_thread())return;
    HMODULE self{};if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&StartupProc),&self))return;
    WNDCLASSW cls{};cls.lpfnWndProc=StartupProc;cls.hInstance=self;cls.lpszClassName=L"CSPToolPLUS.VHSV.Startup.1";
    if(!RegisterClassW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
    startupWindow=CreateWindowExW(0,cls.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,self,nullptr);
    if(startupWindow&&!SetTimer(startupWindow,1,2000,nullptr))cancel_startup();
}
bool QueryActiveDrawingColor(std::uint8_t& outR, std::uint8_t& outG, std::uint8_t& outB, bool& outTransparent) noexcept {
    outTransparent = false;
    const auto sRva = vhsv::host_table().rva_color_singleton;
    if (!sRva) return false;
    try {
        std::uintptr_t p = 0, again = 0;
        SelectionSnapshot a{}, b{};
        if (!read(base() + sRva, p) || !p ||
            !vhsv::read_host_selection_snapshot(p, a) ||
            !vhsv::read_host_selection_snapshot(p, b) ||
            std::memcmp(&a, &b, sizeof(a)) != 0 ||
            !read(base() + sRva, again) || again != p) {
            return false;
        }
        const auto decoded = decode_snapshot(a, base());
        if (!decoded) return false;
        if (decoded->active == DrawingTarget::Transparent) {
            outTransparent = true;
            outR = 255; outG = 255; outB = 255;
            return true;
        }
        const size_t idx = (decoded->active == DrawingTarget::Sub) ? 1u : 0u;
        const auto& col = decoded->colors[idx];
        if (col.rgb8) {
            outR = (*col.rgb8)[0];
            outG = (*col.rgb8)[1];
            outB = (*col.rgb8)[2];
            return true;
        }
        if (const auto res = resolve_rgb(col)) {
            auto to8 = [](std::uint32_t v) noexcept -> std::uint8_t {
                const double scaled = (static_cast<double>(v) / 4294967295.0) * 255.0;
                const int iv = static_cast<int>(scaled + 0.5);
                return static_cast<std::uint8_t>(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
            };
            outR = to8(res->rgb[0]);
            outG = to8(res->rgb[1]);
            outB = to8(res->rgb[2]);
            return true;
        }
    } catch (...) {
    }
    return false;
}
void Shutdown() noexcept {
    try{
        ColorPreviewDebounceModule::Shutdown();
        CanvasFlipModule::Shutdown();
        if(context&&context->thread!=GetCurrentThreadId()){CspIdleLog("V-HSV host termination on another thread; native owner retained until process exit.");return;}
        if(!stopped)CspIdleLog("V-HSV shutdown at host main-window destruction.");
        stopped=true;cancel_startup();
        if(!context)return;
        if(context->wheel){context->wheel->shutdown();context->wheel.reset();}
        if(context->decimals){context->decimals->set_color_link(nullptr);context->decimals->shutdown();}
        try{emit("integrated_shutdown",true);}catch(...){}
        context->decimals.reset();delete context;context=nullptr;
    }catch(...){}
}
}
