#include "../src/common/pose_authority.h"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace fc2vr::authority;

struct Pose {
    struct { float x, y, z; } position;
    struct { float x, y, z, w; } orientation;
};

constexpr PoseEvidence tracked{true, true, true, true, true};
constexpr PoseEvidence estimated{true, true, true, false, false};
constexpr PoseEvidence orientationOnly{true, false, true, false, true};

Pose At(float x, float degrees = 0) {
    const float halfAngle = degrees * (3.14159265358979323846f / 360.0f);
    return {{x, 0, 0}, {0, 0, std::sin(halfAngle), std::cos(halfAngle)}};
}

void Expect(PoseCache<Pose>& cache, const Pose& input, PoseEvidence evidence, bool hold,
            std::uint64_t now, const Pose& expected, bool held, const char* reason) {
    const auto sample = cache.Resolve(input, evidence, hold, now);
    assert(sample.visualValid && sample.held == held);
    assert(sample.pose.position.x == expected.position.x);
    assert(sample.pose.orientation.z == expected.orientation.z);
    assert(std::strcmp(cache.Reason(), reason) == 0);
}

void Run(bool hold) {
    PoseCache<Pose> cache;
    const auto initial = At(0), resting = At(0.019f, 5.9f), drift = At(0.049f);
    assert(!cache.Resolve({}, {}, hold, 0).visualValid);
    Expect(cache, drift, estimated, hold, 0, drift, false, "estimate");
    Expect(cache, initial, tracked, hold, 0, initial, false, "tracked");
    for (std::uint64_t ms = 10; ms <= 1200; ms += 10)
        Expect(cache, resting, tracked, hold, ms, resting, false, "tracked");
    Expect(cache, resting, estimated, hold, 1201, resting, hold, hold ? "idle" : "estimate");
    Expect(cache, drift, estimated, hold, 1250, hold ? resting : drift, hold, hold ? "idle" : "estimate");

    Expect(cache, initial, tracked, hold, 2000, initial, false, "tracked");
    const auto lastMoving = At(0.05f);
    for (std::uint64_t elapsed = 10; elapsed <= 100; elapsed += 10) {
        const auto moving = At(elapsed * 0.0005f);
        Expect(cache, moving, tracked, hold, 2000 + elapsed, moving, false, "tracked");
    }
    Expect(cache, drift, estimated, hold, 2110, drift, false, "estimate");
    Expect(cache, drift, estimated, hold, 2910, drift, false, "estimate");
    Expect(cache, drift, estimated, hold, 3609, drift, false, "estimate");
    Expect(cache, drift, estimated, hold, 3610, hold ? lastMoving : drift, hold, hold ? "lost >1.5 s" : "estimate");
    Expect(cache, drift, estimated, hold, 3710, hold ? lastMoving : drift, hold, hold ? "lost >1.5 s" : "estimate");

    Expect(cache, initial, tracked, hold, 4000, initial, false, "tracked");
    Expect(cache, drift, estimated, hold, 4001, drift, false, "estimate");
    const auto rotated = At(0, 6.1f);
    Expect(cache, initial, tracked, hold, 4100, initial, false, "tracked");
    Expect(cache, initial, tracked, hold, 5300, initial, false, "tracked");
    Expect(cache, rotated, tracked, hold, 5310, rotated, false, "tracked");
    Expect(cache, drift, estimated, hold, 5320, drift, false, "estimate");
    const auto inactive = cache.Resolve(drift, orientationOnly, hold, 5330);
    assert(inactive.visualValid == hold && inactive.held == hold);
    if (hold) assert(inactive.pose.orientation.z == rotated.orientation.z);
    assert(std::strcmp(cache.Reason(), "inactive") == 0);

    cache.Clear();
    assert(!cache.Resolve({}, {}, hold, 5400).visualValid);
    Expect(cache, drift, estimated, hold, 8000, drift, false, "estimate");
    Expect(cache, initial, tracked, hold, 8001, initial, false, "tracked");
    Expect(cache, drift, estimated, hold, 8002, drift, false, "estimate");
}

int main() {
    assert(!estimated.Tracked() && !orientationOnly.Tracked());
    Run(true);
    Run(false);
    std::puts("PASS: idle latch and 3 cm estimate drift, moving estimate at 800 ms, hold at 1500 ms, tracking recovery, orientation reset, inactive fallback, opt-out, and Clear.");
    std::puts("Pose reasons checked: idle, estimate, lost >1.5 s, inactive.");
}
