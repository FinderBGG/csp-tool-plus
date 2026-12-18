#pragma once
#include "SharedGpuRequest.h"
#include "ResidentTexture.h"
#include "PublishedGpuInterval.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <type_traits>
#include <immintrin.h>

namespace BrushLabSharedGpu {
using ScalarFunction = Pixel(*)(const Job&, const Row&, size_t, Pixel);
using Clock = std::chrono::steady_clock;
enum class Route { Bypass, Refused, Published };
struct Attempt {
    Route route = Route::Bypass;
    Snapshot command;
    uint64_t generation = 0;
    BrushLabOwnerField::Input field;

    bool Matches(uint64_t region) const noexcept {
        if (!command && !field) return false;
        const auto stamp=field ? field->Stamp() : command->Stamp();
        return stamp.stroke==region && stamp.generation==generation;
    }
    Snapshot ForCpu(const Job& job) const {
        if (command) return command;
        if (!field || field->Pixels()!=job.before.size()) return {};
        // A fallback takes its own pixels while this callback still owns the job.
        return Command::CopyFieldForCpu(field->Source(),field->Rows(),job.before,field->Stamp(),field->Sequence());
    }
};
struct Counters {
    std::atomic<uint64_t> captured{0}, submitted{0}, published{0}, publishedPixels{0},
        textureInputBytes{0}, tipCopiedBytes{0}, paperCopiedBytes{0}, tipReuses{0}, paperReuses{0},
        snapshotRows{0}, snapshotPixels{0}, snapshotReusedPixels{0}, snapshotSkippedPixels{0},
        rowPixelCopiedBytes{0}, timeouts{0}, busyBypass{0}, unreadyBypass{0}, cooldownBypass{0},
        captureRefused{0}, stale{0}, deviceErrors{0}, mismatches{0}, firstChecks{0}, lateDiscarded{0},
        fieldCaptured{0}, fieldCalculated{0}, fieldPublished{0}, fieldPublishedPixels{0},
        fieldCompactCaptures{0}, fieldCompactRows{0},
        fieldPayloadBytes{0}, fieldDeclined{0}, fieldCopyOnFallback{0}, fieldFallbackPixels{0},
        fieldMissZeroBefore{0}, fieldMissNotFixedPaper{0}, fieldMissPaperless{0},
        fieldMissNotFullNormal{0}, fieldMissWidthGt128{0}, fieldMissInvalidAlpha{0},
        preparationSamples{0}, preparedBeforeWorkerEnd{0}, preparationOverlappedWorker{0},
        preparationOverlappedReadback{0},
        cpuFromShared{0}, cpuFromSharedPixels{0};
};

struct RegionPaperTotals {
    uint64_t contentChecks=0, matches=0, sizeChanges=0, reusedBytes=0, copiedBytes=0;

    uint64_t first=0,owner=0,compact=0,wide=0,mixed=0,differentSize=0;
    uint64_t compactBytes=0,wideBytes=0,mixedBytes=0,ownerBytes=0;
    void RecordSource(const Resources::CopyStats& work,size_t pixels) noexcept {
        using Check=Resources::PaperCheck;
        switch (work.paperCheck) {
        case Check::First: ++first; break;
        case Check::Owner: ++owner; ownerBytes+=pixels*sizeof(uint32_t); break;
        case Check::Compact: ++compact; compactBytes+=work.comparisonBytes; break;
        case Check::Wide: ++wide; wideBytes+=work.comparisonBytes; break;
        case Check::Mixed: ++mixed; mixedBytes+=work.comparisonBytes; break;
        case Check::DifferentSize: ++differentSize; break;
        }
    }

    void Record(RegionPaperDecision decision, size_t bytes) noexcept {
        switch (decision) {
        case RegionPaperDecision::EqualContent:
            ++contentChecks;
            ++matches;
            reusedBytes += bytes;
            break;
        case RegionPaperDecision::ContentChanged:
            ++contentChecks;
            copiedBytes += bytes;
            break;
        case RegionPaperDecision::SizeChanged:
            ++sizeChanges;
            copiedBytes += bytes;
            break;
        case RegionPaperDecision::NotApplicable:
            break;
        }
    }
};

template<class Driver> class Service {
    using TextureReader = TexturePairStats (*)(const Driver&) noexcept;
    using MeasuredCalculation = std::vector<Pixel> (*)(Driver&,const Snapshot&,GpuBatchStages&);
    using FieldReader = BrushLabOwnerField::Result (*)(Driver&,const BrushLabOwnerField::Input&,GpuBatchStages*);
    template<class T, class = void> struct HasDisableFieldFormats : std::false_type {};
    template<class T> struct HasDisableFieldFormats<T, std::void_t<decltype(std::declval<T&>().DisableFieldFormats(uint32_t{}))>> : std::true_type {};
    static void ApplyDisabledFieldFormats(Driver& d, uint32_t mask) noexcept {
        if constexpr (HasDisableFieldFormats<Driver>::value) {
            d.DisableFieldFormats(mask);
        } else {
            (void)d; (void)mask;
        }
    }
    static bool IsRecoverableDeviceError(long hr) noexcept {
        return hr == static_cast<long>(0x887A0005L) || // DXGI_ERROR_DEVICE_REMOVED
               hr == static_cast<long>(0x887A0006L) || // DXGI_ERROR_DEVICE_HUNG
               hr == static_cast<long>(0x887A0007L) || // DXGI_ERROR_DEVICE_RESET
               hr == static_cast<long>(0x887A0020L) || // DXGI_ERROR_DRIVER_INTERNAL_ERROR
               hr == static_cast<long>(0x80070102L);   // HRESULT_FROM_WIN32(WAIT_TIMEOUT)
    }
    struct Session {
        static constexpr unsigned MaxRebuilds = 3;
        static constexpr uint32_t DisableCoverage16Bit = 1u;
        static constexpr uint32_t DisableMixed24Bit = 2u;
        explicit Session(uint64_t serial) : id(serial) {}
        const uint64_t id;
        std::atomic<bool> retired{false}, checked{false};
        std::atomic<uint32_t> disabledFieldFormats{0};
        RequestCache cache; // Exclusively reserved by a single submitting owner during capture.
        bool ready = false, fault = false, fieldAvailable = true;
        bool needsRebuild = false, rebuildQueued = false;
        unsigned failures = 0, rebuilds = 0;
        Clock::time_point retryAfter{};
    };
    struct Request {
        std::shared_ptr<Session> session;
        std::shared_ptr<BrushLabOwnerField::WordPool> wordPool;
        Snapshot command;
        BrushLabOwnerField::Input field;
        BrushLabOwnerField::Result fieldReply;
        std::vector<Pixel> result;
        uint64_t Sequence() const noexcept { return field ? field->Sequence() : command->Sequence(); }
        size_t Pixels() const noexcept { return field ? field->Pixels() : command->Pixels(); }
        Clock::time_point ownerDeadline{};
        GpuBatchStages* stages = nullptr;
        bool calculated = false;
        bool fixedPaper = false;
        ReadbackPath readback=ReadbackPath::Unreported;
        PixelTransfer transfer{};
        std::atomic<bool> done{false}, cancelled{false}, discarded{false};
        Request(std::shared_ptr<Session> s, std::shared_ptr<BrushLabOwnerField::WordPool> pool, PreparedRequest& input)
            : session(std::move(s)), wordPool(std::move(pool)), command(std::move(input.command)), field(std::move(input.field)) {}
        ~Request() {
            if (wordPool && fieldReply && fieldReply->words.capacity())
                wordPool->Return(std::move(fieldReply->words));
        }
    };
    // Only the selected requests allocate space for the timeline.
    struct SampledRequest : Request {
        GpuBatchStages sample;
        SampledRequest(std::shared_ptr<Session> owner, std::shared_ptr<BrushLabOwnerField::WordPool> pool, PreparedRequest& input)
            : Request(std::move(owner), std::move(pool), input) { this->stages=&sample; }
    };
    struct Core {
        Core(TextureReader reader,MeasuredCalculation measured,FieldReader field,Clock::duration cooldown)
            : readTextures(reader),measure(measured),readField(field),rebuildCooldown(cooldown) {}
        const TextureReader readTextures;
        const MeasuredCalculation measure;
        const FieldReader readField;
        const Clock::duration rebuildCooldown;
        std::shared_ptr<BrushLabOwnerField::WordPool> fieldWords = std::make_shared<BrushLabOwnerField::WordPool>();
        CompletedTextureWork textureWork;
        RegionPaperTotals regionPaper;
        std::mutex observationMutex;
        AdjacentSampledFields adjacent;
        std::mutex mutex;
        std::condition_variable wake;
        std::shared_ptr<Session> current;
        std::shared_ptr<Request> queued;
        bool running = false, busy = false;
        uint64_t nextSession = 0;
        std::atomic<uint64_t> activeId{0};
        Counters counts;
    };
    std::shared_ptr<Core> core_;

    static void Discard(Core& core, Request& r) noexcept {
        if (r.done.load(std::memory_order_seq_cst) && r.calculated && !r.discarded.exchange(true, std::memory_order_acq_rel))
            ++core.counts.lateDiscarded;
    }
    static void Retire(Core& c, Request& r) noexcept {
        r.cancelled.store(true, std::memory_order_seq_cst);
        Discard(c, r);
    }
    static void TimeoutLocked(Core& c, Session& s,uint64_t& observedPhase) noexcept {
        ++observedPhase;
        ++c.counts.timeouts;
        if (++s.failures >= 8) {
            s.failures = 0;
            s.retryAfter = Clock::now()+std::chrono::milliseconds(150);
        }
    }
    static void RunWorker(std::shared_ptr<Core> c) noexcept {
        std::unique_ptr<Driver> device;
        TexturePairStats previousTextures{};
        std::shared_ptr<Session> bound;
        for (;;) {
            std::shared_ptr<Request> r;
            std::shared_ptr<Session> desired;
            bool rebuild = false;
            {
                std::unique_lock<std::mutex> guard(c->mutex);
                c->wake.wait(guard, [&]{
                    return c->queued || !c->current || c->current != bound ||
                           (c->current == bound && bound->rebuildQueued);
                });
                r = std::move(c->queued);
                desired = c->current;
                if (!r && desired && desired == bound && bound->rebuildQueued) {
                    bound->rebuildQueued = false;
                    rebuild = true;
                }
            }
            if (!r) {
                {std::lock_guard<std::mutex> sampleGuard(c->observationMutex);c->adjacent.End();}
                device.reset(); // GPU creation, destruction and execution all use this thread.
                bound = desired;
                if (!bound) {
                    std::lock_guard<std::mutex> guard(c->mutex);
                    if (c->current || c->queued) continue;
                    c->running = false;
                    return;
                }
                if (bound->retired.load(std::memory_order_seq_cst)) continue;
                bool recoverableCreate = false;
                try {
                    device = std::make_unique<Driver>();
                    // The constructor primes this device with a private synthetic batch.
                    const uint32_t disabledFormats = bound->disabledFieldFormats.load(std::memory_order_acquire);
                    if (disabledFormats) ApplyDisabledFieldFormats(*device, disabledFormats);
                    if (c->readTextures) previousTextures = c->readTextures(*device);
                } catch (long hr) {
                    ++c->counts.deviceErrors;
                    device.reset();
                    recoverableCreate = IsRecoverableDeviceError(hr);
                } catch (...) {
                    ++c->counts.deviceErrors;
                    device.reset();
                }
                std::lock_guard<std::mutex> guard(c->mutex);
                if (c->current == bound) {
                    if (device) {
                        bound->ready = true;
                        bound->fault = false;
                        bound->needsRebuild = false;
                        if (rebuild) bound->checked.store(false, std::memory_order_release);
                    } else if (recoverableCreate && bound->rebuilds < Session::MaxRebuilds) {
                        ++bound->rebuilds;
                        bound->ready = false;
                        bound->needsRebuild = true;
                        bound->retryAfter = Clock::now() + c->rebuildCooldown;
                    } else {
                        bound->ready = false;
                        bound->fault = true;
                        bound->needsRebuild = false;
                    }
                }
                continue;
            }
            bool error = false;
            bool recoverable = false;
            bool ranDevice = false;
            if (device && bound == r->session && !bound->retired.load(std::memory_order_seq_cst) &&
                !r->cancelled.load(std::memory_order_seq_cst)) {
                try {
                    OwnerReadbackDeadline readbackLimit(r->ownerDeadline, &r->cancelled);
                    if (r->stages) r->stages->Stamp(GpuBatchStages::WorkerBegin);
                    if (Clock::now() < r->ownerDeadline && !r->cancelled.load(std::memory_order_seq_cst)) {
                        const uint32_t disabledFormats = bound->disabledFieldFormats.load(std::memory_order_acquire);
                        if (disabledFormats) ApplyDisabledFieldFormats(*device, disabledFormats);
                        ranDevice = true;
                        if (r->field) {
                            auto scratchWords = c->fieldWords->Take();
                            BrushLabOwnerField::WordBufferScope wordScope(&scratchWords);
                            r->fieldReply=c->readField(*device,r->field,r->stages);
                            if (scratchWords.capacity()) c->fieldWords->Return(std::move(scratchWords));
                            r->calculated=r->fieldReply.has_value();
                            if (r->calculated) ++c->counts.fieldCalculated;
                        } else {
                            r->result=r->stages ? c->measure(*device,r->command,*r->stages) : device->Calculate(r->command);
                            r->calculated=!r->result.empty();
                        }
                    }
                    if (r->stages) r->stages->Stamp(GpuBatchStages::WorkerEnd);
                } catch (long hr) {
                    ++c->counts.deviceErrors;
                    error = true;
                    recoverable = IsRecoverableDeviceError(hr);
                    device.reset();
                } catch (...) {
                    ++c->counts.deviceErrors;
                    error = true;
                    device.reset();
                }
            }
            {
                std::lock_guard<std::mutex> guard(c->mutex);
                if (r->calculated && device && c->readTextures) {
                    const auto current = c->readTextures(*device);
                    r->fixedPaper = current.lastFixedPaper;
                    r->readback=current.lastReadback;
                    c->textureWork.calculatedReadbacks.Record(r->readback);
                    r->transfer=current.lastTransfer;
                    const size_t count = r->field ? r->field->Pixels() : r->result.size();
                    c->textureWork.calculatedTransfers.Record(r->transfer,count);
                    c->textureWork.calculatedPrograms.Record(r->fixedPaper,count);
                    c->textureWork.planes.tip.AddDifference(previousTextures.tip,current.tip);
                    c->textureWork.planes.paper.AddDifference(previousTextures.paper,current.paper);
                    ++c->textureWork.completed;
                    previousTextures = current;
                } else if (ranDevice && device && c->readTextures) {
                    previousTextures = c->readTextures(*device);
                }
                if (error) {
                    r->session->ready = false;
                    if (recoverable && r->session->rebuilds < Session::MaxRebuilds) {
                        ++r->session->rebuilds;
                        r->session->needsRebuild = true;
                        r->session->retryAfter = Clock::now() + c->rebuildCooldown;
                    } else {
                        r->session->fault = true;
                        r->session->needsRebuild = false;
                    }
                }
                c->busy = false;
                r->done.store(true, std::memory_order_seq_cst);
            }
            if (r->cancelled.load(std::memory_order_seq_cst) || r->session->retired.load(std::memory_order_seq_cst))
                Discard(*c, *r);
            // The owner has already been signalled. Only one worker can change the pending pair.
            // A status reader takes this separate lock; no comparison holds the submission mutex.
            if(c->readTextures && (c->adjacent.Pending() || GpuStageTotals::Select(r->Sequence()))) {
                std::lock_guard<std::mutex> sampleGuard(c->observationMutex);
                if(r->session->retired.load(std::memory_order_seq_cst) || bound!=r->session)c->adjacent.End();
                else if(r->field)c->adjacent.Observe(*r->field,r->calculated && r->transfer.sampledField);
                else c->adjacent.Observe(*r->command,r->calculated && r->transfer.sampledField);
            }
        }
    }
    static bool Exact(const Job& job, const std::vector<Pixel>& output, ScalarFunction scalar) {
        if (!scalar || output.size()!=job.before.size()) return false;
        for (const auto& row : job.rows) {
            for (size_t x=0; x<row.geometry[1]; ++x) {
                const auto at = row.geometry[0]+x;
                const auto value = scalar(job, row, x, job.before[at]);
                if (value.alpha!=output[at].alpha || value.rgb!=output[at].rgb) return false;
            }
        }
        return true;
    }
public:
    explicit Service(TextureReader reader = nullptr,MeasuredCalculation measured = nullptr,FieldReader field=nullptr,
                     Clock::duration rebuildCooldown = std::chrono::seconds(2))
        : core_(std::make_shared<Core>(reader,measured,field,rebuildCooldown)) {}
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;
    ~Service() { SetEnabled(false); }

    // Never join or initialize a GPU from the UI, an owner callback or DllMain.
    // A single live worker drains abandoned inputs and observes the newest generation.
    void SetEnabled(bool on) noexcept {
        auto c = core_;
        {
            std::lock_guard<std::mutex> guard(c->mutex);
            if (c->current) c->current->retired.store(true, std::memory_order_seq_cst);
            c->current.reset();
            c->activeId.store(0, std::memory_order_release);
            if (on && c->nextSession != UINT64_MAX) {
                try {
                    c->current = std::make_shared<Session>(++c->nextSession);
                    if (!c->running) {
                        std::thread(RunWorker, c).detach();
                        c->running = true;
                    }
                    c->activeId.store(c->current->id, std::memory_order_release);
                } catch (...) {
                    c->current.reset();
                    ++c->counts.deviceErrors;
                }
            }
        }
        c->wake.notify_one();
    }
    bool Current(uint64_t id) const noexcept {
        return id && core_->activeId.load(std::memory_order_acquire)==id;
    }
    bool Ready() const noexcept {
        std::lock_guard<std::mutex> guard(core_->mutex);
        return core_->current && core_->current->ready && !core_->current->fault;
    }
    bool Stopped() const noexcept {
        std::lock_guard<std::mutex> guard(core_->mutex);
        return !core_->running;
    }
    const Counters& GetStats() const noexcept { return core_->counts; }
    CompletedTextureWork TextureWork() const noexcept {
        CompletedTextureWork result;
        {std::lock_guard<std::mutex> guard(core_->mutex);result=core_->textureWork;}
        {std::lock_guard<std::mutex> sampleGuard(core_->observationMutex);result.adjacent=core_->adjacent.Totals();}
        return result;
    }
    RegionPaperTotals RegionPapers() const noexcept {
        std::lock_guard<std::mutex> guard(core_->mutex);
        return core_->regionPaper;
    }
    void RecordFieldCpuCopy(size_t pixels) noexcept {
        ++core_->counts.fieldCopyOnFallback;
        core_->counts.fieldFallbackPixels += pixels;
    }
    void RecordCpu(size_t pixels) noexcept {
        ++core_->counts.cpuFromShared;
        core_->counts.cpuFromSharedPixels += pixels;
    }

    Attempt Try(const Job& job, std::vector<Pixel>& output, uint64_t region, unsigned budget,
                ScalarFunction scalar) noexcept {
        if (!region || budget < 250 || budget > 5000 || !core_->activeId.load(std::memory_order_acquire)) return {};
        auto& c = *core_;
        const auto began = Clock::now();
        const auto limit = began+std::chrono::microseconds(budget);
        std::shared_ptr<Session> session;
        bool allowField=false, wakeRebuild=false, claimed=false;
        {
            std::unique_lock<std::mutex> guard(c.mutex, std::try_to_lock);
            if (!guard) { ++c.counts.busyBypass; return {}; }
            session = c.current;
            if (!session || session->fault) { ++c.counts.unreadyBypass; return {}; }
            if (!session->ready) {
                if (session->needsRebuild) {
                    if (Clock::now() < session->retryAfter) { ++c.counts.cooldownBypass; return {}; }
                    if (!session->rebuildQueued && !c.busy) {
                        session->rebuildQueued = true;
                        wakeRebuild = true;
                    }
                }
                ++c.counts.unreadyBypass;
            } else if (Clock::now() < session->retryAfter) {
                ++c.counts.cooldownBypass;
            } else if (c.busy) {
                ++c.counts.busyBypass;
            } else {
                allowField=c.readField && session->fieldAvailable && RegionScope::Current()==region;
                c.busy = true;
                claimed = true;
            }
        }
        if (wakeRebuild) c.wake.notify_one();
        if (!claimed) return {};
        std::shared_ptr<Request> r;
        auto paperDecision = RegionPaperDecision::NotApplicable;
        Resources::CopyStats paperWork;
        try {
            // Each private region starts a fresh command and tip. Only fully
            // matched private paper bytes can carry over to the next region.
            const auto n = c.counts.captured.load(std::memory_order_relaxed);
            auto captured = session->cache.Capture(job, {1,1,region,session->id}, n,allowField);
            if (c.measure && GpuStageTotals::Select(n)) {
                r = std::make_shared<SampledRequest>(session,c.fieldWords,captured);
                r->stages->Stamp(GpuBatchStages::OwnerBegin,began);
            } else {
                r = std::make_shared<Request>(session,c.fieldWords,captured);
            }
            paperDecision = captured.regionPaper;
            paperWork = captured.planeCopies;
            ++c.counts.captured;
            c.counts.textureInputBytes += (job.tip.size()+job.paper.size())*sizeof(uint32_t);
            c.counts.snapshotRows += job.rows.size();
            if (r->field) {
                ++c.counts.fieldCaptured;
                const auto& rows=r->field->Rows();
                c.counts.rowPixelCopiedBytes += rows.CapturedBytes();
                if (rows.Shared()) {
                    ++c.counts.fieldCompactCaptures;
                    c.counts.fieldCompactRows += rows.size();
                }
            } else {
                switch (captured.fieldMiss) {
                case FieldMissReason::ZeroBefore: c.counts.fieldMissZeroBefore.fetch_add(1, std::memory_order_relaxed); break;
                case FieldMissReason::NotFixedPaper: c.counts.fieldMissNotFixedPaper.fetch_add(1, std::memory_order_relaxed); break;
                case FieldMissReason::Paperless: c.counts.fieldMissPaperless.fetch_add(1, std::memory_order_relaxed); break;
                case FieldMissReason::NotFullNormal: c.counts.fieldMissNotFullNormal.fetch_add(1, std::memory_order_relaxed); break;
                case FieldMissReason::WidthGt128: c.counts.fieldMissWidthGt128.fetch_add(1, std::memory_order_relaxed); break;
                case FieldMissReason::InvalidAlpha: c.counts.fieldMissInvalidAlpha.fetch_add(1, std::memory_order_relaxed); break;
                case FieldMissReason::None: break;
                }
                c.counts.snapshotPixels += job.before.size();
                c.counts.snapshotReusedPixels += captured.pixelCopies.reusedPixels;
                c.counts.snapshotSkippedPixels += captured.pixelCopies.skippedPixels;
                c.counts.rowPixelCopiedBytes += r->command->SnapshotBytes() - captured.pixelCopies.skippedPixels*sizeof(Pixel);
            }
            c.counts.tipCopiedBytes += captured.planeCopies.tipBytes;
            c.counts.paperCopiedBytes += captured.planeCopies.paperBytes;
            c.counts.tipReuses += captured.planeCopies.tipReused;
            c.counts.paperReuses += captured.planeCopies.paperReused;
        } catch (...) {
            std::lock_guard<std::mutex> guard(c.mutex);
            c.busy = false;
            ++c.counts.captureRefused;
            return {};
        }
        Attempt refused{Route::Refused, r->command, session->id, r->field};
        {
            std::lock_guard<std::mutex> guard(c.mutex);
            if (r->stages) ++c.textureWork.phases.selected;
            c.regionPaper.RecordSource(paperWork,job.paper.size());
            c.regionPaper.Record(paperDecision,job.paper.size()*sizeof(uint32_t));
            if (c.current != session || session->fault) { c.busy = false; ++c.counts.stale; return refused; }
            if (Clock::now() >= limit) { c.busy = false; TimeoutLocked(c,*session,c.textureWork.deadlines.beforeQueue); return refused; }
            if (r->stages) r->stages->Stamp(GpuBatchStages::Queued);
            r->ownerDeadline=limit;
            c.queued = r;
            ++c.counts.submitted;
        }
        c.wake.notify_one();
        // No user or host callback runs from here to BlendPrepared. Only this caller
        // can access its private input pixels and unpublished destination storage.
        BrushLabOwnerField::Reply::OwnerBuffer fieldBuffer(job.before, r->field ? &output : nullptr);
        Clock::time_point prepareBegin{},prepareEnd{};
        if (r->field && !session->retired.load(std::memory_order_seq_cst) && Clock::now()<limit) {
            if (r->stages) prepareBegin=Clock::now();
            fieldBuffer.Prepare();
            if (r->stages) prepareEnd=Clock::now();
            if (!fieldBuffer.ready) {
                Retire(c,*r);
                std::lock_guard<std::mutex> guard(c.mutex);
                ++c.counts.fieldDeclined;
                return refused;
            }
        }
        while (!r->done.load(std::memory_order_acquire)) {
            if (session->retired.load(std::memory_order_seq_cst) || Clock::now() >= limit) {
                Retire(c,*r);
                std::lock_guard<std::mutex> guard(c.mutex);
                if (c.current != session) ++c.counts.stale;
                else {
                    // Observe ownership under the existing lock. The worker may have finished after the first deadline observation.
                    auto& d=c.textureWork.deadlines;
                    if(c.queued==r)TimeoutLocked(c,*session,d.stillQueued);
                    else if(r->done.load(std::memory_order_seq_cst))TimeoutLocked(c,*session,d.doneByLock);
                    else TimeoutLocked(c,*session,d.workerClaimed);
                }
                return refused;
            }
            _mm_pause();
        }
        if (r->stages) r->stages->Stamp(GpuBatchStages::OwnerSawDone);
        size_t fieldWordBytes = 0;
        if (r->field) {
            // No frame, Job, destination pointer or CPU fallback is accessible to the device worker.
            // Only this synchronous owner blends a returned field, into private output.
            using Status=BrushLabOwnerField::BlendStatus;
            Status status=Status::Invalid;
            const auto replyFormat=r->fieldReply ? r->fieldReply->format : BrushLabOwnerField::Format::Wide32;
            try {
                if (r->calculated && Current(session->id) && RegionScope::Current()==region)
                    status=r->fieldReply->BlendPrepared(r->field,{1,1,region,session->id},r->Sequence(),limit,fieldBuffer,
                                                        r->stages ? &r->stages->fieldGroups : nullptr);
            } catch (...) { status=Status::Invalid; }
            if (r->fieldReply) {
                fieldWordBytes=r->fieldReply->words.size();
                c.fieldWords->Return(std::move(r->fieldReply->words));
            }
            if (status!=Status::Ready) {
                std::lock_guard<std::mutex> guard(c.mutex);
                ++c.counts.fieldDeclined;
                if (c.current!=session || RegionScope::Current()!=region) ++c.counts.stale;
                else if (session->fault || session->needsRebuild) {
                    // Device reset/fault was already recorded by RunWorker; preserve fieldAvailable across recovery.
                } else if (status==Status::Expired || Clock::now()>=limit)
                    TimeoutLocked(c,*session,c.textureWork.deadlines.beforePublication);
                else if (status==Status::BufferUnavailable) {
                    // Transient allocation failure: do not disable fieldAvailable or count as mismatch.
                } else if (status==Status::BadSampleWord && r->calculated) {
                    if (replyFormat==BrushLabOwnerField::Format::Coverage16) {
                        if (session->disabledFieldFormats.fetch_or(Session::DisableCoverage16Bit,std::memory_order_acq_rel) & Session::DisableCoverage16Bit) {
                            session->fieldAvailable=false;
                            ++c.counts.mismatches;
                        }
                    } else if (replyFormat==BrushLabOwnerField::Format::Mixed24) {
                        if (session->disabledFieldFormats.fetch_or(Session::DisableMixed24Bit,std::memory_order_acq_rel) & Session::DisableMixed24Bit) {
                            session->fieldAvailable=false;
                            ++c.counts.mismatches;
                        }
                    } else {
                        session->fieldAvailable=false;
                        ++c.counts.mismatches;
                    }
                } else {
                    session->fieldAvailable=false;
                    if (r->calculated) ++c.counts.mismatches;
                }
                Retire(c,*r);
                return refused;
            }
        } else if (!r->calculated) {
            std::lock_guard<std::mutex> guard(c.mutex);
            if (c.current==session && !session->fault && !session->needsRebuild && Clock::now()>=limit)
                TimeoutLocked(c,*session,c.textureWork.deadlines.beforePublication);
            return refused;
        }
        auto& candidate = r->field ? fieldBuffer.result : r->result;
        bool valid = candidate.size()==r->Pixels();
        const auto gpuCompleted = Clock::now();
        const bool first = !session->checked.load(std::memory_order_acquire);
        if (valid && first) {
            ++c.counts.firstChecks;
            try { valid = Exact(job, candidate, scalar); } catch (...) { valid = false; }
        }
        // Original Batch independently range-checks output before native writes.
        // OwnerField outputs are proven in [0, 65535] by SampleComposite; check non-field outputs here.
        if (valid && !r->field) valid = BrushLabOwned::CommandValidationDetail::ValidBeforeAlpha(candidate.data(),candidate.size());
        std::lock_guard<std::mutex> guard(c.mutex);
        if (c.current != session || session->fault || (r->field && RegionScope::Current()!=region)) {
            ++c.counts.stale; Retire(c,*r); return refused;
        }
        if (!valid) {
            ++c.counts.mismatches;
            session->fault = true;
            session->ready = false;
            session->needsRebuild = false;
            return refused;
        }
        if (first) session->checked.store(true, std::memory_order_release);
        const auto checked = Clock::now();
        // Do not penalize one-time startup scalar verification against the 750us GPU deadline.
        if ((first ? gpuCompleted : checked) >= limit) { TimeoutLocked(c,*session,c.textureWork.deadlines.beforePublication); Retire(c,*r); return refused; }
        if (r->field) {
            ++c.counts.fieldPublished;
            c.counts.fieldPublishedPixels+=candidate.size();
            c.counts.fieldPayloadBytes+=fieldWordBytes;
            if (r->stages) {
                using Ns=std::chrono::nanoseconds;
                const auto begin=std::chrono::duration_cast<Ns>(prepareBegin.time_since_epoch()).count();
                const auto end=std::chrono::duration_cast<Ns>(prepareEnd.time_since_epoch()).count();
                const auto& marks=r->stages->ns;
                const auto overlaps=[&](GpuBatchStages::Mark firstMark,GpuBatchStages::Mark lastMark) {
                    return begin<end && marks[firstMark]>0 && marks[firstMark]<marks[lastMark] && begin<marks[lastMark] && marks[firstMark]<end;
                };
                ++c.counts.preparationSamples;
                if (end<=marks[GpuBatchStages::WorkerEnd]) ++c.counts.preparedBeforeWorkerEnd;
                if (overlaps(GpuBatchStages::WorkerBegin,GpuBatchStages::WorkerEnd)) ++c.counts.preparationOverlappedWorker;
                if (overlaps(GpuBatchStages::Dispatched,GpuBatchStages::Mapped)) ++c.counts.preparationOverlappedReadback;
            }
        }
        session->failures = 0;
        output.swap(candidate);
        BrushLabPublicationTime::Scope::Published(began,checked,output.size());
        if (c.readTextures) {
            c.textureWork.publishedPrograms.Record(r->fixedPaper,output.size());
            c.textureWork.publishedReadbacks.Record(r->readback);
            c.textureWork.publishedTransfers.Record(r->transfer,job.before.size());
        }
        if (r->stages) {
            r->stages->Stamp(GpuBatchStages::PublishCheck,checked);
            c.textureWork.phases.Published(*r->stages,output.size());
        }
        ++c.counts.published;
        c.counts.publishedPixels += output.size();
        return {Route::Published, {}, session->id};
    }
};
}
