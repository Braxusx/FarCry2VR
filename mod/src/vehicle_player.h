#pragma once
#include <windows.h>
#include <cstdint>

namespace vehicle_player {
struct Candidate {uintptr_t pawn=0,vehicle=0,entity=0,impl=0,havok=0;};
bool Initialize(HMODULE);
void SetTracking(bool);
bool Tracking();
// Capture before resolving a native pawn. A clear, disable or reload invalidates
// even an in-flight publication that has not finished its native queries.
uint64_t Generation();
// Native game thread only; caller has resolved the local pawn's current driver
// vehicle. All handles/IDs and occupied driver-seat state are revalidated here.
// Invalid publication revokes the previous identity. No native object is owned.
bool PublishCandidate(const Candidate&,uint64_t nowMs,uint64_t generation);
void Clear();
// Physics/damage callbacks: bounded raw reads only, never engine methods or
// entity queries. An expired or changed owner/seat/world fails closed.
bool MatchesWheeledImpl(uintptr_t impl);
struct DrivingLease { uintptr_t havok=0,entity=0; uint64_t serial=0; };
DrivingLease CurrentDriver(); // fresh publication only, physics must also validate ownership
bool IsPublishedHavok(uintptr_t havok); // fast rejection only, not proof of ownership
bool MatchesVehiclePhysics(uintptr_t component);
enum class MatchReason {Matched,NoLease,StaleLease,OwnerGraph,ContextChanged,
    InvalidComponent,DifferentOwner,Wrapper,DriverSeat};
struct MatchDiagnostic {
    MatchReason reason=MatchReason::NoLease;
    uint64_t leaseAgeMs=0,leasedVehicleId=0,componentVehicleId=0;
};
// Optional bounded per-hit evidence; this does not change eligibility.
bool MatchesVehiclePhysics(uintptr_t component,MatchDiagnostic* diagnostic);
const char* MatchReasonName(MatchReason);
}
