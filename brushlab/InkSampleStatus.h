#pragma once
#include "SmallInkCapture.h"
#include <cstdio>
#include <cwchar>

namespace BrushLabInkStatus {
using BrushLabSmallInk::Phase;
using BrushLabSmallInk::Report;

inline bool CanArm(const Report& report) noexcept {
    return report.phase!=Phase::Armed && report.phase!=Phase::Ready && report.phase!=Phase::SaveFailed;
}

inline void Describe(const Report& report,wchar_t (&text)[240]) noexcept {
    const wchar_t* phase=BrushLabSmallInk::PhaseText(report.phase);
    switch(report.phase){
    case Phase::Off:
        wcscpy_s(text,L"有墨小批：未取样");
        break;
    case Phase::Armed:
        swprintf_s(text,L"有墨小批：等待中，已检查 %u 批",report.batches);
        break;
    case Phase::Ready:
    case Phase::Saved:
        swprintf_s(text,L"有墨小批：%s，%u 像素中 %u 个有墨变化",phase,report.pixels,report.ink);
        break;
    case Phase::SaveFailed:
    case Phase::CopyFailed:
        swprintf_s(text,L"有墨小批：%s（系统错误 %lu）",phase,
                   report.phase==Phase::SaveFailed?report.saveError:report.copyError);
        break;
    default:
        swprintf_s(text,L"有墨小批：%s",phase);
        break;
    }
}

inline const char* PhaseName(Phase phase) noexcept {
    switch(phase){
    case Phase::Off:return "off";
    case Phase::Armed:return "armed";
    case Phase::Ready:return "ready";
    case Phase::Saved:return "saved";
    case Phase::BatchLimit:return "batch_limit";
    case Phase::PixelLimit:return "pixel_limit";
    case Phase::TimeLimit:return "time_limit";
    case Phase::CopyFailed:return "copy_failed";
    case Phase::SaveFailed:return "save_failed";
    }
    return "unknown";
}

inline bool Write(FILE* file,const Report& report,bool saveOK) noexcept {
    if(fprintf(file,"\"small_ink_sample\":{\"phase\":\"%s\",\"save_request_ok\":%s,"
               "\"file_saved\":%s,\"batches\":%u,\"compared_pixels\":%u,\"pixels\":%u,\"ink\":%u,"
               "\"cpu_epoch\":%llu,\"generation\":%llu,\"contention_skips_total\":%llu,"
               "\"copy_error\":%lu,\"save_error\":%lu,\"file_name\":\"",
               PhaseName(report.phase),saveOK?"true":"false",report.phase==Phase::Saved?"true":"false",
               report.batches,report.compared,report.pixels,report.ink,report.session,report.generation,
               report.contentionSkipsTotal,report.copyError,report.saveError)<0)return false;
    for(const wchar_t ch:report.fileName){
        if(!ch)break;
        if(ch>=0x20 && ch<=0x7e && ch!=L'"' && ch!=L'\\'){
            if(fputc(static_cast<int>(ch),file)==EOF)return false;
        }else if(fprintf(file,"\\u%04x",static_cast<unsigned>(ch))<0)return false;
    }
    return fputs("\"},",file)>=0;
}
}
