#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace BrushLabSharedGpu {
// One in-flight request owns its marks. Worker writes precede the release-store
// of done. The owner reads them only after its acquire-load has observed done.
struct SampleGroupCounts {
    uint32_t groups=0,zero=0;
    uint32_t eightGroups=0,eightEmpty=0,eightMatching=0;
    uint32_t mixedEightGroups=0,mixedEightEmpty=0;
};
struct GpuBatchStages {
    using Clock = std::chrono::steady_clock;
    enum Mark : size_t {
        OwnerBegin, Queued, WorkerBegin, Uploaded, Dispatched, CopyIssued,
        Mapped, WorkerEnd, OwnerSawDone, PublishCheck, Count
    };
    std::array<int64_t, Count> ns{};
    SampleGroupCounts fieldGroups;
    void Stamp(Mark mark, Clock::time_point time=Clock::now()) noexcept {
        ns[mark]=std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
    }
};

struct GpuStageTotals {
    static constexpr uint64_t Stride=64;
    static constexpr std::array<const char*,GpuBatchStages::Count-1> Labels{
        "capture_to_queue","queue_to_worker","validate_and_upload","bind_dispatch_clear",
        "issue_copy_and_flush","until_map_ready","readback_to_worker_return",
        "worker_return_to_owner_observation","owner_validation_and_lock"
    };
    uint64_t selected=0, measured=0, incomplete=0, pixels=0;
    uint64_t fieldSamples=0, fourGroups=0, zeroGroups=0;
    uint64_t eightSamples=0, eightGroups=0, eightEmpty=0, eightMatching=0;
    uint64_t mixedEightSamples=0,mixedEightGroups=0,mixedEightEmpty=0;
    std::array<uint64_t,GpuBatchStages::Count-1> nanoseconds{};

    void WriteEightGroups(std::FILE* file) const {
        std::fprintf(file,"\"gpu_sampled_eight_groups\":{\"published_samples\":%llu,\"groups\":%llu,"
                     "\"all_zero\":%llu,\"matching_nonempty\":%llu,\"four_pixel_fallback\":%llu},",
                     eightSamples,eightGroups,eightEmpty,eightMatching,eightGroups-eightEmpty-eightMatching);
        std::fprintf(file,"\"gpu_mixed_gray24_groups\":{\"published_samples\":%llu,\"groups\":%llu,\"all_zero\":%llu},",
                     mixedEightSamples,mixedEightGroups,mixedEightEmpty);
    }

    static bool Select(uint64_t captureSequence) noexcept {
        return captureSequence % Stride == 0;
    }
    // The totals share the service's original publication mutex. A sampled
    // timeout can increase selected but never measured, pixels or elapsed time.
    void Published(const GpuBatchStages& stages,size_t size) noexcept {
        const auto& t=stages.ns;
        if (t[0]<=0) { ++incomplete; return; }
        for (size_t i=1;i<t.size();++i) {
            if (t[i]<t[i-1]) { ++incomplete; return; }
        }
        for (size_t i=0;i<nanoseconds.size();++i)
            nanoseconds[i]+=static_cast<uint64_t>(t[i+1]-t[i]);
        if(stages.fieldGroups.groups) {
            ++fieldSamples;fourGroups+=stages.fieldGroups.groups;zeroGroups+=stages.fieldGroups.zero;
        }
        const auto& field=stages.fieldGroups;
        if(field.eightGroups) {
            ++eightSamples;
            eightGroups+=field.eightGroups;
            eightEmpty+=field.eightEmpty;
            eightMatching+=field.eightMatching;
        }
        if(field.mixedEightGroups) {
            ++mixedEightSamples;
            mixedEightGroups+=field.mixedEightGroups;
            mixedEightEmpty+=field.mixedEightEmpty;
        }
        ++measured;
        pixels+=size;
    }
};
}
