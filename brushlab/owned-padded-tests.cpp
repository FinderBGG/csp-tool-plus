#include "PaddedOwnedRows.h"
#include "OwnedBridge.h"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>

using namespace BrushComputeNext;
using Clock = std::chrono::steady_clock;
using Duration = std::chrono::duration<double, std::milli>;

static void Check(bool predicate, const char* message) {
    if (!predicate) throw std::runtime_error(message);
}
static bool Equal(const std::vector<Pixel>& a, const std::vector<Pixel>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()*sizeof(Pixel)) == 0;
}
template<class T>
static std::vector<T> Read(std::ifstream& stream, uint64_t size) {
    std::vector<T> values(static_cast<size_t>(size));
    stream.read(reinterpret_cast<char*>(values.data()), values.size()*sizeof(T));
    Check(bool(stream), "truncated snapshot");
    return values;
}
static std::shared_ptr<const Command> ReadSnapshot(const char* path, std::vector<Pixel>& reference) {
    std::ifstream stream(path, std::ios::binary);
    const auto h = Read<uint64_t>(stream, 8);
    Check(h[0] == 0x003938424f4a4c42ull && h[1] == 1 && h[6] == sizeof(Row) && h[7] == sizeof(Pixel),
          "unrecognized snapshot");
    Check(h[2] <= 4*1024*1024 && h[3] <= 4*1024*1024 && h[4] <= Command::MaxRows && h[5] <= Command::MaxPixels,
          "snapshot exceeds owned command limits");
    const auto tip = Read<uint32_t>(stream, h[2]);
    const auto paper = Read<uint32_t>(stream, h[3]);
    const auto rows = Read<Row>(stream, h[4]);
    const auto before = Read<Pixel>(stream, h[5]);
    reference = Read<Pixel>(stream, h[5]);
    Check(stream.peek() == EOF, "trailing snapshot data");
    return Command::Copy(Resources::Copy(1,1,tip,paper), rows, before, {1,1,1,1}, 1);
}

static void BoundaryChecks() {
    std::mt19937 random(20261116);
    for (unsigned i = 0; i < 1800; ++i) {
        const uint32_t w = 1 + random()%24, h = 1 + random()%24;
        const uint32_t pw = 1 + random()%19, ph = 1 + random()%23, length = 1 + random()%35;
        std::vector<uint32_t> source(w*h), paper(pw*ph);
        const uint32_t flatGray = random()%256;
        for (auto& value : source) {
            const uint32_t alpha = i%9 == 0 || random()%5 == 0 ? 0 : random()%256;
            const uint32_t gray = (i%2 || !alpha) ? random()%256 : flatGray;
            value = (gray<<8) | alpha;
        }
        for (auto& value : paper) value = random()%256;
        Row r{};
        r.geometry[1]=length; r.geometry[2]=w; r.geometry[3]=h;
        for (unsigned lane = 0; lane < 4; ++lane) {
            const auto limit = lane%2 ? h : w;
            r.origin[lane] = int32_t(random() % ((limit+2)*32768)) - 32768;
            r.step[lane] = int32_t(random()%31) - 15;
        }
        r.ink[0] = random()%32769; r.ink[1] = random()%32769;
        r.ink[2] = random()%2; r.ink[3] = 1;
        r.colors[0] = random()&0xffffff; r.colors[1] = random()&0xffffff;
        r.colors[2] = i%2 ? random()%2049 : random(); r.colors[3] = random()%2;
        r.paper[0] = int32_t(pw); r.paper[1] = int32_t(ph);
        r.location[0] = BrushRow::Signed(random()); r.location[1] = BrushRow::Signed(random());
        r.paper[2] = BrushRow::Signed(random()); r.paper[3] = BrushRow::Signed(random());
        r.affine[0] = random(); r.affine[1] = random();
        // Trigger accepted and rejected cases independently, including the
        // exact lower/upper halo boundaries and signed coordinate overflow.
        switch (i%12) {
        case 0: r.flags[random()%2] = 1; break;
        case 1: r.affine[2] = 1; break;
        case 2: r.ink[3] = 0; break;
        case 3: r.origin[0] = INT32_MAX-2; r.step[0] = 1; break;
        case 4: r.location[0] = INT32_MAX; r.paper[2] = 0; break;
        case 5: r.origin[0] = -32768; r.step[0] = 0; break;
        case 6: r.origin[1] = int32_t((h+1)*32768 - 1); r.step[1] = 0; break;
        case 7: r.origin[0] = -32769; break;
        }
        std::vector<Pixel> before(length), actual(length);
        for (auto& p : before) p = {random()%65536, random()};
        auto resource = Resources::Copy(1,1,source,paper);
        auto c = Command::Copy(resource, {r}, before, {1,1,1,1}, 1);
        PaddedTip tip(*c);
        const auto expected = Serial(*c);
        const auto accepted = Compute(*c,tip,actual);
        Check(Equal(actual,expected), "boundary comparison differs");
        if (i%12 < 4 || i%12 == 7 || (i%12==4 && length>1)) Check(!accepted, "guard falsely accepted");
        if (i%32==0) {
            // Same identity/revision numbers and shape, different instance and
            // contents. The derived tip must never be used for that command.
            source[0] ^= 255;
            auto other = Command::Copy(Resources::Copy(1,1,source,paper),{r},before,{1,1,1,1},2);
            Check(Compute(*other,tip,actual)==0 && Equal(actual,Serial(*other)), "stale resources reused");
        }
    }
}

static double Median(std::vector<double> values) {
    std::sort(values.begin(),values.end());
    return (values[(values.size()-1)/2] + values[values.size()/2]) / 2;
}
static volatile uint32_t sink = 0;
using BridgeJob = BrushLabBridge::Job;
static Pixel OraclePixel(const BridgeJob& j,const Row& r,size_t x,Pixel before) {
    return ComputePixel({j.tip,j.paper},r,x,before);
}
static BridgeJob ToJob(const Command& c) {
    const auto input=c.Source()->Input();
    return {input.tip,input.paper,c.Rows(),c.Before(),{}};
}
static void PoolChecks(const std::shared_ptr<const Command>& c,const std::vector<Pixel>& reference) {
    for (const unsigned workers : {1u,2u,4u}) {
        CpuPool pool({workers,2,4096,2048,true});
        unsigned peak=0;
        for (unsigned pass=0;pass<6;++pass) {
            auto ticket=pool.Submit(c);
            Check(ticket.admission==Admission::Accepted && ticket.ticket->Wait(std::chrono::seconds(2)), "pool refused");
            std::vector<Pixel> result;
            PublicationCursor cursor(c->Stamp(),c->Sequence());
            Check(cursor.Take(*ticket.ticket,result) && Equal(result,reference), "pool result");
            Check(!cursor.Take(*ticket.ticket,result), "pool double publication");
            const auto counts=ticket.ticket->Counts();
            Check(counts.finishedChunks==counts.chunks && counts.computedPixels==c->Pixels(), "pool lost work");
            peak=(std::max)(peak,counts.peakWorkers);
        }
        Check(peak<=workers, "pool exceeded configured workers");
        const auto stats=pool.PaddedStats();
        if(c->Pixels()>=8192) {
            Check(stats.builds==1 && stats.hits>0 && stats.rows>0 && !stats.failed, "immutable resource reuse");
            if(workers>1)Check(peak>=2, "parallel worker overlap unobserved");
        } else Check(!stats.builds && !stats.rows,"small batch acquired optimized resources");
    }
}
static void CancelCheck(const std::shared_ptr<const Command>& c) {
    // A much larger synthetic command makes a zero-duration wait observable
    // even under ASan. Use the public pool directly, not the bridge gate.
    std::vector<Row> rows;
    std::vector<Pixel> before;
    while(rows.size()+c->Rows().size()<=Command::MaxRows && before.size()+c->Pixels()<=Command::MaxPixels) {
        const auto offset=uint32_t(before.size());
        for(auto r:c->Rows()) { r.geometry[0]+=offset;rows.push_back(r); }
        before.insert(before.end(),c->Before().begin(),c->Before().end());
    }
    auto longCommand=Command::Copy(c->Source(),rows,before,c->Stamp(),c->Sequence());
    CpuPool pool({1,2,4096,2048,true});
    auto ticket=pool.Submit(longCommand).ticket;
    Check(ticket && !ticket->Wait(std::chrono::milliseconds(0)),"zero-budget wait unexpectedly ready");
    ticket->Cancel();
    Check(ticket->Wait(std::chrono::seconds(2)) && ticket->State()==Completion::Cancelled,"cancel state");
    std::vector<Pixel> destination{{123,456}};
    PublicationCursor cursor(c->Stamp(),c->Sequence());
    Check(!cursor.Take(*ticket,destination) && destination.size()==1 && destination[0].alpha==123
          && destination[0].rgb==456,"cancelled output published");
}

static void FullCost(const Command& c,const std::vector<Pixel>& reference,bool timings) {
    const auto job=ToJob(c);
    BrushLabBridge::State baseline(false),candidate(true);
    baseline.Enable(true); candidate.Enable(true);
    struct Samples {
        std::vector<double> all, accepted;
        unsigned refusals=0;
    } old, next;
    auto submit=[&](BrushLabBridge::State& state,Samples& m) {
        std::vector<Pixel> result{{4242,1234}};
        const auto start=Clock::now();
        const bool ok=state.CpuAfterRefusal(job,result,OraclePixel);
        const auto elapsed=Duration(Clock::now()-start).count();
        m.all.push_back(elapsed);
        if (ok) {
            Check(Equal(result,reference), "bridge output differs from archived pixels");
            m.accepted.push_back(elapsed);
        } else {
            ++m.refusals;
            Check(result.size()==1 && result[0].alpha==4242 && result[0].rgb==1234,"refusal published");
        }
        return ok;
    };
    const unsigned passes=timings?48:16;
    const bool coldOld=submit(baseline,old),coldNext=submit(candidate,next);
    const auto coldOldMs=old.all[0],coldNextMs=next.all[0];
    old={};next={};
    std::vector<double> ratios;
    for(unsigned i=0;i<passes;++i) {
        bool oldOk,nextOk;
        if(i%2) {oldOk=submit(baseline,old);nextOk=submit(candidate,next);}
        else {nextOk=submit(candidate,next);oldOk=submit(baseline,old);}
        if(oldOk && nextOk)ratios.push_back(next.all.back()/old.all.back());
    }
    const auto stats=candidate.PaddedStats();
    if(c.Pixels()<8192)Check(old.refusals==passes && next.refusals==passes && !stats.rows && !stats.builds, "bridge admission changed");
    else Check(!ratios.empty() && stats.builds && stats.rows, "bridge path never completed");
    Check(!baseline.counts.mismatches && !candidate.counts.mismatches && !baseline.counts.errors && !candidate.counts.errors,
          "bridge detected an error");
    std::cout<<",\"bridge\":{\"paired_attempts\":"<<passes<<",\"both_accepted\":"<<ratios.size()
             <<",\"baseline_refused\":"<<old.refusals<<",\"candidate_refused\":"<<next.refusals
             <<",\"baseline_timeouts_including_first\":"<<baseline.counts.timeouts.load()
             <<",\"candidate_timeouts_including_first\":"<<candidate.counts.timeouts.load()
             <<",\"prepared_tip_builds\":"<<stats.builds<<",\"prepared_tip_chunk_hits\":"<<stats.hits
             <<",\"busy_fallback_chunks\":"<<stats.busy<<",\"padded_rows\":"<<stats.rows;
    if(timings && !ratios.empty()) {
        std::cout<<",\"first_baseline_ms\":"<<coldOldMs<<",\"first_candidate_ms\":"<<coldNextMs
                 <<",\"first_baseline_ok\":"<<(coldOld?"true":"false")<<",\"first_candidate_ok\":"<<(coldNext?"true":"false")
                 <<",\"all_baseline_ms\":"<<Median(old.all)<<",\"all_candidate_ms\":"<<Median(next.all)
                 <<",\"paired_success_ratio\":"<<Median(ratios);
    }
    std::cout<<"}";
}

// Repeated resource changes occur in the live trace. Alternate between the
// four real large captures rather than only timing a hot single resource.
static void RotationCheck(int argc,char** argv,bool timings) {
    std::vector<BridgeJob> jobs;
    std::vector<std::vector<Pixel>> references;
    for (int i=2;i<argc;++i) {
        std::vector<Pixel> reference;
        auto c=ReadSnapshot(argv[i],reference);
        if(c->Pixels()>=8192) {jobs.push_back(ToJob(*c));references.push_back(std::move(reference));}
    }
    Check(jobs.size()>=2,"need distinct eligible resource revisions");
    BrushLabBridge::State old(false),next(true);
    old.Enable(true); next.Enable(true);
    std::vector<double> previous,candidate,ratios;
    unsigned matched=0;
    const unsigned rounds=timings?16:6;
    for (unsigned round=0;round<rounds;++round) {
        for (size_t i=0;i<jobs.size();++i) {
            double ms[2]{}; bool accepted[2]{};
            for(unsigned order=0;order<2;++order) {
                const auto mode=(round+i+order)%2;
                auto& state=mode?next:old;
                std::vector<Pixel> output{{112,334}};
                const auto begin=Clock::now();
                accepted[mode]=state.CpuAfterRefusal(jobs[i],output,OraclePixel);
                ms[mode]=Duration(Clock::now()-begin).count();
                if (accepted[mode]) Check(Equal(output,references[i]),"resource rotation stale result");
                else Check(output.size()==1 && output[0].alpha==112 && output[0].rgb==334,"rotation refusal mutated destination");
            }
            previous.push_back(ms[0]);candidate.push_back(ms[1]);
            if(accepted[0] && accepted[1]){++matched;ratios.push_back(ms[1]/ms[0]);}
        }
    }
    Check(next.PaddedStats().builds>1 && next.PaddedStats().rows && matched,"rotating resources never exercised");
    std::cout<<"{\"pairs\":"<<rounds*jobs.size()<<",\"both_accepted\":"<<matched
             <<",\"baseline_timeouts\":"<<old.counts.timeouts.load()<<",\"candidate_timeouts\":"<<next.counts.timeouts.load()
             <<",\"candidate_preparations\":"<<next.PaddedStats().builds
             <<",\"candidate_resource_revisions\":"<<next.counts.resourceCopies.load();
    if(timings) std::cout<<",\"all_baseline_ms\":"<<Median(previous)<<",\"all_candidate_ms\":"<<Median(candidate)
                        <<",\"paired_success_ratio\":"<<Median(ratios);
    std::cout<<"}";
}
template<class F>
static double PerCall(F f, unsigned repeats, std::vector<Pixel>& output) {
    const auto start = Clock::now();
    for (unsigned i=0; i<repeats; ++i) {
        f();
        sink ^= output[i%output.size()].rgb;
    }
    return Duration(Clock::now()-start).count()/repeats;
}
static void Replay(const char* path, bool timings) {
    std::vector<Pixel> reference;
    const auto c = ReadSnapshot(path,reference);
    static bool cancelChecked=false;
    PoolChecks(c,reference);
    if(!cancelChecked) { CancelCheck(c);cancelChecked=true; }
    std::vector<Pixel> scalar(c->Pixels()), optimized(c->Pixels());
    PaddedTip tip(*c);
    ComputeRows(*c,0,c->Rows().size(),scalar);
    const size_t accepted = Compute(*c,tip,optimized);
    Check(Equal(scalar,reference), "baseline differs from archived output");
    Check(Equal(optimized,reference), "candidate differs from archived output");
    std::cout << "{\"rows\":" << c->Rows().size() << ",\"pixels\":" << c->Pixels()
              << ",\"padded_rows\":" << accepted << ",\"uniform_gray\":" << tip.ActiveGray()
              << ",\"mismatched_pixels\":0";
    if (timings) {
        auto old = [&]{ ComputeRows(*c,0,c->Rows().size(),scalar); };
        auto next = [&]{ Compute(*c,tip,optimized); };
        auto cold = [&]{ PaddedTip firstUse(*c); Compute(*c,firstUse,optimized); };
        std::vector<double> previous, candidate, withPrep, ratios;
        for (unsigned pair=0; pair<13; ++pair) {
            double a, b, d;
            if (pair%2) { a=PerCall(old,40,scalar); b=PerCall(next,40,optimized); }
            else { b=PerCall(next,40,optimized); a=PerCall(old,40,scalar); }
            d=PerCall(cold,40,optimized);
            if (pair) { previous.push_back(a); candidate.push_back(b); withPrep.push_back(d); ratios.push_back(b/a); }
        }
        std::cout << ",\"baseline_ms\":" << Median(previous) << ",\"prepared_ms\":" << Median(candidate)
                  << ",\"including_prepare_ms\":" << Median(withPrep)
                  << ",\"median_paired_ratio\":" << Median(ratios);
    }
    FullCost(*c,reference,timings);
    std::cout << "}";
}
int main(int argc, char** argv) {
    try {
        Check(argc>=3, "usage: replay --timings|--check snapshots...");
        const auto mode = std::string(argv[1]);
        Check(mode=="--timings" || mode=="--check", "unknown mode");
        BoundaryChecks();
        std::cout << std::fixed << std::setprecision(6)
                  << "{\"synthetic_cases\":1800,\"snapshots\":[";
        for (int i=2; i<argc; ++i) {
            if (i>2) std::cout << ",";
            Replay(argv[i],mode=="--timings");
        }
        std::cout << "],\"rotating_resources\":";
        RotationCheck(argc,argv,mode=="--timings");
        std::cout << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
