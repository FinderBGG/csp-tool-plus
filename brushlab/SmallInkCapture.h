#pragma once
#include "SmallInkSelector.h"
#include "OwnedBrushCommand.h"
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

namespace BrushLabSmallInk {
enum class Phase { Off, Armed, Ready, Saved, BatchLimit, PixelLimit, TimeLimit, CopyFailed, SaveFailed };
inline const wchar_t* PhaseText(Phase phase) noexcept {
    switch(phase) {
    case Phase::Off: return L"未开启";
    case Phase::Armed: return L"等待有可见变化的小批";
    case Phase::Ready: return L"已取样，待保存";
    case Phase::Saved: return L"样本已保存";
    case Phase::BatchLimit: return L"已达批次数上限，未取到样本";
    case Phase::PixelLimit: return L"已达像素比较上限，未取到样本";
    case Phase::TimeLimit: return L"等待已结束，未取到样本";
    case Phase::CopyFailed: return L"样本复制失败";
    case Phase::SaveFailed: return L"样本保存失败，可重试";
    }
    return L"未知状态";
}
struct Report {
    Phase phase=Phase::Off;
    uint32_t batches=0, compared=0, pixels=0, ink=0;
    uint64_t session=0, generation=0, contentionSkipsTotal=0;
    DWORD copyError=0, saveError=0;
    wchar_t fileName[160]{};
    Counts selected{};
};

class Storage {
    using Job=BrushGpuCompute::Job;
    using Pixel=BrushGpuCompute::Pixel;
    struct Capture {
        std::shared_ptr<const BrushLabOwned::Command> input;
        std::vector<Pixel> returned;
    };
    std::mutex mutex_;
    Selector selector_;
    std::atomic<uint64_t> pending_{0}, skips_{0};
    Report report_;
    Capture capture_;

    void UpdateLocked() noexcept {
        if (report_.phase!=Phase::Armed) return;
        const auto s=selector_.GetStatus();
        report_.batches=s.batches;
        report_.compared=s.compared;
        switch(s.state) {
        case State::BatchLimit: report_.phase=Phase::BatchLimit; break;
        case State::PixelLimit: report_.phase=Phase::PixelLimit; break;
        case State::TimeLimit: report_.phase=Phase::TimeLimit; break;
        default: return;
        }
        pending_.store(0,std::memory_order_release);
    }
    static uint64_t Stamp() noexcept {
        FILETIME t{};
        GetSystemTimeAsFileTime(&t);
        return uint64_t(t.dwHighDateTime)<<32 | t.dwLowDateTime;
    }
    static bool ResourceBounds(const Job& j) noexcept {
        constexpr size_t cap=1024*1024;
        return j.rows.size()<=256 && !j.tip.empty() && !j.paper.empty() &&
               j.tip.size()<=cap && j.paper.size()<=cap-j.tip.size();
    }
    static DWORD WriteNativeFormat(const std::wstring& path,const Capture& c) {
        const auto temp=path+L".part";
        HANDLE file=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return GetLastError();
        DWORD error=ERROR_SUCCESS;
        auto write=[&](const void* data,size_t bytes) noexcept {
            if (error || !bytes) return;
            DWORD count=0;
            if (bytes>MAXDWORD) error=ERROR_ARITHMETIC_OVERFLOW;
            else if (!WriteFile(file,data,static_cast<DWORD>(bytes),&count,nullptr)) error=GetLastError();
            else if (count!=bytes) error=ERROR_WRITE_FAULT;
        };
        const auto src=c.input->Source()->Input();
        const auto& rows=c.input->Rows();
        const auto& before=c.input->Before();
        const uint64_t header[]={0x003938424f4a4c42ull,1,src.tip.size(),src.paper.size(),
                                rows.size(),before.size(),sizeof(BrushGpuCompute::Row),sizeof(Pixel)};
        write(header,sizeof header);
        write(src.tip.data(),src.tip.size()*sizeof(uint32_t));
        write(src.paper.data(),src.paper.size()*sizeof(uint32_t));
        write(rows.data(),rows.size()*sizeof(rows[0]));
        write(before.data(),before.size()*sizeof(Pixel));
        write(c.returned.data(),c.returned.size()*sizeof(Pixel));
        if (!error && !FlushFileBuffers(file)) error=GetLastError();
        if (!CloseHandle(file) && !error) error=GetLastError();
        // No REPLACE_EXISTING: a file from a different capture stays intact.
        if (!error && !MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_WRITE_THROUGH)) error=GetLastError();
        if (error) DeleteFileW(temp.c_str()); // Only the scratch file CREATE_NEW opened above.
        return error;
    }
public:
    explicit Storage(Selector::ReadClock clock=&Selector::Clock::now):selector_(clock){}
    bool Arm(uint64_t epoch) {
        std::lock_guard<std::mutex> lock(mutex_);
        UpdateLocked();
        if (!epoch || report_.phase==Phase::Armed || capture_.input) return false;
        const auto t=selector_.Arm(epoch);
        if (!t.generation) return false;
        report_={};
        report_.session=t.session;
        report_.generation=t.generation;
        report_.phase=Phase::Armed;
        pending_.store(t.generation,std::memory_order_release);
        return true;
    }
    void Stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (report_.phase==Phase::Armed) {
            pending_.store(0,std::memory_order_release);
            UpdateLocked();
            if (report_.phase==Phase::Armed) report_.phase=Phase::Off;
            selector_.Reset();
        }
    }
    uint64_t PendingGeneration() const noexcept {return pending_.load(std::memory_order_acquire);}
    void Observe(uint64_t generation,const Job& job,const std::vector<Pixel>& result) noexcept {
        if (!generation || PendingGeneration()!=generation) return;
        std::unique_lock<std::mutex> lock(mutex_,std::try_to_lock);
        if (!lock.owns_lock()) {skips_.fetch_add(1,std::memory_order_relaxed);return;}
        if (PendingGeneration()!=generation || report_.phase!=Phase::Armed) return;
        const auto decision=selector_.Observe({report_.session,generation},job,result);
        UpdateLocked();
        if (decision.result!=Result::Selected) return;
        pending_.store(0,std::memory_order_release);
        report_.selected=decision.pixels;
        report_.pixels=decision.pixels.compared;
        report_.ink=decision.pixels.ink;
        report_.phase=Phase::CopyFailed;
        try {
            if (!ResourceBounds(job)) {report_.copyError=ERROR_INVALID_DATA;return;}
            for (const auto& pixel:result) if (pixel.alpha>65535) {report_.copyError=ERROR_INVALID_DATA;return;}
            // Use the stock pure owned-data validation; this dedicated one-shot copy
            // does not touch the worker resource cache, command sequence or old slots.
            auto resources=BrushLabOwned::Resources::Copy(1,1,job.tip,job.paper);
            auto input=BrushLabOwned::Command::Copy(std::move(resources),job.rows,job.before,
                                                    {1,1,1,report_.session},0);
            Capture owned{std::move(input),result};
            swprintf_s(report_.fileName,L"owned-ink-job-%lu-%llu-%llu-%llu.bin",
                       GetCurrentProcessId(),Stamp(),report_.session,generation);
            capture_=std::move(owned);
            report_.phase=Phase::Ready;
        }catch(const std::bad_alloc&){report_.copyError=ERROR_NOT_ENOUGH_MEMORY;}
         catch(...){report_.copyError=ERROR_INVALID_DATA;}
    }
    Report Status() {
        std::lock_guard<std::mutex> lock(mutex_);
        UpdateLocked();
        report_.contentionSkipsTotal=skips_.load(std::memory_order_relaxed);
        return report_;
    }
    bool Save(const wchar_t* directory) {
        std::lock_guard<std::mutex> lock(mutex_);
        UpdateLocked();
        if (!capture_.input) return true;
        DWORD error=ERROR_PATH_NOT_FOUND;
        try {
            if (directory && *directory) {
                std::wstring path(directory);
                if (path.back()!=L'\\' && path.back()!=L'/') path+=L'\\';
                path+=report_.fileName;
                error=WriteNativeFormat(path,capture_);
            }
        }catch(const std::bad_alloc&){error=ERROR_NOT_ENOUGH_MEMORY;}
         catch(...){error=ERROR_INVALID_DATA;}
        report_.saveError=error;
        if (error) {report_.phase=Phase::SaveFailed;return false;}
        report_.phase=Phase::Saved;
        capture_={};
        return true;
    }
};
}
