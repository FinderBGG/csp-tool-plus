#pragma once
#include "LayerDigestSdk.h"
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <type_traits>

// Values only: no SDK object/function/server, pixel pointer or live capability
// survives FilterRun. This is a timestamped observation, not document identity.
namespace BrushLabSdkMetadata {
struct ErrorScope { DWORD value=GetLastError(); ~ErrorScope(){SetLastError(value);} };
struct Outcome {
    bool present{}, called{}, returned{}, valid{};
    TriglavPlugInInt code{};
};
template<class T> struct Field { Outcome outcome{}; T value{}; };
struct Snapshot {
    DWORD pid{}, thread{};
    uint64_t processCreation{}, owner{}, requestOrdinal{}, armedTick{}, expiresTick{}, callbackTick{};
    LONGLONG qpcBegin{}, qpcEnd{}, qpcFrequency{};
    bool lifetimeRead{}, hostPresent{}, runPresent{}, digestOk{}, abortConfirmed{};
    Field<TriglavPlugInInt> canvasWidth{}, canvasHeight{};
    Field<TriglavPlugInDouble> canvasResolution{};
    Field<TriglavPlugInPoint> layerOrigin{};
    LONG offLeft{}, offTop{}, offWidth{}, offHeight{}, alpha{};
    ULONG visible{};
    BYTE digest[32]{};
};
static_assert(std::is_trivially_copyable_v<Snapshot>);

inline Snapshot Begin(HWND owner, ULONGLONG callbackTick) noexcept {
    ErrorScope error;
    Snapshot s{};
    s.pid=GetCurrentProcessId();s.thread=GetCurrentThreadId();
    s.owner=reinterpret_cast<uintptr_t>(owner);
    s.requestOrdinal=BrushLabLayerDigest::request.ordinal;
    s.armedTick=BrushLabLayerDigest::request.armedAt;
    s.expiresTick=BrushLabLayerDigest::request.expires;s.callbackTick=callbackTick;
    FILETIME creation{},exit{},kernel{},user{};
    s.lifetimeRead=GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user)!=FALSE;
    if(s.lifetimeRead)s.processCreation=(uint64_t(creation.dwHighDateTime)<<32)|creation.dwLowDateTime;
    LARGE_INTEGER q{};if(QueryPerformanceFrequency(&q))s.qpcFrequency=q.QuadPart;
    if(QueryPerformanceCounter(&q))s.qpcBegin=q.QuadPart;
    return s;
}
template<class T,class F,class V>
inline void ReadField(Field<T>& f,F function,TriglavPlugInHostObject host,V valid) noexcept {
    f.outcome.present=function!=nullptr;
    if(!function||!host)return;
    f.outcome.called=true;
    try {
        f.outcome.code=function(&f.value,host);f.outcome.returned=true;
        f.outcome.valid=f.outcome.code==kTriglavPlugInAPIResultSuccess&&valid(f.value);
    } catch(...) { /* Keep explicit called/not-returned; the original Abort still runs. */ }
}
// Must be called synchronously only after a valid, consumed SDK request, before
// its existing Abort. SDK values are sequential callback reads, not atomic data.
inline void Read(Snapshot& s,TriglavPlugInServer& server,
                 const BrushLabLayerDigest::Result& digest,bool digestOk) noexcept {
    ErrorScope error;
    s.digestOk=digestOk;s.offLeft=digest.left;s.offTop=digest.top;
    s.offWidth=digest.width;s.offHeight=digest.height;s.alpha=digest.alpha;s.visible=digest.visible;
    std::memcpy(s.digest,digest.sha,sizeof(s.digest));
    const auto run=server.recordSuite.filterRunRecord;
    s.hostPresent=server.hostObject!=nullptr;s.runPresent=run!=nullptr;
    if(run){
        auto positive=[](TriglavPlugInInt v){return v>0;};
        ReadField(s.canvasWidth,run->getCanvasWidthProc,server.hostObject,positive);
        ReadField(s.canvasHeight,run->getCanvasHeightProc,server.hostObject,positive);
        ReadField(s.canvasResolution,run->getCanvasResolutionProc,server.hostObject,
            [](TriglavPlugInDouble v){return std::isfinite(v)&&v>0;});
        ReadField(s.layerOrigin,run->getLayerOriginProc,server.hostObject,
            [](TriglavPlugInPoint){return true;});
    }
    LARGE_INTEGER q{};if(QueryPerformanceCounter(&q))s.qpcEnd=q.QuadPart;
}

namespace detail {
inline const char* Bool(bool v) noexcept{return v?"true":"false";}
struct Json {
    char text[4096]{};size_t used{};bool good=true;
    void Add(const char* format,...) noexcept {
        if(!good)return;
        va_list args;va_start(args,format);
        const int n=vsnprintf(text+used,sizeof(text)-used,format,args);va_end(args);
        if(n<0||size_t(n)>=sizeof(text)-used){good=false;return;}used+=size_t(n);
    }
    void StartField(const char* name,const Outcome& o) noexcept {
        Add(",\"%s\":{\"present\":%s,\"called\":%s,\"returned\":%s,\"valid\":%s,\"sdk_result\":",
            name,Bool(o.present),Bool(o.called),Bool(o.returned),Bool(o.valid));
        if(o.returned)Add("%ld",o.code);else Add("null");
        Add(",\"value\":");
    }
};
}
inline size_t Serialize(const Snapshot& s,char* output,size_t capacity) noexcept {
    ErrorScope error;
    detail::Json j{};
#ifdef BRUSHLAB_SDK_MOCK
    constexpr const char* evidence="sdk_mock";
#else
    constexpr const char* evidence="real_sdk";
#endif
    j.Add("{\"schema\":1,\"event\":\"filter_sdk_metadata\",\"evidence_kind\":\"%s\","
        "\"source\":\"consumed_layer_request_in_FilterRun\",\"snapshot_only\":true,"
        "\"document_identity_proven\":false,\"zoom\":null,\"pid\":%lu,\"thread\":%lu,"
        "\"process_creation\":%llu,\"lifetime_read\":%s,\"owner\":%llu,"
        "\"request_ordinal\":%llu,\"armed_tick\":%llu,\"request_expires_tick\":%llu,"
        "\"callback_tick\":%llu,\"qpc_begin\":%lld,\"qpc_end\":%lld,\"qpc_frequency\":%lld,"
        "\"host_object_present\":%s,\"filter_run_record_present\":%s,\"abort_confirmed\":%s",
        evidence,s.pid,s.thread,s.processCreation,detail::Bool(s.lifetimeRead),s.owner,
        s.requestOrdinal,s.armedTick,s.expiresTick,s.callbackTick,s.qpcBegin,s.qpcEnd,s.qpcFrequency,
        detail::Bool(s.hostPresent),detail::Bool(s.runPresent),detail::Bool(s.abortConfirmed));
    for(const auto* f:{&s.canvasWidth,&s.canvasHeight}){
        j.StartField(f==&s.canvasWidth?"canvas_width":"canvas_height",f->outcome);
        if(f->outcome.valid)j.Add("%ld",f->value);else j.Add("null");j.Add("}");
    }
    j.StartField("canvas_resolution",s.canvasResolution.outcome);
    if(s.canvasResolution.outcome.valid){
        char number[64]{};
        auto r=std::to_chars(number,number+sizeof(number)-1,s.canvasResolution.value);
        if(r.ec==std::errc{}){*r.ptr=0;j.Add("%s",number);}else j.good=false;
    }else j.Add("null");j.Add("}");
    j.StartField("layer_origin",s.layerOrigin.outcome);
    if(s.layerOrigin.outcome.valid)j.Add("[%ld,%ld]",s.layerOrigin.value.x,s.layerOrigin.value.y);
    else j.Add("null");j.Add("}");
    j.Add(",\"offscreen\":{\"source\":\"same_LayerDigest_Read\",\"validated_rect_available\":%s,"
        "\"digest_ok\":%s,\"rect\":",detail::Bool(s.offWidth>0&&s.offHeight>0),detail::Bool(s.digestOk));
    if(s.offWidth>0&&s.offHeight>0)j.Add("[%ld,%ld,%lld,%lld]",s.offLeft,s.offTop,
        int64_t(s.offLeft)+s.offWidth,int64_t(s.offTop)+s.offHeight);else j.Add("null");
    j.Add(",\"sha256\":");
    if(s.digestOk){j.Add("\"");for(BYTE v:s.digest)j.Add("%02x",unsigned(v));j.Add("\"");}
    else j.Add("null");
    j.Add(",\"visible_pixels\":");if(s.digestOk)j.Add("%lu",s.visible);else j.Add("null");
    j.Add("}}\n");
    if(!j.good||!output||capacity<=j.used)return 0;
    std::memcpy(output,j.text,j.used+1);return j.used;
}
inline bool Publish(const Snapshot& s) noexcept {
    ErrorScope error;
    char line[4096]{};const auto length=Serialize(s,line,sizeof(line));if(!length)return false;
    try{
        constexpr DWORD MaxPathChars=32768;
        std::wstring root(MaxPathChars,L'\0');
#ifdef BRUSHLAB_SDK_MOCK
        const auto n=GetEnvironmentVariableW(L"BRUSHLAB_TEST_OUTPUT",root.data(),MaxPathChars);
#else
        const auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",root.data(),MaxPathChars);
#endif
        if(!n||n>=MaxPathChars-100)return false;
        root.resize(n);
#ifndef BRUSHLAB_SDK_MOCK
        root+=L"\\CSPBrushLab";CreateDirectoryW(root.c_str(),nullptr);
#endif
        wchar_t suffix[64]{};
        swprintf_s(suffix,L"\\sdk-metadata-%lu.jsonl",s.pid);
        const std::wstring path=root+suffix;
        const auto file=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
            OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file==INVALID_HANDLE_VALUE)return false;
        DWORD written{};const bool okay=WriteFile(file,line,DWORD(length),&written,nullptr)&&written==length;
        CloseHandle(file);return okay;
    }catch(...){return false;}
}
}
