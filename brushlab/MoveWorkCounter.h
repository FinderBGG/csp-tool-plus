#pragma once
#include <array>
#include "TailGeometry.h"
#include "RowAdmissionRecords.h"
#include "SavedReferenceRows.h"
#include "ShortEdgeRows.h"
#include "PublishedGpuInterval.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

// Caller owns one fixed-address session through Stop, Ready and scope teardown.
// Clock::Now() and Clock::Thread() must be noexcept and preserve caller state.
// Use only inside an existing verified Consume and existing synchronous owned
// row calculation. No thread handoff, input, native resources or writer I/O.
namespace BrushMoveWork {

enum class Part : unsigned { ResidentBatch, ResidentScalar, Delegate, Count };
constexpr size_t Parts=static_cast<size_t>(Part::Count);

struct MoveRecord {
    BrushLabPublicationTime::Totals publishedGpu;
    BrushTailGeometry::Samples boundary{};
    BrushRowAdmission::MoveIndex admission{};
    BrushSavedRows::Counts savedReferenceRows{};
    uint64_t sequence{},begin{},end{},span{},residentBatch{},residentScalar{},delegated{};
    uint64_t sampledRowTicks{},sampledPartTicks[Parts]{};
    uint32_t rows{},accepted{},refused{},abnormal{},samples{},sampledParts[Parts]{};
    uint32_t emptyRefusalsAvoided{}, singlePixelSearchesAvoided{};
    uint32_t nestedMoves{},nestedRows{},taintedRows{},excludedSampledRows{};
    bool returned{},cutAtStop{},rowLimit{},partLimit{},diagnosticLimit{},invalidSpan{},invalidCounts{},badClock{},overlappingParts{};
};

template<class Clock,size_t MaxMoves=128,uint32_t Stride=256,uint32_t MaxRows=65536,size_t MaxAdmissionRecords=BrushRowAdmission::SessionCapacity>
class Survey {
    static_assert(MaxMoves>0 && MaxMoves<=65536 && Stride>0 && MaxRows>0 && MaxRows<=65536);
    static_assert(MaxAdmissionRecords>0 && MaxAdmissionRecords<=BrushRowAdmission::SessionCapacity);
    enum : unsigned { Closed=0, Running=1, Writing=2, Fresh=4, Starting=8 };
    std::atomic<unsigned> gate_{Fresh};
    uintptr_t owner_{};
    uint64_t deadline_{},lastSequence_{};
    uint32_t phase_{};
    size_t count_{};
    bool limit_{},sequenceError_{},expired_{};
    std::array<MoveRecord,MaxMoves> records_{};
    uint32_t admissionPhase_{},admissionCount_{};
    std::array<BrushRowAdmission::Record,MaxAdmissionRecords> admissionRecords_{};

    BrushShortEdge::Ledger shortEdges_{};

    static uint64_t Delta(MoveRecord& r,uint64_t start,uint64_t end) noexcept {
        if (end>=start) return end-start;
        r.badClock=true;
        return 0;
    }
    static void IncrementDiagnostic(MoveRecord& r,uint32_t& count) noexcept {
        if (count<std::numeric_limits<uint32_t>::max()) ++count; else r.diagnosticLimit=true;
    }

public:
    Survey()=default;
    Survey(const Survey&)=delete;
    Survey& operator=(const Survey&)=delete;

    bool StartOnOwner(uint64_t durationTicks) noexcept {
        unsigned state=Fresh;
        if (!durationTicks || !gate_.compare_exchange_strong(state,Starting)) return false;
        const auto now=Clock::Now();
        if (durationTicks>std::numeric_limits<uint64_t>::max()-now) {
            gate_.store(Closed,std::memory_order_release);
            return false;
        }
        owner_=Clock::Thread();
        deadline_=now+durationTicks;
        state=Starting;
        return gate_.compare_exchange_strong(state,Running,std::memory_order_release,std::memory_order_relaxed);
    }
    void Stop() noexcept {gate_.fetch_and(Writing,std::memory_order_acq_rel);}
    bool Ready() const noexcept {return gate_.load(std::memory_order_acquire)==Closed;}
    // Read the following only after Ready(), once the initiating StartOnOwner
    // call has returned. Single-use state prevents accidental data aliasing.
    size_t Size() const noexcept {return count_;}
    const MoveRecord* TryRead(size_t i) const noexcept {
        return Ready() && i<count_ ? &records_[i] : nullptr;
    }
    bool MoveLimit() const noexcept {return limit_;}
    bool SequenceError() const noexcept {return sequenceError_;}
    bool Expired() const noexcept {return expired_;}

    const BrushRowAdmission::Record* TryReadAdmission(const MoveRecord& move) const noexcept {
        const auto& a=move.admission;
        return Ready() && a.firstRecord<=admissionCount_ && a.count<=admissionCount_-a.firstRecord
            ? admissionRecords_.data()+a.firstRecord : nullptr;
    }

    const BrushShortEdge::Ledger* ShortEdges() const noexcept {
        return Ready() ? &shortEdges_ : nullptr;
    }
    class Admission;
    class Finish;
    class Row;
    class Move {
        friend class Row;
        friend class Admission;
        friend class Finish;
        inline static thread_local Move* current_{};
        Move* previous_{};
        BrushLabPublicationTime::Scope publishedScope_;
        Survey* session_{};
        MoveRecord* record_{};
        bool rowOpen_{},rowTainted_{},linked_{};
        BrushRowAdmission::Record* admissionOpen_{};
        BrushShortEdge::Record* pendingShort_{};
        BrushShortEdge::Record* activeShort_{};
        const void* shortContext_{}; // equality only, cleared in this synchronous Move
        BrushPendingEdge::Expected projectedOutput_{};
        void ShortBarrier() noexcept {
            projectedOutput_ = {};
            if (pendingShort_) pendingShort_->interrupted = true;
            if (activeShort_) activeShort_->interrupted = true;
            pendingShort_ = nullptr;
            shortContext_ = nullptr;
        }
    public:
        Move(Survey* session,uint64_t actualSequence) noexcept {
            previous_=current_;
            if (previous_) {
                // A nested native event is an attribution boundary even when
                // the inner request has no survey or another sequence.
                if (previous_->record_) {
                    IncrementDiagnostic(*previous_->record_,previous_->record_->nestedMoves);
                    previous_->ShortBarrier();
                    if (previous_->rowOpen_) previous_->rowTainted_=true;
                    if (previous_->admissionOpen_) previous_->admissionOpen_->nestedMove=true;
                }
                publishedScope_.Bind(nullptr);
                current_=this;
                linked_=true;
                return;
            }
            if (!session || session->gate_.load(std::memory_order_acquire)!=Running ||
                session->owner_!=Clock::Thread()) return;
            unsigned expected=Running;
            if (!session->gate_.compare_exchange_strong(expected,Running|Writing,std::memory_order_acq_rel)) return;
            session_=session;
            const auto begin=Clock::Now();
            if (begin>=session->deadline_ || session->count_==MaxMoves) {
                session->expired_=begin>=session->deadline_;
                session->limit_=session->count_==MaxMoves;
                session->Stop();
                return;
            }
            if (!actualSequence || actualSequence<=session->lastSequence_) {
                session->sequenceError_=true;
                return;
            }
            session->lastSequence_=actualSequence;
            record_=&session->records_[session->count_++];
            record_->sequence=actualSequence;
            record_->begin=begin;
            publishedScope_.Bind(&record_->publishedGpu);
            current_=this;
            linked_=true;
        }
        Move(const Move&)=delete;
        Move& operator=(const Move&)=delete;
        static void SkippedEmptyRefusal() noexcept {
            auto* m = current_;
            if (m && m->record_ && (m->session_->gate_.load(std::memory_order_acquire) & Running))
                IncrementDiagnostic(*m->record_, m->record_->emptyRefusalsAvoided);
        }
        static void SkippedSinglePixelSearch() noexcept {
            auto* m = current_;
            if(m && m->record_ && (m->session_->gate_.load(std::memory_order_acquire) & Running))
                IncrementDiagnostic(*m->record_,m->record_->singlePixelSearchesAvoided);
        }
        bool Admitted() const noexcept {return record_!=nullptr;}
        void Returned() noexcept {if (record_) record_->returned=true;}
        ~Move() noexcept {
            ShortBarrier();
            publishedScope_.Close();
            if (linked_) current_=previous_;
            if (!session_) return;
            if (record_) {
                record_->end=Clock::Now();
                Delta(*record_,record_->begin,record_->end);
                if (record_->end>=session_->deadline_) {session_->expired_=true;session_->Stop();}
                record_->cutAtStop=!(session_->gate_.load(std::memory_order_relaxed)&Running);
            }
            session_->gate_.fetch_and(~Writing,std::memory_order_release);
        }
    };

    // Independent ordinal/selection from the regular CPU-row survey. Fixed
    // session storage is initialized once, never cleared on each hooked row.
    class Admission {
        friend class Finish;
        BrushShortEdge::Record* short_{};
        BrushPendingEdge::Expected projectedOutput_{};
        const void* shortContext_{};
        inline static thread_local Admission* current_{};
        Admission* previous_{};
        Move* move_{};
        BrushRowAdmission::Record* record_{};
        bool linked_{};
    public:
        static bool Needed() noexcept {return current_ || (Move::current_ && Move::current_->record_);}
        Admission(bool eligible,uint32_t caller,int32_t first,int32_t last,int32_t y) noexcept {
            auto* m=Move::current_;previous_=current_;
            if (!previous_ && (!m || !m->record_)) return;
            current_=this;linked_=true;
            if(m) m->ShortBarrier();
            if(previous_){
                if(previous_->record_)previous_->record_->nestedRow=true;
                if(m && m->record_)IncrementDiagnostic(*m->record_,m->record_->admission.nestedRows);
                return; // Nested/rejected row is a barrier even when unsampled.
            }
            if(!eligible || !m || !m->record_)return;
            auto& session=*m->session_;auto& saved=m->record_->admission;
            if(!(session.gate_.load(std::memory_order_acquire)&Running)){saved.stopped=true;return;}
            if(saved.rows==MaxRows){saved.rowLimit=true;return;}
            ++saved.rows;
            if(++session.admissionPhase_!=Stride)return;
            session.admissionPhase_=0;++saved.selected;
            if(saved.count==BrushRowAdmission::MoveCapacity){saved.moveLimit=true;return;}
            if(session.admissionCount_==MaxAdmissionRecords){saved.sessionLimit=true;return;}
            const auto now=Clock::Now();
            if(now>=session.deadline_){saved.deadlineReached=true;session.expired_=true;session.Stop();return;}
            if(!saved.count)saved.firstRecord=session.admissionCount_;
            record_=&session.admissionRecords_[session.admissionCount_++];++saved.count;
            move_=m;record_->begin=now;record_->rowOrdinal=saved.rows;record_->caller=caller;
            record_->first=first;record_->last=last;record_->y=y;m->admissionOpen_=record_;
        }
        static bool SelectedCleanAdmission() noexcept {
            auto* a = current_;
            return a && a->record_ && !a->short_ && Move::current_ == a->move_ &&
                !a->record_->nestedMove && !a->record_->nestedRow &&
                (a->move_->session_->gate_.load(std::memory_order_acquire) & Running);
        }
        static BrushDestinationBounds::DecisionSample* SelectedDestinationSample() noexcept {
            return SelectedCleanAdmission() ? &current_->record_->destinations : nullptr;
        }
        static BrushSavedRows::Counts* SelectedReferenceSample() noexcept {
            if (!SelectedCleanAdmission()) return nullptr;
            auto& counts = current_->move_->record_->savedReferenceRows;
            return counts.HasRoom() ? &counts : nullptr;
        }
        static void BindProjection(BrushShortEdge::Record& r, BrushPendingEdge::Expected expected) noexcept {
            auto* a = current_;
            if(a && a->short_ == &r) a->projectedOutput_ = expected;
        }
        static void MatchShortOutput(BrushShortEdge::Record& r, const void* alpha, const void* color) noexcept {
            auto* m = Move::current_;
            if(!m || m->activeShort_ != &r || r.interrupted) return;
            r.pending.Match(m->projectedOutput_,alpha,color);
            m->projectedOutput_ = {};
        }
        template<class Describe>
        static void ObserveNoAnchor(const void* context, const BrushTailPlan::Geometry& geometry, Describe describe) noexcept {
            auto* a = current_;
            if (!SelectedCleanAdmission()) return;
            const auto& r = *a->record_;
            auto& session = *a->move_->session_;
            a->short_ = session.shortEdges_.Add(a->move_->record_->sequence, r.rowOrdinal, r.first, r.last, r.y, geometry);
            if (a->short_) {
                a->shortContext_ = context;
                describe(*a->short_);
            }
        }
        static BrushShortEdge::Record* TakeShort(const void* context, int first, int last, int y) noexcept {
            auto* m = Move::current_;
            if (!m || !m->record_) return nullptr;
            if (m->activeShort_) { m->ShortBarrier(); return nullptr; }
            auto* r = m->pendingShort_;
            if (!r) return nullptr;
            const bool same = !current_ && m->shortContext_ == context && r->first == first &&
                r->last == last && r->y == y && r->ordinal == m->record_->admission.rows &&
                (m->session_->gate_.load(std::memory_order_acquire) & Running);
            m->pendingShort_ = nullptr;
            m->shortContext_ = nullptr;
            if (!same || Clock::Now() >= m->session_->deadline_) { m->projectedOutput_ = {}; r->interrupted = true; return nullptr; }
            m->activeShort_ = r;
            r->matched = true;
            return r;
        }
        static void FinishShort(BrushShortEdge::Record& r, bool returned, unsigned reason) noexcept {
            auto* m = Move::current_;
            if (!m || m->activeShort_ != &r) { r.interrupted = true; return; }
            m->activeShort_ = nullptr;
            m->projectedOutput_ = {};
            r.fallbackReturned = returned;
            r.result = reason;
            if (!returned || !(m->session_->gate_.load(std::memory_order_acquire) & Running) ||
                Clock::Now() >= m->session_->deadline_) r.interrupted = true;
        }
        Admission(const Admission&)=delete;Admission& operator=(const Admission&)=delete;
        void Returned(bool accepted) noexcept {if(record_){record_->returned=true;record_->accepted=accepted;}}
        ~Admission() noexcept {
            if(record_){
                auto& s=*move_->session_;record_->end=Clock::Now();
                if(record_->end>=record_->begin)record_->ticks=record_->end-record_->begin;else record_->badClock=true;
                if(record_->end>=s.deadline_){s.expired_=true;s.Stop();}
                record_->cutAtStop=!(s.gate_.load(std::memory_order_acquire)&Running);
                move_->admissionOpen_=nullptr;
                if (short_) {
                    short_->refusedReturned = record_->returned && !record_->accepted;
                    if (short_->refusedReturned && !record_->cutAtStop && !record_->badClock &&
                        !record_->nestedRow && !record_->nestedMove && !record_->nestedFinish && !record_->finishLimit &&
                        !move_->activeShort_) {
                        move_->pendingShort_ = short_;
                        move_->projectedOutput_ = projectedOutput_;
                        move_->shortContext_ = shortContext_;
                    } else short_->interrupted = true;
                }
            }
            if(linked_)current_=previous_;
        }
    };
    class Finish {
        inline static thread_local Finish* current_{};
        Finish* previous_{};
        Admission* row_{};
        BrushRowAdmission::FinishRecord* record_{};
        uint32_t depth_{};
        bool linked_{};
    public:
        static bool Needed() noexcept {
            const auto* row=Admission::current_;
            return row && row->record_ && Move::current_==row->move_ &&
                (row->move_->session_->gate_.load(std::memory_order_acquire)&Running);
        }
        explicit Finish(uint32_t reason) noexcept {
            auto* row=Admission::current_;previous_=current_;
            if(!row && !previous_)return;
            current_=this;linked_=true;
            depth_=previous_ && previous_->depth_<UINT32_MAX?previous_->depth_+1:1;
            if(!row || !row->record_ || Move::current_!=row->move_)return;
            auto& r=*row->record_;auto& s=*row->move_->session_;
            if(previous_)r.nestedFinish=true;
            if(!(s.gate_.load(std::memory_order_acquire)&Running))return;
            if(r.finishCount==BrushRowAdmission::FinishCapacity){r.finishLimit=true;return;}
            const auto now=Clock::Now();
            if(now>=s.deadline_){row->move_->record_->admission.deadlineReached=true;s.expired_=true;s.Stop();return;}
            row_=row;record_=&r.finishes[r.finishCount++];record_->begin=now;record_->reason=reason;record_->depth=depth_;
        }
        Finish(const Finish&)=delete;Finish& operator=(const Finish&)=delete;
        void Returned() noexcept {if(record_)record_->returned=true;}
        ~Finish() noexcept {
            if(record_){auto& s=*row_->move_->session_;record_->end=Clock::Now();
                if(record_->end>=record_->begin)record_->ticks=record_->end-record_->begin;else record_->badClock=true;
                if(record_->end>=s.deadline_){s.expired_=true;s.Stop();}
                record_->cutAtStop=!(s.gate_.load(std::memory_order_acquire)&Running);}
            if(linked_)current_=previous_;
        }
    };

    class Segment;
    class Row {
        friend class Segment;
        Move* move_{};
        MoveRecord* r_{};
        uint64_t start_{};
        uint64_t partTicks_[Parts];
        uint32_t partSamples_[Parts];
        uint32_t length_{},resident_{},batched_{},delegated_{};
        unsigned partCount_{};
        bool measured_{},partOpen_{},completed_{};
        bool acceptedResult_{},countsValid_{};
        // A private fixed session slot, not a native/context pointer. No large
        // per-row Record object or unconditional geometry initialization.
        BrushTailGeometry::Record* boundary_{};
    public:
        // No clock read, atomic, allocation, or global counter in the common
        // inactive-row case. A valid outer owner TLS is the only admission.
        explicit Row(int64_t length) noexcept {
            auto* m=Move::current_;
            if (!m || !m->record_) return;
            auto& r=*m->record_;
            if (m->rowOpen_) {IncrementDiagnostic(r,r.nestedRows);m->rowTainted_=true;return;}
            if (r.rows==MaxRows) {r.rowLimit=true;return;}
            if (length<1 || length>4096) {r.invalidSpan=true;return;}
            m->rowOpen_=true;m->rowTainted_=false;
            move_=m;r_=&r;length_=static_cast<uint32_t>(length);
            ++r.rows;r.span+=length_;
            if (++m->session_->phase_==Stride) {
                m->session_->phase_=0;measured_=true;
                for (size_t i=0;i<Parts;++i) {partTicks_[i]=0;partSamples_[i]=0;}
                ++r.samples;start_=Clock::Now();
            }
        }
        Row(const Row&)=delete;
        Row& operator=(const Row&)=delete;
        bool Sampled() const noexcept {return measured_;}
        void ObserveGeometry(const void* context,int32_t first,int32_t last,int32_t y,
                             BrushTailGeometry::ReadFunction read) noexcept {
            if (!measured_ || !r_ || completed_ || boundary_ || !read) return;
            if (!(move_->session_->gate_.load(std::memory_order_acquire)&Running)) return;
            auto& saved=r_->boundary;
            if (start_>=move_->session_->deadline_) {saved.deadlineReached=true;return;}
            if (move_->session_->count_>BrushTailGeometry::MaxObservedMoves ||
                saved.attempts==BrushTailGeometry::MaxSamplesPerMove) {saved.limit=true;return;}
            // Reserve before invoking the synchronous callback. A duplicate or
            // callback reentry cannot consume another slot for this same row.
            boundary_=&saved.records[saved.attempts++];
            *boundary_=BrushTailGeometry::Record{};
            boundary_->moveSequence=r_->sequence;
            boundary_->moveOrdinal=static_cast<uint32_t>(move_->session_->count_);
            boundary_->rowOrdinal=r_->rows;boundary_->length=length_;
            boundary_->first=first;boundary_->last=last;boundary_->y=y;
            boundary_->status=read(context,boundary_->geometry);
            if (boundary_->status!=BrushTailGeometry::Status::Ready &&
                boundary_->status!=BrushTailGeometry::Status::FormatExcluded) {
                boundary_->status=BrushTailGeometry::Status::ReadFault;
                boundary_->geometry=BrushTailGeometry::Geometry{};
            }
        }
        // Supply actual per-row deltas from the existing owned counters.
        // batched is a subset of resident. A refusal reports no route counts.
        void Returned(bool accepted,uint32_t resident=0,uint32_t batched=0,uint32_t delegated=0) noexcept {
            if (!r_) return;
            if (completed_) {r_->invalidCounts=true;countsValid_=false;return;}
            completed_=true;acceptedResult_=accepted;
            if (accepted) ++r_->accepted; else ++r_->refused;
            if (batched>resident || uint64_t(resident)+delegated!=uint64_t(accepted?length_:0)) {
                r_->invalidCounts=true;
                return;
            }
            countsValid_=true;
            resident_=resident;batched_=batched;delegated_=delegated;
        }
        ~Row() noexcept {
            if (!r_) return;
            if (!completed_) ++r_->abnormal;
            if (boundary_) {
                boundary_->flags=(completed_?BrushTailGeometry::Returned:BrushTailGeometry::Abnormal)|
                    (acceptedResult_?BrushTailGeometry::Accepted:0u)|
                    (move_->rowTainted_?BrushTailGeometry::Tainted:0u)|(countsValid_?BrushTailGeometry::CountsValid:0u)|
                    ((move_->session_->gate_.load(std::memory_order_acquire)&Running)?0u:BrushTailGeometry::Stopped);
                ++r_->boundary.count;
            }
            if (move_->rowTainted_) {
                ++r_->taintedRows;
                if (measured_) ++r_->excludedSampledRows;
            } else {
                r_->residentBatch+=batched_;
                r_->residentScalar+=resident_-batched_;
                r_->delegated+=delegated_;
                if (measured_) {
                    r_->sampledRowTicks+=Delta(*r_,start_,Clock::Now());
                    for (size_t i=0;i<Parts;++i) {
                        r_->sampledPartTicks[i]+=partTicks_[i];
                        r_->sampledParts[i]+=partSamples_[i];
                    }
                }
            }
            move_->rowOpen_=false;
        }
    };

    // Construct only in the sampled route. Keep interval definitions explicit:
    // a bounded, nonoverlapping block of existing work, never every pixel
    // merely because its enclosing row was selected.
    class Segment {
        Row* row_{};
        size_t index_{};
        uint64_t start_{};
    public:
        Segment(Row& row,Part part) noexcept {
            const auto i=static_cast<size_t>(part);
            if (!row.Sampled() || i>=Parts) return;
            if (row.partOpen_) {row.r_->overlappingParts=true;return;}
            if (row.partCount_==32) {row.r_->partLimit=true;return;}
            ++row.partCount_;
            row_=&row;index_=i;row.partOpen_=true;start_=Clock::Now();
        }
        Segment(const Segment&)=delete;
        Segment& operator=(const Segment&)=delete;
        ~Segment() noexcept {
            if (!row_) return;
            auto& r=*row_->r_;
            ++row_->partSamples_[index_];row_->partTicks_[index_]+=Delta(r,start_,Clock::Now());
            row_->partOpen_=false;
        }
    };
};
}
