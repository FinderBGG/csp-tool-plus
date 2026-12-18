#include "../TabTarget.h"

#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>

namespace tab = BrushLabTabTarget;

static_assert(std::is_standard_layout_v<tab::Snapshot> && std::is_standard_layout_v<tab::Press>);

struct Click {
    tab::Snapshot before, after;
    tab::Press press;
};

Click Example() {
    const tab::Host host{10, 1000, 101};
    const tab::View a{202, 1, {-260, 20, -150, 48}, {-252, 24, -178, 44}};
    const tab::View b{303, 2, {-150, 20, -50, 48}, {-141, 24, -77, 44}};
    tab::Snapshot s{host, 100, host.main, a.canvas, 2, 2, true, true, a, b};
    Click sample{s, s, {host, 105, host.main, -110, 30, 0x0201u, 0, 0}};
    sample.after.qpc = 110;
    return sample;
}

void SwapActive(tab::Snapshot& s) {
    std::swap(s.active, s.inactive);
    s.activeCanvas = s.active.canvas;
}

unsigned checks = 0;
void Check(const char* name, const Click& sample, tab::Outcome outcome, std::uint64_t canvas = 0) {
    const auto got = tab::Classify(sample.before, sample.press, sample.after);
    const auto resolved = tab::Resolve(sample.before, sample.press, sample.after);
    if (got.outcome != outcome || got.canvas != canvas || resolved != (outcome == tab::Outcome::TargetKnown ? canvas : 0)) {
        std::fprintf(stderr, "FAIL %s\n", name);
        std::exit(1);
    }
    ++checks;
}

template<class F> void Reject(const char* name, F mutate) {
    auto sample = Example();
    mutate(sample);
    Check(name, sample, tab::Outcome::Unknown);
}

int main() {
    auto s = Example();
    Check("ordinary down", s, tab::Outcome::TargetKnown, 303);
    s.press.x = s.before.inactive.body.left;
    s.press.y = s.before.inactive.body.top;
    Check("included body left and top", s, tab::Outcome::TargetKnown, 303);
    SwapActive(s.before);
    SwapActive(s.after);
    s.press.x = -205;
    Check("opposite direction", s, tab::Outcome::TargetKnown, 202);
    SwapActive(s.after);
    Check("already switched opposite direction", s, tab::Outcome::AlreadyActive, 202);

    s = Example();
    SwapActive(s.after);
    s.after.inactive.tab.right = s.after.active.tab.left = -168;
    s.after.inactive.body.right = -185;
    s.after.active.body.left = -158;
    Check("already switched with native width change", s, tab::Outcome::AlreadyActive, 303);
    std::swap(s.after.active.tab, s.after.inactive.tab);
    std::swap(s.after.active.body, s.after.inactive.body);
    Check("switch plus physical reorder", s, tab::Outcome::Unknown);

    Reject("click current tab", [](Click& c) { c.press.x = -205; });
    Reject("close button", [](Click& c) { c.press.x = -57; });
    Reject("strip background", [](Click& c) { c.press.x = 5; });
    Reject("excluded right", [](Click& c) { c.press.x = c.before.inactive.body.right; });
    Reject("excluded bottom", [](Click& c) { c.press.y = c.before.inactive.body.bottom; });
    Reject("body touches tab border", [](Click& c) { c.before.active.body.top = c.before.active.tab.top; });
    Reject("empty body", [](Click& c) { c.after.inactive.body.right = c.after.inactive.body.left; });
    Reject("overlapping full tabs", [](Click& c) { ++c.before.active.tab.right; });
    Reject("second tab in different row", [](Click& c) {
        c.after.inactive.tab.top += 30; c.after.inactive.tab.bottom += 30;
        c.after.inactive.body.top += 30; c.after.inactive.body.bottom += 30;
    });
    Reject("other hit window", [](Click& c) { c.press.hit = c.before.inactive.canvas; });
    Reject("another foreground", [](Click& c) { c.after.foreground = 555; });
    Reject("another main", [](Click& c) { c.press.host.main = 555; });
    Reject("other process", [](Click& c) { ++c.after.host.pid; });
    Reject("reused pid", [](Click& c) { ++c.press.host.creation; });
    Reject("absent process timestamp", [](Click& c) { c.before.host.creation = 0; });
    Reject("unmeasured inventory", [](Click& c) { c.before.inventoryComplete = false; });
    Reject("body no longer verified", [](Click& c) { c.after.bodiesVerified = false; });
    Reject("extra document tab", [](Click& c) { ++c.before.documentTabCount; });
    Reject("extra canvas", [](Click& c) { ++c.after.canvasCount; });
    Reject("two views of one document", [](Click& c) { c.before.inactive.document = c.before.active.document; });
    Reject("same canvas twice", [](Click& c) { c.after.inactive.canvas = c.after.active.canvas; });
    Reject("canvas aliases main", [](Click& c) { c.before.inactive.canvas = c.before.host.main; });
    Reject("active canvas mismatch", [](Click& c) { c.before.activeCanvas = c.before.inactive.canvas; });
    Reject("missing enrollment", [](Click& c) { c.before.active.document = 0; });
    Reject("same HWND replacement document", [](Click& c) { ++c.after.inactive.document; });
    Reject("replacement view", [](Click& c) { ++c.after.inactive.canvas; });
    Reject("active body shifted", [](Click& c) { ++c.after.active.body.left; });
    Reject("inactive tab shifted", [](Click& c) { ++c.after.inactive.tab.right; });
    Reject("swapped unidentified document", [](Click& c) { SwapActive(c.after); ++c.after.active.document; });
    Reject("swapped incomplete inventory", [](Click& c) { SwapActive(c.after); c.after.inventoryComplete = false; });
    Reject("shift", [](Click& c) { c.press.modifiers = 1; });
    Reject("unknown modifiers", [](Click& c) { c.press.modifiers = tab::Press{}.modifiers; });
    Reject("another held button", [](Click& c) { c.press.otherButtons = 2; });
    Reject("unknown button state", [](Click& c) { c.press.otherButtons = tab::Press{}.otherButtons; });
    Reject("double click", [](Click& c) { c.press.message = 0x0203u; });
    Reject("up event", [](Click& c) { c.press.message = 0x0202u; });
    Reject("absent press time", [](Click& c) { c.press.qpc = 0; });
    Reject("same sample twice", [](Click& c) { c.after.qpc = c.before.qpc; });
    Reject("press before first sample", [](Click& c) { c.press.qpc = 99; });
    Reject("press after last sample", [](Click& c) { c.press.qpc = 111; });
    std::printf("PASS %u tab target checks\n", checks);
}
