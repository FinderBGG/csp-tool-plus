#pragma once
#include <cstdint>
#include <cstring>
#include <atomic>
#include <stdexcept>
#include "HostProfileData.h"
#include "Csp501Profile.h"
#include "Csp515Profile.h"

// Each DLL selects its profile before registering callbacks. A version number,
// executable filename or externally supplied address table cannot select it.
namespace CspHost {
enum class Kind { Unknown, Csp510, Udm405, Csp510Original, Csp501, Csp515, ExternalV2 };
using ExternalRvaLookupFn = uintptr_t(*)(uintptr_t) noexcept;
inline constexpr char Csp510Hash[]="fa35039c92af8472fd77de789a0f978c41a0946f9e707e945fdf37b3d69544ee";
// Same independently audited native code/layout as the decoded reference, but
// a different PE resource RVA for ProductVersion. Keep its table distinct.
inline constexpr char Csp510OriginalHash[]="9cc2f3816539df7c46b477ae1d3adcf3f4c00c4364a9603ca62410ab017673c6";
inline constexpr char Udm405Hash[]="818f40a8ac56e0cb21ce4c1a58baa9c217f6ee4494ae15813ca61be23b5185ab";
inline std::atomic<Kind> selected{Kind::Unknown};
inline std::atomic<ExternalRvaLookupFn> externalRvaLookup{nullptr};
inline std::atomic<const char*> externalDisplayName{nullptr};
inline std::atomic<bool> externalIsUdm{false};
inline bool Select(const char* hash) {
    Kind value=Kind::Unknown;
    if(hash&&std::strcmp(hash,Csp510Hash)==0)value=Kind::Csp510;
    else if(hash&&std::strcmp(hash,Csp510OriginalHash)==0)value=Kind::Csp510Original;
    else if(hash&&std::strcmp(hash,Udm405Hash)==0)value=Kind::Udm405;
    else if(hash&&std::strcmp(hash,Csp501::Hash)==0)value=Kind::Csp501;
    else if(hash&&std::strcmp(hash,Csp515::Hash)==0)value=Kind::Csp515;
    selected.store(value);return value!=Kind::Unknown;
}
inline bool SelectExternalV2(const char* displayName, bool isUdm, ExternalRvaLookupFn rvaLookup) noexcept {
    if(!rvaLookup)return false;
    externalDisplayName.store(displayName&&*displayName?displayName:"CLIP STUDIO PAINT (Profile v2)");
    externalIsUdm.store(isUdm);
    externalRvaLookup.store(rvaLookup);
    selected.store(Kind::ExternalV2);
    return true;
}
inline bool IsSelected(){return selected.load()!=Kind::Unknown;}
inline bool IsExternalV2(){return selected.load()==Kind::ExternalV2;}
inline bool IsCsp510(){const auto kind=selected.load();return kind==Kind::Csp510||kind==Kind::Csp510Original;}
inline bool IsCsp501(){return selected.load()==Kind::Csp501;}
inline bool IsCsp515(){return selected.load()==Kind::Csp515;}
inline bool IsCsp(){return IsCsp510()||IsCsp501()||IsCsp515()||(IsExternalV2()&&!externalIsUdm.load());}
inline bool IsUdm405(){return selected.load()==Kind::Udm405;}
inline bool IsUdm(){return IsUdm405()||(IsExternalV2()&&externalIsUdm.load());}
inline const char* Name(){switch(selected.load()){
    case Kind::Csp510:return "CSP 5.1.0";
    case Kind::Csp510Original:return "CSP 5.1.0 (original executable)";
    case Kind::Csp501:return "CSP 5.0.1";
    case Kind::Csp515:return "CSP 5.1.5";
    case Kind::Udm405:return "UDM PRO 4.0.5";
    case Kind::ExternalV2:{const auto* n=externalDisplayName.load();return (n&&*n)?n:"CLIP STUDIO PAINT (Profile v2)";}
    default:return "unsupported host";
}}
inline uintptr_t Rva(uintptr_t source) {
    auto kind=selected.load();
    if((kind==Kind::Csp510||kind==Kind::Csp510Original)&&source)return source;
    if(kind==Kind::Csp501){if(const auto target=Csp501::Rva(source))return target;}
    if(kind==Kind::Csp515){if(const auto target=Csp515::Rva(source))return target;}
    if(kind==Kind::ExternalV2){
        if(const auto fn=externalRvaLookup.load()){
            if(const auto target=fn(source))return target;
        }
    }
    if(kind==Kind::Udm405){
        size_t first=0,last=sizeof(Detail::Udm405Map)/sizeof(Detail::Udm405Map[0]);
        while(first<last){auto mid=first+(last-first)/2;
            if(Detail::Udm405Map[mid].source<source)first=mid+1;else last=mid;
        }
        if(first<sizeof(Detail::Udm405Map)/sizeof(Detail::Udm405Map[0])&&Detail::Udm405Map[first].source==source)
            return Detail::Udm405Map[first].target;
    }
    throw std::runtime_error("Host profile has no verified native entry");
}
inline const char* CanonicalTable(){switch(selected.load()){
    case Kind::Csp510:return Detail::Csp510Table;
    case Kind::Csp510Original:return Detail::Csp510OriginalTable;
    case Kind::Csp501:return Csp501::Table;
    case Kind::Csp515:return Csp515::Table;
    case Kind::Udm405:return Detail::Udm405Table;
    default:throw std::runtime_error("Host profile is not selected");
}}
}
