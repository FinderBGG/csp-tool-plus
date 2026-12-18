#pragma once
#include <algorithm>
#include <cstdint>
#include "TriglavAbi.h"

namespace smooth_blur_limits {
constexpr unsigned MaxTextureDim    = 16384u;
constexpr uint64_t WorkingSetBudget = 512ULL * 1024ULL * 1024ULL;
}

// Plans the GPU source-upload rectangle within the 512 MiB working-set budget.
struct BlurInputPlan {
    TriglavPlugInRect inputRect{};
    TriglavPlugInRect outputRect{};
    uint64_t estimatedWorkingBytes = 0;

    static uint64_t AlignedRgbaBytes(unsigned w, unsigned h) noexcept {
        return ((uint64_t(w) * 4ULL + 255ULL) & ~uint64_t(255ULL)) * uint64_t(h);
    }

    bool Build(int width, int height, const TriglavPlugInRect& selection, bool hasMask) noexcept {
        *this = {};
        if (width <= 0 || height <= 0 ||
            selection.left < 0 || selection.top < 0 ||
            selection.right > width || selection.bottom > height ||
            selection.right <= selection.left || selection.bottom <= selection.top) {
            return false;
        }

        const unsigned outW = static_cast<unsigned>(selection.right - selection.left);
        const unsigned outH = static_cast<unsigned>(selection.bottom - selection.top);
        if (outW > smooth_blur_limits::MaxTextureDim || outH > smooth_blur_limits::MaxTextureDim) {
            return false;
        }

        const uint64_t outPlaneBytes = AlignedRgbaBytes(outW, outH);
        const uint64_t outTotalBytes = outPlaneBytes * (hasMask ? 4ULL : 3ULL) + (hasMask ? 0ULL : 4ULL);
        if (outTotalBytes >= smooth_blur_limits::WorkingSetBudget) {
            return false;
        }
        const uint64_t inputBudget = smooth_blur_limits::WorkingSetBudget - outTotalBytes;

        outputRect = selection;

        if (static_cast<unsigned>(width) <= smooth_blur_limits::MaxTextureDim &&
            static_cast<unsigned>(height) <= smooth_blur_limits::MaxTextureDim) {
            const uint64_t fullBytes = AlignedRgbaBytes(static_cast<unsigned>(width), static_cast<unsigned>(height));
            if (fullBytes <= inputBudget) {
                inputRect = { 0, 0, width, height };
                estimatedWorkingBytes = fullBytes + outTotalBytes;
                return true;
            }
        }

        auto makePadded = [&](int pad) noexcept -> TriglavPlugInRect {
            return {
                (std::max<TriglavPlugInInt>)(0, selection.left - pad),
                (std::max<TriglavPlugInInt>)(0, selection.top - pad),
                static_cast<TriglavPlugInInt>((std::min<int64_t>)(width, int64_t(selection.right) + pad)),
                static_cast<TriglavPlugInInt>((std::min<int64_t>)(height, int64_t(selection.bottom) + pad))
            };
        };
        auto fits = [&](const TriglavPlugInRect& r, uint64_t& bytesOut) noexcept -> bool {
            const unsigned rw = static_cast<unsigned>(r.right - r.left);
            const unsigned rh = static_cast<unsigned>(r.bottom - r.top);
            if (rw == 0 || rh == 0 || rw > smooth_blur_limits::MaxTextureDim || rh > smooth_blur_limits::MaxTextureDim) {
                return false;
            }
            bytesOut = AlignedRgbaBytes(rw, rh);
            return bytesOut <= inputBudget;
        };

        uint64_t minBytes = 0;
        if (!fits(selection, minBytes)) {
            return false;
        }

        int lo = 0;
        int hi = (std::max)(width, height);
        TriglavPlugInRect bestRect = selection;
        uint64_t bestBytes = minBytes;
        while (lo <= hi) {
            const int mid = lo + (hi - lo) / 2;
            const TriglavPlugInRect cand = makePadded(mid);
            uint64_t candBytes = 0;
            if (fits(cand, candBytes)) {
                bestRect = cand;
                bestBytes = candBytes;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }

        inputRect = bestRect;
        estimatedWorkingBytes = bestBytes + outTotalBytes;
        return true;
    }
};
