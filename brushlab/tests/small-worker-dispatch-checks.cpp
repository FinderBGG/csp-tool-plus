#include "OwnedBridge.h"
#include <array>
#include <fstream>
#include <stdexcept>
#include <thread>

using BrushLabBridge::Job;
using BrushLabBridge::Pixel;
using BrushLabBridge::State;

// The generated include contains only the status writer from the prepared source.
#include "status-writer.inc"

static void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class T>
static void Read(std::ifstream& in, std::vector<T>& values, size_t size) {
    values.resize(size);
    Require(bool(in.read(reinterpret_cast<char*>(values.data()), size * sizeof(T))), "truncated fixture");
}

static Job Load(const char* input) {
    std::ifstream in(input, std::ios::binary);
    uint64_t h[8]{};
    Require(bool(in.read(reinterpret_cast<char*>(h), sizeof(h))), "header");
    Require(h[0] == 0x003938424f4a4c42ull && h[1] == 1 && h[2] <= 1024*1024 &&
            h[3] <= 1024*1024 && h[4] == 180 && h[5] == 7389 &&
            h[6] == sizeof(BrushGpuCompute::Row) && h[7] == sizeof(Pixel), "R90 sample");
    Job j;
    Read(in, j.tip, h[2]); Read(in, j.paper, h[3]); Read(in, j.rows, h[4]);
    Read(in, j.before, h[5]); Read(in, j.after, h[5]);
    Require(in.peek() == EOF, "trailing data");
    return j;
}

struct Worker {
    unsigned calls = 0;
    bool accept = false;
};
static bool Original(void* ptr, const Job&, std::vector<Pixel>&, unsigned budget) {
    Require(budget == 750 && GetLastError() == 123, "worker context");
    auto& worker = *static_cast<Worker*>(ptr);
    ++worker.calls;
    SetLastError(456);
    return worker.accept;
}

static void Invoke(State& state, Worker& worker, const Job& job, bool caller, bool reachesWorker) {
    std::vector<Pixel> output{{127, 255}};
    const auto calls = worker.calls;
    SetLastError(123);
    const bool ok = state.Dispatch(Original, nullptr, caller, &worker, job, output, 750);
    const DWORD error = GetLastError();
    Require(ok == (reachesWorker && worker.accept), "return value");
    Require(error == (reachesWorker ? 456u : 123u), "LastError");
    Require(worker.calls - calls == unsigned(reachesWorker), "original forwarding");
    Require(output.size() == 1 && output[0].alpha == 127 && output[0].rgb == 255, "changed output");
}

static void Save(State* state, const char* name) {
    FILE* f = nullptr;
    Require(fopen_s(&f, name, "wb") == 0, "open status");
    fixture::state.store(state);
    std::fputs("{", f);
    fixture::Write(f);
    std::fputs("\"end\":true}\n", f);
    Require(fclose(f) == 0, "save status");
}

int main(int argc, char** argv) try {
    Require(argc == 2, "one archived sample required");
    Job archivedJob = Load(argv[1]);
    Job invalid, large;
    invalid.before.resize(4100);
    large.before.resize(8192);
    Save(nullptr, "absent.json");
    State s;
    Worker worker;
    Invoke(s, worker, archivedJob, true, true); // disabled
    s.Enable(true);
    Invoke(s, worker, archivedJob, false, true);
    worker.accept = true;
    Invoke(s, worker, archivedJob, true, true); // actual original successes are excluded
    worker.accept = false;
    Invoke(s, worker, archivedJob, true, true);
    Invoke(s, worker, invalid, true, true);
    archivedJob.before.resize(8191);
    Invoke(s, worker, archivedJob, true, true); // the third attempted refusal starts backoff
    archivedJob.before.resize(7389);
    Invoke(s, worker, archivedJob, true, false);
    archivedJob.before.resize(4096);
    Invoke(s, worker, archivedJob, true, false);
    Invoke(s, worker, invalid, true, false);
    archivedJob.before.resize(4095);
    Invoke(s, worker, archivedJob, true, false);
    Invoke(s, worker, large, true, false);
    Save(&s, "dispatch.json");

    State parallel;
    std::array<std::thread, 8> threads;
    for (unsigned i = 0; i < threads.size(); ++i)
        threads[i] = std::thread([&, i] {
            for (unsigned n = 0; n < 20000; ++n)
                parallel.smallWorkerDeclines.Record(i % 2 != 0, (i / 2) % 2 != 0);
        });
    for (auto& thread : threads) thread.join();
    Save(&parallel, "concurrent.json");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
