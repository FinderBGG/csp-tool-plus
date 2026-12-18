#pragma once
#include "TriglavAbi.h"

// Follow the standard host filter protocol. The host owns preview visibility and cancel;
// every Restart consumes the latest property state, including the final one.
template<class Process, class Render>
bool RunFilterSession(Process process, Render render) {
    bool restart = true;
    for (;;) {
        TriglavPlugInInt next = 0;
        if (restart) {
            restart = false;
            if (process(&next, kTriglavPlugInFilterRunProcessStateStart) != kTriglavPlugInAPIResultSuccess) return false;
            if (next == kTriglavPlugInFilterRunProcessResultExit) return true;
            if (!render()) {
                process(&next, kTriglavPlugInFilterRunProcessStateAbort);
                return false;
            }
        }
        if (process(&next, kTriglavPlugInFilterRunProcessStateEnd) != kTriglavPlugInAPIResultSuccess) return false;
        if (next == kTriglavPlugInFilterRunProcessResultExit) return true;
        if (next == kTriglavPlugInFilterRunProcessResultRestart) restart = true;
        else if (next != kTriglavPlugInFilterRunProcessResultContinue) return false;
    }
}
