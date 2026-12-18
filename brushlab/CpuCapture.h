#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdio>

// Worker-owned, fixed-capacity process accounting. No background sampler,
// thread enumeration, target process handle, hooks, or input access.
namespace BrushLabCpu {
enum class Point : unsigned {Start,BeforeOn,AfterOn,BeforeRestore,AfterRestore,End,Count};
constexpr unsigned PointCount=static_cast<unsigned>(Point::Count);
inline const char* Name(Point point) noexcept {
    constexpr const char* names[]={"start","before_on","after_on","before_restore","after_restore","end"};
    const auto index=static_cast<unsigned>(point);return index<PointCount?names[index]:"invalid";
}
struct Operations {
    decltype(&::GetProcessTimes) times=&::GetProcessTimes;
    decltype(&::QueryPerformanceCounter) qpc=&::QueryPerformanceCounter;
    decltype(&::GetActiveProcessorCount) processors=&::GetActiveProcessorCount;
};
inline uint64_t FileTime(FILETIME value) noexcept {return (uint64_t(value.dwHighDateTime)<<32)|value.dwLowDateTime;}
struct Endpoint {
    bool present=false,timesOk=false,qpcBeginOk=false,qpcEndOk=false,logicalOk=false;
    DWORD pid=0,logical=0,timesError=0,qpcBeginError=0,qpcEndError=0,logicalError=0;
    uint64_t creation=0,kernel100ns=0,user100ns=0;
    int64_t qpcBegin=0,qpcEnd=0;
    bool Valid() const noexcept {
        return present&&timesOk&&qpcBeginOk&&qpcEndOk&&logicalOk&&pid&&creation&&logical&&qpcEnd>=qpcBegin;
    }
};
struct Interval {
    bool valid=false;
    const char* reason="missing_endpoint";
    double cpuSeconds=0,wallSeconds=0,wallLowerSeconds=0,wallUpperSeconds=0,oneCorePercent=0,machinePercent=0;
};
inline Interval ComputeInterval(const Endpoint& begin,const Endpoint& end,int64_t frequency) noexcept {
    Interval result;
    if(!begin.present||!end.present)return result;
    if(!begin.Valid()||!end.Valid()){result.reason="endpoint_query_failed_or_invalid";return result;}
    if(begin.pid!=end.pid||begin.creation!=end.creation){result.reason="process_identity_changed";return result;}
    if(begin.logical!=end.logical){result.reason="logical_processor_count_changed";return result;}
    if(frequency<=0||end.qpcBegin<=begin.qpcEnd){result.reason="clock_order_or_frequency_invalid";return result;}
    if(end.kernel100ns<begin.kernel100ns||end.user100ns<begin.user100ns){result.reason="cpu_counter_regressed";return result;}
    const double beginMid=double(begin.qpcBegin)+double(begin.qpcEnd-begin.qpcBegin)*.5;
    const double endMid=double(end.qpcBegin)+double(end.qpcEnd-end.qpcBegin)*.5;
    result.cpuSeconds=(double(end.kernel100ns-begin.kernel100ns)+double(end.user100ns-begin.user100ns))/10000000.;
    result.wallSeconds=(endMid-beginMid)/double(frequency);
    result.wallLowerSeconds=double(end.qpcBegin-begin.qpcEnd)/double(frequency);
    result.wallUpperSeconds=double(end.qpcEnd-begin.qpcBegin)/double(frequency);
    if(result.wallSeconds<=0){result.reason="clock_interval_not_positive";return result;}
    result.oneCorePercent=100.*result.cpuSeconds/result.wallSeconds;
    result.machinePercent=result.oneCorePercent/double(begin.logical);
    result.valid=true;result.reason="ok";return result;
}
struct Recorder {
    Endpoint endpoints[PointCount]{};
    void Reset() noexcept {for(auto& endpoint:endpoints)endpoint={};}
    const Endpoint& Get(Point point) const noexcept {return endpoints[static_cast<unsigned>(point)];}
    bool Sample(Point point,const Operations& operations=Operations{}) noexcept {
        const DWORD savedError=GetLastError();
        const auto index=static_cast<unsigned>(point);
        if(index>=PointCount||endpoints[index].present){SetLastError(savedError);return false;}
        Endpoint endpoint;endpoint.present=true;endpoint.pid=GetCurrentProcessId();
        LARGE_INTEGER begin{},end{};FILETIME creation{},exit{},kernel{},user{};
        endpoint.qpcBeginOk=operations.qpc(&begin)!=FALSE;
        if(endpoint.qpcBeginOk)endpoint.qpcBegin=begin.QuadPart;else endpoint.qpcBeginError=GetLastError();
        endpoint.timesOk=operations.times(GetCurrentProcess(),&creation,&exit,&kernel,&user)!=FALSE;
        if(endpoint.timesOk){endpoint.creation=FileTime(creation);endpoint.kernel100ns=FileTime(kernel);endpoint.user100ns=FileTime(user);}
        else endpoint.timesError=GetLastError();
        endpoint.logical=operations.processors(ALL_PROCESSOR_GROUPS);endpoint.logicalOk=endpoint.logical!=0;
        if(!endpoint.logicalOk)endpoint.logicalError=GetLastError();
        endpoint.qpcEndOk=operations.qpc(&end)!=FALSE;
        if(endpoint.qpcEndOk)endpoint.qpcEnd=end.QuadPart;else endpoint.qpcEndError=GetLastError();
        endpoints[index]=endpoint;SetLastError(savedError);return endpoint.Valid();
    }
    // The file is still valid evidence when an API failed. Each unavailable
    // raw value is blank, with a separate presence/success/error ledger.
    bool WriteCsv(FILE* file) const noexcept {
        if(!file)return false;
        fprintf(file,"endpoint,present,valid,pid,creation_filetime,qpc_begin,qpc_end,kernel_100ns,user_100ns,logical_processors,times_ok,times_error,qpc_begin_ok,qpc_begin_error,qpc_end_ok,qpc_end_error,logical_ok,logical_error\n");
        for(unsigned index=0;index<PointCount;++index){
            const auto& value=endpoints[index];
            fprintf(file,"%s,%u,%u,",Name(static_cast<Point>(index)),value.present?1:0,value.Valid()?1:0);
            if(value.present)fprintf(file,"%lu",value.pid);fputc(',',file);
            if(value.timesOk)fprintf(file,"%llu",static_cast<unsigned long long>(value.creation));fputc(',',file);
            if(value.qpcBeginOk)fprintf(file,"%lld",static_cast<long long>(value.qpcBegin));fputc(',',file);
            if(value.qpcEndOk)fprintf(file,"%lld",static_cast<long long>(value.qpcEnd));fputc(',',file);
            if(value.timesOk)fprintf(file,"%llu",static_cast<unsigned long long>(value.kernel100ns));fputc(',',file);
            if(value.timesOk)fprintf(file,"%llu",static_cast<unsigned long long>(value.user100ns));fputc(',',file);
            if(value.logicalOk)fprintf(file,"%lu",value.logical);fputc(',',file);
            fprintf(file,"%u,%lu,%u,%lu,%u,%lu,%u,%lu\n",value.timesOk?1:0,value.timesError,value.qpcBeginOk?1:0,value.qpcBeginError,value.qpcEndOk?1:0,value.qpcEndError,value.logicalOk?1:0,value.logicalError);
        }
        return ferror(file)==0;
    }
};
}
