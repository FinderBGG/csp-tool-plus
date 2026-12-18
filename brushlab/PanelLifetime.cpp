#include "PanelLifetime.h"
#include "WindowScope.h"
#include <commctrl.h>

namespace BrushLabPanelLifetime {
namespace {
struct Error {DWORD value=GetLastError();~Error(){SetLastError(value);}};
struct State {
    HWND root{};DWORD owner{},process{};uint64_t creation{},rootEpoch{},generation{},closedThrough{};
    bool rootEnded{},terminalObserved{};Token current{};
} state;
constexpr wchar_t RootMarker[]=L"CSP.BrushLab.Panel.RootLifetime.95cdfbff";
constexpr wchar_t PanelMarker[]=L"CSP.BrushLab.Panel.Generation.95cdfbff";
constexpr UINT_PTR RootSubclass=0x42525031,PanelSubclass=0x42525032;
uint64_t Creation() noexcept {
    FILETIME c{},e{},k{},u{};
    return GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)?
        (uint64_t(c.dwHighDateTime)<<32)|c.dwLowDateTime:0;
}
bool Owner() noexcept {return state.owner&&state.owner==GetCurrentThreadId();}
LRESULT CALLBACK RootProc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    const LRESULT result=DefSubclassProc(w,m,wp,lp);
    if(id==RootSubclass&&data==reinterpret_cast<DWORD_PTR>(&state)&&w==state.root&&
       Owner()&&m==WM_NCDESTROY&&!IsWindow(w))state.rootEnded=true;
    return result;
}
LRESULT CALLBACK PanelProc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR generation) {
    // Do not erase our marker/subclass here: a delivered NCDESTROY while the
    // created instance still exists must not become evidence of destruction.
    const LRESULT result=DefSubclassProc(w,m,wp,lp);
    if(id==PanelSubclass&&Owner()&&w==state.current.panel&&generation==state.current.panelEpoch&&
       m==WM_NCDESTROY&&!IsWindow(w))state.terminalObserved=true;
    return result;
}
bool RootAlive() noexcept {
    DWORD process=0;DWORD_PTR reference=0;
    if(!Owner()||state.rootEnded||!state.root||!state.rootEpoch||state.creation!=Creation()||
       state.process!=GetCurrentProcessId())return false;
    if(!IsWindow(state.root)){state.rootEnded=true;return false;}
    return GetAncestor(state.root,GA_ROOT)==state.root&&
        GetWindowThreadProcessId(state.root,&process)==state.owner&&process==state.process&&
        GetPropW(state.root,RootMarker)==reinterpret_cast<HANDLE>(&state)&&
        GetWindowSubclass(state.root,RootProc,RootSubclass,&reference)&&reference==reinterpret_cast<DWORD_PTR>(&state);
}
bool SameRoot(const Token& t) noexcept {
    return t.root==state.root&&t.owner==state.owner&&t.process==state.process&&
        t.creation==state.creation&&t.rootEpoch==state.rootEpoch;
}
void FinalizeTerminal() noexcept {
    // Caller has established actual successful destruction of this exact token,
    // or absence before the next owned CreateWindowEx. Markers are not proof.
    state.closedThrough=state.current.panelEpoch;state.current={};state.terminalObserved=false;
}
bool CurrentRaw(HWND panel,Token& out,bool allowTerminal=false) noexcept {
    out={};DWORD process=0;DWORD_PTR generation=0;
    if(!RootAlive()||!panel||(state.terminalObserved&&!allowTerminal)||panel!=state.current.panel||
       !SameRoot(state.current))return false;
    if(!IsWindow(panel)){state.terminalObserved=true;return false;}
    if(GetWindowThreadProcessId(panel,&process)!=state.owner||process!=state.process||
       BrushLabInput::RootOwner(panel)!=state.root||
       GetPropW(panel,PanelMarker)!=reinterpret_cast<HANDLE>(state.current.panelEpoch)||
       !GetWindowSubclass(panel,PanelProc,PanelSubclass,&generation)||generation!=state.current.panelEpoch)return false;
    out=state.current;return true;
}
}
bool Bind(HWND panel) noexcept {
    Error error;DWORD process=0,rootProcess=0;const auto owner=GetCurrentThreadId();
    const auto root=BrushLabInput::RootOwner(panel);
    if(!panel||!root||panel==root||!IsWindow(panel)||!IsWindow(root)||
       GetWindowThreadProcessId(panel,&process)!=owner||process!=GetCurrentProcessId()||
       GetWindowThreadProcessId(root,&rootProcess)!=owner||rootProcess!=process)return false;
    if(!state.owner){
        const auto creation=Creation();if(!creation||GetPropW(root,RootMarker))return false;
        state.root=root;state.owner=owner;state.process=process;state.creation=creation;state.rootEpoch=1;
        if(!SetPropW(root,RootMarker,reinterpret_cast<HANDLE>(&state))||
           !SetWindowSubclass(root,RootProc,RootSubclass,reinterpret_cast<DWORD_PTR>(&state))){
            if(GetPropW(root,RootMarker)==reinterpret_cast<HANDLE>(&state))RemovePropW(root,RootMarker);
            state={};return false;
        }
    }
    if(!RootAlive()||root!=state.root)return false;
    Token existing{};
    if(state.current.panel)return CurrentRaw(panel,existing);
    if(state.generation==UINT64_MAX||state.closedThrough!=state.generation||GetPropW(panel,PanelMarker))return false;
    const auto generation=state.generation+1;
    if(!SetPropW(panel,PanelMarker,reinterpret_cast<HANDLE>(generation)))return false;
    if(!SetWindowSubclass(panel,PanelProc,PanelSubclass,static_cast<DWORD_PTR>(generation))){
        if(GetPropW(panel,PanelMarker)==reinterpret_cast<HANDLE>(generation))RemovePropW(panel,PanelMarker);
        return false;
    }
    state.generation=generation;state.current={panel,root,owner,process,state.creation,state.rootEpoch,generation};
    state.terminalObserved=false;return true;
}
bool BeforeCreate(HWND root) noexcept {
    Error error;
    if(!state.owner)return root&&IsWindow(root)&&BrushLabInput::RootOwner(root)==root&&
        GetWindowThreadProcessId(root,nullptr)==GetCurrentThreadId();
    if(!RootAlive()||root!=state.root)return false;
    if(state.current.panel){
        if(IsWindow(state.current.panel))return false;
        FinalizeTerminal();
    }
    return state.closedThrough==state.generation;
}
bool Destroy(HWND panel) noexcept {
    Error error;Token before{};
    if(!CurrentRaw(panel,before,true))return false;
    const bool destroyed=DestroyWindow(panel)!=FALSE;
    if(destroyed&&Same(before,state.current))FinalizeTerminal();
    return destroyed;
}
bool Current(HWND panel,Token& out) noexcept {Error error;return CurrentRaw(panel,out);}
bool RootLive(const Token& token) noexcept {Error error;return RootAlive()&&SameRoot(token);}
bool ClosedBefore(const Token& previous,const Token& entry) noexcept {
    Error error;Token current{};
    return previous.panel&&previous.panelEpoch&&CurrentRaw(entry.panel,current)&&Same(current,entry)&&
        SameRoot(previous)&&previous.panelEpoch<entry.panelEpoch&&previous.panelEpoch<=state.closedThrough;
}
}
