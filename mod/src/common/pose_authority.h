#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::authority {
constexpr std::uint64_t MaxAgeMs = 100;
constexpr std::uint64_t GripGapMs = 250;
struct Stamp {
    std::uint64_t sequence = 0, receivedMs = 0, generation = 0;
    std::uint64_t handGeneration[2]{};
    std::int64_t predictedTime = 0;   // XR display clock; never used for elapsed freshness
    bool focused = false, synced = false;
    std::uint64_t publicationGaps = 0;
    std::uint64_t supportSqueeze = 0;  // Same physical left press, including while only its pose is lost.
};
class SupportSqueeze {
    std::uint64_t serial = 0, held = 0;
public:
    void Update(float value) {
        if (!(value > .35f)) held = 0;
        else if (!held) held = ++serial;
    }
    std::uint64_t Held() const { return held; }
    template<class Owns> bool ResumePose(const Stamp& previous,bool tracked,bool wasTracked,
            float trigger,std::uint64_t now,Owns owns) const {
        if (!tracked || !(trigger <= .15f)) return false;
        // A release can complete on a continuously tracked hand. A release
        // first observed while the hand was hidden never commits a gesture.
        const auto press=held?held:(wasTracked?previous.supportSqueeze:0);
        return press && owns(previous,press,now);
    }
};
inline bool SameContext(const Stamp& source, const Stamp& current, int hand = -1) {
    return source.sequence && source.sequence <= current.sequence && source.receivedMs <= current.receivedMs
        && source.focused && source.synced && current.focused && current.synced
        && source.generation == current.generation
        && (hand < 0 || (hand < 2 && source.handGeneration[hand] == current.handGeneration[hand]));
}
inline bool Fresh(const Stamp& source, const Stamp& current, std::uint64_t nowMs, int hand = -1) {
    return SameContext(source,current,hand) && nowMs >= source.receivedMs
        && nowMs-source.receivedMs <= MaxAgeMs && nowMs >= current.receivedMs
        && nowMs-current.receivedMs <= MaxAgeMs;
}
// A latched ATV grip already supports a 350 ms pause in the steering
// integrator. This only preserves its baseline across a missed publication.
// Fresh() still rejects every input older than 100 ms.
constexpr std::uint64_t BarGapMs=350;
inline bool BriefPublicationGap(const Stamp& last, std::uint64_t nowMs,std::uint64_t barGripMs=0) {
    const bool bars=barGripMs && barGripMs<=last.receivedMs && last.receivedMs-barGripMs<=MaxAgeMs;
    return last.sequence && last.focused && last.synced && nowMs>=last.receivedMs
        && nowMs-last.receivedMs>MaxAgeMs && nowMs-last.receivedMs<=(bars?BarGapMs:GripGapMs);
}
struct PoseEvidence {
    bool active = false, positionValid = false, orientationValid = false;
    bool positionTracked = false, orientationTracked = false;
    bool Valid() const { return active && positionValid && orientationValid; }
    bool Tracked() const { return Valid() && positionTracked && orientationTracked; }
};
template<class Pose> bool FinitePosition(const Pose& p) {
    return std::isfinite(p.position.x) && std::isfinite(p.position.y) && std::isfinite(p.position.z);
}
template<class Pose> bool FiniteOrientation(const Pose& p) {
    const auto& q = p.orientation; const float n = q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;
    return std::isfinite(n) && n > 0.25f && n < 4;
}
// A held visual pose never changes the original location evidence.
template<class Pose> struct PoseResult { Pose pose{}; bool visualValid = false, held = false; };
constexpr float StillPositionMeters = 0.02f;
constexpr float StillOrientationDegrees = 6.0f;
constexpr std::uint64_t IdleBeforeLossMs = 1000;
constexpr std::uint64_t HoldAfterLossMs = 1500;

template<class Pose> class PoseCache {
    Pose saved{}, anchor{};
    std::uint64_t stillSince = 0, lostSince = 0;
    bool have = false, lost = false, idleAtLoss = false;
    const char* reason = "inactive";

    bool WithinAnchor(const Pose& raw) const {
        const auto& p = raw.position;
        const auto& a = anchor.position;
        const float dx = p.x - a.x, dy = p.y - a.y, dz = p.z - a.z;
        if (dx*dx + dy*dy + dz*dz > StillPositionMeters * StillPositionMeters) return false;

        const auto& q = raw.orientation;
        const auto& r = anchor.orientation;
        const float dot = q.x*r.x + q.y*r.y + q.z*r.z + q.w*r.w;
        const float qNormSq = q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w;
        const float rNormSq = r.x*r.x + r.y*r.y + r.z*r.z + r.w*r.w;
        // Squaring the normalized dot compares the shortest rotation and treats q and -q alike.
        const float limit = std::cos(StillOrientationDegrees * (3.14159265358979323846f / 360.0f));
        return dot*dot >= qNormSq * rNormSq * limit*limit;
    }

public:
    PoseResult<Pose> Resolve(const Pose& raw, const PoseEvidence& evidence, bool hold, std::uint64_t nowMs) {
        if (evidence.Tracked()) {
            if (!have || lost || !WithinAnchor(raw)) {
                anchor = raw;
                stillSince = nowMs;
            }
            saved = raw;
            have = true;
            lost = idleAtLoss = false;
            lostSince = 0;
            reason = "tracked";
            return {raw, true, false};
        }

        if (have && !lost) {
            lost = true;
            lostSince = nowMs;
            idleAtLoss = nowMs - stillSince >= IdleBeforeLossMs;
        }

        if (!evidence.Valid()) {
            reason = "inactive";
            return hold && have ? PoseResult<Pose>{saved, true, true} : PoseResult<Pose>{};
        }
        if (hold && have && idleAtLoss) {
            reason = "idle";
            return {saved, true, true};
        }
        if (hold && have && nowMs - lostSince >= HoldAfterLossMs) {
            reason = "lost >1.5 s";
            return {saved, true, true};
        }
        reason = "estimate";
        return {raw, true, false};
    }

    const char* Reason() const { return reason; }
    void Clear() { *this = {}; }
};
class RearmGate {
    bool armed = false;
public:
    bool Update(bool current, bool neutral) {
        if (!current) armed = false;
        else if (neutral) armed = true;
        return armed;
    }
    void Clear() { armed = false; }
};
class SampleCursor {
    std::uint64_t generation = 0, sequence = 0;
public:
    bool Take(const Stamp& stamp) {
        if (!stamp.sequence || (generation == stamp.generation && stamp.sequence <= sequence)) return false;
        generation = stamp.generation; sequence = stamp.sequence; return true;
    }
    void Clear() { generation = sequence = 0; }
};
inline float FiniteAxis(float v, float low = -1, float high = 1) {
    return !std::isfinite(v) ? 0 : v < low ? low : v > high ? high : v;
}
inline bool SameOwner(const void* leased, const void* current) { return leased && leased == current; }
} // namespace fc2vr::authority
