#include "CspPlus.h"
#include "CspPlusCoreApi.h"
#include "CspPlusExports.h"
#include "CspPlusInternal.h"
#include "BrushSizeHudModule.h"
#include "CanvasFlipModule.h"
#include "ChannelBBindings.h"
#include "MixPaletteModule.h"
#include "NativeBridge.h"
#include "HostProfileV2Loader.h"
#include "ToolPlusMessages.h"
#include "UiLanguage.h"
#include "UpdateChecker.h"
#include "VhsvModule.h"
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <cstdio>
#include <vector>
static void* host;
static void(*loadMenu)(void*,void*,NativeShared*);
static int(*dispatch)(void*,void*,unsigned);
static int(*execute)(void*,unsigned,unsigned,unsigned);
static void(*buildShortcutCatalog)(void*,void*,NativeShared*,NativeShared*,int);
static NativeShared*(*buildFilterPluginMenu)(void*,NativeShared*,int);
static unsigned ROOT_ID=0x7cf00100,COLOR_ID=0x7cf00101,TIME_ID=0x7cf00102;
static unsigned COLOR_GROUP_ID=0x7cf00103,APPLY_ID=0x7cf00104,ABOUT_ID=0x7cf00105;
static unsigned LAYER_LABEL_ID=0x7cf00108;
static unsigned FLIP_CANVAS_CENTER_ID=0x7cf00109,FLIP_BRUSH_TIP_ID=0x7cf0010a,FLIP_WINDOW_CENTER_ID=0x7cf0010b;
static unsigned BRUSH_HUD_ID=0x7cf0010c;
static unsigned FILTER_PLUS_ROOT_ID=0x7cf0010d,FILTER_BLUR_GROUP_ID=0x7cf0010e;
static unsigned CHECK_UPDATE_ID=0x7cf0010f;
static constexpr uintptr_t RVA_MAKE_SEPARATOR_515=0x1a75730;
static constexpr uintptr_t RVA_SET_CHECKED_515=0x1a3b120;
static bool commandsRegistered;
static bool separatorReady;
static bool setCheckedReady;
static CspProfileV2::MenuBinding menuBinding{};
static bool menuBindingExplicit=false;
static CspProfileV2::FilterPluginMenuBinding filterPluginBinding{};
static bool filterPluginHookReady=false;
static NativeShared g_mainFilterPlusSubmenu{};
static NativeShared g_nativeFilterSubmenu{};
struct CachedSmoothFilterItem {
    NativeShared item;
    std::wstring catHint;
};
struct NativeFilterCategoryInfo {
    std::wstring title;
    std::vector<std::wstring> items;
};
enum class NativeFilterSlotKind : int {
    Separator = 0,
    PluginPlaceholder = 1,
    Category = 2,
    NativeTop = 3,
    NativeTopEffect = 4,
};
struct NativeFilterLayoutSlot {
    NativeFilterSlotKind kind = NativeFilterSlotKind::Separator;
    int catKind = -1; // static_cast<int>(NativeFilterCatKind)
    std::wstring title;
    NativeShared mirroredItem{};
};
static std::vector<CachedSmoothFilterItem> g_cachedSmoothItems;
static std::vector<NativeShared> g_cachedNativeTopItems;
static std::vector<NativeShared> g_cachedNativeEffectItems;
static std::vector<NativeFilterCategoryInfo> g_nativeFilterCatalog;
static std::vector<NativeFilterLayoutSlot> g_nativeFilterLayout;
static std::wstring g_nativeFilterLayoutSig;
static std::vector<void*> g_installedSmoothObjects;
static std::atomic<long> g_udmZhRedirectHits{0};
static std::atomic<bool> g_dualFilterMenuMode{false};
static SRWLOCK g_loadedFilterCategoriesLock=SRWLOCK_INIT;
static std::vector<SmoothFilterCategoryStatus> g_loadedFilterCategories;
static bool DetectDualFilterMenuMode(const wchar_t* iniPath) noexcept {
    wchar_t envBuf[16]{};
    const DWORD envLen=GetEnvironmentVariableW(L"CSPPLUS_DUAL_FILTER_MENU",envBuf,static_cast<DWORD>(_countof(envBuf)));
    if(envLen>0&&envLen<_countof(envBuf)){
        if(envBuf[0]==L'0')return false;
        if(envBuf[0]==L'1'||envBuf[0]==L't'||envBuf[0]==L'T'||envBuf[0]==L'y'||envBuf[0]==L'Y')return true;
    }
    wchar_t localApp[MAX_PATH]{};
    const DWORD laLen=GetEnvironmentVariableW(L"LOCALAPPDATA",localApp,static_cast<DWORD>(_countof(localApp)));
    if(laLen>0&&laLen<MAX_PATH-48){
        std::wstring sentinel(localApp,laLen);
        sentinel+=L"\\CSPPlus\\DEV_DUAL_FILTER_MENU";
        const DWORD attr=GetFileAttributesW(sentinel.c_str());
        if(attr!=INVALID_FILE_ATTRIBUTES&&(attr&FILE_ATTRIBUTE_DIRECTORY)==0){
            return true;
        }
    }
    if(iniPath&&*iniPath){
        if(GetPrivateProfileIntW(L"Diagnostics",L"DualFilterMenu",0,iniPath)!=0){
            return true;
        }
    }
    return false;
}
void ConfigureFilterMenuMode(const wchar_t* iniPath) noexcept {
    const bool dual=DetectDualFilterMenuMode(iniPath);
    g_dualFilterMenuMode.store(dual,std::memory_order_release);
    CspIdleLog(dual
        ? "FilterMenuMode: DUAL (native 滤镜 + 滤镜++ side-by-side compare enabled via dev sentinel/env/INI)."
        : "FilterMenuMode: SINGLE (distribution mode — smooth filters replace matching entries in-place inside native 滤镜).");
}
bool IsDualFilterMenuEnabled() noexcept {
    return g_dualFilterMenuMode.load(std::memory_order_acquire);
}
static void(*menuReadyCallback)()=nullptr;
void SetCspPlusMenuReadyCallback(void(*cb)()) noexcept { menuReadyCallback=cb; }
static bool CapLayerLabel(){return menuBindingExplicit?menuBinding.capLayerLabelCommand:CspHost::IsCsp515();}
static bool CapFlipPivot(){return menuBindingExplicit?menuBinding.capFlipPivotCommands:CspHost::IsCsp515();}
static bool IsGroup(unsigned id){return id==ROOT_ID||id==COLOR_GROUP_ID||id==FILTER_PLUS_ROOT_ID||id==FILTER_BLUR_GROUP_ID;}
static bool IsLayerLabelCommand(unsigned id){return CapLayerLabel()&&id==LAYER_LABEL_ID;}
static bool IsFlipPivotCommand(unsigned id){return CapFlipPivot()&&(id==FLIP_CANVAS_CENTER_ID||id==FLIP_BRUSH_TIP_ID||id==FLIP_WINDOW_CENTER_ID);}
static bool IsCommand(unsigned id){return IsGroup(id)||id==COLOR_ID||id==TIME_ID||id==APPLY_ID||id==CHECK_UPDATE_ID||id==ABOUT_ID||id==BRUSH_HUD_ID||IsLayerLabelCommand(id)||IsFlipPivotCommand(id);}
static unsigned char* Bytes(void* p){return static_cast<unsigned char*>(p);}
template<class T> static T MFn(uint32_t boundRva,uintptr_t legacyRva){
    if(menuBindingExplicit)return reinterpret_cast<T>(Bytes(host)+boundRva);
    return CspNative<T>(host,legacyRva);
}
static void MakeMenuWideString(void* strBuf,const wchar_t* text){
    if(menuBindingExplicit){
        MFn<void*(*)(void*)>(menuBinding.rvaPwStringInit,0x20e6180)(strBuf);
        if(!text)return;
        const int n=static_cast<int>(wcslen(text));
        if(n<=0)return;
        auto out=MFn<wchar_t*(*)(void*,int)>(menuBinding.rvaPwStringResize,0x20e7050)(strBuf,n);
        if(out)memcpy(out,text,static_cast<size_t>(n)*sizeof(wchar_t));
    } else {
        NativeWideString(host,strBuf,text);
    }
}
static NativeShared* Begin(void* p){return *reinterpret_cast<NativeShared**>(Bytes(p)+menuBinding.offMenuBegin);}
static int Count(void* p){return static_cast<int>(*reinterpret_cast<NativeShared**>(Bytes(p)+menuBinding.offMenuEnd)-Begin(p));}
static std::wstring Title(void* item){
    auto s=Bytes(item)+menuBinding.offItemTitle;
    int n=*reinterpret_cast<int*>(s+menuBinding.offPwStringLen);
    if(n<0||n>200)return L"";
    auto p=*reinterpret_cast<wchar_t**>(s+menuBinding.offPwStringHeapPtr);
    if(!p)p=reinterpret_cast<wchar_t*>(s+menuBinding.offPwStringInlineBuf);
    return std::wstring(p,n);
}
static NativeShared MakeItem(unsigned id,const wchar_t* text,wchar_t mnemonic=0){
    alignas(16) unsigned char str[0x30]{};MakeMenuWideString(str,text);NativeShared item{};
    // Item identity (+8) and command identity (+0x48's lazy resource ID) are
    // distinct. The final factory argument is the command ID, not an icon.
    MFn<NativeShared*(*)(NativeShared*,unsigned,void*,int)>(menuBinding.rvaMenuItemCreate,0x1a76440)(&item,id,str,IsGroup(id)?0:id);
    if(item.object){
        // Both native resource readers store the access key separately from the
        // title at +0x40. Native menu rendering adds its own underline/(key) text.
        *reinterpret_cast<wchar_t*>(Bytes(item.object)+menuBinding.offItemMnemonic)=mnemonic;
        // This native field requests the trailing "..." from the caption formatter;
        // execution uses the separate command resource above. Keep dialog suffixes
        // out of the raw title so CSP places them AFTER the access-key suffix.
        *reinterpret_cast<unsigned*>(Bytes(item.object)+menuBinding.offItemEllipsis)=(id==COLOR_ID||id==CHECK_UPDATE_ID||id==ABOUT_ID)?1:0;
    }
    MFn<void(*)(void*)>(menuBinding.rvaPwStringDestroy,0x20e61b0)(str);return item;
}
static NativeShared MakeSeparator(){
    NativeShared item{};
    const uint32_t rva=menuBindingExplicit?menuBinding.rvaMakeSeparator:static_cast<uint32_t>(CspHost::IsCsp515()?RVA_MAKE_SEPARATOR_515:0);
    if(separatorReady&&host&&rva){
        reinterpret_cast<NativeShared*(*)(NativeShared*)>(Bytes(host)+rva)(&item);
    }
    return item;
}
static void SetMenuParamChecked(void* param,bool checked){
    const uint32_t rva=menuBindingExplicit?menuBinding.rvaSetChecked:static_cast<uint32_t>(CspHost::IsCsp515()?RVA_SET_CHECKED_515:0);
    if(setCheckedReady&&host&&param&&rva){
        reinterpret_cast<void(*)(void*,int)>(Bytes(host)+rva)(param,checked?1:0);
    }
}
static NativeShared RetainShared(const NativeShared& s) noexcept {
    NativeShared copy = s;
    if (copy.control) {
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(Bytes(copy.control) + 8));
    }
    return copy;
}
static void ReleaseShared(NativeShared& s) noexcept {
    if (s.control && host) {
        MFn<void(*)(NativeShared*)>(menuBinding.rvaSharedRelease, 0x183050)(&s);
    }
    s = {};
}
static NativeShared TakeItemAt(void* menu, int idx) noexcept {
    NativeShared taken{};
    if (!menu) return taken;
    auto* begin = Begin(menu);
    const int n = Count(menu);
    if (!begin || idx < 0 || idx >= n) return taken;
    taken = begin[idx];
    if (idx + 1 < n) {
        std::memmove(begin + idx, begin + idx + 1, static_cast<size_t>(n - 1 - idx) * sizeof(NativeShared));
    }
    *reinterpret_cast<NativeShared**>(Bytes(menu) + menuBinding.offMenuEnd) = begin + (n - 1);
    return taken;
}
static void Append(void* menu,NativeShared item){
    if(!menu||!item.object){
        if(item.control)MFn<void(*)(NativeShared*)>(menuBinding.rvaSharedRelease,0x183050)(&item);
        return;
    }
    MFn<void(*)(void*,int,NativeShared*)>(menuBinding.rvaMenuInsertItem,0x1a3c9b0)(menu,Count(menu),&item);
}
static void InsertAt(void* menu,int index,NativeShared item){
    if(!menu||!item.object){
        if(item.control)MFn<void(*)(NativeShared*)>(menuBinding.rvaSharedRelease,0x183050)(&item);
        return;
    }
    const int n=Count(menu);
    const int clamped=(index<0)?0:((index>n)?n:index);
    MFn<void(*)(void*,int,NativeShared*)>(menuBinding.rvaMenuInsertItem,0x1a3c9b0)(menu,clamped,&item);
}
static bool OwnItem(void* menu,unsigned id){
    if(!menu)return false;
    auto begin=Begin(menu);int count=Count(menu);
    if(!begin||count<=0)return false;
    for(int i=0;i<count;++i){
        auto obj=begin[i].object;
        if(obj&&*reinterpret_cast<unsigned*>(Bytes(obj)+menuBinding.offItemId)==id)return true;
    }
    return false;
}
static void RegisterCommands(){
    if(commandsRegistered)return;
    // Same named command namespace as CSP's fileparent and menu actions.
    // Native shortcut persistence stores these names, never process-local IDs.
    auto add=MFn<unsigned(*)(const char*,const char*,unsigned,int)>(menuBinding.rvaRegisterCommand,0x1b40220);
    auto root=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusparent",1,1);
    auto color=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplussmoothcolorconfig",1,1);
    auto time=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusworktimestyle",1,1);
    auto group=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplussmoothcolorparent",1,1);
    auto apply=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusapplyeffects",1,1);
    auto about=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","csppluscolorabout",1,1);
    auto brushHud=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusbrushsizehud",1,1);
    auto filterPlus=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusfilterplusparent",1,1);
    auto filterBlur=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusfilterblurparent",1,1);
    auto checkUpdate=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","csppluscheckupdate",1,1);
    unsigned ids[16]={root,color,time,group,apply,about,brushHud,filterPlus,filterBlur,checkUpdate,0,0,0,0,0,0};
    int count=10;
    unsigned layerL=0,flipC=0,flipB=0,flipW=0;
    if(CapLayerLabel()){
        layerL=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","csppluslayerlabelstyle",1,1);
        ids[count++]=layerL;
    }
    if(CapFlipPivot()){
        flipC=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusflipcanvascenter",1,1);
        flipB=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusflipbrushtip",1,1);
        flipW=add("742DEA58-ED6B-4402-BC11-20DFC6D08040","cspplusflipwindowcenter",1,1);
        ids[count++]=flipC;
        ids[count++]=flipB;
        ids[count++]=flipW;
    }
    for(int i=0;i<count;++i){if(!ids[i])return;for(int j=0;j<i;++j)if(ids[i]==ids[j])return;}
    // Keep the existing configuration command name so saved shortcuts survive.
    ROOT_ID=root;COLOR_ID=color;TIME_ID=time;COLOR_GROUP_ID=group;APPLY_ID=apply;ABOUT_ID=about;BRUSH_HUD_ID=brushHud;
    FILTER_PLUS_ROOT_ID=filterPlus;FILTER_BLUR_GROUP_ID=filterBlur;CHECK_UPDATE_ID=checkUpdate;
    if(layerL){LAYER_LABEL_ID=layerL;}
    if(flipC&&flipB&&flipW){FLIP_CANVAS_CENTER_ID=flipC;FLIP_BRUSH_TIP_ID=flipB;FLIP_WINDOW_CENTER_ID=flipW;}
    commandsRegistered=true;
    char line[256];sprintf_s(line,"CSP+ named commands registered: root=%u filterplus=%u color=%u time=%u brushhud=%u layerlabel=%u flip=(%u,%u,%u)",root,filterPlus,color,time,brushHud,layerL,flipC,flipB,flipW);CspIdleLog(line);
}
static NativeShared MakePlusMenu(bool includeSeparators=true);
static NativeShared MakeMenu();
static std::wstring ToLowerCopy(const std::wstring& s){
    std::wstring out=s;
    for(wchar_t& c:out)c=static_cast<wchar_t>(std::towlower(c));
    return out;
}
static bool IsSeparatorItem(void* obj){
    if(!obj)return false;
    if(*reinterpret_cast<unsigned*>(Bytes(obj)+0x70)==1u)return true;
    void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
    const unsigned id=*reinterpret_cast<unsigned*>(Bytes(obj)+menuBinding.offItemId);
    return (!sub&&id==0u&&Title(obj).empty());
}
static int PruneDanglingSeparators(void* menu){
    if(!menu)return 0;
    int pruned=0;
    // Remove leading separators
    while(Count(menu)>0&&IsSeparatorItem(Begin(menu)[0].object)){
        NativeShared s=TakeItemAt(menu,0);
        ReleaseShared(s);
        ++pruned;
    }
    // Remove trailing separators
    while(Count(menu)>0&&IsSeparatorItem(Begin(menu)[Count(menu)-1].object)){
        NativeShared s=TakeItemAt(menu,Count(menu)-1);
        ReleaseShared(s);
        ++pruned;
    }
    // Collapse consecutive duplicate separators
    for(int i=1;i<Count(menu);){
        if(IsSeparatorItem(Begin(menu)[i].object)&&IsSeparatorItem(Begin(menu)[i-1].object)){
            NativeShared s=TakeItemAt(menu,i);
            ReleaseShared(s);
            ++pruned;
        } else {
            ++i;
        }
    }
    return pruned;
}
static std::wstring StripSmoothPrefix(const std::wstring& t){
    static constexpr const wchar_t* kPrefixes[]={
        L"流畅",L"流暢",L"Smooth ",L"smooth ",L"SMOOTH ",L"Smooth",L"スムーズ"
    };
    for(const wchar_t* p:kPrefixes){
        const size_t len=wcslen(p);
        if(t.size()>len&&t.compare(0,len,p)==0){
            size_t start=len;
            while(start<t.size()&&iswspace(t[start]))++start;
            return t.substr(start);
        }
    }
    return t;
}
enum class NativeFilterCatKind : int {
    Unknown = -1,
    Blur = 0,
    CorrectLine = 1,
    Distort = 2,
    Sharpen = 3,
    Effect = 4,
    Render = 5,
};
static const wchar_t* DefaultNativeCatTitle(NativeFilterCatKind k) noexcept {
    using CspPlus::UiLanguage::Pick;
    switch(k){
    case NativeFilterCatKind::Blur:        return Pick(L"模糊", L"Blur");
    case NativeFilterCatKind::CorrectLine: return Pick(L"修正线条绘制", L"Correct line");
    case NativeFilterCatKind::Distort:     return Pick(L"变换", L"Distort");
    case NativeFilterCatKind::Sharpen:     return Pick(L"锐化", L"Sharpen");
    case NativeFilterCatKind::Effect:      return Pick(L"效果", L"Effect");
    case NativeFilterCatKind::Render:      return Pick(L"描画", L"Render");
    default:                               return L"";
    }
}
static NativeFilterCatKind MatchCategoryKindByName(const std::wstring& name){
    if(name.empty())return NativeFilterCatKind::Unknown;
    const std::wstring low=ToLowerCopy(name);
    if(name.find(L"模糊")!=std::wstring::npos||name.find(L"ぼかし")!=std::wstring::npos||low.find(L"blur")!=std::wstring::npos)
        return NativeFilterCatKind::Blur;
    if(name.find(L"修正线条")!=std::wstring::npos||name.find(L"修正线稿")!=std::wstring::npos||
       name.find(L"修正線條")!=std::wstring::npos||name.find(L"修正線稿")!=std::wstring::npos||
       name.find(L"线宽")!=std::wstring::npos||name.find(L"線画修正")!=std::wstring::npos||
       low.find(L"correct")!=std::wstring::npos)
        return NativeFilterCatKind::CorrectLine;
    if(name.find(L"变换")!=std::wstring::npos||name.find(L"變換")!=std::wstring::npos||
       name.find(L"变形")!=std::wstring::npos||name.find(L"變形")!=std::wstring::npos||
       name.find(L"変形")!=std::wstring::npos||name.find(L"扭曲")!=std::wstring::npos||
       low.find(L"distort")!=std::wstring::npos||low.find(L"transform")!=std::wstring::npos)
        return NativeFilterCatKind::Distort;
    if(name.find(L"锐化")!=std::wstring::npos||name.find(L"銳化")!=std::wstring::npos||
       name.find(L"シャープ")!=std::wstring::npos||low.find(L"sharp")!=std::wstring::npos)
        return NativeFilterCatKind::Sharpen;
    if(name.find(L"效果")!=std::wstring::npos||name.find(L"効果")!=std::wstring::npos||low.find(L"effect")!=std::wstring::npos)
        return NativeFilterCatKind::Effect;
    if(name.find(L"描画")!=std::wstring::npos||name.find(L"描畫")!=std::wstring::npos||
       name.find(L"渲染")!=std::wstring::npos||low.find(L"render")!=std::wstring::npos)
        return NativeFilterCatKind::Render;
    return NativeFilterCatKind::Unknown;
}
static bool IsSmoothFilterCategoryItem(void* item,std::wstring* explicitCatOut=nullptr){
    if(explicitCatOut)explicitCatOut->clear();
    if(!item)return false;
    void* sub=*reinterpret_cast<void**>(Bytes(item)+menuBinding.offItemSubmenu);
    if(!sub)return false;
    const std::wstring t=Title(item);
    if(t.empty())return false;
    if(t.find(L"流畅调色")!=std::wstring::npos||
       t.find(L"流暢調色")!=std::wstring::npos||
       t.find(L"流畅滤镜")!=std::wstring::npos||
       t.find(L"流暢濾鏡")!=std::wstring::npos||
       t.find(L"スムーズ色調補正")!=std::wstring::npos||
       t.find(L"スムーズぼかし")!=std::wstring::npos){
        return true;
    }
    static constexpr const wchar_t* kFilterPlusPrefixes[]={
        L"滤镜++",L"濾鏡++",L"Filter++",L"filter++",L"フィルター++"
    };
    for(const wchar_t* pref:kFilterPlusPrefixes){
        const size_t plen=wcslen(pref);
        if(t.size()>=plen&&t.compare(0,plen,pref)==0){
            const size_t sep=t.find_first_of(L"/\\:",plen);
            if(sep!=std::wstring::npos&&sep+1<t.size()&&explicitCatOut){
                *explicitCatOut=t.substr(sep+1);
            }
            return true;
        }
    }
    const std::wstring low=ToLowerCopy(t);
    if(low.find(L"smooth blur")!=std::wstring::npos||
       low.find(L"smooth color")!=std::wstring::npos||
       low.find(L"smooth filter")!=std::wstring::npos){
        return true;
    }
    // Support smooth sub-category packages such as "流畅模糊", "流畅变换", "流畅锐化", "流畅效果", "流畅描画", "流畅修正线条绘制".
    const std::wstring stripped=StripSmoothPrefix(t);
    if(stripped!=t&&MatchCategoryKindByName(stripped)!=NativeFilterCatKind::Unknown){
        if(explicitCatOut)*explicitCatOut=stripped;
        return true;
    }
    return false;
}
static int BlurFilterSortRank(const std::wstring& t){
    const std::wstring s=StripSmoothPrefix(t);
    const std::wstring low=ToLowerCopy(s);
    if(s==L"模糊"||s==L"ぼかし"||low==L"blur")return 0;
    if(s.find(L"进一步")!=std::wstring::npos||s.find(L"强")!=std::wstring::npos||s.find(L"強")!=std::wstring::npos||low.find(L"strong")!=std::wstring::npos)return 1;
    if(s.find(L"高斯")!=std::wstring::npos||s.find(L"ガウス")!=std::wstring::npos||low.find(L"gauss")!=std::wstring::npos)return 2;
    if(s.find(L"移动")!=std::wstring::npos||s.find(L"动态")!=std::wstring::npos||s.find(L"动感")!=std::wstring::npos||s.find(L"移動")!=std::wstring::npos||low.find(L"motion")!=std::wstring::npos)return 3;
    if(s.find(L"径向")!=std::wstring::npos||s.find(L"放射")!=std::wstring::npos||low.find(L"radial")!=std::wstring::npos)return 4;
    if(s.find(L"旋转")!=std::wstring::npos||s.find(L"回転")!=std::wstring::npos||low.find(L"rotat")!=std::wstring::npos)return 5;
    if(s.find(L"平滑")!=std::wstring::npos||s.find(L"平均")!=std::wstring::npos||s.find(L"スムージング")!=std::wstring::npos||low.find(L"smooth")!=std::wstring::npos)return 6;
    if(s.find(L"镜头")!=std::wstring::npos||s.find(L"レンズ")!=std::wstring::npos||low.find(L"lens")!=std::wstring::npos)return 7;
    return 8;
}
static NativeFilterCatKind ClassifyFilterKindByTitle(const std::wstring& rawTitle){
    const std::wstring t=StripSmoothPrefix(rawTitle);
    const std::wstring low=ToLowerCopy(t);
    if(t.find(L"模糊")!=std::wstring::npos||t.find(L"平滑")!=std::wstring::npos||t.find(L"平均")!=std::wstring::npos||
       t.find(L"ぼかし")!=std::wstring::npos||t.find(L"スムージング")!=std::wstring::npos||low.find(L"blur")!=std::wstring::npos||low==L"smoothing")
        return NativeFilterCatKind::Blur;
    if(t.find(L"线宽")!=std::wstring::npos||t.find(L"杂点")!=std::wstring::npos||t.find(L"灰尘")!=std::wstring::npos||
       t.find(L"線幅")!=std::wstring::npos||t.find(L"ごみ")!=std::wstring::npos||t.find(L"雜點")!=std::wstring::npos||
       low.find(L"line width")!=std::wstring::npos||low.find(L"dust")!=std::wstring::npos)
        return NativeFilterCatKind::CorrectLine;
    if(t.find(L"失真")!=std::wstring::npos||t.find(L"全景")!=std::wstring::npos||t.find(L"鱼眼")!=std::wstring::npos||
       t.find(L"拉伸")!=std::wstring::npos||t.find(L"挤压")!=std::wstring::npos||t.find(L"极坐标")!=std::wstring::npos||
       t.find(L"曲面")!=std::wstring::npos||t.find(L"球面")!=std::wstring::npos||t.find(L"漩涡")!=std::wstring::npos||
       t.find(L"波形")!=std::wstring::npos||t.find(L"波浪")!=std::wstring::npos||t==L"波"||t.find(L"锯齿")!=std::wstring::npos||
       t.find(L"液化")!=std::wstring::npos||t.find(L"畸变")!=std::wstring::npos||
       low.find(L"fisheye")!=std::wstring::npos||low.find(L"panorama")!=std::wstring::npos||low.find(L"pinch")!=std::wstring::npos||
       low.find(L"polar")!=std::wstring::npos||low.find(L"sphere")!=std::wstring::npos||low.find(L"spiral")!=std::wstring::npos||
       low.find(L"wave")!=std::wstring::npos||low.find(L"zigzag")!=std::wstring::npos||low.find(L"distort")!=std::wstring::npos)
        return NativeFilterCatKind::Distort;
    if(t.find(L"锐化")!=std::wstring::npos||t.find(L"銳化")!=std::wstring::npos||t.find(L"钝化蒙版")!=std::wstring::npos||
       t.find(L"シャープ")!=std::wstring::npos||low.find(L"sharp")!=std::wstring::npos||low.find(L"unsharp")!=std::wstring::npos)
        return NativeFilterCatKind::Sharpen;
    if(t.find(L"柏林")!=std::wstring::npos||t.find(L"パーリン")!=std::wstring::npos||low.find(L"perlin")!=std::wstring::npos)
        return NativeFilterCatKind::Render;
    if(t.find(L"马赛克")!=std::wstring::npos||t.find(L"馬賽克")!=std::wstring::npos||
       t.find(L"插画")!=std::wstring::npos||t.find(L"插畫")!=std::wstring::npos||t.find(L"艺术")!=std::wstring::npos||
       t.find(L"铅笔")!=std::wstring::npos||t.find(L"鉛筆")!=std::wstring::npos||
       t.find(L"杂色")!=std::wstring::npos||t.find(L"雜訊")!=std::wstring::npos||t.find(L"噪点")!=std::wstring::npos||
       t.find(L"色差")!=std::wstring::npos||t.find(L"胶片")!=std::wstring::npos||t.find(L"底片")!=std::wstring::npos||
       t.find(L"法线")!=std::wstring::npos||t.find(L"法線")!=std::wstring::npos||
       t.find(L"浮雕")!=std::wstring::npos||t.find(L"水晶")!=std::wstring::npos||t.find(L"投影")!=std::wstring::npos||
       low.find(L"mosaic")!=std::wstring::npos||low.find(L"artistic")!=std::wstring::npos||low.find(L"pencil")!=std::wstring::npos||
       low.find(L"noise")!=std::wstring::npos||low.find(L"chromatic")!=std::wstring::npos||low.find(L"film")!=std::wstring::npos||
       low.find(L"normal map")!=std::wstring::npos)
        return NativeFilterCatKind::Effect;
    if(t.find(L"噪声")!=std::wstring::npos)
        return NativeFilterCatKind::Render;
    return NativeFilterCatKind::Unknown;
}
static bool FilterTitlesEquivalent(const std::wstring& a,const std::wstring& b){
    if(a==b)return true;
    const std::wstring na=StripSmoothPrefix(a),nb=StripSmoothPrefix(b);
    if(na==nb)return true;
    if(ToLowerCopy(na)==ToLowerCopy(nb))return true;
    static constexpr std::pair<const wchar_t*,const wchar_t*> kSynonyms[]={
        {L"模糊（强）",L"进一步模糊"},
        {L"模糊(强)",L"模糊（强）"},
        {L"模糊(强)",L"进一步模糊"},
        {L"ぼかし(強)",L"ぼかし（強）"},
        {L"ガウシアンブラー",L"ガウスぼかし"},
        {L"动态模糊",L"移动模糊"},
        {L"动感模糊",L"移动模糊"},
        {L"动态模糊",L"动感模糊"},
        {L"平滑",L"平均"},
        {L"修正线宽",L"调整线宽"},
        {L"去除杂点",L"清除杂点"},
        {L"去除杂点",L"清理杂点"},
        {L"去除杂点",L"去除灰尘"},
        {L"失真修正",L"歪曲像差修正"},
        {L"拉伸",L"挤压"},
        {L"波",L"波纹"},
        {L"漩涡",L"旋转扭曲"},
        {L"波形",L"波浪"},
        {L"锯齿",L"水波"},
        {L"锐化（强）",L"进一步锐化"},
        {L"锐化(强)",L"锐化（强）"},
        {L"锐化(强)",L"进一步锐化"},
        {L"シャープ(強)",L"シャープ（強）"},
        {L"取消锐化蒙版",L"钝化蒙版"},
        {L"取消锐化蒙版",L"USM锐化"},
        {L"插画风格",L"插画风"},
        {L"插画风格",L"艺术风格"},
        {L"铅笔画风格",L"铅笔画风"},
        {L"胶片",L"胶片复古风"},
        {L"胶片",L"复古胶片"},
        {L"胶片复古风",L"复古胶片"},
        {L"法线映射",L"法线贴图"},
        {L"色差",L"色差（色偏）"},
        {L"色収差(色ずれ)",L"色収差（色ずれ）"},
        {L"杂色",L"噪点"},
        {L"柏林噪声",L"柏林噪点"},
    };
    for(const auto& p:kSynonyms){
        if((na==p.first&&nb==p.second)||(na==p.second&&nb==p.first))return true;
    }
    return false;
}
static bool IsLensBlurTitle(const std::wstring& rawTitle){
    const std::wstring s=StripSmoothPrefix(rawTitle);
    const std::wstring low=ToLowerCopy(s);
    return s.find(L"镜头模糊")!=std::wstring::npos||
           s.find(L"鏡頭模糊")!=std::wstring::npos||
           s.find(L"レンズぼかし")!=std::wstring::npos||
           low.find(L"lens blur")!=std::wstring::npos;
}
static void CaptureNativeFilterCatalog(void* pluginRoot){
    if(!pluginRoot)return;
    const int n=Count(pluginRoot);
    auto* begin=Begin(pluginRoot);
    if(!begin||n<=0)return;
    std::vector<NativeFilterCategoryInfo> captured;
    for(int i=0;i<n;++i){
        void* obj=begin[i].object;
        if(!obj)continue;
        // Official CSP categories always appear before the separator preceding 3rd-party plugins.
        if(IsSeparatorItem(obj))break;
        if(IsSmoothFilterCategoryItem(obj))continue;
        void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
        if(!sub)continue;
        const std::wstring catTitle=Title(obj);
        if(catTitle.empty())continue;
        NativeFilterCategoryInfo info{};
        info.title=catTitle;
        const int sn=Count(sub);
        auto* sbegin=Begin(sub);
        for(int j=0;j<sn&&sbegin;++j){
            if(sbegin[j].object&&!IsSeparatorItem(sbegin[j].object)){
                const std::wstring it=Title(sbegin[j].object);
                if(!it.empty())info.items.push_back(it);
            }
        }
        captured.push_back(std::move(info));
    }
    if(!captured.empty()){
        g_nativeFilterCatalog=std::move(captured);
    }
}
static void ClearMenuItems(void* menu){
    if(!menu)return;
    while(Count(menu)>0){
        NativeShared item=TakeItemAt(menu,Count(menu)-1);
        ReleaseShared(item);
    }
}
static void ClearCachedSmoothItems(){
    for(auto& e:g_cachedSmoothItems){
        ReleaseShared(e.item);
    }
    g_cachedSmoothItems.clear();
}
static void ClearCachedNativeLayout(){
    for(auto& slot:g_nativeFilterLayout){
        ReleaseShared(slot.mirroredItem);
    }
    g_nativeFilterLayout.clear();
    g_nativeFilterLayoutSig.clear();
}
static void ClearCachedNativeMirrors(){
    for(auto& e:g_cachedNativeTopItems) ReleaseShared(e);
    g_cachedNativeTopItems.clear();
    for(auto& e:g_cachedNativeEffectItems) ReleaseShared(e);
    g_cachedNativeEffectItems.clear();
    ClearCachedNativeLayout();
}
static bool IsNativeNonePlaceholderTitle(const std::wstring& t){
    if(t.empty())return false;
    const std::wstring low=ToLowerCopy(t);
    return t==L"无"||t==L"無"||t==L"なし"||low==L"none";
}
static std::string WideToUtf8Compact(const std::wstring& w){
    if(w.empty())return {};
    const int n=WideCharToMultiByte(CP_UTF8,0,w.data(),static_cast<int>(w.size()),nullptr,0,nullptr,nullptr);
    if(n<=0)return {};
    std::string out(static_cast<size_t>(n),'\0');
    WideCharToMultiByte(CP_UTF8,0,w.data(),static_cast<int>(w.size()),out.data(),n,nullptr,nullptr);
    return out;
}
static bool IsNativeQuickFilterOrGalleryTitle(const std::wstring& t){
    if(t.empty())return false;
    const std::wstring low=ToLowerCopy(t);
    return t.find(L"彩色滤镜")!=std::wstring::npos||
           t.find(L"颜色滤镜")!=std::wstring::npos||
           t.find(L"色彩濾鏡")!=std::wstring::npos||
           t.find(L"顏色濾鏡")!=std::wstring::npos||
           t.find(L"カラーフィルター")!=std::wstring::npos||
           t.find(L"滤镜库")!=std::wstring::npos||
           t.find(L"濾鏡庫")!=std::wstring::npos||
           t.find(L"フィルターギャラリー")!=std::wstring::npos||
           low.find(L"quick filter")!=std::wstring::npos||
           low.find(L"quick effect")!=std::wstring::npos||
           low.find(L"color filter")!=std::wstring::npos||
           low.find(L"filter gallery")!=std::wstring::npos;
}
static bool IsNativeAcceleratedEffectTitle(const std::wstring& t){
    if(t.empty())return false;
    const std::wstring low=ToLowerCopy(t);
    return t.find(L"水晶")!=std::wstring::npos||
           t.find(L"クリスタライズ")!=std::wstring::npos||
           low.find(L"crystallize")!=std::wstring::npos||
           t.find(L"浮雕")!=std::wstring::npos||
           t.find(L"エンボス")!=std::wstring::npos||
           low.find(L"emboss")!=std::wstring::npos||
           low.find(L"inflate")!=std::wstring::npos||
           t.find(L"投影")!=std::wstring::npos||
           t.find(L"ドロップシャドウ")!=std::wstring::npos||
           low.find(L"drop shadow")!=std::wstring::npos||
           t.find(L"发光")!=std::wstring::npos||
           t.find(L"發光")!=std::wstring::npos||
           t.find(L"光彩")!=std::wstring::npos||
           low.find(L"glow")!=std::wstring::npos||
           t.find(L"提取线条")!=std::wstring::npos||
           t.find(L"提取線條")!=std::wstring::npos||
           t.find(L"線画抽出")!=std::wstring::npos||
           low.find(L"extract line")!=std::wstring::npos;
}
static bool HasCachedTitle(const std::vector<NativeShared>& vec,const std::wstring& title){
    for(const auto& item:vec){
        if(item.object&&Title(item.object)==title)return true;
    }
    return false;
}
static void CaptureNativeFilterMirrors(void* menu){
    if(!menu)return;
    const int n=Count(menu);
    auto* begin=Begin(menu);
    if(!begin||n<=0)return;
    for(int i=0;i<n;++i){
        void* obj=begin[i].object;
        if(!obj||IsSeparatorItem(obj))continue;
        void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
        const std::wstring t=Title(obj);
        if(IsNativeQuickFilterOrGalleryTitle(t)){
            if(!HasCachedTitle(g_cachedNativeTopItems,t)){
                g_cachedNativeTopItems.push_back(RetainShared(begin[i]));
            }
        } else if(sub&&MatchCategoryKindByName(t)==NativeFilterCatKind::Effect){
            const int sn=Count(sub);
            auto* sbegin=Begin(sub);
            for(int j=0;j<sn&&sbegin;++j){
                void* child=sbegin[j].object;
                if(!child||IsSeparatorItem(child))continue;
                void* csub=*reinterpret_cast<void**>(Bytes(child)+menuBinding.offItemSubmenu);
                if(csub)continue;
                const std::wstring ct=Title(child);
                if(IsNativeAcceleratedEffectTitle(ct)&&!HasCachedTitle(g_cachedNativeEffectItems,ct)){
                    g_cachedNativeEffectItems.push_back(RetainShared(sbegin[j]));
                }
            }
        }
    }
}
static bool CaptureNativeFilterLayout(void* nativeFilterMenu){
    if(!nativeFilterMenu)return false;
    const int n=Count(nativeFilterMenu);
    auto* begin=Begin(nativeFilterMenu);
    if(!begin||n<=0)return false;

    std::vector<NativeFilterLayoutSlot> nextLayout;
    std::vector<NativeFilterCategoryInfo> mergedCats;
    std::wstring sig;
    bool hasPlaceholder=false;
    for(int i=0;i<n;++i){
        void* obj=begin[i].object;
        if(!obj)continue;
        if(IsSeparatorItem(obj)){
            NativeFilterLayoutSlot s{};
            s.kind=NativeFilterSlotKind::Separator;
            nextLayout.push_back(std::move(s));
            sig+=L"|SEP";
            continue;
        }
        if(IsSmoothFilterCategoryItem(obj))continue;
        void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
        const std::wstring t=Title(obj);
        if(t.empty())continue;

        if(IsNativeQuickFilterOrGalleryTitle(t)){
            NativeFilterLayoutSlot s{};
            s.kind=NativeFilterSlotKind::NativeTop;
            s.title=t;
            s.mirroredItem=RetainShared(begin[i]);
            nextLayout.push_back(std::move(s));
            sig+=L"|TOP:";
            sig+=t;
            if(!HasCachedTitle(g_cachedNativeTopItems,t)){
                g_cachedNativeTopItems.push_back(RetainShared(begin[i]));
            }
        } else if(!sub&&IsNativeAcceleratedEffectTitle(t)){
            NativeFilterLayoutSlot s{};
            s.kind=NativeFilterSlotKind::NativeTopEffect;
            s.title=t;
            s.mirroredItem=RetainShared(begin[i]);
            nextLayout.push_back(std::move(s));
            sig+=L"|TEFF:";
            sig+=t;
        } else if(!sub&&IsNativeNonePlaceholderTitle(t)){
            NativeFilterLayoutSlot s{};
            s.kind=NativeFilterSlotKind::PluginPlaceholder;
            s.title=t;
            nextLayout.push_back(std::move(s));
            hasPlaceholder=true;
            sig+=L"|PH";
        } else if(sub){
            const NativeFilterCatKind ck=MatchCategoryKindByName(t);
            NativeFilterLayoutSlot s{};
            s.kind=NativeFilterSlotKind::Category;
            s.catKind=static_cast<int>(ck);
            s.title=t;
            nextLayout.push_back(std::move(s));
            sig+=L"|CAT:";
            sig+=t;

            NativeFilterCategoryInfo ci{};
            ci.title=t;
            const int sn=Count(sub);
            auto* sbegin=Begin(sub);
            for(int j=0;j<sn&&sbegin;++j){
                void* child=sbegin[j].object;
                if(!child||IsSeparatorItem(child))continue;
                void* csub=*reinterpret_cast<void**>(Bytes(child)+menuBinding.offItemSubmenu);
                const std::wstring ct=Title(child);
                if(ct.empty())continue;
                ci.items.push_back(ct);
                sig+=L",";
                sig+=ct;
                if(!csub&&ck==NativeFilterCatKind::Effect&&IsNativeAcceleratedEffectTitle(ct)&&!HasCachedTitle(g_cachedNativeEffectItems,ct)){
                    g_cachedNativeEffectItems.push_back(RetainShared(sbegin[j]));
                }
            }
            if(!ci.items.empty()){
                mergedCats.push_back(std::move(ci));
            }
        }
    }

    // Merge post-merge native category child lists (which include built-in items like 镜头模糊 / 水晶 / 浮雕)
    // into g_nativeFilterCatalog so child ordering matches the final native 滤镜 menu 1:1.
    if(!mergedCats.empty()){
        if(!hasPlaceholder&&mergedCats.size()>=g_nativeFilterCatalog.size()){
            g_nativeFilterCatalog=std::move(mergedCats);
        } else {
            for(const auto& mc:mergedCats){
                const NativeFilterCatKind mk=MatchCategoryKindByName(mc.title);
                bool updated=false;
                for(auto& existing:g_nativeFilterCatalog){
                    if(existing.title==mc.title||(mk!=NativeFilterCatKind::Unknown&&MatchCategoryKindByName(existing.title)==mk)){
                        if(mc.items.size()>=existing.items.size()){
                            existing.items=mc.items;
                        } else {
                            for(const auto& it:mc.items){
                                bool dup=false;
                                for(const auto& exIt:existing.items){
                                    if(FilterTitlesEquivalent(exIt,it)){dup=true;break;}
                                }
                                if(!dup)existing.items.push_back(it);
                            }
                        }
                        updated=true;
                        break;
                    }
                }
                if(!updated&&g_nativeFilterCatalog.empty()){
                    g_nativeFilterCatalog.push_back(mc);
                }
            }
        }
    }

    const bool changed=(sig!=g_nativeFilterLayoutSig);
    ClearCachedNativeLayout();
    g_nativeFilterLayout=std::move(nextLayout);
    g_nativeFilterLayoutSig=std::move(sig);
    return changed;
}
static void PublishLoadedFilterCategories(const std::vector<SmoothFilterCategoryStatus>& cats){
    AcquireSRWLockExclusive(&g_loadedFilterCategoriesLock);
    g_loadedFilterCategories=cats;
    ReleaseSRWLockExclusive(&g_loadedFilterCategoriesLock);
}
std::vector<SmoothFilterCategoryStatus> GetLoadedSmoothFilterCategories(){
    AcquireSRWLockShared(&g_loadedFilterCategoriesLock);
    auto copy=g_loadedFilterCategories;
    ReleaseSRWLockShared(&g_loadedFilterCategoriesLock);
    return copy;
}
static bool PopulateFilterPlusMenu(void* dstMenu,bool publishSnapshot=false,bool includeNativeMirrors=true){
    bool hasLayoutNativeTop=false;
    for(const auto& sl:g_nativeFilterLayout){
        if((sl.kind==NativeFilterSlotKind::NativeTop||sl.kind==NativeFilterSlotKind::NativeTopEffect)&&sl.mirroredItem.object){
            hasLayoutNativeTop=true;
            break;
        }
    }
    const bool hasNativeTop=includeNativeMirrors&&(!g_cachedNativeTopItems.empty()||hasLayoutNativeTop);
    const bool hasNativeEff=includeNativeMirrors&&!g_cachedNativeEffectItems.empty();
    if(!dstMenu||(g_cachedSmoothItems.empty()&&!hasNativeTop&&!hasNativeEff))return false;
    ClearMenuItems(dstMenu);

    struct RankedEntry {
        NativeShared item;
        std::wstring title;
        int itemOrder;
    };
    struct Bucket {
        std::wstring catTitle;
        int catOrder;
        NativeFilterCatKind kind;
        std::vector<RankedEntry> entries;
    };
    std::vector<Bucket> buckets;
    std::vector<NativeShared> topLevelExtras;

    auto findOrCreateBucket=[&](const std::wstring& title,int order,NativeFilterCatKind kind)->Bucket&{
        for(auto& b:buckets){
            if(b.catTitle==title)return b;
        }
        buckets.push_back({title,order,kind,{}});
        return buckets.back();
    };

    auto findNativeCatByKind=[&](NativeFilterCatKind k)->int{
        for(size_t ci=0;ci<g_nativeFilterCatalog.size();++ci){
            if(MatchCategoryKindByName(g_nativeFilterCatalog[ci].title)==k)return static_cast<int>(ci);
        }
        return -1;
    };

    for(const auto& cached:g_cachedSmoothItems){
        void* obj=cached.item.object;
        if(!obj)continue;
        const std::wstring itemTitle=Title(obj);
        if(itemTitle.empty())continue;

        int matchedCatIdx=-1;
        int matchedItemOrder=1000;
        std::wstring resolvedCatTitle;
        NativeFilterCatKind resolvedKind=NativeFilterCatKind::Unknown;

        // 1) Explicit category hint (e.g. "滤镜++/变换" or "流畅变换")
        if(!cached.catHint.empty()){
            const NativeFilterCatKind hintKind=MatchCategoryKindByName(cached.catHint);
            for(size_t ci=0;ci<g_nativeFilterCatalog.size();++ci){
                if(g_nativeFilterCatalog[ci].title==cached.catHint||
                   (hintKind!=NativeFilterCatKind::Unknown&&MatchCategoryKindByName(g_nativeFilterCatalog[ci].title)==hintKind)){
                    matchedCatIdx=static_cast<int>(ci);
                    resolvedCatTitle=g_nativeFilterCatalog[ci].title;
                    resolvedKind=MatchCategoryKindByName(resolvedCatTitle);
                    break;
                }
            }
            if(matchedCatIdx<0){
                resolvedCatTitle=(hintKind!=NativeFilterCatKind::Unknown)?DefaultNativeCatTitle(hintKind):cached.catHint;
                resolvedKind=hintKind;
            }
        }

        // 2) Exact/normalized title match against live native 滤镜 submenus
        if(matchedCatIdx<0){
            for(size_t ci=0;ci<g_nativeFilterCatalog.size()&&matchedCatIdx<0;++ci){
                const auto& nc=g_nativeFilterCatalog[ci];
                for(size_t ji=0;ji<nc.items.size();++ji){
                    if(FilterTitlesEquivalent(itemTitle,nc.items[ji])){
                        matchedCatIdx=static_cast<int>(ci);
                        matchedItemOrder=static_cast<int>(ji);
                        resolvedCatTitle=nc.title;
                        resolvedKind=MatchCategoryKindByName(nc.title);
                        break;
                    }
                }
            }
        } else {
            // Find native item order inside the hinted native category if present
            const auto& nc=g_nativeFilterCatalog[matchedCatIdx];
            for(size_t ji=0;ji<nc.items.size();++ji){
                if(FilterTitlesEquivalent(itemTitle,nc.items[ji])){
                    matchedItemOrder=static_cast<int>(ji);
                    break;
                }
            }
        }

        // 3) Built-in keyword classification (handles built-in filters like 镜头模糊 and non-plugin native filters)
        if(resolvedCatTitle.empty()){
            const NativeFilterCatKind k=ClassifyFilterKindByTitle(itemTitle);
            if(k!=NativeFilterCatKind::Unknown){
                resolvedKind=k;
                const int nativeIdx=findNativeCatByKind(k);
                if(nativeIdx>=0){
                    matchedCatIdx=nativeIdx;
                    resolvedCatTitle=g_nativeFilterCatalog[nativeIdx].title;
                } else {
                    resolvedCatTitle=DefaultNativeCatTitle(k);
                }
            }
        }

        if(resolvedCatTitle.empty()){
            topLevelExtras.push_back(RetainShared(cached.item));
            continue;
        }

        if(resolvedKind==NativeFilterCatKind::Blur&&matchedItemOrder>=1000){
            // Place built-in Lens Blur right after native plugin blurs (Gaussian/Motion/Radial/Rotation).
            matchedItemOrder=100+BlurFilterSortRank(itemTitle);
        }
        const int catOrder=(matchedCatIdx>=0)
            ? matchedCatIdx
            : (resolvedKind!=NativeFilterCatKind::Unknown ? 100+static_cast<int>(resolvedKind) : 500);
        auto& b=findOrCreateBucket(resolvedCatTitle,catOrder,resolvedKind);
        b.entries.push_back({RetainShared(cached.item),itemTitle,matchedItemOrder});
    }

    if(hasNativeEff){
        const int effNativeIdx=findNativeCatByKind(NativeFilterCatKind::Effect);
        const std::wstring effTitle=(effNativeIdx>=0)?g_nativeFilterCatalog[effNativeIdx].title:DefaultNativeCatTitle(NativeFilterCatKind::Effect);
        const int effCatOrder=(effNativeIdx>=0)?effNativeIdx:(100+static_cast<int>(NativeFilterCatKind::Effect));
        auto& eb=findOrCreateBucket(effTitle,effCatOrder,NativeFilterCatKind::Effect);
        for(size_t ni=0;ni<g_cachedNativeEffectItems.size();++ni){
            void* nobj=g_cachedNativeEffectItems[ni].object;
            if(!nobj)continue;
            const std::wstring nt=Title(nobj);
            bool dup=false;
            for(const auto& existing:eb.entries){
                if(FilterTitlesEquivalent(existing.title,nt)){dup=true;break;}
            }
            if(!dup){
                int order=1100+static_cast<int>(ni);
                if(effNativeIdx>=0){
                    const auto& nc=g_nativeFilterCatalog[effNativeIdx];
                    for(size_t ji=0;ji<nc.items.size();++ji){
                        if(FilterTitlesEquivalent(nt,nc.items[ji])){order=static_cast<int>(ji);break;}
                    }
                }
                eb.entries.push_back({RetainShared(g_cachedNativeEffectItems[ni]),nt,order});
            }
        }
    }

    if(buckets.empty()&&topLevelExtras.empty()&&!hasNativeTop)return false;

    std::stable_sort(buckets.begin(),buckets.end(),
        [](const Bucket& a,const Bucket& b){return a.catOrder<b.catOrder;});

    std::vector<SmoothFilterCategoryStatus> snapshot;
    for(auto& b:buckets){
        if(b.kind==NativeFilterCatKind::Blur){
            std::stable_sort(b.entries.begin(),b.entries.end(),[](const RankedEntry& x,const RankedEntry& y){
                if(x.itemOrder!=y.itemOrder)return x.itemOrder<y.itemOrder;
                return BlurFilterSortRank(x.title)<BlurFilterSortRank(y.title);
            });
        } else {
            std::stable_sort(b.entries.begin(),b.entries.end(),
                [](const RankedEntry& x,const RankedEntry& y){return x.itemOrder<y.itemOrder;});
        }
    }

    bool emittedAny=false;
    bool pendingSep=false;
    auto flushPendingSep=[&](){
        if(pendingSep&&emittedAny&&separatorReady){
            Append(dstMenu,MakeSeparator());
        }
        pendingSep=false;
    };

    std::vector<bool> bucketEmitted(buckets.size(),false);
    auto emitBucket=[&](size_t bi){
        if(bi>=buckets.size()||bucketEmitted[bi])return;
        bucketEmitted[bi]=true;
        auto& b=buckets[bi];
        auto subMenu=MakeMenu();
        if(!subMenu.object){
            for(auto& e:b.entries)ReleaseShared(e.item);
            return;
        }
        SmoothFilterCategoryStatus catStatus{};
        catStatus.categoryName=b.catTitle;
        for(auto& e:b.entries){
            catStatus.itemNames.push_back(e.title);
            Append(subMenu.object,e.item);
        }
        const unsigned groupId=(b.kind==NativeFilterCatKind::Blur)?FILTER_BLUR_GROUP_ID:0u;
        auto subItem=MakeItem(groupId,b.catTitle.c_str(),0);
        if(subItem.object){
            flushPendingSep();
            MFn<void(*)(void*,NativeShared*)>(menuBinding.rvaMenuItemSetSubmenu,0x1a76920)(subItem.object,&subMenu);
            Append(dstMenu,subItem);
            emittedAny=true;
            snapshot.push_back(std::move(catStatus));
        } else {
            ReleaseShared(subMenu);
        }
    };

    if(!g_nativeFilterLayout.empty()){
        bool layoutHasPlaceholder=false;
        size_t layoutCatSlotCount=0;
        for(const auto& sl:g_nativeFilterLayout){
            if(sl.kind==NativeFilterSlotKind::PluginPlaceholder)layoutHasPlaceholder=true;
            else if(sl.kind==NativeFilterSlotKind::Category)++layoutCatSlotCount;
        }
        const bool emitBucketsAtZone=layoutHasPlaceholder||(layoutCatSlotCount==0);
        bool zoneEmitted=false;
        for(const auto& sl:g_nativeFilterLayout){
            if(sl.kind==NativeFilterSlotKind::Separator){
                if(emittedAny)pendingSep=true;
            } else if(sl.kind==NativeFilterSlotKind::NativeTop||sl.kind==NativeFilterSlotKind::NativeTopEffect){
                if(!includeNativeMirrors||!sl.mirroredItem.object)continue;
                flushPendingSep();
                Append(dstMenu,RetainShared(sl.mirroredItem));
                emittedAny=true;
                if(sl.kind==NativeFilterSlotKind::NativeTop&&!sl.title.empty()){
                    SmoothFilterCategoryStatus st{};
                    st.categoryName=sl.title;
                    snapshot.push_back(std::move(st));
                }
            } else if(sl.kind==NativeFilterSlotKind::PluginPlaceholder){
                if(!zoneEmitted){
                    zoneEmitted=true;
                    for(size_t bi=0;bi<buckets.size();++bi)emitBucket(bi);
                }
            } else if(sl.kind==NativeFilterSlotKind::Category){
                if(emitBucketsAtZone){
                    if(!zoneEmitted){
                        zoneEmitted=true;
                        for(size_t bi=0;bi<buckets.size();++bi)emitBucket(bi);
                    }
                } else {
                    const NativeFilterCatKind wantKind=static_cast<NativeFilterCatKind>(sl.catKind);
                    for(size_t bi=0;bi<buckets.size();++bi){
                        if(bucketEmitted[bi])continue;
                        if(buckets[bi].catTitle==sl.title||
                           (wantKind!=NativeFilterCatKind::Unknown&&buckets[bi].kind==wantKind)){
                            emitBucket(bi);
                            break;
                        }
                    }
                }
            }
        }
        for(size_t bi=0;bi<buckets.size();++bi)emitBucket(bi);
        for(auto& extra:topLevelExtras){
            flushPendingSep();
            Append(dstMenu,extra);
            emittedAny=true;
        }
    } else {
        for(size_t bi=0;bi<buckets.size();++bi)emitBucket(bi);
        for(auto& extra:topLevelExtras){
            Append(dstMenu,extra);
            emittedAny=true;
        }
        if(hasNativeTop){
            if(emittedAny&&separatorReady){
                Append(dstMenu,MakeSeparator());
            }
            for(const auto& ntItem:g_cachedNativeTopItems){
                if(!ntItem.object)continue;
                const std::wstring t=Title(ntItem.object);
                Append(dstMenu,RetainShared(ntItem));
                emittedAny=true;
                if(!t.empty()){
                    SmoothFilterCategoryStatus st{};
                    st.categoryName=t;
                    snapshot.push_back(std::move(st));
                }
            }
        }
    }
    if(publishSnapshot){
        PublishLoadedFilterCategories(snapshot);
    }
    return Count(dstMenu)>0;
}
static std::string SummarizeMenuItemsUtf8(void* menu){
    if(!menu)return "[]";
    const int n=Count(menu);
    auto* begin=Begin(menu);
    if(!begin||n<=0)return "[]";
    std::string out="[";
    for(int i=0;i<n;++i){
        if(i>0)out+=", ";
        void* obj=begin[i].object;
        if(!obj){out+="null";continue;}
        if(IsSeparatorItem(obj)){out+="---";continue;}
        out+=WideToUtf8Compact(Title(obj));
        void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
        if(sub){
            const int sc=Count(sub);
            char cnt[32];
            sprintf_s(cnt,"(%d",sc);
            out+=cnt;
            if(sc>0&&Begin(sub)&&Begin(sub)[0].object&&!IsSeparatorItem(Begin(sub)[0].object)){
                out+=":";
                out+=WideToUtf8Compact(Title(Begin(sub)[0].object));
            }
            out+=")";
        }
    }
    out+="]";
    return out;
}
static int FindMainMenuFilterIndex(void* root){
    if(!root)return -1;
    const int count=Count(root);
    auto* begin=Begin(root);
    if(!begin||count<=0)return -1;
    if(filterPluginBinding.filterItemId!=0){
        for(int i=0;i<count;++i){
            void* obj=begin[i].object;
            if(!obj)continue;
            void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
            if(!sub)continue;
            if(*reinterpret_cast<unsigned*>(Bytes(obj)+menuBinding.offItemId)==filterPluginBinding.filterItemId){
                return i;
            }
        }
        return -1;
    }
    for(int i=0;i<count;++i){
        void* obj=begin[i].object;
        if(!obj)continue;
        void* sub=*reinterpret_cast<void**>(Bytes(obj)+menuBinding.offItemSubmenu);
        if(!sub)continue;
        const std::wstring t=Title(obj);
        if(t==L"滤镜"||t==L"濾鏡"||t==L"フィルター"||ToLowerCopy(t)==L"filter")return i;
    }
    return -1;
}
static bool IsInstalledSmoothObject(void* obj) noexcept {
    if(!obj)return false;
    for(void* p:g_installedSmoothObjects){
        if(p==obj)return true;
    }
    return false;
}
static void RecordInstalledSmoothObject(void* obj){
    if(!obj||IsInstalledSmoothObject(obj))return;
    g_installedSmoothObjects.push_back(obj);
}
static int ApplySmoothReplacementsInPlace(void* targetMenu,bool checkAlreadyInstalled,std::vector<bool>* usedOut=nullptr,std::vector<SmoothFilterCategoryStatus>* snapshotOut=nullptr){
    if(!targetMenu||g_cachedSmoothItems.empty())return 0;
    const int n=Count(targetMenu);
    auto* begin=Begin(targetMenu);
    if(!begin||n<=0)return 0;

    std::vector<bool> localUsed;
    auto& used=usedOut?*usedOut:localUsed;
    if(used.size()<g_cachedSmoothItems.size())used.resize(g_cachedSmoothItems.size(),false);

    auto appendSnapshot=[&](const std::wstring& catTitle,const std::wstring& itemTitle){
        if(!snapshotOut||catTitle.empty()||itemTitle.empty())return;
        for(auto& st:*snapshotOut){
            if(st.categoryName==catTitle){
                for(const auto& existing:st.itemNames){
                    if(existing==itemTitle)return;
                }
                st.itemNames.push_back(itemTitle);
                return;
            }
        }
        SmoothFilterCategoryStatus st{};
        st.categoryName=catTitle;
        st.itemNames.push_back(itemTitle);
        snapshotOut->push_back(std::move(st));
    };

    int replaced=0;
    for(int i=0;i<n;++i){
        void* catObj=begin[i].object;
        if(!catObj||IsSeparatorItem(catObj)||IsSmoothFilterCategoryItem(catObj))continue;
        void* sub=*reinterpret_cast<void**>(Bytes(catObj)+menuBinding.offItemSubmenu);
        if(!sub)continue;
        const std::wstring catTitle=Title(catObj);
        if(catTitle.empty()||IsNativeQuickFilterOrGalleryTitle(catTitle))continue;
        const NativeFilterCatKind catKind=MatchCategoryKindByName(catTitle);
        const int sn=Count(sub);
        auto* sbegin=Begin(sub);
        if(!sbegin||sn<=0)continue;

        for(int j=0;j<sn;++j){
            void* child=sbegin[j].object;
            if(!child||IsSeparatorItem(child))continue;
            void* csub=*reinterpret_cast<void**>(Bytes(child)+menuBinding.offItemSubmenu);
            if(csub)continue;
            const std::wstring childTitle=Title(child);
            if(childTitle.empty())continue;

            // Note: all Triglav filter plugin PWMenuItems share the same host command ID at +0x48,
            // so NEVER compare +0x48 to detect already-replaced items; track exact installed object pointers instead!
            if(checkAlreadyInstalled&&IsInstalledSmoothObject(child)){
                for(size_t si=0;si<g_cachedSmoothItems.size();++si){
                    if(used[si]||!g_cachedSmoothItems[si].item.object)continue;
                    if(FilterTitlesEquivalent(childTitle,Title(g_cachedSmoothItems[si].item.object))){
                        used[si]=true;
                        break;
                    }
                }
                appendSnapshot(catTitle,childTitle);
                continue;
            }

            int matchedIdx=-1;
            for(size_t si=0;si<g_cachedSmoothItems.size();++si){
                if(used[si])continue;
                void* sobj=g_cachedSmoothItems[si].item.object;
                if(!sobj)continue;
                const std::wstring stitle=Title(sobj);
                if(stitle.empty()||!FilterTitlesEquivalent(childTitle,stitle))continue;
                const NativeFilterCatKind hintKind=MatchCategoryKindByName(g_cachedSmoothItems[si].catHint);
                const NativeFilterCatKind itemKind=(hintKind!=NativeFilterCatKind::Unknown)?hintKind:ClassifyFilterKindByTitle(stitle);
                if(catKind!=NativeFilterCatKind::Unknown&&itemKind!=NativeFilterCatKind::Unknown&&catKind!=itemKind)continue;
                matchedIdx=static_cast<int>(si);
                break;
            }
            if(matchedIdx>=0){
                const size_t idx=static_cast<size_t>(matchedIdx);
                used[idx]=true;
                void* sobj=g_cachedSmoothItems[idx].item.object;
                const std::wstring smoothTitle=Title(sobj);
                if(child!=sobj){
                    NativeShared prev=sbegin[j];
                    sbegin[j]=RetainShared(g_cachedSmoothItems[idx].item);
                    ReleaseShared(prev);
                    ++replaced;
                }
                RecordInstalledSmoothObject(sobj);
                appendSnapshot(catTitle,smoothTitle.empty()?childTitle:smoothTitle);
            }
        }
    }
    return replaced;
}
static void MountFilterPlusTopLevel(void* root){
    if(!root||!filterPluginHookReady)return;
    const int count=Count(root);
    if(count<1||count>80)return;
    if(OwnItem(root,FILTER_PLUS_ROOT_ID))return;

    const int filterIdx=FindMainMenuFilterIndex(root);
    if(filterIdx<0)return;

    // Retain native 滤镜 submenu for both modes:
    // - Single-menu (distribution): used to replace built-in 镜头模糊 in-place after merge.
    // - Dual-menu (local dev): used to mirror exact native item order & separators into 滤镜++.
    if(void* nativeFilterObj=Begin(root)[filterIdx].object){
        auto* nativeSubShared=reinterpret_cast<NativeShared*>(Bytes(nativeFilterObj)+menuBinding.offItemSubmenu);
        if(nativeSubShared&&nativeSubShared->object){
            ReleaseShared(g_nativeFilterSubmenu);
            g_nativeFilterSubmenu=RetainShared(*nativeSubShared);
            CaptureNativeFilterLayout(g_nativeFilterSubmenu.object);
        }
    }

    if(!g_dualFilterMenuMode.load(std::memory_order_acquire)){
        CspIdleLog("Filter menu: single-menu distribution mode (no 滤镜++ top-level menu; smooth filters replace matching entries in-place inside native 滤镜).");
        return;
    }

    auto fpSub=MakeMenu();
    if(!fpSub.object)return;
    ReleaseShared(g_mainFilterPlusSubmenu);
    g_mainFilterPlusSubmenu=RetainShared(fpSub);

    if(!g_cachedSmoothItems.empty()||!g_cachedNativeTopItems.empty()||!g_cachedNativeEffectItems.empty()||!g_nativeFilterLayout.empty()){
        PopulateFilterPlusMenu(fpSub.object,true,true);
    }

    auto fpRoot=MakeItem(FILTER_PLUS_ROOT_ID,CspPlus::UiLanguage::Pick(L"滤镜++",L"Filter++"),0);
    if(!fpRoot.object){
        ReleaseShared(g_mainFilterPlusSubmenu);
        ReleaseShared(fpSub);
        return;
    }
    MFn<void(*)(void*,NativeShared*)>(menuBinding.rvaMenuItemSetSubmenu,0x1a76920)(fpRoot.object,&fpSub);
    InsertAt(root,filterIdx+1,fpRoot);

    char line[512];
    sprintf_s(line,"滤镜++ inserted right of 滤镜 (filterIdx=%d -> filterPlusIdx=%d, chunkTotal=%d, nativeTop=%zu, nativeEff=%zu, layoutSlots=%zu).",
        filterIdx,filterIdx+1,Count(root),g_cachedNativeTopItems.size(),g_cachedNativeEffectItems.size(),g_nativeFilterLayout.size());
    CspIdleLog(line);
}
static NativeShared* HookBuildFilterPluginMenu(void* mgr,NativeShared* outMenu,int flag){
    auto* res=buildFilterPluginMenu(mgr,outMenu,flag);
    if(!nativeCallbacksActive.load()||!outMenu||!outMenu->object)return res;
    RegisterCommands();
    void* pluginRoot=outMenu->object;
    if(Count(pluginRoot)<=0)return res;

    // 1. Capture exact native 滤镜 category order & live menu layout before stripping smooth categories.
    const size_t prevMirrors=g_cachedNativeTopItems.size()+g_cachedNativeEffectItems.size();
    CaptureNativeFilterCatalog(pluginRoot);
    CaptureNativeFilterMirrors(pluginRoot);
    bool layoutChanged=false;
    if(g_nativeFilterSubmenu.object){
        layoutChanged=CaptureNativeFilterLayout(g_nativeFilterSubmenu.object);
    }
    const bool mirrorsGrew=(g_cachedNativeTopItems.size()+g_cachedNativeEffectItems.size())>prevMirrors;

    // 2. Extract ALL smooth filter categories (流畅调色 / 滤镜++ / 流畅模糊 / 流畅变换 / ...) from pluginRoot.
    std::vector<CachedSmoothFilterItem> extracted;
    int extractedCats=0;
    for(int i=0;i<Count(pluginRoot);){
        void* itemObj=Begin(pluginRoot)[i].object;
        std::wstring explicitCat;
        if(!IsSmoothFilterCategoryItem(itemObj,&explicitCat)){
            ++i;
            continue;
        }
        NativeShared taken=TakeItemAt(pluginRoot,i);
        ++extractedCats;
        if(taken.object){
            auto* subShared=reinterpret_cast<NativeShared*>(Bytes(taken.object)+menuBinding.offItemSubmenu);
            if(subShared&&subShared->object){
                const int sn=Count(subShared->object);
                auto* sbegin=Begin(subShared->object);
                for(int j=0;j<sn&&sbegin;++j){
                    void* childObj=sbegin[j].object;
                    if(!childObj||IsSeparatorItem(childObj))continue;
                    auto* grandSub=reinterpret_cast<NativeShared*>(Bytes(childObj)+menuBinding.offItemSubmenu);
                    if(grandSub&&grandSub->object){
                        const std::wstring innerCat=Title(childObj);
                        const int gn=Count(grandSub->object);
                        auto* gbegin=Begin(grandSub->object);
                        for(int k=0;k<gn&&gbegin;++k){
                            if(gbegin[k].object&&!IsSeparatorItem(gbegin[k].object)){
                                extracted.push_back({RetainShared(gbegin[k]),innerCat.empty()?explicitCat:innerCat});
                            }
                        }
                    } else {
                        extracted.push_back({RetainShared(sbegin[j]),explicitCat});
                    }
                }
            }
            ReleaseShared(taken);
        }
    }

    // 3. Remove any separator left dangling at the top/bottom/duplicated in native 滤镜 menu!
    const int prunedSeps=extractedCats>0?PruneDanglingSeparators(pluginRoot):0;

    // 4. Distribution single-menu mode: seamlessly replace matching native items IN-PLACE!
    if(!g_dualFilterMenuMode.load(std::memory_order_acquire)){
        if(!extracted.empty()){
            ClearCachedSmoothItems();
            g_cachedSmoothItems=std::move(extracted);
        }
        if(!g_cachedSmoothItems.empty()){
            std::vector<bool> used(g_cachedSmoothItems.size(),false);
            std::vector<SmoothFilterCategoryStatus> snapshot;
            const int repPlugin=ApplySmoothReplacementsInPlace(pluginRoot,false,&used,&snapshot);
            const int repNative=g_nativeFilterSubmenu.object
                ? ApplySmoothReplacementsInPlace(g_nativeFilterSubmenu.object,true,&used,&snapshot)
                : 0;
            // Preserve any standalone extra smooth filter (e.g. 替换颜色) that has no native counterpart
            // (skipping 镜头模糊 which merges as a built-in item into g_nativeFilterSubmenu -> 模糊).
            int appendedExtras=0;
            for(size_t si=0;si<g_cachedSmoothItems.size();++si){
                if(used[si]||!g_cachedSmoothItems[si].item.object)continue;
                const std::wstring stitle=Title(g_cachedSmoothItems[si].item.object);
                if(stitle.empty()||IsLensBlurTitle(stitle))continue;
                const NativeFilterCatKind hintKind=MatchCategoryKindByName(g_cachedSmoothItems[si].catHint);
                const NativeFilterCatKind k=(hintKind!=NativeFilterCatKind::Unknown)?hintKind:ClassifyFilterKindByTitle(stitle);
                bool inserted=false;
                if(k!=NativeFilterCatKind::Unknown){
                    for(int i=0;i<Count(pluginRoot);++i){
                        void* catObj=Begin(pluginRoot)[i].object;
                        if(!catObj||IsSeparatorItem(catObj))continue;
                        void* sub=*reinterpret_cast<void**>(Bytes(catObj)+menuBinding.offItemSubmenu);
                        if(sub&&MatchCategoryKindByName(Title(catObj))==k){
                            Append(sub,RetainShared(g_cachedSmoothItems[si].item));
                            inserted=true;
                            ++appendedExtras;
                            break;
                        }
                    }
                }
                if(!inserted){
                    if(appendedExtras==0&&Count(pluginRoot)>0&&!IsSeparatorItem(Begin(pluginRoot)[Count(pluginRoot)-1].object)&&separatorReady){
                        Append(pluginRoot,MakeSeparator());
                    }
                    Append(pluginRoot,RetainShared(g_cachedSmoothItems[si].item));
                    ++appendedExtras;
                }
            }
            if(!snapshot.empty()){
                PublishLoadedFilterCategories(snapshot);
            }
            char line[512];
            sprintf_s(line,"Filter single-menu in-place (flag=%d, extracted=%zu, replacedPlugin=%d, replacedNative=%d, extras=%d, activeCats=%zu, prunedSeps=%d, remainingInFilter=%d, udmZhHits=%ld).",
                flag,g_cachedSmoothItems.size(),repPlugin,repNative,appendedExtras,snapshot.size(),prunedSeps,Count(pluginRoot),g_udmZhRedirectHits.load(std::memory_order_relaxed));
            CspIdleLog(line);
            if(g_nativeFilterSubmenu.object){
                std::string detail="Filter single-menu native="+SummarizeMenuItemsUtf8(g_nativeFilterSubmenu.object);
                CspIdleLog(detail.c_str());
            }
        }
        return res;
    }

    if(!extracted.empty()||mirrorsGrew||layoutChanged){
        if(!extracted.empty()){
            ClearCachedSmoothItems();
            g_cachedSmoothItems=std::move(extracted);
        }
        int populatedGroups=0;
        if(g_mainFilterPlusSubmenu.object){
            PopulateFilterPlusMenu(g_mainFilterPlusSubmenu.object,true);
            populatedGroups=Count(g_mainFilterPlusSubmenu.object);
        } else {
            // Still compute & publish loaded parent categories snapshot for Settings UI.
            auto tmp=MakeMenu();
            if(tmp.object){
                PopulateFilterPlusMenu(tmp.object,true);
                populatedGroups=Count(tmp.object);
                ReleaseShared(tmp);
            }
        }
        char line[512];
        sprintf_s(line,"滤镜++ populated (flag=%d, extracted=%zu, nativeCats=%zu, nativeTop=%zu, nativeEff=%zu, layoutSlots=%zu, filterPlusGroups=%d, prunedSeps=%d, remainingInFilter=%d).",
            flag,g_cachedSmoothItems.size(),g_nativeFilterCatalog.size(),g_cachedNativeTopItems.size(),g_cachedNativeEffectItems.size(),g_nativeFilterLayout.size(),populatedGroups,prunedSeps,Count(pluginRoot));
        CspIdleLog(line);
        if(g_mainFilterPlusSubmenu.object){
            const std::string fpSummary=SummarizeMenuItemsUtf8(g_mainFilterPlusSubmenu.object);
            const std::string natSummary=g_nativeFilterSubmenu.object?SummarizeMenuItemsUtf8(g_nativeFilterSubmenu.object):"[]";
            std::string detail="Filter++ order: native="+natSummary+" -> filter++="+fpSummary;
            const long zhHits=g_udmZhRedirectHits.load(std::memory_order_relaxed);
            if(zhHits>0){detail+=" (udmZhHits="+std::to_string(zhHits)+")";}
            CspIdleLog(detail.c_str());
        }
    }
    return res;
}
static void AppendShortcutRootNamed(void* catalog,unsigned id,const wchar_t* title){
    alignas(16) unsigned char str[0x30]{};MakeMenuWideString(str,title);
    // Native row fields: assignable, depth, top-level category, command ID.
    // The category is registered here; CSP itself traverses all descendants.
    MFn<void(*)(void*,int,int,int,unsigned,void*)>(menuBinding.rvaShortcutAppendRoot,0xf81f80)(catalog,0,0,1,id,str);
    MFn<void(*)(void*)>(menuBinding.rvaPwStringDestroy,0x20e61b0)(str);
}
static void HookShortcutCatalog(void* catalog,void* context,NativeShared* a,NativeShared* b,int flags){
    const bool dualMode=g_dualFilterMenuMode.load(std::memory_order_acquire);
    // In single-menu distribution mode, ensure built-in 镜头模糊 in g_nativeFilterSubmenu is
    // swapped to SmoothFilter_LensBlur BEFORE CSP traverses g_nativeFilterSubmenu for shortcuts!
    if(!dualMode&&nativeCallbacksActive.load()&&g_nativeFilterSubmenu.object&&!g_cachedSmoothItems.empty()){
        std::vector<bool> used(g_cachedSmoothItems.size(),false);
        std::vector<SmoothFilterCategoryStatus> snapshot;
        const int repNative=ApplySmoothReplacementsInPlace(g_nativeFilterSubmenu.object,true,&used,&snapshot);
        if(!snapshot.empty()){
            PublishLoadedFilterCategories(snapshot);
        }
        if(repNative>0){
            char line[256];
            sprintf_s(line,"Filter single-menu synced built-in items before shortcut catalog (replacedNative=%d, activeCats=%zu).",
                repNative,snapshot.size());
            CspIdleLog(line);
        }
    }
    buildShortcutCatalog(catalog,context,a,b,flags);if(!nativeCallbacksActive.load())return;RegisterCommands();
    if(!commandsRegistered)return;
    // Built-in filter items and final native category ordering are merged into the native
    // 滤镜 submenu AFTER HookBuildFilterPluginMenu returns; re-scan g_nativeFilterSubmenu here
    // and refresh 滤镜++ whenever its layout or mirrors changed (dual-menu mode only).
    if(dualMode&&g_nativeFilterSubmenu.object){
        const size_t prevMirrors=g_cachedNativeTopItems.size()+g_cachedNativeEffectItems.size();
        const bool layoutChanged=CaptureNativeFilterLayout(g_nativeFilterSubmenu.object);
        const bool mirrorsGrew=(g_cachedNativeTopItems.size()+g_cachedNativeEffectItems.size())>prevMirrors;
        if((layoutChanged||mirrorsGrew)&&g_mainFilterPlusSubmenu.object){
            PopulateFilterPlusMenu(g_mainFilterPlusSubmenu.object,true,true);
            char line[320];
            sprintf_s(line,"滤镜++ synced final native layout (nativeTop=%zu, nativeEff=%zu, layoutSlots=%zu, filterPlusGroups=%d).",
                g_cachedNativeTopItems.size(),g_cachedNativeEffectItems.size(),g_nativeFilterLayout.size(),Count(g_mainFilterPlusSubmenu.object));
            CspIdleLog(line);
            const std::string fpSummary=SummarizeMenuItemsUtf8(g_mainFilterPlusSubmenu.object);
            const std::string natSummary=SummarizeMenuItemsUtf8(g_nativeFilterSubmenu.object);
            std::string detail="Filter++ final order: native="+natSummary+" -> filter++="+fpSummary;
            CspIdleLog(detail.c_str());
        }
    }
    auto first=*reinterpret_cast<unsigned char**>(catalog),last=*reinterpret_cast<unsigned char**>(Bytes(catalog)+8);
    if(!first||last<first||last-first>320000||(last-first)%32)return;
    bool hasPlusRoot=false,hasFilterPlus=false;
    for(auto p=first;p<last;p+=32){
        const unsigned rowId=*reinterpret_cast<unsigned*>(p+12);
        if(rowId==ROOT_ID)hasPlusRoot=true;
        if(rowId==FILTER_PLUS_ROOT_ID)hasFilterPlus=true;
    }
    if(dualMode&&!hasFilterPlus&&!g_cachedSmoothItems.empty()){
        auto fpMenu=MakeMenu();
        if(fpMenu.object){
            if(PopulateFilterPlusMenu(fpMenu.object,false,false)){
                AppendShortcutRootNamed(catalog,FILTER_PLUS_ROOT_ID,CspPlus::UiLanguage::Pick(L"滤镜++",L"Filter++"));
                MFn<void(*)(void*,NativeShared*,int)>(menuBinding.rvaShortcutTraverse,0xf81dd0)(catalog,&fpMenu,1);
                CspIdleLog("滤镜++ shortcut subtree generated by CSP's native menu traversal.");
            } else {
                ReleaseShared(fpMenu);
            }
        }
    }
    if(!hasPlusRoot){
        auto menu=MakePlusMenu(false);
        if(!menu.object)return;
        AppendShortcutRootNamed(catalog,ROOT_ID,CspPlus::UiLanguage::Pick(L"清漆层",L"CSP Tool PLUS"));
        // CSP's own recursive menu-to-shortcut converter derives titles, command
        // IDs, groups and nesting from the SAME menu builder as the menu bar.
        // It consumes this NativeShared, including the final strong reference.
        MFn<void(*)(void*,NativeShared*,int)>(menuBinding.rvaShortcutTraverse,0xf81dd0)(catalog,&menu,1);
        CspIdleLog("CSP+ shortcut subtree generated by CSP's native menu traversal (shared menu definition; no default keys).");
    }
}
static NativeShared MakeMenu(){
    NativeShared menu{};menu.object=MFn<void*(*)(size_t)>(menuBinding.rvaOperatorNew,0x39cc738)(0x20);
    if(!menu.object)return menu;
    MFn<void*(*)(void*)>(menuBinding.rvaMenuInit,0x1a3c150)(menu.object);
    MFn<void**(*)(void**,void*)>(menuBinding.rvaSharedCreateControl,0x225d80)(&menu.control,menu.object);return menu;
}
static NativeShared MakePlusMenu(bool includeSeparators){
    using CspPlus::UiLanguage::Pick;
    auto menu=MakeMenu();
    if(!menu.object)return menu;
    // Same native hierarchy for CSP and UDM, driven by profile capability flags.
    // Persistent command names (TIME_ID, LAYER_LABEL_ID) remain registered for saved shortcuts.
    Append(menu.object,MakeItem(APPLY_ID,Pick(L"应用后期组",L"Apply Effects Group"),L'A'));
    Append(menu.object,MakeItem(BRUSH_HUD_ID,Pick(L"画笔浮窗",L"Brush Quick HUD"),L'H'));
    if(CapFlipPivot()){
        if(includeSeparators&&separatorReady)Append(menu.object,MakeSeparator());
        Append(menu.object,MakeItem(FLIP_CANVAS_CENTER_ID,Pick(L"以画布中心翻转",L"Flip Around Canvas Center"),L'M'));
        Append(menu.object,MakeItem(FLIP_BRUSH_TIP_ID,Pick(L"以笔尖位置翻转",L"Flip Around Brush Tip"),L'B'));
        Append(menu.object,MakeItem(FLIP_WINDOW_CENTER_ID,Pick(L"以窗口中心翻转",L"Flip Around Window Center"),L'W'));
        if(includeSeparators&&separatorReady)Append(menu.object,MakeSeparator());
    }
    Append(menu.object,MakeItem(COLOR_ID,Pick(L"工具设置",L"Tool Settings"),L'S'));
    Append(menu.object,MakeItem(CHECK_UPDATE_ID,Pick(L"检查更新",L"Check for Updates"),L'U'));
    Append(menu.object,MakeItem(ABOUT_ID,Pick(L"关于清漆层",L"About CSP Tool PLUS")));
    return menu;
}
static void SyncHostLanguageFromMenuBar(void* root,unsigned helpItemId){
    if(!root)return;
    if(CspHost::IsUdm405()){
        CspPlus::UiLanguage::SetHostIsUdm(true);
        CspPlus::UiLanguage::SetHostDetectedLangId(0x0804u);
        return;
    }
    const int count=Count(root);
    auto begin=Begin(root);
    if(!begin||count<1||count>80)return;
    LANGID detected=0u;
    for(int i=0;i<count;++i){
        auto item=begin[i].object;if(!item)continue;
        if(*reinterpret_cast<unsigned*>(Bytes(item)+menuBinding.offItemId)==helpItemId){
            const std::wstring t=Title(item);
            detected=CspPlus::UiLanguage::DetectLangIdFromHostMenuTitle(t.c_str(),true);
            if(detected!=0u)break;
        }
    }
    if(detected==0u){
        for(int i=0;i<count;++i){
            auto item=begin[i].object;if(!item)continue;
            const std::wstring t=Title(item);
            detected=CspPlus::UiLanguage::DetectLangIdFromHostMenuTitle(t.c_str(),false);
            if(detected!=0u)break;
        }
    }
    if(detected!=0u&&detected!=CspPlus::UiLanguage::GetHostDetectedLangId()){
        CspPlus::UiLanguage::SetHostDetectedLangId(detected);
        char line[160];
        sprintf_s(line,"Host UI language detected from menu bar: 0x%04x (%s).",
            static_cast<unsigned>(detected),
            PRIMARYLANGID(detected)==LANG_CHINESE?"zh-CN":"en-US");
        CspIdleLog(line);
    }
}
static void AddMenu(void* root){
    if(!root)return;
    int count=Count(root);if(count<1||count>80)return;
    const unsigned helpItemId=menuBindingExplicit?menuBinding.helpItemId:(CspHost::IsUdm405()?0x000d0160u:0x000d0164u);
    SyncHostLanguageFromMenuBar(root,helpItemId);
    // CSP/UDM loads each top-level menu bar entry in its own PWMenu chunk
    // (or all together in a single root). Mount 滤镜++ whenever the 滤镜 entry
    // is present, independently of the 帮助 chunk that mounts 清漆层.
    MountFilterPlusTopLevel(root);
    if(OwnItem(root,ROOT_ID))return;
    count=Count(root);
    auto begin=Begin(root);if(!begin)return;
    for(int i=0;i<count;++i){
        auto item=begin[i].object;if(!item)continue;
        void* sub=*reinterpret_cast<void**>(Bytes(item)+menuBinding.offItemSubmenu);if(!sub)continue;
        // Stable item resource identity from each hash-validated native main
        // menu (resources.mainMenuHelpItemId). Captions are localized.
        if(*reinterpret_cast<unsigned*>(Bytes(item)+menuBinding.offItemId)!=helpItemId)continue;
        auto menu=MakePlusMenu(true);if(!menu.object)return;
        // The native formatter supplies the (T) suffix and its underline for
        // this Chinese caption; no caption-formatting hook is necessary.
        auto plus=MakeItem(ROOT_ID,CspPlus::UiLanguage::Pick(L"清漆层",L"CSP Tool PLUS"),L'T');
        if(!plus.object){MFn<void(*)(NativeShared*)>(menuBinding.rvaSharedRelease,0x183050)(&menu);return;}
        MFn<void(*)(void*,NativeShared*)>(menuBinding.rvaMenuItemSetSubmenu,0x1a76920)(plus.object,&menu);Append(root,plus);
        if(menuReadyCallback)menuReadyCallback();
        CspIdleLog("清漆层 inserted as a top-level native menu: apply effects / work-time style / tool settings / about 清漆层; access keys T / A,W,S; about has no access key.");return;
    }
}
static std::atomic<bool> gettingStartedLatched{false};
static std::atomic<bool> coreSubclassLatched{false};
static void EnsureCoreMainWindowSubclass(){
    if(coreSubclassLatched.load(std::memory_order_acquire))return;
    if(CspPlus::CspPlusHost::EnsureMainWindowSubclass())
        coreSubclassLatched.store(true,std::memory_order_release);
}
void RestoreGettingStarted(){
    gettingStartedLatched.store(true,std::memory_order_release);
}
void TestNativeSkin();
static void HookLoad(void* menu,void* reader,NativeShared* resource){loadMenu(menu,reader,resource);if(!nativeCallbacksActive.load())return;EnsureCoreMainWindowSubclass();RegisterCommands();AddMenu(menu);RestoreGettingStarted();TestNativeSkin();VhsvModule::OnNativeMenu();}
static void ShowColor(){ShowFunctionSettings();}
static bool ApplyAvailable(){
    return CspPlus::CspPlusModules::CanApplyEffects();
}
static bool CommandEnabled(unsigned id){
    if(id==APPLY_ID)return ApplyAvailable();
    if(id==BRUSH_HUD_ID)return BrushSizeHudModule::Available();
    if(id==CHECK_UPDATE_ID)return !UpdateChecker::IsDialogOpen();
    if(IsFlipPivotCommand(id))return CanvasFlipModule::Active();
    return true;
}
static bool CommandChecked(unsigned id){
    if(!IsFlipPivotCommand(id)||!CanvasFlipModule::Active())return false;
    const auto mode=CanvasFlipModule::GetPivotMode();
    if(id==FLIP_BRUSH_TIP_ID)return mode==CanvasFlipModule::PivotMode::BrushCursor;
    if(id==FLIP_CANVAS_CENTER_ID)return mode==CanvasFlipModule::PivotMode::SmartCenter;
    if(id==FLIP_WINDOW_CENTER_ID)return mode==CanvasFlipModule::PivotMode::WindowCenter;
    return false;
}
static void ShowCoreAction(unsigned id){
    if(id==APPLY_ID){
        if(CspPlus::CspPlusModules::CanApplyEffects()){
            CspPlus::CspPlusModules::ApplyEffects();
            return;
        }
    }else if(CspPlus::CspPlusModules::ShowAboutDialog()){
        return;
    }
    CspIdleLog("清漆层 command unavailable: smooth-color component or native action provider is missing.");
    ToolPlusMessages::Show(nullptr,
        CspPlus::UiLanguage::Pick(L"当前流畅调色组件与功能入口不匹配。",L"The smooth color component does not match this menu action."),
        CspPlus::UiLanguage::Pick(L"清漆层",L"CSP Tool PLUS"),
        MB_OK|MB_ICONINFORMATION);
}
static void RunCommand(unsigned id){
    if(id==COLOR_ID)ShowColor();
    else if(id==TIME_ID)ShowWorkTimeStyle();
    else if(IsLayerLabelCommand(id))ShowLayerLabelStyle();
    else if(id==ABOUT_ID){if(!ShowAboutDialog())ShowCoreAction(id);}
    else if(id==CHECK_UPDATE_ID){UpdateChecker::ShowUpdateDialog(CspPlus::CspPlusHost::GetNativeWindowHandle());}
    else if(id==APPLY_ID)ShowCoreAction(id);
    else if(id==BRUSH_HUD_ID){
        BrushSizeHudModule::ToggleFromShortcut();
    }
    else if(IsFlipPivotCommand(id)){
        if(!CanvasFlipModule::Active())return;
        CanvasFlipModule::PivotMode target=CanvasFlipModule::PivotMode::SmartCenter;
        if(id==FLIP_BRUSH_TIP_ID)target=CanvasFlipModule::PivotMode::BrushCursor;
        else if(id==FLIP_WINDOW_CENTER_ID)target=CanvasFlipModule::PivotMode::WindowCenter;
        if(!SaveCanvasFlipPivotMode(target)){
            ToolPlusMessages::Show(nullptr,
                CspPlus::UiLanguage::Pick(L"无法保存智能翻转配置，请检查安装目录的写入权限。",L"Failed to save Smart Flip settings. Please check write permissions for the config path."),
                CspPlus::UiLanguage::Pick(L"清漆层",L"CSP Tool PLUS"),
                MB_OK|MB_ICONWARNING);
        }
    }
}
static bool TryDispatchCustomAdjustment(unsigned id){
    return CspPlus::CspPlusModules::TryDispatchCustomAdjustmentCommand(id);
}
static thread_local int s_dispatchDepth=0;
struct DispatchDepthGuard {
    DispatchDepthGuard() noexcept { ++s_dispatchDepth; }
    ~DispatchDepthGuard() noexcept { --s_dispatchDepth; }
};
// Mouse menu commands use this direct ID path, which bypasses the event
// dispatch path used to query enabled/checked state and keyboard commands.
static int HookExecute(void* self,unsigned id,unsigned flags,unsigned chain){
    if(!nativeCallbacksActive.load())return execute(self,id,flags,chain);
    if(IsCommand(id)){CspIdleLog("CSP+ direct menu command received.");RunCommand(id);return 1;}
    if(TryDispatchCustomAdjustment(id))return 1;
    if(MixPaletteModule::TryHandleExecute(id))return 1;
    return execute(self,id,flags,chain);
}
static int HookDispatch(void* self,void* event,unsigned flag){
    if(!nativeCallbacksActive.load())return dispatch(self,event,flag);
    if(!coreSubclassLatched.load(std::memory_order_relaxed))EnsureCoreMainWindowSubclass();
    auto type=MFn<unsigned(*)(void*)>(menuBinding.rvaEventGetType,0x6d2ba0)(event);
    if(MFn<int(*)(unsigned)>(menuBinding.rvaIsCommandEventType,0x1a3be80)(type)){
        alignas(16) unsigned char param[0x70]{};MFn<void(*)(void*,void*)>(menuBinding.rvaCmdParamUnpack,0x1a3ba90)(param,event);
        auto id=*reinterpret_cast<unsigned*>(param+menuBinding.offCmdParamId);
        const uintptr_t queryGlobalRva=menuBindingExplicit?menuBinding.rvaCommandQueryEventGlobal:CspHost::Rva(0x555f1c8);
        const bool query=type==MFn<unsigned(*)(void*)>(menuBinding.rvaGetAtomId,0x19e66a0)(Bytes(host)+queryGlobalRva);
        if(IsCommand(id)){
            if(query){
                MFn<void(*)(void*,int)>(menuBinding.rvaCmdParamSetEnabled,0x1a3bf30)(param,CommandEnabled(id));
                if(IsFlipPivotCommand(id))SetMenuParamChecked(param,CommandChecked(id));
                MFn<void(*)(void*,void*)>(menuBinding.rvaCmdParamPack,0x1a3bdf0)(param,event);
            }
            MFn<void(*)(void*)>(menuBinding.rvaCmdParamDestroy,0x1a3bcb0)(param);
            if(!query){CspIdleLog("CSP+ event command received.");RunCommand(id);}
            return 1;
        }
        if(s_dispatchDepth==0){
            bool mixEnabled=false;
            if(MixPaletteModule::TryHandleDispatch(id,query,&mixEnabled)){
                if(query){
                    MFn<void(*)(void*,int)>(menuBinding.rvaCmdParamSetEnabled,0x1a3bf30)(param,mixEnabled?1:0);
                    MFn<void(*)(void*,void*)>(menuBinding.rvaCmdParamPack,0x1a3bdf0)(param,event);
                }
                MFn<void(*)(void*)>(menuBinding.rvaCmdParamDestroy,0x1a3bcb0)(param);
                return 1;
            }
        }
        MFn<void(*)(void*)>(menuBinding.rvaCmdParamDestroy,0x1a3bcb0)(param);
    }
    DispatchDepthGuard depthGuard;
    return dispatch(self,event,flag);
}
static std::atomic<int> g_filterPreviewEnabled{1};
static uint32_t g_filterPreviewOff=0;
static bool g_filterPreviewWatchReady=false;
static void(*origFilterOnControlChanged)(void*,int)=nullptr;
static void(*origFilterSetPreview)(void*,int)=nullptr;

extern "C" CSPPLUS_EXPORT int CSPPlus_IsFilterPreviewEnabled() {
    return g_filterPreviewEnabled.load(std::memory_order_acquire);
}
namespace CspPlusInternal {
int QueryFilterPreviewEnabled() noexcept {
    return g_filterPreviewEnabled.load(std::memory_order_acquire);
}
}
static int ReadFilterHandlerPreviewFlag(void* handler) noexcept {
    if(!handler||!g_filterPreviewOff)return 1;
    const auto* ptr=reinterpret_cast<const int*>(Bytes(handler)+g_filterPreviewOff);
    return (*ptr!=0)?1:0;
}
static void HookFilterOnControlChanged(void* handler,int itemKey){
    if(nativeCallbacksActive.load()&&handler&&g_filterPreviewOff){
        g_filterPreviewEnabled.store(ReadFilterHandlerPreviewFlag(handler),std::memory_order_release);
    }
    if(origFilterOnControlChanged)origFilterOnControlChanged(handler,itemKey);
}
static void HookFilterSetPreview(void* handler,int enabled){
    if(nativeCallbacksActive.load()){
        g_filterPreviewEnabled.store(enabled?1:0,std::memory_order_release);
    }
    if(origFilterSetPreview)origFilterSetPreview(handler,enabled);
    if(nativeCallbacksActive.load()&&handler&&g_filterPreviewOff){
        g_filterPreviewEnabled.store(ReadFilterHandlerPreviewFlag(handler),std::memory_order_release);
    }
}
static bool InstallFilterPreviewWatch(void* base){
    if(g_filterPreviewWatchReady)return true;
    if(!base||!NativeReadable(base,0x1000))return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>0x10000)return false;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(Bytes(base)+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE||nt->FileHeader.NumberOfSections==0||nt->FileHeader.NumberOfSections>64)return false;
    const auto* secs=IMAGE_FIRST_SECTION(nt);
    const uint8_t* textPtr=nullptr; size_t textSize=0;
    const uint8_t* rdataPtr=nullptr; size_t rdataSize=0;
    const uint8_t* dataPtr=nullptr; size_t dataSize=0;
    for(WORD i=0;i<nt->FileHeader.NumberOfSections;++i){
        const char* nm=reinterpret_cast<const char*>(secs[i].Name);
        const size_t vsz=secs[i].Misc.VirtualSize;
        const uint8_t* ptr=Bytes(base)+secs[i].VirtualAddress;
        if(std::strncmp(nm,".text",5)==0){textPtr=ptr;textSize=vsz;}
        else if(std::strncmp(nm,".rdata",6)==0){rdataPtr=ptr;rdataSize=vsz;}
        else if(std::strncmp(nm,".data",5)==0){dataPtr=ptr;dataSize=vsz;}
    }
    if(!textPtr||!rdataPtr||!dataPtr||textSize<0x1000||rdataSize<0x1000||dataSize<0x100)return false;

    static constexpr char kRttiName[]=".?AVPWExtensionPropertyHandler@Planeswalker@@";
    const size_t kNameLen=sizeof(kRttiName); // includes trailing '\0'
    auto findBytes=[](const uint8_t* hay,size_t hlen,const uint8_t* needle,size_t nlen)->const uint8_t*{
        if(hlen<nlen)return nullptr;
        const uint8_t first=needle[0];
        const size_t lim=hlen-nlen+1;
        for(size_t i=0;i<lim;++i){
            if(hay[i]==first&&std::memcmp(hay+i,needle,nlen)==0)return hay+i;
        }
        return nullptr;
    };
    const uint8_t* nameHit=findBytes(dataPtr,dataSize,reinterpret_cast<const uint8_t*>(kRttiName),kNameLen);
    if(!nameHit)nameHit=findBytes(rdataPtr,rdataSize,reinterpret_cast<const uint8_t*>(kRttiName),kNameLen);
    if(!nameHit||static_cast<size_t>(nameHit-Bytes(base))<0x10)return false;
    const uint32_t tdRva=static_cast<uint32_t>((nameHit-Bytes(base))-0x10);

    // Find MSVC x64 RTTICompleteObjectLocator (sig=1, off=0, cdOff=0, pTypeDescriptor=tdRva)
    const uintptr_t baseAddr=reinterpret_cast<uintptr_t>(base);
    const uint8_t* vtablePtr=nullptr;
    for(size_t off=0;off+24<=rdataSize;off+=4){
        uint32_t sig=0,o0=0,o1=0,td=0;
        std::memcpy(&sig,rdataPtr+off+0,4);
        std::memcpy(&o0,rdataPtr+off+4,4);
        std::memcpy(&o1,rdataPtr+off+8,4);
        std::memcpy(&td,rdataPtr+off+12,4);
        if(sig==1u&&o0==0u&&o1==0u&&td==tdRva){
            const uint64_t colVa=static_cast<uint64_t>(baseAddr+static_cast<uintptr_t>((rdataPtr+off)-Bytes(base)));
            for(size_t vo=0;vo+24<=rdataSize;vo+=8){
                uint64_t q=0;
                std::memcpy(&q,rdataPtr+vo,8);
                if(q==colVa){
                    vtablePtr=rdataPtr+vo+8;
                    break;
                }
            }
            if(vtablePtr)break;
        }
    }
    if(!vtablePtr)return false;

    uint64_t slot0Va=0,slot1Va=0;
    std::memcpy(&slot0Va,vtablePtr+0,8);
    std::memcpy(&slot1Va,vtablePtr+8,8);
    const uintptr_t textStart=reinterpret_cast<uintptr_t>(textPtr);
    const uintptr_t textEnd=textStart+textSize;
    if(slot0Va<textStart||slot1Va>=textEnd||slot1Va<=slot0Va||(slot1Va-slot0Va)>0x8000u)return false;

    // Scan [slot0..slot1] for unique SetPreview signature:
    //   8B 81 <off:u32>   mov eax, [rcx+off]
    //   85 D2             test edx, edx
    //   0F 84 <rel32>     je ...
    //   85 C0             test eax, eax
    //   0F 85 <rel32>     jne ...
    //   89 91 <off:u32>   mov [rcx+off], edx
    const uint8_t* winStart=reinterpret_cast<const uint8_t*>(slot0Va);
    const size_t winLen=static_cast<size_t>(slot1Va-slot0Va);
    const uint8_t* spHit=nullptr;
    uint32_t foundOff=0;
    int spMatches=0;
    for(size_t i=0;i+28<=winLen;++i){
        if(winStart[i]==0x8Bu&&winStart[i+1]==0x81u&&
           winStart[i+6]==0x85u&&winStart[i+7]==0xD2u&&
           winStart[i+8]==0x0Fu&&winStart[i+9]==0x84u&&
           winStart[i+14]==0x85u&&winStart[i+15]==0xC0u&&
           winStart[i+16]==0x0Fu&&winStart[i+17]==0x85u&&
           winStart[i+22]==0x89u&&winStart[i+23]==0x91u){
            uint32_t off1=0,off2=0;
            std::memcpy(&off1,winStart+i+2,4);
            std::memcpy(&off2,winStart+i+24,4);
            if(off1==off2&&off1>=0x40u&&off1<=0x400u){
                spHit=winStart+i;
                foundOff=off1;
                ++spMatches;
            }
        }
    }
    if(spMatches!=1||!spHit)return false;

    // Walk backwards from spHit to 0xCC padding to find SetPreview entry
    const uint8_t* spEntry=spHit;
    for(size_t back=0;back<24&&spEntry>winStart&&spEntry[-1]!=0xCCu;++back)--spEntry;
    const size_t spStolen=static_cast<size_t>((spHit+6)-spEntry);
    if(spEntry==winStart||spEntry[-1]!=0xCCu||spStolen<12||spStolen>24)return false;
    // Verify stolen prologue before spHit contains no branches or RIP-relative calls
    for(const uint8_t* p=spEntry;p<spHit;++p){
        if(*p==0xE8u||*p==0xE9u||*p==0xEBu||*p==0xC3u)return false;
    }

    // Immediately preceding function is OnControlChanged
    const uint8_t* occEnd=spEntry;
    while(occEnd>winStart&&occEnd[-1]==0xCCu)--occEnd;
    if(occEnd<=winStart+32)return false;
    const uint8_t* occEntry=occEnd-1;
    while(occEntry>winStart&&occEntry[-1]!=0xCCu)--occEntry;
    const size_t occSize=static_cast<size_t>(occEnd-occEntry);
    if(occSize<0x40||occSize>0x300)return false;

    // Validate standard prologue: mov [rsp+18],rbx; mov [rsp+20],rsi; push rdi; sub rsp, imm8 (15 B)
    static constexpr uint8_t kOccPrologue[14]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x83,0xEC};
    if(std::memcmp(occEntry,kOccPrologue,sizeof(kOccPrologue))!=0)return false;

    // Confirm OnControlChanged body checks `cmp dword ptr [reg + foundOff], 0` (83 B8..BF <off32> 00)
    bool occChecksPreview=false;
    for(size_t i=0;i+7<=occSize;++i){
        if(occEntry[i]==0x83u&&(occEntry[i+1]>=0xB8u&&occEntry[i+1]<=0xBFu)&&occEntry[i+6]==0x00u){
            uint32_t d=0;
            std::memcpy(&d,occEntry+i+2,4);
            if(d==foundOff){occChecksPreview=true;break;}
        }
    }
    if(!occChecksPreview)return false;

    g_filterPreviewOff=foundOff;
    g_filterPreviewEnabled.store(1,std::memory_order_release);
    uint8_t occOrig[32]{},spOrig[32]{};
    std::memcpy(occOrig,occEntry,15);
    std::memcpy(spOrig,spEntry,spStolen);
    const bool ok1=InstallNativeHook(
        const_cast<uint8_t*>(occEntry),
        reinterpret_cast<void*>(HookFilterOnControlChanged),
        occOrig,15,&origFilterOnControlChanged)!=nullptr;
    const bool ok2=ok1&&InstallNativeHook(
        const_cast<uint8_t*>(spEntry),
        reinterpret_cast<void*>(HookFilterSetPreview),
        spOrig,spStolen,&origFilterSetPreview)!=nullptr;
    g_filterPreviewWatchReady=ok2;
    char msg[256];
    sprintf_s(msg,ok2
        ? "FilterPreviewWatch: hooked PWExtensionPropertyHandler (onCtrl=0x%llx, setPrev=0x%llx, off=0x%x)."
        : "FilterPreviewWatch: hook installation failed.",
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(occEntry)-baseAddr),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(spEntry)-baseAddr),
        foundOff);
    CspIdleLog(msg);
    return ok2;
}
using UdmFindResourceExWFn = HRSRC(WINAPI*)(HMODULE,LPCWSTR,LPCWSTR,WORD);
static UdmFindResourceExWFn g_origUdmFindResourceExW=nullptr;
static void** g_udmFindResourceExWIatSlot=nullptr;
static HMODULE g_udmHostModule=nullptr;

static bool IsSmoothFilterPluginModule(HMODULE hMod) noexcept {
    if(!hMod||hMod==g_udmHostModule)return false;
    wchar_t path[MAX_PATH]{};
    const DWORD n=GetModuleFileNameW(hMod,path,MAX_PATH);
    if(n==0||n>=MAX_PATH)return false;
    const wchar_t* baseName=wcsrchr(path,L'\\');
    baseName=baseName?(baseName+1):path;
    return _wcsnicmp(baseName,L"SmoothFilter_",13)==0;
}
static HRSRC WINAPI HookUdmFindResourceExW(HMODULE hModule,LPCWSTR lpType,LPCWSTR lpName,WORD wLanguage){
    auto orig=g_origUdmFindResourceExW;
    if(!orig)return FindResourceExW(hModule,lpType,lpName,wLanguage);
    if(wLanguage==0x0411u&&
       IS_INTRESOURCE(lpType)&&reinterpret_cast<uintptr_t>(lpType)==6u&&
       IsSmoothFilterPluginModule(hModule)){
        if(HRSRC zh=orig(hModule,lpType,lpName,0x0804u)){
            g_udmZhRedirectHits.fetch_add(1,std::memory_order_relaxed);
            return zh;
        }
    }
    return orig(hModule,lpType,lpName,wLanguage);
}
bool InitializeUdmSmoothFilterZhRedirect(void* base) noexcept {
    if(g_udmFindResourceExWIatSlot)return true;
    if(!base||!NativeReadable(base,0x1000))return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>0x10000)return false;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(Bytes(base)+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE)return false;
    const auto& impDir=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if(!impDir.VirtualAddress||impDir.Size<sizeof(IMAGE_IMPORT_DESCRIPTOR))return false;

    const auto* desc=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(Bytes(base)+impDir.VirtualAddress);
    for(;desc->Name!=0;++desc){
        const char* dllName=reinterpret_cast<const char*>(Bytes(base)+desc->Name);
        if(!dllName)continue;
        if(_stricmp(dllName,"kernel32.dll")!=0&&
           _stricmp(dllName,"kernelbase.dll")!=0&&
           _strnicmp(dllName,"api-ms-win-core-libraryloader",29)!=0){
            continue;
        }
        const DWORD origRva=desc->OriginalFirstThunk?desc->OriginalFirstThunk:desc->FirstThunk;
        if(!origRva||!desc->FirstThunk)continue;
        const auto* origThunk=reinterpret_cast<const IMAGE_THUNK_DATA64*>(Bytes(base)+origRva);
        auto* iatThunk=reinterpret_cast<IMAGE_THUNK_DATA64*>(Bytes(base)+desc->FirstThunk);
        for(;origThunk->u1.AddressOfData!=0;++origThunk,++iatThunk){
            if(IMAGE_SNAP_BY_ORDINAL64(origThunk->u1.Ordinal))continue;
            const auto* byName=reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(Bytes(base)+origThunk->u1.AddressOfData);
            if(!byName||std::strcmp(reinterpret_cast<const char*>(byName->Name),"FindResourceExW")!=0)continue;
            void** slot=reinterpret_cast<void**>(&iatThunk->u1.Function);
            DWORD oldProt=0;
            if(!CspVirtualProtect(slot,sizeof(void*),PAGE_READWRITE,&oldProt))return false;
            g_udmHostModule=reinterpret_cast<HMODULE>(base);
            g_origUdmFindResourceExW=reinterpret_cast<UdmFindResourceExWFn>(*slot);
            InterlockedExchangePointer(slot,reinterpret_cast<void*>(HookUdmFindResourceExW));
            DWORD ignored=0;
            CspVirtualProtect(slot,sizeof(void*),oldProt,&ignored);
            g_udmFindResourceExWIatSlot=slot;
            g_udmZhRedirectHits.store(0,std::memory_order_relaxed);
            CspIdleLog("UdmSmoothFilterZh: IAT hooked FindResourceExW (0x0411 -> 0x0804 for SmoothFilter_*.dll).");
            return true;
        }
    }
    return false;
}
void ShutdownUdmSmoothFilterZhRedirect() noexcept {
    if(g_udmFindResourceExWIatSlot&&g_origUdmFindResourceExW){
        DWORD oldProt=0;
        if(CspVirtualProtect(g_udmFindResourceExWIatSlot,sizeof(void*),PAGE_READWRITE,&oldProt)){
            InterlockedExchangePointer(g_udmFindResourceExWIatSlot,reinterpret_cast<void*>(g_origUdmFindResourceExW));
            DWORD ignored=0;
            CspVirtualProtect(g_udmFindResourceExWIatSlot,sizeof(void*),oldProt,&ignored);
        }
    }
    g_udmFindResourceExWIatSlot=nullptr;
    g_origUdmFindResourceExW=nullptr;
    g_udmHostModule=nullptr;
}
void ShutdownCspPlusMenu() noexcept {
    UpdateChecker::Shutdown();
    ReleaseShared(g_mainFilterPlusSubmenu);
    ReleaseShared(g_nativeFilterSubmenu);
    ClearCachedSmoothItems();
    ClearCachedNativeMirrors();
    g_nativeFilterCatalog.clear();
    g_installedSmoothObjects.clear();
    PublishLoadedFilterCategories({});
    filterPluginBinding={};
    filterPluginHookReady=false;
    buildFilterPluginMenu=nullptr;
    g_filterPreviewWatchReady=false;
    g_filterPreviewOff=0;
    g_filterPreviewEnabled.store(1,std::memory_order_release);
    origFilterOnControlChanged=nullptr;
    origFilterSetPreview=nullptr;
    commandsRegistered=false;
    separatorReady=false;
    setCheckedReady=false;
    menuBinding={};
    menuBindingExplicit=false;
    loadMenu=nullptr;
    dispatch=nullptr;
    execute=nullptr;
    buildShortcutCatalog=nullptr;
    coreSubclassLatched.store(false,std::memory_order_release);
}
bool InitializeCspPlusFilterMenu(void* base, const CspProfileV2::FilterPluginMenuBinding* binding){
    InstallFilterPreviewWatch(base);
    if(!base||!binding||!binding->present||!binding->rvaBuildFilterPluginMenu||binding->guardBuildFilterPluginMenu.len<12){
        return false;
    }
    if(filterPluginHookReady)return true;
    const auto baseAddr=reinterpret_cast<uintptr_t>(base);
    uint8_t origBytes[32]{};
    if(CspProfileV2::VerifyGuardAndRead(baseAddr,binding->guardBuildFilterPluginMenu,CspProfileV2::DefaultProcessMemReader,origBytes)!=CspProfileV2::ModuleStatus::Ready){
        CspIdleLog("滤镜++ filter-plugin menu guard mismatch; keeping default 滤镜 submenu.");
        return false;
    }
    filterPluginBinding=*binding;
    const bool ok=InstallNativeHook(
        Bytes(base)+binding->rvaBuildFilterPluginMenu,
        reinterpret_cast<void*>(HookBuildFilterPluginMenu),
        origBytes,
        binding->guardBuildFilterPluginMenu.len,
        &buildFilterPluginMenu);
    filterPluginHookReady=ok;
    CspIdleLog(ok
        ? "Prepared 滤镜++ filter-plugin menu reorganization hook (mount right of 滤镜 + 模糊 submenu)."
        : "滤镜++ filter-plugin menu hook installation failed.");
    return ok;
}
bool InitializeCspPlusMenu(void* base, const CspProfileV2::MenuBinding* binding){
    if(!base||!binding||!binding->present){
        CspIdleLog("CSP+ menu: no verified profile binding; original menu retained.");
        return false;
    }
    host=base;
    menuBinding=*binding;
    menuBindingExplicit=true;
    const auto baseAddr=reinterpret_cast<uintptr_t>(base);

    uint8_t loadBytes[32]{},dispBytes[32]{},execBytes[32]{},catBytes[32]{};
    const bool reqOk=
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardLoadMenu,CspProfileV2::DefaultProcessMemReader,loadBytes)==CspProfileV2::ModuleStatus::Ready&&
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardDispatch,CspProfileV2::DefaultProcessMemReader,dispBytes)==CspProfileV2::ModuleStatus::Ready&&
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardExecute,CspProfileV2::DefaultProcessMemReader,execBytes)==CspProfileV2::ModuleStatus::Ready&&
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardShortcutCatalog,CspProfileV2::DefaultProcessMemReader,catBytes)==CspProfileV2::ModuleStatus::Ready&&
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardShortcutTraverse,CspProfileV2::DefaultProcessMemReader,nullptr)==CspProfileV2::ModuleStatus::Ready&&
        (!menuBinding.hasGuardQueryEventGlobal||CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardQueryEventGlobal,CspProfileV2::DefaultProcessMemReader,nullptr)==CspProfileV2::ModuleStatus::Ready)&&
        CspProfileV2::VerifyGuards(baseAddr,menuBinding.extraGuards,CspProfileV2::DefaultProcessMemReader)==CspProfileV2::ModuleStatus::Ready;
    if(!reqOk){
        menuBinding={};menuBindingExplicit=false;
        CspIdleLog("CSP+ menu signatures mismatch; original menu retained.");
        return false;
    }
    separatorReady=menuBinding.rvaMakeSeparator!=0&&menuBinding.hasGuardMakeSeparator&&
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardMakeSeparator,CspProfileV2::DefaultProcessMemReader,nullptr)==CspProfileV2::ModuleStatus::Ready;
    setCheckedReady=menuBinding.rvaSetChecked!=0&&menuBinding.hasGuardSetChecked&&
        CspProfileV2::VerifyGuardAndRead(baseAddr,menuBinding.guardSetChecked,CspProfileV2::DefaultProcessMemReader,nullptr)==CspProfileV2::ModuleStatus::Ready;

    const bool ready=
        InstallNativeHook(Bytes(base)+menuBinding.rvaDispatch,reinterpret_cast<void*>(HookDispatch),dispBytes,menuBinding.guardDispatch.len,&dispatch)&&
        InstallNativeHook(Bytes(base)+menuBinding.rvaExecute,reinterpret_cast<void*>(HookExecute),execBytes,menuBinding.guardExecute.len,&execute)&&
        InstallNativeHook(Bytes(base)+menuBinding.rvaLoadMenu,reinterpret_cast<void*>(HookLoad),loadBytes,menuBinding.guardLoadMenu.len,&loadMenu)&&
        InstallNativeHook(Bytes(base)+menuBinding.rvaBuildShortcutCatalog,reinterpret_cast<void*>(HookShortcutCatalog),catBytes,menuBinding.guardShortcutCatalog.len,&buildShortcutCatalog);
    if(ready)InstallFilterPreviewWatch(base);
    char line[180];
    sprintf_s(line,ready?"Prepared CSP+ native menu, command and shortcut hooks (separator=%d, setChecked=%d).":"CSP+ native menu hook installation failed (separator=%d, setChecked=%d).",separatorReady?1:0,setCheckedReady?1:0);
    CspIdleLog(line);
    return ready;
}
bool InitializeCspPlusMenu(void* base){
    if(!base||!CspHost::IsSelected())return false;
    const char* hash=nullptr;
    switch(CspHost::selected.load()){
    case CspHost::Kind::Csp515: hash=Csp515::Hash; break;
    case CspHost::Kind::Csp510: hash=CspHost::Csp510Hash; break;
    case CspHost::Kind::Csp510Original: hash=CspHost::Csp510OriginalHash; break;
    case CspHost::Kind::Csp501: hash=Csp501::Hash; break;
    case CspHost::Kind::Udm405: hash=CspHost::Udm405Hash; break;
    default: return false;
    }
    CspProfileV2::HostProfileV2 prof{};
    CspProfileV2::MenuBinding b{};
    if(!CspProfileV2::TryBuildBuiltinProfileV2(hash,prof)||!CspProfileV2::ExtractMenuBinding(prof,b))return false;
    return InitializeCspPlusMenu(base,&b);
}
