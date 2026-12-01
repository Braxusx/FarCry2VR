#pragma once
#include <openxr/openxr.h>

namespace fc2vr::presentation {

struct SwapchainCalls {
    PFN_xrAcquireSwapchainImage acquire;
    PFN_xrWaitSwapchainImage wait;
    PFN_xrReleaseSwapchainImage release;
};

// Every instance belongs to one swapchain. A timeout leaves that same image
// acquired until a later frame can wait on it. A failed release is retried
// before another acquire, without ever submitting the previous frame's pixels.
class SwapchainImage {
    enum class Phase { Idle, Waiting, Releasing, Lost };
    Phase phase = Phase::Idle;
    uint32_t index = 0;

    template<class Report>
    bool Completed(XrResult result, const char* call, Report report) {
        if (result == XR_SUCCESS || result == XR_SESSION_LOSS_PENDING) return true;
        if (result == XR_ERROR_SESSION_LOST || result == XR_ERROR_INSTANCE_LOST ||
            result == XR_ERROR_HANDLE_INVALID || result == XR_ERROR_CALL_ORDER_INVALID) phase = Phase::Lost;
        report(result, call);
        return false;
    }

public:
    template<class Draw, class Report>
    bool Write(XrSwapchain chain, const SwapchainCalls& calls, Draw draw, Report report) {
        if (phase == Phase::Lost) return false;
        const XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO, nullptr};
        if (phase == Phase::Releasing) {
            if (!Completed(calls.release(chain, &release), "xrReleaseSwapchainImage", report)) return false;
            phase = Phase::Idle;
        }
        if (phase == Phase::Idle) {
            const XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO, nullptr};
            if (!Completed(calls.acquire(chain, &acquire, &index), "xrAcquireSwapchainImage", report)) return false;
            phase = Phase::Waiting;
        }
        const XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, 100000000};
        const XrResult ready = calls.wait(chain, &wait);
        if (ready == XR_TIMEOUT_EXPIRED || !Completed(ready, "xrWaitSwapchainImage", report)) return false;
        phase = Phase::Releasing;
        const bool drawn = draw(index);
        if (!Completed(calls.release(chain, &release), "xrReleaseSwapchainImage", report)) return false;
        phase = Phase::Idle;
        return drawn;
    }
};

// Advance both swapchains even when only one is ready. A projection is valid
// only when the two images released during this frame contain its two views.
template<class Write>
bool WriteStereoImages(Write write) {
    const bool left = write(0);
    const bool right = write(1);
    return left && right;
}
}
