#include "ScrollbarHideModule.h"
#include "ScrollbarHideMath.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "ChannelBBindings.h"
#include "UiLanguage.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ScrollbarHideModule {
namespace {

// Verified CSP 5.1.5 RVAs (SHA-256 6a80a8ff77f1b58c...); all 9 hook targets
// audited rip=0 and collision-free against Channel A & CSP_BrushLab.dll.
constexpr uintptr_t RVA_PWBOOTH_ON_MENU_BUTTON_EVENT = 0x1c78a80; // int(void* booth, void* event)
constexpr uintptr_t RVA_PWSV_RELAYOUT_SCROLLBARS     = 0x1a31060; // void(void* sv)
constexpr uintptr_t RVA_PWSV_GET_BAR_FLAGS           = 0x1a29e80; // uint32_t(NativeShared* svSp)
constexpr uintptr_t RVA_PWSV_ON_DRAW                 = 0x1a28480; // void(void* sv, void* ctx, void* a, void* b)
constexpr uintptr_t RVA_PWSV_DTOR                    = 0x1a27720; // void(void* sv)
constexpr uintptr_t RVA_UXSV_UPDATE_BAR_VISIBILITY   = 0x37870c0; // void(void* uxsv)
constexpr uintptr_t RVA_UXSV_MEASURE                 = 0x37877d0; // void(void* uxsv, void* ctx)
constexpr uintptr_t RVA_UXSV_DTOR                    = 0x3785c60; // void*(void* uxsv, unsigned flags)
constexpr uintptr_t RVA_SEND_MINMAX_EVENT            = 0x1c42460; // void(NativeShared* senderSp, MinMaxInfo32* info, int flag)

// Verified CSP 5.1.5 native helper RVAs (called, never hooked)
constexpr uintptr_t RVA_PWBOOTH_UPDATE_MINMAX        = 0x1c7d7f0; // void(void* booth, int flag)
constexpr uintptr_t RVA_PWVIEW_GET_DPI_METRIC        = 0x19caa50; // void(void* view, void* rationalOut)
constexpr uintptr_t RVA_PWVIEW_GET_SCALE             = 0x19ca500; // double(void* view)
constexpr uintptr_t RVA_PWRATIONAL_CTOR              = 0x20e9c50; // void*(void* r)
constexpr uintptr_t RVA_PW_GET_SCROLLBAR_WIDTH       = 0x19db190; // int(const void* dpiMetric)
constexpr uintptr_t RVA_PWSV_UPDATE_PAGE_SIZE        = 0x1a27d00; // void(void* sv)
constexpr uintptr_t RVA_PWSV_SYNC_CONTENT            = 0x1a27b80; // void(void* sv)
constexpr uintptr_t RVA_PWVIEW_INVALIDATE            = 0x19d1d90; // void(void* view)
constexpr uintptr_t RVA_UXVIEW_SET_VISIBLE           = 0x374f920; // void(void* uxView, int visible)
constexpr uintptr_t RVA_UXVIEW_INVALIDATE_LAYOUT     = 0x374dce0; // void(void* uxView)
constexpr uintptr_t RVA_PWMENU_MAKE_ITEM             = 0x1a75690; // NativeShared*(NativeShared* out, unsigned itemId, void* pwStr, unsigned cmdId)
constexpr uintptr_t RVA_PWMENU_MAKE_SEPARATOR        = 0x1a75730; // NativeShared*(NativeShared* out)
constexpr uintptr_t RVA_PWMENU_ADD_ITEM              = 0x1a3b440; // void(void* menu, NativeShared* itemByVal)
constexpr uintptr_t RVA_PWMENU_GET_COUNT             = 0x09e6560; // int(void* menu)
constexpr uintptr_t RVA_PWMENU_GET_ITEM              = 0x1a3b8e0; // NativeShared*(void* menu, NativeShared* out, int index)
constexpr uintptr_t RVA_PWMENU_ITEM_GET_CMD_ID       = 0x1a750f0; // unsigned(void* menuItem)
constexpr uintptr_t RVA_PWMENU_QPARAM_CTOR           = 0x1a3c010; // void*(void* qparam, unsigned atomId)
constexpr uintptr_t RVA_PWMENU_QPARAM_DTOR           = 0x1a3c0b0; // void(void* qparam)
constexpr uintptr_t RVA_PWMENU_QPARAM_UNPACK         = 0x1a3c280; // void(void* qparam, void* event)
constexpr uintptr_t RVA_PWMENU_QPARAM_GET_MENU       = 0x01c47c0; // NativeShared*(void* qparam, NativeShared* out)
constexpr uintptr_t RVA_PWATOM_GET_ID                = 0x19e58f0; // unsigned(void* atomObj)
constexpr uintptr_t RVA_PWEVENT_GET_TYPE             = 0x06d3090; // unsigned(void* evOrParam)
constexpr uintptr_t RVA_PWCMD_IS_COMMAND_EVENT       = 0x1a3b0d0; // int(unsigned evType)
constexpr uintptr_t RVA_PWCMD_UNPACK_PARAM           = 0x1a3ace0; // void*(void* param, void* event)
constexpr uintptr_t RVA_PWCMD_DTOR_PARAM             = 0x1a3af00; // void(void* param)
constexpr uintptr_t RVA_PWCMD_PACK_PARAM             = 0x1a3b040; // void(void* param, void* event)
constexpr uintptr_t RVA_PWCMD_SET_ENABLED            = 0x1a3b180; // void(void* param, int enabled)
constexpr uintptr_t RVA_PWCMD_SET_CHECKED            = 0x1a3b120; // void(void* param, int checked)

// Verified CSP 5.1.5 static PWAtom objects
constexpr uintptr_t RVA_ATOM_QUERY_MENU              = 0x5569578;
constexpr uintptr_t RVA_ATOM_CMD_EXECUTE             = 0x55694f0;
constexpr uintptr_t RVA_ATOM_CMD_QUERY               = 0x5569518;

// Verified CSP 5.1.5 final class vtables (all 5 confirmed 0 derived subclasses via RTTI)
constexpr uintptr_t RVA_VT_PWBOOTH                   = 0x45a7ad0;
constexpr uintptr_t RVA_VT_PWSCROLLVIEW              = 0x4597438;
constexpr uintptr_t RVA_VT_PWUXVIEWADAPTOR           = 0x4659258;
constexpr uintptr_t RVA_VT_UXROOTVIEW                = 0x4659868;
constexpr uintptr_t RVA_VT_UXROOTVIEWOWNER_ADAPTOR   = 0x46596f0;
constexpr uintptr_t RVA_VT_UXSCROLLVIEW              = 0x465b640;

// Verified CSP 5.1.5 object member offsets
constexpr size_t OFF_PWVIEW_PARENT_PX                = 0x28;
constexpr size_t OFF_PWVIEW_PARENT_PN                = 0x30;
constexpr size_t OFF_PWVIEW_CHILDREN_HEAD            = 0x38;
constexpr size_t OFF_PWVIEW_CHILDREN_SIZE            = 0x40;
constexpr size_t OFF_PWSV_BAR_FLAGS                  = 0x280;
constexpr size_t OFF_PWBOOTH_ENTRIES_BEGIN           = 0x240;
constexpr size_t OFF_PWBOOTH_ENTRIES_END             = 0x248;
constexpr size_t OFF_PWBOOTH_ACTIVE_VIEW             = 0x2b0;
constexpr size_t STRIDE_PWBOOTH_ENTRY                = 0x158;
constexpr size_t OFF_PWBOOTH_ENTRY_VIEW              = 0x00;
constexpr size_t OFF_PWBOOTH_ENTRY_TITLE             = 0x20;
constexpr size_t OFF_PWBOOTH_ENTRY_CMDID             = 0x70;
constexpr size_t OFF_PWUXADAPTOR_UXROOTVIEW          = 0x250;
constexpr size_t OFF_UXVIEW_PARENT_PX                = 0x30;
constexpr size_t OFF_UXVIEW_PARENT_PN                = 0x38;
constexpr size_t OFF_UXVIEW_CHILDREN_HEAD            = 0x40;
constexpr size_t OFF_UXVIEW_CHILDREN_SIZE            = 0x48;
constexpr size_t OFF_UXVIEW_VISIBLE                  = 0x108;
constexpr size_t OFF_UXROOT_OWNER_PX                 = 0x1a8;
constexpr size_t OFF_UXROOT_OWNER_PN                 = 0x1b0;
constexpr size_t OFF_UXOWNER_ADAPTOR_PWVIEW          = 0x08;
constexpr size_t OFF_UXSV_VBAR                       = 0x1b8;
constexpr size_t OFF_UXSV_HBAR                       = 0x1c8;
constexpr size_t OFF_UXSV_AXIS                       = 0x1d8;
constexpr size_t OFF_UXSV_SHOW_BAR                   = 0x1e4;

struct ByteGuard {
    uintptr_t rva;
    const unsigned char* bytes;
    size_t size;
    const char* name;
};

constexpr unsigned char G_BOOTH_MENU[]   = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55};
constexpr unsigned char G_PWSV_RELAY[]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
constexpr unsigned char G_PWSV_FLAGS[]   = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x40};
constexpr unsigned char G_PWSV_DRAW[]    = {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54};
constexpr unsigned char G_PWSV_DTOR[]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20};
constexpr unsigned char G_UXSV_VIS[]     = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
constexpr unsigned char G_UXSV_MEAS[]    = {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x10, 0xfe, 0xff, 0xff};
constexpr unsigned char G_UXSV_DTOR[]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
constexpr unsigned char G_SEND_MINMAX[]  = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x83, 0xec, 0x70};
constexpr unsigned char G_BOOTH_MINMAX[] = {0x40, 0x55, 0x53, 0x56, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x38, 0xff, 0xff, 0xff, 0x48, 0x81, 0xec};
constexpr unsigned char G_VIEW_DPI[]     = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0x8b, 0xfa, 0x48, 0x83, 0xc1};
constexpr unsigned char G_VIEW_SCALE[]   = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50, 0x0f, 0x29, 0x74, 0x24, 0x40, 0x48};
constexpr unsigned char G_RAT_CTOR[]     = {0x48, 0xc7, 0x01, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8b, 0xc1, 0x48, 0xc7, 0x41, 0x08, 0x01, 0x00};
constexpr unsigned char G_SB_WIDTH[]     = {0x48, 0x83, 0xec, 0x58, 0x80, 0x3d, 0xf5, 0xce, 0xb8, 0x03, 0x00, 0x74, 0x0b, 0x8b, 0x05, 0xf1};
constexpr unsigned char G_PWSV_PAGE[]    = {0x40, 0x53, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0x05, 0x1b, 0x36, 0x7a, 0x03};
constexpr unsigned char G_PWSV_SYNC[]    = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7c, 0x24, 0x20};
constexpr unsigned char G_PWVIEW_INV[]   = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18, 0x55, 0x48, 0x8d, 0x6c, 0x24, 0xa9};
constexpr unsigned char G_UX_SETVIS[]    = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20};
constexpr unsigned char G_UX_INVLAY[]    = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x30};
constexpr unsigned char G_MENU_ITEM[]    = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08};
constexpr unsigned char G_MENU_SEP[]     = {0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xd9};
constexpr unsigned char G_MENU_ADD[]     = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x54, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20};
constexpr unsigned char G_MENU_CNT[]     = {0x48, 0x8b, 0x41, 0x10, 0x48, 0x2b, 0x41, 0x08, 0x48, 0xc1, 0xf8, 0x04};
constexpr unsigned char G_MENU_GET[]     = {0x4d, 0x63, 0xc8, 0x49, 0xc1, 0xe1, 0x04, 0x4c, 0x03, 0x49, 0x08, 0x49, 0x8b, 0x01};
constexpr unsigned char G_MENU_CMDID[]   = {0x48, 0x83, 0xc1, 0x48, 0xe9, 0x77, 0xbd, 0x0c, 0x00};
constexpr unsigned char G_QPARAM_CTOR[]  = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20};
constexpr unsigned char G_QPARAM_DTOR[]  = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8d, 0x05, 0x3b, 0xba, 0xb5, 0x02};
constexpr unsigned char G_QPARAM_UNP[]   = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18};
constexpr unsigned char G_QPARAM_MENU[]  = {0x48, 0x8b, 0x41, 0x08, 0x48, 0x89, 0x02, 0x4c, 0x8b, 0x41, 0x10, 0x4c, 0x89, 0x42, 0x08};
constexpr unsigned char G_ATOM_ID[]      = {0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xd9, 0x48, 0x89, 0x4c, 0x24, 0x28};
constexpr unsigned char G_EV_TYPE[]      = {0x8b, 0x41, 0x08, 0xc3};
constexpr unsigned char G_CMD_IS[]       = {0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x8b, 0xd9, 0x48, 0x8d, 0x0d, 0x11, 0xe4, 0xb2, 0x03};
constexpr unsigned char G_CMD_UNP[]      = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x55, 0x56};
constexpr unsigned char G_CMD_DTOR[]     = {0x48, 0x8d, 0x05, 0x61, 0xcb, 0xb5, 0x02, 0x48, 0x89, 0x01, 0x48, 0x83, 0xc1, 0x20};
constexpr unsigned char G_CMD_PACK[]     = {0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x48, 0x83, 0xec, 0x20};
constexpr unsigned char G_CMD_EN[]       = {0x89, 0x51, 0x14, 0xc7, 0x41, 0x10, 0x01, 0x00, 0x00, 0x00, 0xc3};
constexpr unsigned char G_CMD_CHK[]      = {0x89, 0x51, 0x18, 0xc7, 0x41, 0x1c, 0x01, 0x00, 0x00, 0x00, 0xc3};

constexpr ByteGuard kGuards[] = {
    {RVA_PWBOOTH_ON_MENU_BUTTON_EVENT, G_BOOTH_MENU,  sizeof(G_BOOTH_MENU),  "PWBooth::OnMenuButtonEvent"},
    {RVA_PWSV_RELAYOUT_SCROLLBARS,     G_PWSV_RELAY,  sizeof(G_PWSV_RELAY),  "PWScrollView::RelayoutScrollBars"},
    {RVA_PWSV_GET_BAR_FLAGS,           G_PWSV_FLAGS,  sizeof(G_PWSV_FLAGS),  "PWScrollView::GetBarFlags"},
    {RVA_PWSV_ON_DRAW,                 G_PWSV_DRAW,   sizeof(G_PWSV_DRAW),   "PWScrollView::OnDraw"},
    {RVA_PWSV_DTOR,                    G_PWSV_DTOR,   sizeof(G_PWSV_DTOR),   "PWScrollView::~PWScrollView"},
    {RVA_UXSV_UPDATE_BAR_VISIBILITY,   G_UXSV_VIS,    sizeof(G_UXSV_VIS),    "UXScrollView::UpdateScrollBarVisibility"},
    {RVA_UXSV_MEASURE,                 G_UXSV_MEAS,   sizeof(G_UXSV_MEAS),   "UXScrollView::Measure"},
    {RVA_UXSV_DTOR,                    G_UXSV_DTOR,   sizeof(G_UXSV_DTOR),   "UXScrollView::~UXScrollView"},
    {RVA_SEND_MINMAX_EVENT,            G_SEND_MINMAX, sizeof(G_SEND_MINMAX), "PWBooth/Dock::SendMinMaxEvent"},
    {RVA_PWBOOTH_UPDATE_MINMAX,        G_BOOTH_MINMAX,sizeof(G_BOOTH_MINMAX),"PWBooth::UpdateMinMax"},
    {RVA_PWVIEW_GET_DPI_METRIC,        G_VIEW_DPI,    sizeof(G_VIEW_DPI),    "PWView::GetDpiMetric"},
    {RVA_PWVIEW_GET_SCALE,             G_VIEW_SCALE,  sizeof(G_VIEW_SCALE),  "PWView::GetScale"},
    {RVA_PWRATIONAL_CTOR,              G_RAT_CTOR,    sizeof(G_RAT_CTOR),    "PWRational::ctor"},
    {RVA_PW_GET_SCROLLBAR_WIDTH,       G_SB_WIDTH,    sizeof(G_SB_WIDTH),    "PWGetScrollBarWidth"},
    {RVA_PWSV_UPDATE_PAGE_SIZE,        G_PWSV_PAGE,   sizeof(G_PWSV_PAGE),   "PWScrollView::UpdatePageSize"},
    {RVA_PWSV_SYNC_CONTENT,            G_PWSV_SYNC,   sizeof(G_PWSV_SYNC),   "PWScrollView::SyncContent"},
    {RVA_PWVIEW_INVALIDATE,            G_PWVIEW_INV,  sizeof(G_PWVIEW_INV),  "PWView::Invalidate"},
    {RVA_UXVIEW_SET_VISIBLE,           G_UX_SETVIS,   sizeof(G_UX_SETVIS),   "UXView::SetVisible"},
    {RVA_UXVIEW_INVALIDATE_LAYOUT,     G_UX_INVLAY,   sizeof(G_UX_INVLAY),   "UXView::InvalidateLayout"},
    {RVA_PWMENU_MAKE_ITEM,             G_MENU_ITEM,   sizeof(G_MENU_ITEM),   "PWMenu::MakeItem"},
    {RVA_PWMENU_MAKE_SEPARATOR,        G_MENU_SEP,    sizeof(G_MENU_SEP),    "PWMenu::MakeSeparator"},
    {RVA_PWMENU_ADD_ITEM,              G_MENU_ADD,    sizeof(G_MENU_ADD),    "PWMenu::AddItem"},
    {RVA_PWMENU_GET_COUNT,             G_MENU_CNT,    sizeof(G_MENU_CNT),    "PWMenu::GetCount"},
    {RVA_PWMENU_GET_ITEM,              G_MENU_GET,    sizeof(G_MENU_GET),    "PWMenu::GetItem"},
    {RVA_PWMENU_ITEM_GET_CMD_ID,       G_MENU_CMDID,  sizeof(G_MENU_CMDID),  "PWMenuItem::GetCmdId"},
    {RVA_PWMENU_QPARAM_CTOR,           G_QPARAM_CTOR, sizeof(G_QPARAM_CTOR), "PWMenuQueryParam::ctor"},
    {RVA_PWMENU_QPARAM_DTOR,           G_QPARAM_DTOR, sizeof(G_QPARAM_DTOR), "PWMenuQueryParam::dtor"},
    {RVA_PWMENU_QPARAM_UNPACK,         G_QPARAM_UNP,  sizeof(G_QPARAM_UNP),  "PWMenuQueryParam::Unpack"},
    {RVA_PWMENU_QPARAM_GET_MENU,       G_QPARAM_MENU, sizeof(G_QPARAM_MENU), "PWMenuQueryParam::GetMenu"},
    {RVA_PWATOM_GET_ID,                G_ATOM_ID,     sizeof(G_ATOM_ID),     "PWAtom::GetId"},
    {RVA_PWEVENT_GET_TYPE,             G_EV_TYPE,     sizeof(G_EV_TYPE),     "PWEvent::GetType"},
    {RVA_PWCMD_IS_COMMAND_EVENT,       G_CMD_IS,      sizeof(G_CMD_IS),      "PWCmd::IsCommandEvent"},
    {RVA_PWCMD_UNPACK_PARAM,           G_CMD_UNP,     sizeof(G_CMD_UNP),     "PWCmd::UnpackParam"},
    {RVA_PWCMD_DTOR_PARAM,             G_CMD_DTOR,    sizeof(G_CMD_DTOR),    "PWCmd::DtorParam"},
    {RVA_PWCMD_PACK_PARAM,             G_CMD_PACK,    sizeof(G_CMD_PACK),    "PWCmd::PackParam"},
    {RVA_PWCMD_SET_ENABLED,            G_CMD_EN,      sizeof(G_CMD_EN),      "PWCmd::SetEnabled"},
    {RVA_PWCMD_SET_CHECKED,            G_CMD_CHK,     sizeof(G_CMD_CHK),     "PWCmd::SetChecked"},
};

unsigned char* gHost = nullptr;
CspProfileV2::ScrollbarHideBinding gBinding{};
std::atomic<bool> gSupported{false};
std::atomic<bool> gHooksInstalled{false};
std::atomic<bool> gRequested{true};
std::atomic<bool> gActive{false};
std::atomic<DWORD> gUiThreadId{0};
std::atomic<uint32_t> gHideScrollbarCmdId{0};
std::atomic<uint32_t> gAtomQueryMenu{0};
std::atomic<uint32_t> gAtomCmdExecute{0};
std::atomic<uint32_t> gAtomCmdQuery{0};

SRWLOCK gStoreLock = SRWLOCK_INIT;
ScrollbarHideMath::HiddenPaletteStore gStore;
std::atomic<size_t> gHiddenCount{0};

std::mutex gLiveViewsMutex;
std::unordered_set<void*> gLivePWScrollViews;
std::unordered_set<void*> gLiveUXScrollViews;
std::unordered_set<void*> gMinMaxSyncedViews;

struct CachedHideDecision {
    uint64_t generation = 0;
    bool hide = false;
};
SRWLOCK gHideCacheLock = SRWLOCK_INIT;
std::atomic<uint64_t> gHideCacheGeneration{1};
std::unordered_map<void*, CachedHideDecision> gPWHideCache;
std::unordered_map<void*, CachedHideDecision> gUXHideCache;

inline void InvalidateHideCache() noexcept {
    gHideCacheGeneration.fetch_add(1, std::memory_order_acq_rel);
}

struct MinMaxInfo32 {
    int32_t defW;
    int32_t defH;
    int32_t minW;
    int32_t minH;
    int32_t maxW;
    int32_t maxH;
    int32_t modeX;
    int32_t modeY;
};
static_assert(sizeof(MinMaxInfo32) == 32, "MinMaxInfo32 size");

// Original trampoline pointers
int (*gOrigBoothOnMenu)(void*, void*) = nullptr;
void (*gOrigPWSVRelayout)(void*) = nullptr;
uint32_t (*gOrigPWSVGetBarFlags)(NativeShared*) = nullptr;
void (*gOrigPWSVOnDraw)(void*, void*, void*, void*) = nullptr;
void (*gOrigPWSVDtor)(void*) = nullptr;
void (*gOrigUXSVUpdateVis)(void*) = nullptr;
void (*gOrigUXSVMeasure)(void*, void*) = nullptr;
void* (*gOrigUXSVDtor)(void*, unsigned) = nullptr;
void (*gOrigSendMinMaxEvent)(NativeShared*, MinMaxInfo32*, int) = nullptr;

template<class T>
inline T RawFn(uintptr_t rva) noexcept {
    return reinterpret_cast<T>(gHost + rva);
}

inline unsigned char* Bytes(void* p) noexcept {
    return static_cast<unsigned char*>(p);
}

inline void RecordUiThread() noexcept {
    if (gUiThreadId.load(std::memory_order_relaxed) == 0) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    }
}

inline void ReleaseNativeShared(NativeShared* sp) noexcept {
    if (!sp) return;
    void* ctrl = sp->control;
    sp->object = nullptr;
    sp->control = nullptr;
    if (!ctrl || !NativeReadable(ctrl, 0x10)) return;
    auto* useCount = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 8);
    if (InterlockedDecrement(useCount) == 0) {
        auto* vt = *reinterpret_cast<void***>(ctrl);
        if (vt && NativeReadable(vt, 0x18)) {
            reinterpret_cast<void(*)(void*)>(vt[1])(ctrl); // dispose
        }
        auto* weakCount = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 12);
        if (InterlockedDecrement(weakCount) == 0) {
            if (vt && NativeReadable(vt, 0x18)) {
                reinterpret_cast<void(*)(void*)>(vt[2])(ctrl); // destroy
            }
        }
    }
}

inline bool CheckAllGuards(unsigned char* base) noexcept {
    if (!base) return false;
    for (const auto& g : kGuards) {
        if (!NativeBytesMatch(base + g.rva, g.bytes, g.size)) {
            char line[220];
            sprintf_s(line, "ScrollbarHide: byte guard mismatch at %s (0x%llx).",
                      g.name, static_cast<unsigned long long>(g.rva));
            CspIdleLog(line);
            return false;
        }
    }
    return true;
}

inline bool EnsureAtomsAndCommand() noexcept {
    if (!gHost) return false;
    auto getAtom = RawFn<uint32_t(*)(void*)>(gBinding.rvaGetAtomId);
    if (gAtomQueryMenu.load(std::memory_order_acquire) == 0) {
        const uint32_t qm = getAtom(gHost + gBinding.rvaAtomQueryMenu);
        const uint32_t ce = getAtom(gHost + gBinding.rvaAtomCmdExecute);
        const uint32_t cq = getAtom(gHost + gBinding.rvaAtomCmdQuery);
        if (!qm || !ce || !cq) return false;
        gAtomQueryMenu.store(qm, std::memory_order_release);
        gAtomCmdExecute.store(ce, std::memory_order_release);
        gAtomCmdQuery.store(cq, std::memory_order_release);
    }
    if (gHideScrollbarCmdId.load(std::memory_order_acquire) == 0) {
        auto regCmd = RawFn<uint32_t(*)(const char*, const char*, unsigned, int)>(gBinding.rvaRegisterCommand);
        const uint32_t id = regCmd("742DEA58-ED6B-4402-BC11-20DFC6D08040", "cspplushidescrollbar", 1, 1);
        if (!id) return false;
        gHideScrollbarCmdId.store(id, std::memory_order_release);
        char line[128];
        sprintf_s(line, "ScrollbarHide: registered command cspplushidescrollbar id=%u.", id);
        CspIdleLog(line);
    }
    return true;
}

inline void BuildBoundWideString(void* strBuf, const wchar_t* text) noexcept {
    RawFn<void*(*)(void*)>(gBinding.rvaPwStringInit)(strBuf);
    if (!text) return;
    const int n = static_cast<int>(wcslen(text));
    if (n <= 0) return;
    auto* dst = RawFn<wchar_t*(*)(void*, int)>(gBinding.rvaPwStringResize)(strBuf, n);
    if (dst) memcpy(dst, text, static_cast<size_t>(n) * sizeof(wchar_t));
}

inline bool HasVtable(void* obj, uintptr_t vtRva) noexcept {
    if (!obj || !gHost || !NativeReadable(obj, sizeof(uintptr_t))) return false;
    return *reinterpret_cast<uintptr_t*>(obj) == reinterpret_cast<uintptr_t>(gHost + vtRva);
}

inline void* LockWeakPtrRaw(void* obj, size_t pxOff, size_t pnOff) noexcept {
    if (!obj || !NativeReadable(obj, pnOff + sizeof(void*))) return nullptr;
    void* px = *reinterpret_cast<void**>(Bytes(obj) + pxOff);
    void* pn = *reinterpret_cast<void**>(Bytes(obj) + pnOff);
    if (!px || !pn || !NativeReadable(pn, 0x10)) return nullptr;
    const LONG useCount = *reinterpret_cast<const LONG*>(Bytes(pn) + 8);
    return (useCount > 0) ? px : nullptr;
}

inline std::wstring ReadPWString(const void* pwStr) {
    if (!pwStr || !NativeReadable(pwStr, 0x30)) return {};
    const auto* s = static_cast<const unsigned char*>(pwStr);
    const int len = *reinterpret_cast<const int*>(s + gBinding.offPwStringLen);
    if (len <= 0 || len > 256) return {};
    const wchar_t* p = *reinterpret_cast<const wchar_t* const*>(s + gBinding.offPwStringHeapPtr);
    if (!p) p = reinterpret_cast<const wchar_t*>(s + gBinding.offPwStringInlineBuf);
    if (!NativeReadable(p, static_cast<size_t>(len) * sizeof(wchar_t))) return {};
    return std::wstring(p, static_cast<size_t>(len));
}

inline uintptr_t SafeVtableRva(void* obj) noexcept {
    if (!obj || !gHost || !NativeReadable(obj, sizeof(uintptr_t))) return 0;
    const uintptr_t vt = *reinterpret_cast<uintptr_t*>(obj);
    const uintptr_t base = reinterpret_cast<uintptr_t>(gHost);
    return (vt >= base && vt - base < 0x10000000u) ? (vt - base) : 0;
}

// Resolves a stable palette key for `targetPaletteView` inside `booth`.
std::wstring ResolvePaletteKeyInBooth(void* booth, void* targetPaletteView) {
    if (!booth || !targetPaletteView || !HasVtable(booth, gBinding.rvaVtPWBooth)) return {};
    if (!NativeReadable(booth, OFF_PWBOOTH_ACTIVE_VIEW + sizeof(void*))) return {};
    auto* begin = *reinterpret_cast<unsigned char**>(Bytes(booth) + OFF_PWBOOTH_ENTRIES_BEGIN);
    auto* end   = *reinterpret_cast<unsigned char**>(Bytes(booth) + OFF_PWBOOTH_ENTRIES_END);
    if (begin && end > begin) {
        const size_t span = static_cast<size_t>(end - begin);
        if (span % STRIDE_PWBOOTH_ENTRY == 0) {
            const size_t count = span / STRIDE_PWBOOTH_ENTRY;
            if (count > 0 && count <= 128 && NativeReadable(begin, span)) {
                for (size_t i = 0; i < count; ++i) {
                    const unsigned char* entry = begin + i * STRIDE_PWBOOTH_ENTRY;
                    void* entryView = *reinterpret_cast<void* const*>(entry + OFF_PWBOOTH_ENTRY_VIEW);
                    if (entryView == targetPaletteView) {
                        const auto title = ReadPWString(entry + OFF_PWBOOTH_ENTRY_TITLE);
                        const uint32_t cmdId = *reinterpret_cast<const uint32_t*>(entry + OFF_PWBOOTH_ENTRY_CMDID);
                        return ScrollbarHideMath::MakePaletteKey(title, cmdId, SafeVtableRva(targetPaletteView));
                    }
                }
            }
        }
    }
    return {};
}

// Walks up PWView parent links until reaching a PWBooth ancestor, then matches
// one of the visited child views against the booth's registered palette views.
// Returns empty string for non-palette views (canvas, dialogs, booth chrome).
std::wstring ResolvePaletteKeyForPWView(void* pwView) {
    if (!pwView || !gHost) return {};
    void* chain[48]{};
    size_t chainLen = 0;
    void* cur = pwView;
    for (int hop = 0; hop < 48 && cur; ++hop) {
        if (HasVtable(cur, gBinding.rvaVtPWBooth)) {
            for (size_t i = chainLen; i > 0; --i) {
                auto key = ResolvePaletteKeyInBooth(cur, chain[i - 1]);
                if (!key.empty()) return key;
            }
            return {};
        }
        if (chainLen < 48) chain[chainLen++] = cur;
        void* next = LockWeakPtrRaw(cur, OFF_PWVIEW_PARENT_PX, OFF_PWVIEW_PARENT_PN);
        if (!next || next == cur) break;
        cur = next;
    }
    return {};
}

// Walks up UXView parent links -> UXRootView -> RootViewOwner@PWUXViewAdaptor
// -> PWUXViewAdaptor (PWView) -> PWBooth palette key.
std::wstring ResolvePaletteKeyForUXView(void* uxView) {
    if (!uxView || !gHost) return {};
    void* cur = uxView;
    for (int hop = 0; hop < 64 && cur; ++hop) {
        if (HasVtable(cur, gBinding.rvaVtUXRootView)) {
            void* owner = LockWeakPtrRaw(cur, gBinding.offUxRootOwnerPx, gBinding.offUxRootOwnerPn);
            if (!owner || !HasVtable(owner, gBinding.rvaVtUXRootViewOwnerAdaptor)) return {};
            if (!NativeReadable(owner, OFF_UXOWNER_ADAPTOR_PWVIEW + sizeof(void*))) return {};
            void* adaptor = *reinterpret_cast<void**>(Bytes(owner) + OFF_UXOWNER_ADAPTOR_PWVIEW);
            return ResolvePaletteKeyForPWView(adaptor);
        }
        void* next = LockWeakPtrRaw(cur, OFF_UXVIEW_PARENT_PX, OFF_UXVIEW_PARENT_PN);
        if (!next || next == cur) break;
        cur = next;
    }
    return {};
}

inline bool IsFeatureActiveNow() noexcept {
    return nativeCallbacksActive.load(std::memory_order_acquire) &&
           gHooksInstalled.load(std::memory_order_acquire) &&
           gActive.load(std::memory_order_acquire);
}

inline bool IsPaletteKeyHidden(const std::wstring& key) {
    if (key.empty()) return false;
    AcquireSRWLockShared(&gStoreLock);
    const bool hidden = gStore.IsHidden(key);
    ReleaseSRWLockShared(&gStoreLock);
    return hidden;
}

inline bool ShouldHideForPWView(void* pwView, bool forceRefresh = false) {
    if (!IsFeatureActiveNow() || !pwView || gHiddenCount.load(std::memory_order_acquire) == 0) return false;
    const uint64_t gen = gHideCacheGeneration.load(std::memory_order_acquire);
    if (!forceRefresh) {
        AcquireSRWLockShared(&gHideCacheLock);
        const auto it = gPWHideCache.find(pwView);
        if (it != gPWHideCache.end() && it->second.generation == gen) {
            const bool cached = it->second.hide;
            ReleaseSRWLockShared(&gHideCacheLock);
            return cached;
        }
        ReleaseSRWLockShared(&gHideCacheLock);
    }
    const auto key = ResolvePaletteKeyForPWView(pwView);
    const bool hide = ScrollbarHideMath::ShouldHidePaletteScrollbar(true, IsPaletteKeyHidden(key));
    AcquireSRWLockExclusive(&gHideCacheLock);
    if (gPWHideCache.size() > 1024) gPWHideCache.clear();
    gPWHideCache[pwView] = {gen, hide};
    ReleaseSRWLockExclusive(&gHideCacheLock);
    return hide;
}

inline bool ShouldHideForUXView(void* uxView, bool forceRefresh = false) {
    if (!IsFeatureActiveNow() || !uxView || gHiddenCount.load(std::memory_order_acquire) == 0) return false;
    const uint64_t gen = gHideCacheGeneration.load(std::memory_order_acquire);
    if (!forceRefresh) {
        AcquireSRWLockShared(&gHideCacheLock);
        const auto it = gUXHideCache.find(uxView);
        if (it != gUXHideCache.end() && it->second.generation == gen) {
            const bool cached = it->second.hide;
            ReleaseSRWLockShared(&gHideCacheLock);
            return cached;
        }
        ReleaseSRWLockShared(&gHideCacheLock);
    }
    const auto key = ResolvePaletteKeyForUXView(uxView);
    const bool hide = ScrollbarHideMath::ShouldHidePaletteScrollbar(true, IsPaletteKeyHidden(key));
    AcquireSRWLockExclusive(&gHideCacheLock);
    if (gUXHideCache.size() > 1024) gUXHideCache.clear();
    gUXHideCache[uxView] = {gen, hide};
    ReleaseSRWLockExclusive(&gHideCacheLock);
    return hide;
}

inline void TrackPWScrollView(void* sv) {
    if (!sv) return;
    std::lock_guard<std::mutex> lock(gLiveViewsMutex);
    gLivePWScrollViews.insert(sv);
}

inline void UntrackPWScrollView(void* sv) {
    if (!sv) return;
    {
        std::lock_guard<std::mutex> lock(gLiveViewsMutex);
        gLivePWScrollViews.erase(sv);
        gMinMaxSyncedViews.erase(sv);
    }
    AcquireSRWLockExclusive(&gHideCacheLock);
    gPWHideCache.erase(sv);
    ReleaseSRWLockExclusive(&gHideCacheLock);
}

inline void TrackUXScrollView(void* uxsv) {
    if (!uxsv) return;
    std::lock_guard<std::mutex> lock(gLiveViewsMutex);
    gLiveUXScrollViews.insert(uxsv);
}

inline void UntrackUXScrollView(void* uxsv) {
    if (!uxsv) return;
    {
        std::lock_guard<std::mutex> lock(gLiveViewsMutex);
        gLiveUXScrollViews.erase(uxsv);
        gMinMaxSyncedViews.erase(uxsv);
    }
    AcquireSRWLockExclusive(&gHideCacheLock);
    gUXHideCache.erase(uxsv);
    ReleaseSRWLockExclusive(&gHideCacheLock);
}

inline bool MarkMinMaxSyncOnce(void* scrollView) {
    if (!scrollView) return false;
    std::lock_guard<std::mutex> lock(gLiveViewsMutex);
    return gMinMaxSyncedViews.insert(scrollView).second;
}

void* ResolveBoothForPWView(void* pwView) {
    if (!pwView || !gHost) return nullptr;
    void* cur = pwView;
    for (int hop = 0; hop < 48 && cur; ++hop) {
        if (HasVtable(cur, gBinding.rvaVtPWBooth)) return cur;
        void* next = LockWeakPtrRaw(cur, OFF_PWVIEW_PARENT_PX, OFF_PWVIEW_PARENT_PN);
        if (!next || next == cur) break;
        cur = next;
    }
    return nullptr;
}

void* ResolveBoothForUXView(void* uxView) {
    if (!uxView || !gHost) return nullptr;
    void* cur = uxView;
    for (int hop = 0; hop < 64 && cur; ++hop) {
        if (HasVtable(cur, gBinding.rvaVtUXRootView)) {
            void* owner = LockWeakPtrRaw(cur, gBinding.offUxRootOwnerPx, gBinding.offUxRootOwnerPn);
            if (!owner || !HasVtable(owner, gBinding.rvaVtUXRootViewOwnerAdaptor)) return nullptr;
            if (!NativeReadable(owner, OFF_UXOWNER_ADAPTOR_PWVIEW + sizeof(void*))) return nullptr;
            void* adaptor = *reinterpret_cast<void**>(Bytes(owner) + OFF_UXOWNER_ADAPTOR_PWVIEW);
            return ResolveBoothForPWView(adaptor);
        }
        void* next = LockWeakPtrRaw(cur, OFF_UXVIEW_PARENT_PX, OFF_UXVIEW_PARENT_PN);
        if (!next || next == cur) break;
        cur = next;
    }
    return nullptr;
}

// Forward declarations of refresh helpers
void RefreshOnePWScrollView(void* sv);
void RefreshOneUXScrollView(void* uxsv);
void TriggerBoothMinMaxUpdate(void* booth);

void CollectUXScrollViews(void* uxView, std::vector<void*>& out, int depth) {
    if (!uxView || depth > 48 || !NativeReadable(uxView, OFF_UXVIEW_CHILDREN_SIZE + sizeof(size_t))) return;
    if (HasVtable(uxView, gBinding.rvaVtUXScrollView)) {
        out.push_back(uxView);
    }
    void* head = *reinterpret_cast<void**>(Bytes(uxView) + OFF_UXVIEW_CHILDREN_HEAD);
    const size_t count = *reinterpret_cast<const size_t*>(Bytes(uxView) + OFF_UXVIEW_CHILDREN_SIZE);
    if (!head || count == 0 || count > 2048 || !NativeReadable(head, 0x10)) return;
    void* node = *reinterpret_cast<void**>(head);
    for (size_t i = 0; i < count && node && node != head; ++i) {
        if (!NativeReadable(node, 0x20)) break;
        void* child = *reinterpret_cast<void**>(Bytes(node) + 0x10);
        if (child) CollectUXScrollViews(child, out, depth + 1);
        node = *reinterpret_cast<void**>(node);
    }
}

void CollectPaletteScrollViews(void* pwView, std::vector<void*>& pwOut, std::vector<void*>& uxOut, int depth) {
    if (!pwView || depth > 48 || !NativeReadable(pwView, OFF_PWVIEW_CHILDREN_SIZE + sizeof(size_t))) return;
    if (HasVtable(pwView, gBinding.rvaVtPWScrollView)) {
        pwOut.push_back(pwView);
    }
    if (HasVtable(pwView, gBinding.rvaVtPWUXViewAdaptor) &&
        NativeReadable(pwView, OFF_PWUXADAPTOR_UXROOTVIEW + sizeof(void*))) {
        void* uxRoot = *reinterpret_cast<void**>(Bytes(pwView) + OFF_PWUXADAPTOR_UXROOTVIEW);
        if (uxRoot && HasVtable(uxRoot, gBinding.rvaVtUXRootView)) {
            CollectUXScrollViews(uxRoot, uxOut, 0);
        }
    }
    void* head = *reinterpret_cast<void**>(Bytes(pwView) + OFF_PWVIEW_CHILDREN_HEAD);
    const size_t count = *reinterpret_cast<const size_t*>(Bytes(pwView) + OFF_PWVIEW_CHILDREN_SIZE);
    if (!head || count == 0 || count > 2048 || !NativeReadable(head, 0x10)) return;
    void* node = *reinterpret_cast<void**>(head);
    for (size_t i = 0; i < count && node && node != head; ++i) {
        if (!NativeReadable(node, 0x20)) break;
        void* child = *reinterpret_cast<void**>(Bytes(node) + 0x10);
        if (child) CollectPaletteScrollViews(child, pwOut, uxOut, depth + 1);
        node = *reinterpret_cast<void**>(node);
    }
}

int ComputeHiddenVerticalScrollbarWidth(void* booth, void* paletteView) {
    if (!booth || !paletteView || !gHost) return 0;
    std::vector<void*> pwList, uxList;
    CollectPaletteScrollViews(paletteView, pwList, uxList, 0);
    bool hasVerticalPW = false;
    for (void* sv : pwList) {
        if (!NativeReadable(sv, gBinding.offPwsvBarFlags + sizeof(uint32_t))) continue;
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(Bytes(sv) + gBinding.offPwsvBarFlags);
        // Bits 0x4 (right VBar) / 0x8 (left VBar) indicate active vertical bar;
        // 0x0 (no horizontal-only bar) covers auto-hidden vertical scrollviews.
        if ((flags & 0x0Cu) != 0 || (flags & 0x03u) == 0) {
            hasVerticalPW = true;
            break;
        }
    }
    bool hasVerticalUX = false;
    for (void* uxsv : uxList) {
        if (!NativeReadable(uxsv, gBinding.offUxsvAxis + sizeof(uint32_t))) continue;
        void* vBar = *reinterpret_cast<void**>(Bytes(uxsv) + gBinding.offUxsvVbar);
        const uint32_t axis = *reinterpret_cast<const uint32_t*>(Bytes(uxsv) + gBinding.offUxsvAxis);
        if (vBar && axis == 0) {
            hasVerticalUX = true;
            break;
        }
    }
    if (!hasVerticalPW && !hasVerticalUX) return 0;

    int pwVBarW = 0;
    alignas(16) unsigned char dpiMetric[0x20]{};
    RawFn<void*(*)(void*)>(gBinding.rvaPwRationalCtor)(dpiMetric);
    RawFn<void(*)(void*, void*)>(gBinding.rvaViewGetDpiMetric)(booth, dpiMetric);
    pwVBarW = RawFn<int(*)(const void*)>(gBinding.rvaGetScrollbarWidth)(dpiMetric);

    int uxVBarW = pwVBarW;
    if (hasVerticalUX) {
        const double scale = RawFn<double(*)(void*)>(gBinding.rvaViewGetScale)(booth);
        if (std::isfinite(scale) && scale > 0.0 && scale <= 8.0) {
            const int scaledUx = static_cast<int>(std::lround(14.0 * scale));
            if (scaledUx > uxVBarW) uxVBarW = scaledUx;
        }
    }
    return ScrollbarHideMath::SelectHiddenVerticalBarWidth(hasVerticalPW, pwVBarW, hasVerticalUX, uxVBarW);
}

thread_local bool tInMinMaxUpdate = false;

void TriggerBoothMinMaxUpdate(void* booth) {
    if (!booth || !gHost || tInMinMaxUpdate || !HasVtable(booth, gBinding.rvaVtPWBooth)) return;
    struct Guard {
        Guard() noexcept { tInMinMaxUpdate = true; }
        ~Guard() noexcept { tInMinMaxUpdate = false; }
    } guard;
    RawFn<void(*)(void*, int)>(gBinding.rvaBoothUpdateMinMax)(booth, 0);
}

void RefreshOnePWScrollView(void* sv) {
    if (!sv || !gHost || !HasVtable(sv, gBinding.rvaVtPWScrollView)) return;
    RawFn<void(*)(void*)>(gBinding.rvaPwsvRelayoutScrollbars)(sv);
    RawFn<void(*)(void*)>(gBinding.rvaPwsvUpdatePageSize)(sv);
    RawFn<void(*)(void*)>(gBinding.rvaPwsvSyncContent)(sv);
    RawFn<void(*)(void*)>(gBinding.rvaViewInvalidate)(sv);
}

void RefreshOneUXScrollView(void* uxsv) {
    if (!uxsv || !gHost || !HasVtable(uxsv, gBinding.rvaVtUXScrollView)) return;
    RawFn<void(*)(void*)>(gBinding.rvaUxsvUpdateBarVisibility)(uxsv);
    RawFn<void(*)(void*)>(gBinding.rvaUxViewInvalidateLayout)(uxsv);
}

void RefreshPaletteSubtree(void* paletteView) {
    if (!paletteView || !gHost) return;
    std::vector<void*> pwList, uxList;
    CollectPaletteScrollViews(paletteView, pwList, uxList, 0);
    for (void* sv : pwList) RefreshOnePWScrollView(sv);
    for (void* uxsv : uxList) RefreshOneUXScrollView(uxsv);
    RawFn<void(*)(void*)>(gBinding.rvaViewInvalidate)(paletteView);
}

void RefreshAllLiveScrollViewsOnUiThread() {
    if (!gHost || !gHooksInstalled.load(std::memory_order_acquire)) return;
    const DWORD uiTid = gUiThreadId.load(std::memory_order_acquire);
    if (uiTid != 0 && GetCurrentThreadId() != uiTid) return;
    std::vector<void*> pwSnapshot, uxSnapshot;
    {
        std::lock_guard<std::mutex> lock(gLiveViewsMutex);
        pwSnapshot.assign(gLivePWScrollViews.begin(), gLivePWScrollViews.end());
        uxSnapshot.assign(gLiveUXScrollViews.begin(), gLiveUXScrollViews.end());
    }
    std::unordered_set<void*> booths;
    for (void* sv : pwSnapshot) {
        if (HasVtable(sv, gBinding.rvaVtPWScrollView)) {
            RefreshOnePWScrollView(sv);
            if (void* booth = ResolveBoothForPWView(sv)) booths.insert(booth);
        }
    }
    for (void* uxsv : uxSnapshot) {
        if (HasVtable(uxsv, gBinding.rvaVtUXScrollView)) {
            RefreshOneUXScrollView(uxsv);
            if (void* booth = ResolveBoothForUXView(uxsv)) booths.insert(booth);
        }
    }
    for (void* booth : booths) {
        TriggerBoothMinMaxUpdate(booth);
    }
}

std::mutex                        gMenuExtMutex;
std::vector<PaletteMenuExtension> gMenuExts;

bool HasPaletteMenuExtensions() noexcept {
    std::lock_guard<std::mutex> lock(gMenuExtMutex);
    return !gMenuExts.empty();
}

std::vector<PaletteMenuExtension> SnapshotPaletteMenuExtensions() {
    std::lock_guard<std::mutex> lock(gMenuExtMutex);
    return gMenuExts;
}

bool ContainsViewInSubtreeImpl(void* rootView, void* targetView, int depth) noexcept {
    if (!rootView || !targetView || depth > 24) return false;
    if (rootView == targetView) return true;
    if (!NativeReadable(rootView, OFF_PWVIEW_CHILDREN_SIZE + sizeof(size_t))) return false;
    void* head = *reinterpret_cast<void**>(Bytes(rootView) + OFF_PWVIEW_CHILDREN_HEAD);
    const size_t count = *reinterpret_cast<const size_t*>(Bytes(rootView) + OFF_PWVIEW_CHILDREN_SIZE);
    if (!head || count == 0 || count > 2048 || !NativeReadable(head, 0x10)) return false;
    void* node = *reinterpret_cast<void**>(head);
    for (size_t i = 0; i < count && node && node != head; ++i) {
        if (!NativeReadable(node, 0x20)) break;
        void* child = *reinterpret_cast<void**>(Bytes(node) + 0x10);
        if (child && ContainsViewInSubtreeImpl(child, targetView, depth + 1)) return true;
        node = *reinterpret_cast<void**>(node);
    }
    return false;
}

bool MenuApiContainsViewInSubtree(void* rootView, void* targetView) {
    return ContainsViewInSubtreeImpl(rootView, targetView, 0);
}

uint32_t MenuApiRegisterCommand(const char* guid, const char* name) {
    if (!gHost || !gBinding.rvaRegisterCommand || !guid || !name) return 0;
    return RawFn<uint32_t(*)(const char*, const char*, unsigned, int)>(gBinding.rvaRegisterCommand)(guid, name, 1, 1);
}

bool MenuAlreadyHasCommand(void* menu, uint32_t cmdId) {
    if (!menu || !cmdId) return false;
    const int count = RawFn<int(*)(void*)>(gBinding.rvaMenuGetCount)(menu);
    if (count <= 0 || count > 256) return false;
    auto getItem = RawFn<NativeShared*(*)(void*, NativeShared*, int)>(gBinding.rvaMenuGetItem);
    auto getCmd  = RawFn<uint32_t(*)(void*)>(gBinding.rvaMenuItemGetCmdId);
    bool found = false;
    for (int i = 0; i < count; ++i) {
        NativeShared item{};
        getItem(menu, &item, i);
        if (item.object && getCmd(item.object) == cmdId) found = true;
        ReleaseNativeShared(&item);
        if (found) break;
    }
    return found;
}

bool MenuAlreadyHasItemId(void* menu, uint32_t itemId) {
    if (!menu || !itemId) return false;
    const int count = RawFn<int(*)(void*)>(gBinding.rvaMenuGetCount)(menu);
    if (count <= 0 || count > 256) return false;
    auto getItem = RawFn<NativeShared*(*)(void*, NativeShared*, int)>(gBinding.rvaMenuGetItem);
    bool found = false;
    for (int i = 0; i < count; ++i) {
        NativeShared item{};
        getItem(menu, &item, i);
        if (item.object && NativeReadable(item.object, 16) &&
            *reinterpret_cast<const uint32_t*>(Bytes(item.object) + 8) == itemId) {
            found = true;
        }
        ReleaseNativeShared(&item);
        if (found) break;
    }
    return found;
}

bool MenuApiAddSeparator(void* menu) {
    if (!menu || !gHost || !gBinding.rvaMenuMakeSeparator || !gBinding.rvaMenuAddItem) return false;
    const int count = RawFn<int(*)(void*)>(gBinding.rvaMenuGetCount)(menu);
    if (count <= 0 || count > 200) return false;
    NativeShared sep{};
    RawFn<NativeShared*(*)(NativeShared*)>(gBinding.rvaMenuMakeSeparator)(&sep);
    if (!sep.object) return false;
    RawFn<void(*)(void*, NativeShared*)>(gBinding.rvaMenuAddItem)(menu, &sep); // consumes sep
    return true;
}

bool MenuApiAddSubmenu(
    void* menu,
    const wchar_t* title,
    uint32_t parentItemId,
    const PaletteMenuSubItemSpec* items,
    size_t itemCount,
    bool prependSeparator)
{
    if (!menu || !title || !*title || !parentItemId || !items || itemCount == 0 || !gHost) return false;
    if (!gBinding.rvaOperatorNew || !gBinding.rvaMenuInit ||
        !gBinding.rvaSharedCreateControl || !gBinding.rvaMenuItemSetSubmenu ||
        !gBinding.rvaMenuMakeItem || !gBinding.rvaMenuAddItem) {
        return false;
    }
    if (MenuAlreadyHasItemId(menu, parentItemId)) return true;
    const int count = RawFn<int(*)(void*)>(gBinding.rvaMenuGetCount)(menu);
    if (count < 0 || count > 200) return false;

    // 1. Construct native PWMenu for the nested submenu (二级菜单).
    NativeShared subMenu{};
    subMenu.object = RawFn<void*(*)(size_t)>(gBinding.rvaOperatorNew)(0x20);
    if (!subMenu.object) return false;
    RawFn<void*(*)(void*)>(gBinding.rvaMenuInit)(subMenu.object);
    RawFn<void**(*)(void**, void*)>(gBinding.rvaSharedCreateControl)(&subMenu.control, subMenu.object);
    if (!subMenu.control) return false;

    auto makeItem = RawFn<NativeShared*(*)(NativeShared*, unsigned, void*, unsigned)>(gBinding.rvaMenuMakeItem);
    auto addItem  = RawFn<void(*)(void*, NativeShared*)>(gBinding.rvaMenuAddItem);
    auto destroyS = RawFn<void(*)(void*)>(gBinding.rvaPwStringDestroy);

    // 2. Populate submenu leaf items.
    size_t added = 0;
    for (size_t i = 0; i < itemCount; ++i) {
        if (!items[i].label || !*items[i].label || !items[i].cmdId) continue;
        alignas(16) unsigned char sBuf[0x30]{};
        BuildBoundWideString(sBuf, items[i].label);
        NativeShared leaf{};
        makeItem(&leaf, 0, sBuf, items[i].cmdId);
        destroyS(sBuf);
        if (leaf.object) {
            addItem(subMenu.object, &leaf); // consumes leaf
            ++added;
        }
    }
    if (added == 0) {
        ReleaseNativeShared(&subMenu);
        return false;
    }

    // 3. Create parent menu item (itemId = parentItemId, cmdId = 0 for native submenu group).
    alignas(16) unsigned char titleBuf[0x30]{};
    BuildBoundWideString(titleBuf, title);
    NativeShared parentItem{};
    makeItem(&parentItem, parentItemId, titleBuf, 0);
    destroyS(titleBuf);
    if (!parentItem.object) {
        ReleaseNativeShared(&subMenu);
        return false;
    }

    // 4. Attach submenu (consumes subMenu by value) and append to parent palette menu.
    RawFn<void(*)(void*, NativeShared*)>(gBinding.rvaMenuItemSetSubmenu)(parentItem.object, &subMenu);
    if (prependSeparator && count > 0) {
        MenuApiAddSeparator(menu);
    }
    addItem(menu, &parentItem); // consumes parentItem
    return true;
}

const PaletteMenuBuilderApi kMenuBuilderApi = {
    MenuApiRegisterCommand,
    MenuApiContainsViewInSubtree,
    MenuAlreadyHasItemId,
    MenuAlreadyHasCommand,
    MenuApiAddSeparator,
    MenuApiAddSubmenu,
};

bool InjectHideScrollbarItem(void* menu, uint32_t cmdId) {
    if (!menu || !cmdId || MenuAlreadyHasCommand(menu, cmdId)) return false;
    const int count = RawFn<int(*)(void*)>(gBinding.rvaMenuGetCount)(menu);
    if (count < 0 || count > 200) return false;
    auto addItem = RawFn<void(*)(void*, NativeShared*)>(gBinding.rvaMenuAddItem);
    if (count > 0) {
        NativeShared sep{};
        RawFn<NativeShared*(*)(NativeShared*)>(gBinding.rvaMenuMakeSeparator)(&sep);
        if (sep.object) {
            addItem(menu, &sep); // consumes sep's refcount
        }
    }
    alignas(16) unsigned char strBuf[0x30]{};
    BuildBoundWideString(strBuf, CspPlus::UiLanguage::Pick(L"隐藏滚动条", L"Hide Scrollbar"));
    NativeShared item{};
    RawFn<NativeShared*(*)(NativeShared*, unsigned, void*, unsigned)>(gBinding.rvaMenuMakeItem)(&item, 0, strBuf, cmdId);
    RawFn<void(*)(void*)>(gBinding.rvaPwStringDestroy)(strBuf);
    if (item.object) {
        addItem(menu, &item); // consumes item's refcount
        return true;
    }
    return false;
}

// =========================================================================
// Hook 1: PWBooth::OnMenuButtonEvent
// Handles ALL palette top-left ≡ option menus: docked (PWBoothTabBar),
// placard (PWBoothPlacard), floating window (PWWindowTitleBar), and pop-out.
// Hosts both "隐藏滚动条" and registered native palette-menu extensions
// (including nested 二级菜单 submenus such as Navigator "实时显示").
// =========================================================================
int HookBoothOnMenuButtonEvent(void* booth, void* event) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) || !gOrigBoothOnMenu) {
        return gOrigBoothOnMenu ? gOrigBoothOnMenu(booth, event) : 0;
    }
    RecordUiThread();
    const bool hideScrollbarOn = IsFeatureActiveNow();
    const bool hasExts = HasPaletteMenuExtensions();
    if ((!hideScrollbarOn && !hasExts) || !booth || !event || !EnsureAtomsAndCommand()) {
        return gOrigBoothOnMenu(booth, event);
    }

    const uint32_t evType = RawFn<uint32_t(*)(void*)>(gBinding.rvaEventGetType)(event);
    const uint32_t atomQM = gAtomQueryMenu.load(std::memory_order_acquire);
    const uint32_t atomCE = gAtomCmdExecute.load(std::memory_order_acquire);
    const uint32_t atomCQ = gAtomCmdQuery.load(std::memory_order_acquire);
    const uint32_t cmdId  = gHideScrollbarCmdId.load(std::memory_order_acquire);

    // Phase 1: QueryMenu — let PWBooth construct the palette menu, then inject our items/submenus.
    if (evType == atomQM) {
        const int res = gOrigBoothOnMenu(booth, event);
        if (res != 0) {
            void* activeView = NativeReadable(booth, OFF_PWBOOTH_ACTIVE_VIEW + sizeof(void*))
                ? *reinterpret_cast<void**>(Bytes(booth) + OFF_PWBOOTH_ACTIVE_VIEW)
                : nullptr;
            if (activeView) {
                alignas(16) unsigned char qparam[0x60]{};
                RawFn<void*(*)(void*, uint32_t)>(gBinding.rvaMenuQParamCtor)(qparam, atomQM);
                RawFn<void(*)(void*, void*)>(gBinding.rvaMenuQParamUnpack)(qparam, event);
                NativeShared menuSp{};
                RawFn<NativeShared*(*)(void*, NativeShared*)>(gBinding.rvaMenuQParamGetMenu)(qparam, &menuSp);
                RawFn<void(*)(void*)>(gBinding.rvaMenuQParamDtor)(qparam);
                if (menuSp.object) {
                    if (hideScrollbarOn && ScrollbarHideMath::ShouldInjectPaletteMenu(hideScrollbarOn)) {
                        InjectHideScrollbarItem(menuSp.object, cmdId);
                    }
                    if (hasExts) {
                        const auto exts = SnapshotPaletteMenuExtensions();
                        for (const auto& ext : exts) {
                            if (ext.onQueryMenu) {
                                ext.onQueryMenu(booth, activeView, menuSp.object, &kMenuBuilderApi);
                            }
                        }
                    }
                }
                ReleaseNativeShared(&menuSp);
            }
        }
        return res;
    }

    // Phase 2 & 3: CommandQuery / CommandExecute for "隐藏滚动条" and registered extensions.
    if (RawFn<int(*)(uint32_t)>(gBinding.rvaIsCommandEvent)(evType)) {
        alignas(16) unsigned char param[0x70]{};
        RawFn<void*(*)(void*, void*)>(gBinding.rvaCmdUnpackParam)(param, event);
        const uint32_t itemCmdId = RawFn<uint32_t(*)(void*)>(gBinding.rvaEventGetType)(param);
        void* activeView = NativeReadable(booth, OFF_PWBOOTH_ACTIVE_VIEW + sizeof(void*))
            ? *reinterpret_cast<void**>(Bytes(booth) + OFF_PWBOOTH_ACTIVE_VIEW)
            : nullptr;

        if (hideScrollbarOn && itemCmdId == cmdId) {
            const auto key = activeView ? ResolvePaletteKeyInBooth(booth, activeView) : std::wstring{};

            if (evType == atomCQ) {
                const bool hidden = !key.empty() && IsPaletteKeyHidden(key);
                RawFn<void(*)(void*, int)>(gBinding.rvaCmdSetEnabled)(param, key.empty() ? 0 : 1);
                RawFn<void(*)(void*, int)>(gBinding.rvaCmdSetChecked)(param, hidden ? 1 : 0);
                RawFn<void(*)(void*, void*)>(gBinding.rvaCmdPackParam)(param, event);
                RawFn<void(*)(void*)>(gBinding.rvaCmdDtorParam)(param);
                return 1;
            }
            if (evType == atomCE) {
                RawFn<void(*)(void*)>(gBinding.rvaCmdDtorParam)(param);
                if (!key.empty()) {
                    bool newHidden = false;
                    std::wstring serialized;
                    AcquireSRWLockExclusive(&gStoreLock);
                    newHidden = gStore.Toggle(key);
                    gHiddenCount.store(gStore.Count(), std::memory_order_release);
                    serialized = gStore.Serialize();
                    ReleaseSRWLockExclusive(&gStoreLock);
                    InvalidateHideCache();

                    if (!SaveScrollbarHiddenPalettes(serialized)) {
                        AcquireSRWLockExclusive(&gStoreLock);
                        gStore.SetHidden(key, !newHidden);
                        gHiddenCount.store(gStore.Count(), std::memory_order_release);
                        ReleaseSRWLockExclusive(&gStoreLock);
                        InvalidateHideCache();
                        CspIdleLog("ScrollbarHide: failed to persist HiddenPalettes to INI; reverted toggle.");
                    } else {
                        RefreshPaletteSubtree(activeView);
                        TriggerBoothMinMaxUpdate(booth);
                        // Also refresh any other live views sharing this key (e.g., if palette moved).
                        if (CspVerboseDiagnostics()) {
                            char line[256];
                            sprintf_s(line, "ScrollbarHide: toggled palette (len=%zu) -> hidden=%d",
                                      key.size(), newHidden ? 1 : 0);
                            CspIdleLog(line);
                        }
                    }
                }
                return 1;
            }
            RawFn<void(*)(void*)>(gBinding.rvaCmdDtorParam)(param);
            return 0;
        }

        if (hasExts) {
            const auto exts = SnapshotPaletteMenuExtensions();
            if (evType == atomCQ) {
                for (const auto& ext : exts) {
                    if (!ext.onCommandQuery) continue;
                    bool en = false, chk = false;
                    if (ext.onCommandQuery(booth, activeView, itemCmdId, &en, &chk)) {
                        RawFn<void(*)(void*, int)>(gBinding.rvaCmdSetEnabled)(param, en ? 1 : 0);
                        RawFn<void(*)(void*, int)>(gBinding.rvaCmdSetChecked)(param, chk ? 1 : 0);
                        RawFn<void(*)(void*, void*)>(gBinding.rvaCmdPackParam)(param, event);
                        RawFn<void(*)(void*)>(gBinding.rvaCmdDtorParam)(param);
                        return 1;
                    }
                }
            } else if (evType == atomCE) {
                for (const auto& ext : exts) {
                    if (!ext.onCommandExecute) continue;
                    if (ext.onCommandExecute(booth, activeView, itemCmdId)) {
                        RawFn<void(*)(void*)>(gBinding.rvaCmdDtorParam)(param);
                        return 1;
                    }
                }
            }
        }
        RawFn<void(*)(void*)>(gBinding.rvaCmdDtorParam)(param);
    }

    return gOrigBoothOnMenu(booth, event);
}

// =========================================================================
// Hooks 2-5: PWScrollView (RelayoutScrollBars, GetBarFlags, OnDraw, ~dtor)
// Temporarily zeroes [sv + 0x280] around native layout/rect/draw so CSP's own
// zero-scrollbar path reclaims 100% of the right column & bottom row and skips
// the corner box, while immediately restoring [sv + 0x280] so wheel scrolling
// and toggling back ON remain 100% lossless.
// =========================================================================
struct ScopedZeroBarFlags {
    uint32_t* slot = nullptr;
    uint32_t saved = 0;
    ScopedZeroBarFlags(void* sv, bool hide) noexcept {
        if (hide && sv && NativeReadable(sv, gBinding.offPwsvBarFlags + sizeof(uint32_t))) {
            auto* p = reinterpret_cast<uint32_t*>(Bytes(sv) + gBinding.offPwsvBarFlags);
            if (*p != 0) {
                slot = p;
                saved = *p;
                *p = 0;
            }
        }
    }
    ~ScopedZeroBarFlags() noexcept {
        if (slot) *slot = saved;
    }
};

void HookPWSVRelayout(void* sv) {
    if (!gOrigPWSVRelayout) return;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        gOrigPWSVRelayout(sv);
        return;
    }
    RecordUiThread();
    TrackPWScrollView(sv);
    const bool hide = ShouldHideForPWView(sv, true);
    {
        ScopedZeroBarFlags guard(sv, hide);
        gOrigPWSVRelayout(sv);
    }
    if (hide && !tInMinMaxUpdate && MarkMinMaxSyncOnce(sv)) {
        if (void* booth = ResolveBoothForPWView(sv)) {
            TriggerBoothMinMaxUpdate(booth);
        }
    }
}

uint32_t HookPWSVGetBarFlags(NativeShared* svSp) {
    if (!gOrigPWSVGetBarFlags) return 0;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        return gOrigPWSVGetBarFlags(svSp);
    }
    void* sv = (svSp && NativeReadable(svSp, sizeof(void*))) ? svSp->object : nullptr;
    ScopedZeroBarFlags guard(sv, sv && ShouldHideForPWView(sv));
    return gOrigPWSVGetBarFlags(svSp);
}

void HookPWSVOnDraw(void* sv, void* ctx, void* a, void* b) {
    if (!gOrigPWSVOnDraw) return;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        gOrigPWSVOnDraw(sv, ctx, a, b);
        return;
    }
    ScopedZeroBarFlags guard(sv, ShouldHideForPWView(sv));
    gOrigPWSVOnDraw(sv, ctx, a, b);
}

void HookPWSVDtor(void* sv) {
    UntrackPWScrollView(sv);
    if (gOrigPWSVDtor) gOrigPWSVDtor(sv);
}

// =========================================================================
// Hooks 6-8: UXScrollView (UpdateScrollBarVisibility, Measure, ~dtor)
// Uses UXView::SetVisible(0) on vScrollBar/hScrollBar so UXScrollView::Measure
// & Arrange reclaim 100% of the right column while UXScrollView::OnMouseWheel
// continues scrolling natively.
// =========================================================================
void SyncUXScrollBars(void* uxsv, bool hide) {
    if (!uxsv || !gHost || !NativeReadable(uxsv, gBinding.offUxsvShowBar + sizeof(uint32_t))) return;
    void* vBar = *reinterpret_cast<void**>(Bytes(uxsv) + gBinding.offUxsvVbar);
    void* hBar = *reinterpret_cast<void**>(Bytes(uxsv) + gBinding.offUxsvHbar);
    auto setVis = RawFn<void(*)(void*, int)>(gBinding.rvaUxViewSetVisible);
    if (hide) {
        if (vBar && NativeReadable(vBar, gBinding.offUxViewVisible + sizeof(uint32_t)) &&
            *reinterpret_cast<uint32_t*>(Bytes(vBar) + gBinding.offUxViewVisible) != 0) {
            setVis(vBar, 0);
        }
        if (hBar && NativeReadable(hBar, gBinding.offUxViewVisible + sizeof(uint32_t)) &&
            *reinterpret_cast<uint32_t*>(Bytes(hBar) + gBinding.offUxViewVisible) != 0) {
            setVis(hBar, 0);
        }
    } else {
        const uint32_t axis = *reinterpret_cast<uint32_t*>(Bytes(uxsv) + gBinding.offUxsvAxis);
        const uint32_t show = *reinterpret_cast<uint32_t*>(Bytes(uxsv) + gBinding.offUxsvShowBar);
        const uint32_t wantV = (show != 0 && axis == 0) ? 1u : 0u;
        const uint32_t wantH = (show != 0 && axis == 1) ? 1u : 0u;
        if (vBar && NativeReadable(vBar, gBinding.offUxViewVisible + sizeof(uint32_t)) &&
            *reinterpret_cast<uint32_t*>(Bytes(vBar) + gBinding.offUxViewVisible) != wantV) {
            setVis(vBar, static_cast<int>(wantV));
        }
        if (hBar && NativeReadable(hBar, gBinding.offUxViewVisible + sizeof(uint32_t)) &&
            *reinterpret_cast<uint32_t*>(Bytes(hBar) + gBinding.offUxViewVisible) != wantH) {
            setVis(hBar, static_cast<int>(wantH));
        }
    }
}

void HookUXSVUpdateVis(void* uxsv) {
    if (!gOrigUXSVUpdateVis) return;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        gOrigUXSVUpdateVis(uxsv);
        return;
    }
    RecordUiThread();
    TrackUXScrollView(uxsv);
    const bool hide = ShouldHideForUXView(uxsv, true);
    if (hide) {
        SyncUXScrollBars(uxsv, true);
        if (!tInMinMaxUpdate && MarkMinMaxSyncOnce(uxsv)) {
            if (void* booth = ResolveBoothForUXView(uxsv)) {
                TriggerBoothMinMaxUpdate(booth);
            }
        }
        return;
    }
    gOrigUXSVUpdateVis(uxsv);
}

void HookUXSVMeasure(void* uxsv, void* ctx) {
    if (!gOrigUXSVMeasure) return;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        gOrigUXSVMeasure(uxsv, ctx);
        return;
    }
    RecordUiThread();
    TrackUXScrollView(uxsv);
    SyncUXScrollBars(uxsv, ShouldHideForUXView(uxsv));
    gOrigUXSVMeasure(uxsv, ctx);
}

void* HookUXSVDtor(void* uxsv, unsigned flags) {
    UntrackUXScrollView(uxsv);
    return gOrigUXSVDtor ? gOrigUXSVDtor(uxsv, flags) : uxsv;
}

// =========================================================================
// Hook 9: SendMinMaxEvent (0x1c42460)
// Intercepts PWBooth's min/default/max size broadcast (atom 0x5573070) to
// PWDockContainer -> PWDock (docked columns) and PWPaletteWindowController
// -> PWWindow::SetMinSize -> WM_GETMINMAXINFO (floating palette windows).
// When the active palette hides its vertical scrollbar, reduces minW by the
// exact DPI-scaled scrollbar column width without mutating CSP's stored
// PWBooth entry minSize, ensuring 100% lossless restore on un-hide.
// =========================================================================
void HookSendMinMaxEvent(NativeShared* senderSp, MinMaxInfo32* info, int flag) {
    if (!gOrigSendMinMaxEvent) return;
    if (!IsFeatureActiveNow() || gHiddenCount.load(std::memory_order_acquire) == 0 ||
        !senderSp || !info ||
        !NativeReadable(senderSp, sizeof(NativeShared)) ||
        !NativeReadable(info, sizeof(MinMaxInfo32))) {
        gOrigSendMinMaxEvent(senderSp, info, flag);
        return;
    }
    void* sender = senderSp->object;
    if (sender && HasVtable(sender, gBinding.rvaVtPWBooth) &&
        NativeReadable(sender, OFF_PWBOOTH_ACTIVE_VIEW + sizeof(void*))) {
        void* activeView = *reinterpret_cast<void**>(Bytes(sender) + OFF_PWBOOTH_ACTIVE_VIEW);
        if (activeView) {
            const auto key = ResolvePaletteKeyInBooth(sender, activeView);
            if (ScrollbarHideMath::ShouldHidePaletteScrollbar(true, IsPaletteKeyHidden(key))) {
                const int barW = ComputeHiddenVerticalScrollbarWidth(sender, activeView);
                const int newMinW = ScrollbarHideMath::ComputeReducedMinWidth(info->minW, info->maxW, info->modeX, barW);
                if (newMinW != info->minW) {
                    MinMaxInfo32 adjusted = *info;
                    adjusted.minW = newMinW;
                    gOrigSendMinMaxEvent(senderSp, &adjusted, flag);
                    return;
                }
            }
        }
    }
    gOrigSendMinMaxEvent(senderSp, info, flag);
}

CspProfileV2::ScrollbarHideBinding MakeLegacy515Binding() noexcept {
    CspProfileV2::ScrollbarHideBinding b{};
    b.present = true;
    b.rvaBoothOnMenuButtonEvent  = static_cast<uint32_t>(RVA_PWBOOTH_ON_MENU_BUTTON_EVENT);
    b.rvaPwsvRelayoutScrollbars  = static_cast<uint32_t>(RVA_PWSV_RELAYOUT_SCROLLBARS);
    b.rvaPwsvGetBarFlags         = static_cast<uint32_t>(RVA_PWSV_GET_BAR_FLAGS);
    b.rvaPwsvOnDraw              = static_cast<uint32_t>(RVA_PWSV_ON_DRAW);
    b.rvaPwsvDtor                = static_cast<uint32_t>(RVA_PWSV_DTOR);
    b.rvaUxsvUpdateBarVisibility = static_cast<uint32_t>(RVA_UXSV_UPDATE_BAR_VISIBILITY);
    b.rvaUxsvMeasure             = static_cast<uint32_t>(RVA_UXSV_MEASURE);
    b.rvaUxsvDtor                = static_cast<uint32_t>(RVA_UXSV_DTOR);
    b.rvaSendMinMaxEvent         = static_cast<uint32_t>(RVA_SEND_MINMAX_EVENT);
    b.rvaBoothUpdateMinMax       = static_cast<uint32_t>(RVA_PWBOOTH_UPDATE_MINMAX);
    b.rvaViewGetDpiMetric        = static_cast<uint32_t>(RVA_PWVIEW_GET_DPI_METRIC);
    b.rvaViewGetScale            = static_cast<uint32_t>(RVA_PWVIEW_GET_SCALE);
    b.rvaPwRationalCtor          = static_cast<uint32_t>(RVA_PWRATIONAL_CTOR);
    b.rvaGetScrollbarWidth       = static_cast<uint32_t>(RVA_PW_GET_SCROLLBAR_WIDTH);
    b.rvaPwsvUpdatePageSize      = static_cast<uint32_t>(RVA_PWSV_UPDATE_PAGE_SIZE);
    b.rvaPwsvSyncContent         = static_cast<uint32_t>(RVA_PWSV_SYNC_CONTENT);
    b.rvaViewInvalidate          = static_cast<uint32_t>(RVA_PWVIEW_INVALIDATE);
    b.rvaUxViewSetVisible        = static_cast<uint32_t>(RVA_UXVIEW_SET_VISIBLE);
    b.rvaUxViewInvalidateLayout  = static_cast<uint32_t>(RVA_UXVIEW_INVALIDATE_LAYOUT);
    b.rvaMenuMakeItem            = static_cast<uint32_t>(RVA_PWMENU_MAKE_ITEM);
    b.rvaMenuMakeSeparator       = static_cast<uint32_t>(RVA_PWMENU_MAKE_SEPARATOR);
    b.rvaMenuAddItem             = static_cast<uint32_t>(RVA_PWMENU_ADD_ITEM);
    b.rvaMenuGetCount            = static_cast<uint32_t>(RVA_PWMENU_GET_COUNT);
    b.rvaMenuGetItem             = static_cast<uint32_t>(RVA_PWMENU_GET_ITEM);
    b.rvaMenuItemGetCmdId        = static_cast<uint32_t>(RVA_PWMENU_ITEM_GET_CMD_ID);
    b.rvaMenuQParamCtor          = static_cast<uint32_t>(RVA_PWMENU_QPARAM_CTOR);
    b.rvaMenuQParamDtor          = static_cast<uint32_t>(RVA_PWMENU_QPARAM_DTOR);
    b.rvaMenuQParamUnpack        = static_cast<uint32_t>(RVA_PWMENU_QPARAM_UNPACK);
    b.rvaMenuQParamGetMenu       = static_cast<uint32_t>(RVA_PWMENU_QPARAM_GET_MENU);
    b.rvaGetAtomId               = static_cast<uint32_t>(RVA_PWATOM_GET_ID);
    b.rvaEventGetType            = static_cast<uint32_t>(RVA_PWEVENT_GET_TYPE);
    b.rvaIsCommandEvent          = static_cast<uint32_t>(RVA_PWCMD_IS_COMMAND_EVENT);
    b.rvaCmdUnpackParam          = static_cast<uint32_t>(RVA_PWCMD_UNPACK_PARAM);
    b.rvaCmdDtorParam            = static_cast<uint32_t>(RVA_PWCMD_DTOR_PARAM);
    b.rvaCmdPackParam            = static_cast<uint32_t>(RVA_PWCMD_PACK_PARAM);
    b.rvaCmdSetEnabled           = static_cast<uint32_t>(RVA_PWCMD_SET_ENABLED);
    b.rvaCmdSetChecked           = static_cast<uint32_t>(RVA_PWCMD_SET_CHECKED);
    b.rvaRegisterCommand         = 0x1b3f460u;
    b.rvaPwStringInit            = 0x20eaf40u;
    b.rvaPwStringResize          = 0x20ebe10u;
    b.rvaPwStringDestroy         = 0x20eaf70u;
    b.rvaOperatorNew             = 0x39d3db8u;
    b.rvaMenuInit                = 0x1a3b3a0u;
    b.rvaSharedCreateControl     = 0x0225fc0u;
    b.rvaMenuItemSetSubmenu      = 0x1a75b70u;
    b.rvaAtomQueryMenu           = static_cast<uint32_t>(RVA_ATOM_QUERY_MENU);
    b.rvaAtomCmdExecute          = static_cast<uint32_t>(RVA_ATOM_CMD_EXECUTE);
    b.rvaAtomCmdQuery            = static_cast<uint32_t>(RVA_ATOM_CMD_QUERY);
    b.rvaVtPWBooth                = static_cast<uint32_t>(RVA_VT_PWBOOTH);
    b.rvaVtPWScrollView           = static_cast<uint32_t>(RVA_VT_PWSCROLLVIEW);
    b.rvaVtPWUXViewAdaptor        = static_cast<uint32_t>(RVA_VT_PWUXVIEWADAPTOR);
    b.rvaVtUXRootView             = static_cast<uint32_t>(RVA_VT_UXROOTVIEW);
    b.rvaVtUXRootViewOwnerAdaptor = static_cast<uint32_t>(RVA_VT_UXROOTVIEWOWNER_ADAPTOR);
    b.rvaVtUXScrollView           = static_cast<uint32_t>(RVA_VT_UXSCROLLVIEW);
    b.offPwsvBarFlags             = static_cast<uint16_t>(OFF_PWSV_BAR_FLAGS);
    b.offUxViewVisible            = static_cast<uint16_t>(OFF_UXVIEW_VISIBLE);
    b.offUxRootOwnerPx            = static_cast<uint16_t>(OFF_UXROOT_OWNER_PX);
    b.offUxRootOwnerPn            = static_cast<uint16_t>(OFF_UXROOT_OWNER_PN);
    b.offUxsvVbar                 = static_cast<uint16_t>(OFF_UXSV_VBAR);
    b.offUxsvHbar                 = static_cast<uint16_t>(OFF_UXSV_HBAR);
    b.offUxsvAxis                 = static_cast<uint16_t>(OFF_UXSV_AXIS);
    b.offUxsvShowBar              = static_cast<uint16_t>(OFF_UXSV_SHOW_BAR);
    return b;
}

} // namespace

void RegisterPaletteMenuExtension(const PaletteMenuExtension& ext) noexcept {
    if (!ext.name || !*ext.name) return;
    std::lock_guard<std::mutex> lock(gMenuExtMutex);
    for (auto& existing : gMenuExts) {
        if (existing.name && std::strcmp(existing.name, ext.name) == 0) {
            existing = ext;
            return;
        }
    }
    gMenuExts.push_back(ext);
}

void UnregisterPaletteMenuExtension(const char* name) noexcept {
    if (!name || !*name) return;
    std::lock_guard<std::mutex> lock(gMenuExtMutex);
    for (auto it = gMenuExts.begin(); it != gMenuExts.end(); ) {
        if (it->name && std::strcmp(it->name, name) == 0) {
            it = gMenuExts.erase(it);
        } else {
            ++it;
        }
    }
}

void Prepare(const wchar_t* ini, bool supported) noexcept {
    gSupported.store(supported, std::memory_order_release);
    const bool enabled = (!ini || !*ini) ? true
        : (GetPrivateProfileIntW(L"ScrollbarHide", L"Enabled", 1, ini) != 0);
    gRequested.store(enabled, std::memory_order_release);
    if (ini && *ini) {
        std::vector<wchar_t> buf(16384, L'\0');
        const DWORD n = GetPrivateProfileStringW(L"ScrollbarHide", L"HiddenPalettes", L"",
                                                 buf.data(), static_cast<DWORD>(buf.size()), ini);
        std::wstring raw(buf.data(), n);
        AcquireSRWLockExclusive(&gStoreLock);
        gStore.LoadSerialized(raw);
        gHiddenCount.store(gStore.Count(), std::memory_order_release);
        ReleaseSRWLockExclusive(&gStoreLock);
        InvalidateHideCache();
    }
    gActive.store(gSupported.load(std::memory_order_acquire) &&
                  gHooksInstalled.load(std::memory_order_acquire) &&
                  enabled, std::memory_order_release);
}

bool InitializeHooks(void* base, const CspProfileV2::ScrollbarHideBinding* binding) noexcept {
    using namespace CspProfileV2;
    if (!base) return false;
    if (gHooksInstalled.load(std::memory_order_acquire)) return true;
    auto* hostBytes = static_cast<unsigned char*>(base);

    if (binding && binding->present) {
        const auto baseAddr = reinterpret_cast<uintptr_t>(hostBytes);
        uint8_t act[9][32]{};
        const GuardSpec* hGuards[9] = {
            &binding->guardBoothOnMenuButtonEvent,
            &binding->guardPwsvRelayoutScrollbars,
            &binding->guardPwsvGetBarFlags,
            &binding->guardPwsvOnDraw,
            &binding->guardPwsvDtor,
            &binding->guardUxsvUpdateBarVisibility,
            &binding->guardUxsvMeasure,
            &binding->guardUxsvDtor,
            &binding->guardSendMinMaxEvent,
        };
        for (size_t i = 0; i < 9; ++i) {
            if (VerifyGuardAndRead(baseAddr, *hGuards[i], DefaultProcessMemReader, act[i]) != ModuleStatus::Ready) {
                char line[192];
                sprintf_s(line, "ScrollbarHide: Profile v2 hook guard[%zu] mismatch at RVA 0x%x; disabled.",
                          i, hGuards[i]->rva);
                CspIdleLog(line);
                return false;
            }
        }
        if (VerifyGuards(baseAddr, binding->helperGuards, DefaultProcessMemReader) != ModuleStatus::Ready ||
            VerifyGuards(baseAddr, binding->dataRefGuards, DefaultProcessMemReader) != ModuleStatus::Ready) {
            CspIdleLog("ScrollbarHide: Profile v2 helper/DataRef guard mismatch; disabled.");
            return false;
        }
        gBinding = *binding;
        gHost = hostBytes;

        const bool ok =
            InstallNativeHook(hostBytes + gBinding.rvaBoothOnMenuButtonEvent,
                              reinterpret_cast<void*>(HookBoothOnMenuButtonEvent),
                              act[0], hGuards[0]->len, &gOrigBoothOnMenu) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaPwsvRelayoutScrollbars,
                              reinterpret_cast<void*>(HookPWSVRelayout),
                              act[1], hGuards[1]->len, &gOrigPWSVRelayout) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaPwsvGetBarFlags,
                              reinterpret_cast<void*>(HookPWSVGetBarFlags),
                              act[2], hGuards[2]->len, &gOrigPWSVGetBarFlags) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaPwsvOnDraw,
                              reinterpret_cast<void*>(HookPWSVOnDraw),
                              act[3], hGuards[3]->len, &gOrigPWSVOnDraw) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaPwsvDtor,
                              reinterpret_cast<void*>(HookPWSVDtor),
                              act[4], hGuards[4]->len, &gOrigPWSVDtor) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaUxsvUpdateBarVisibility,
                              reinterpret_cast<void*>(HookUXSVUpdateVis),
                              act[5], hGuards[5]->len, &gOrigUXSVUpdateVis) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaUxsvMeasure,
                              reinterpret_cast<void*>(HookUXSVMeasure),
                              act[6], hGuards[6]->len, &gOrigUXSVMeasure) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaUxsvDtor,
                              reinterpret_cast<void*>(HookUXSVDtor),
                              act[7], hGuards[7]->len, &gOrigUXSVDtor) != nullptr &&
            InstallNativeHook(hostBytes + gBinding.rvaSendMinMaxEvent,
                              reinterpret_cast<void*>(HookSendMinMaxEvent),
                              act[8], hGuards[8]->len, &gOrigSendMinMaxEvent) != nullptr;

        if (!ok) {
            CspIdleLog("ScrollbarHide: native hook installation failed; feature disabled.");
            gSupported.store(false, std::memory_order_release);
            gActive.store(false, std::memory_order_release);
            return false;
        }
        gHooksInstalled.store(true, std::memory_order_release);
        gSupported.store(true, std::memory_order_release);
        const bool activeNow = gRequested.load(std::memory_order_acquire);
        gActive.store(activeNow, std::memory_order_release);
        AcquireSRWLockShared(&gStoreLock);
        const size_t savedCount = gStore.Count();
        ReleaseSRWLockShared(&gStoreLock);
        char line[220];
        sprintf_s(line, "ScrollbarHide: installed 9 post-commit hooks via Profile v2 (%zu helper + %zu DataRef guards verified, active=%d, savedPalettes=%zu).",
                  binding->helperGuards.size(), binding->dataRefGuards.size(), activeNow ? 1 : 0, savedCount);
        CspIdleLog(line);
        return true;
    }

    if (!CspHost::IsCsp515()) return false;
    if (!CheckAllGuards(hostBytes)) return false;
    gBinding = MakeLegacy515Binding();
    gHost = hostBytes;

    const bool ok =
        InstallNativeHook(hostBytes + RVA_PWBOOTH_ON_MENU_BUTTON_EVENT,
                          reinterpret_cast<void*>(HookBoothOnMenuButtonEvent),
                          G_BOOTH_MENU, sizeof(G_BOOTH_MENU), &gOrigBoothOnMenu) != nullptr &&
        InstallNativeHook(hostBytes + RVA_PWSV_RELAYOUT_SCROLLBARS,
                          reinterpret_cast<void*>(HookPWSVRelayout),
                          G_PWSV_RELAY, sizeof(G_PWSV_RELAY), &gOrigPWSVRelayout) != nullptr &&
        InstallNativeHook(hostBytes + RVA_PWSV_GET_BAR_FLAGS,
                          reinterpret_cast<void*>(HookPWSVGetBarFlags),
                          G_PWSV_FLAGS, sizeof(G_PWSV_FLAGS), &gOrigPWSVGetBarFlags) != nullptr &&
        InstallNativeHook(hostBytes + RVA_PWSV_ON_DRAW,
                          reinterpret_cast<void*>(HookPWSVOnDraw),
                          G_PWSV_DRAW, sizeof(G_PWSV_DRAW), &gOrigPWSVOnDraw) != nullptr &&
        InstallNativeHook(hostBytes + RVA_PWSV_DTOR,
                          reinterpret_cast<void*>(HookPWSVDtor),
                          G_PWSV_DTOR, sizeof(G_PWSV_DTOR), &gOrigPWSVDtor) != nullptr &&
        InstallNativeHook(hostBytes + RVA_UXSV_UPDATE_BAR_VISIBILITY,
                          reinterpret_cast<void*>(HookUXSVUpdateVis),
                          G_UXSV_VIS, sizeof(G_UXSV_VIS), &gOrigUXSVUpdateVis) != nullptr &&
        InstallNativeHook(hostBytes + RVA_UXSV_MEASURE,
                          reinterpret_cast<void*>(HookUXSVMeasure),
                          G_UXSV_MEAS, sizeof(G_UXSV_MEAS), &gOrigUXSVMeasure) != nullptr &&
        InstallNativeHook(hostBytes + RVA_UXSV_DTOR,
                          reinterpret_cast<void*>(HookUXSVDtor),
                          G_UXSV_DTOR, sizeof(G_UXSV_DTOR), &gOrigUXSVDtor) != nullptr &&
        InstallNativeHook(hostBytes + RVA_SEND_MINMAX_EVENT,
                          reinterpret_cast<void*>(HookSendMinMaxEvent),
                          G_SEND_MINMAX, sizeof(G_SEND_MINMAX), &gOrigSendMinMaxEvent) != nullptr;

    if (!ok) {
        CspIdleLog("ScrollbarHide: native hook installation failed; feature disabled.");
        gSupported.store(false, std::memory_order_release);
        gActive.store(false, std::memory_order_release);
        return false;
    }

    gHooksInstalled.store(true, std::memory_order_release);
    gSupported.store(true, std::memory_order_release);
    const bool activeNow = gRequested.load(std::memory_order_acquire);
    gActive.store(activeNow, std::memory_order_release);

    AcquireSRWLockShared(&gStoreLock);
    const size_t savedCount = gStore.Count();
    ReleaseSRWLockShared(&gStoreLock);
    char line[192];
    sprintf_s(line, "ScrollbarHide: installed 9 post-commit hooks (37 guards verified, active=%d, savedPalettes=%zu).",
              activeNow ? 1 : 0, savedCount);
    CspIdleLog(line);
    return true;
}

bool InitializeHooks(void* base) noexcept {
    return InitializeHooks(base, nullptr);
}

bool Available() noexcept {
    return gSupported.load(std::memory_order_acquire) &&
           gHooksInstalled.load(std::memory_order_acquire);
}

bool Requested() noexcept {
    return gRequested.load(std::memory_order_acquire);
}

bool Active() noexcept {
    return Available() && gActive.load(std::memory_order_acquire);
}

bool SetEnabled(bool enabled) noexcept {
    if (!Available()) return !enabled;
    const bool prev = gActive.exchange(enabled, std::memory_order_acq_rel);
    InvalidateHideCache();
    if (prev != enabled) {
        RefreshAllLiveScrollViewsOnUiThread();
    }
    return true;
}

void CommitPreference(bool enabled) noexcept {
    gRequested.store(enabled, std::memory_order_release);
}

void Shutdown() noexcept {
    gActive.store(false, std::memory_order_release);
    gHooksInstalled.store(false, std::memory_order_release);
    InvalidateHideCache();
    {
        std::lock_guard<std::mutex> lock(gLiveViewsMutex);
        gLivePWScrollViews.clear();
        gLiveUXScrollViews.clear();
        gMinMaxSyncedViews.clear();
    }
    AcquireSRWLockExclusive(&gHideCacheLock);
    gPWHideCache.clear();
    gUXHideCache.clear();
    ReleaseSRWLockExclusive(&gHideCacheLock);
}

} // namespace ScrollbarHideModule
