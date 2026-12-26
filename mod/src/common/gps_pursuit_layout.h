#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fc2vr::gps {

constexpr unsigned MaxMarkers = 16;
constexpr unsigned MaxFootContacts = 64;
constexpr unsigned MaxContacts = 16 + MaxFootContacts;

enum class CombatTarget { Missing, Player, Other };
enum class Gun { Hidden, Green, Yellow, Red };

// Retail CPawnAgent armies 0/1 are the two military factions. State 2 is
// alert, 3..5 are combat. An investigation starts before a combat target exists.
constexpr Gun GunFor(unsigned army, unsigned state, CombatTarget target, bool wasRed) {
    if (army > 1 || state > 5) return Gun::Hidden;
    if (state == 2) return target == CombatTarget::Player ? Gun::Red : Gun::Yellow;
    if (state < 2 || target == CombatTarget::Other) return Gun::Green;
    return target == CombatTarget::Player || wasRed ? Gun::Red : Gun::Green;
}

// Keep the investigation hold separate from combat/search memory. A
// brief investigation must not latch red in combat without a player target.
struct FootAlert {
    static constexpr uint32_t Investigation = 1u << 28;
    static constexpr uint32_t GraceMs = 450;
    uint32_t lastInvestigation = 0;
    bool investigating = false, combat = false;

    Gun Update(unsigned army, unsigned state, CombatTarget target, uint32_t flags, uint32_t now) {
        const Gun base = GunFor(army, state, target, combat);
        if (base == Gun::Hidden) {
            *this = {};
            return base;
        }
        combat = base == Gun::Red;
        if (flags & Investigation) {
            lastInvestigation = now;
            investigating = true;
        } else if (now - lastInvestigation >= GraceMs) {
            investigating = false;
        }
        return investigating && base == Gun::Green ? Gun::Yellow : base;
    }
};

struct ContactPosition {
    uint64_t id = 0;
    float world[3]{};
    bool onFoot = false, alerted = false, yellow = false, boat = false;
};

// Smooth only the enemy's world position. The map is still reprojected from
// the current pose each frame, including when the player turns in place.
struct ContactMotion {
    ContactPosition previous[MaxContacts]{};
    unsigned previousCount = 0;

    void Update(ContactPosition* contacts, unsigned count, unsigned elapsedMs) {
        if (elapsedMs <= 150) {
            const float blend = 1.f - std::exp(-float(elapsedMs) / 65.f);
            for (unsigned i = 0; i < count; ++i) {
                auto& contact = contacts[i];
                const auto old = std::find_if(previous, previous + previousCount,
                    [&](const ContactPosition& entry) { return entry.id == contact.id && entry.onFoot == contact.onFoot; });
                if (old == previous + previousCount) continue;
                const float dx = contact.world[0] - old->world[0];
                const float dy = contact.world[1] - old->world[1];
                const float dz = contact.world[2] - old->world[2];
                if (dx*dx + dy*dy + dz*dz > 144.f) continue;
                for (unsigned axis = 0; axis < 3; ++axis)
                    contact.world[axis] = old->world[axis] + blend * (contact.world[axis] - old->world[axis]);
            }
        }
        std::copy_n(contacts, count, previous);
        previousCount = count;
    }
};

struct MarkerPoint {
    uint64_t vehicle;
    float x, y;
    float iconX, iconY;
    bool onFoot = false, alerted = false, yellow = false, boat = false;
};

struct MarkerLayout {
    struct Placement {
        uint64_t id = 0;
        int col = 0, row = 0;
        float targetX = 0, targetY = 0, drawnX = 0, drawnY = 0;
    };
    Placement previous[MaxMarkers]{};

    // Remember each contact's displacement from its actual map position. A
    // retained placement has a small overlap allowance, while changing slots
    // requires extra clearance. Only the displacement is eased, so turning the
    // map or moving the player still updates the true position immediately.
    unsigned Update(MarkerPoint* points, unsigned count, float width, float height, unsigned elapsedMs) {
        std::sort(points, points + count, [](const MarkerPoint& a, const MarkerPoint& b) {
            return a.vehicle < b.vehicle;
        });
        constexpr int offsets[][2]{
            {1,0}, {-1,0}, {0,1}, {0,-1}, {1,1}, {1,-1}, {-1,1}, {-1,-1}
        };
        const float stepX = width + .012f, stepY = height + .012f;
        const float edgeX = (.986f - width) * .5f, edgeY = (.986f - height) * .5f;
        const float blend = 1.f - std::exp(-float(elapsedMs) / 65.f);
        Placement next[MaxMarkers]{};
        unsigned shifted = 0;

        for (unsigned i = 0; i < count; ++i) {
            auto& point = points[i];
            auto& placed = next[i];
            placed.id = point.vehicle;
            placed.targetX = std::clamp(point.x, -edgeX, edgeX);
            placed.targetY = std::clamp(point.y, -edgeY, edgeY);
            const auto old = std::find_if(previous, previous + MaxMarkers,
                [&](const Placement& entry) { return entry.id == point.vehicle; });
            const bool hasHistory = old != previous + MaxMarkers && elapsedMs <= 150;
            float bestScore = 1e9f;
            const auto trySlot = [&](int col, int row) {
                const float x = std::clamp(point.x + col * stepX, -edgeX, edgeX);
                const float y = std::clamp(point.y + row * stepY, -edgeY, edgeY);
                const bool retained = hasHistory && old->col == col && old->row == row;
                const float clearance = !hasHistory ? 0.f : retained ? -.008f : .014f;
                const float dx = x - point.x, dy = y - point.y;
                const float score = dx*dx + dy*dy + (hasHistory && !retained ? .0045f : 0.f);
                if (score >= bestScore) return;
                for (unsigned j = 0; j < i; ++j)
                    if (std::abs(x - next[j].targetX) < width + clearance
                        && std::abs(y - next[j].targetY) < height + clearance) return;
                bestScore = score;
                placed.col = col;
                placed.row = row;
                placed.targetX = x;
                placed.targetY = y;
            };
            if (hasHistory) trySlot(old->col, old->row);
            trySlot(0, 0);
            if (bestScore != 0.f)
                for (int ring = 1; ring <= 3; ++ring)
                    for (const auto& offset : offsets) trySlot(ring * offset[0], ring * offset[1]);

            placed.drawnX = placed.targetX - point.x;
            placed.drawnY = placed.targetY - point.y;
            if (hasHistory) {
                placed.drawnX = old->drawnX + blend * (placed.drawnX - old->drawnX);
                placed.drawnY = old->drawnY + blend * (placed.drawnY - old->drawnY);
            }
            point.iconX = std::clamp(point.x + placed.drawnX, -edgeX, edgeX);
            point.iconY = std::clamp(point.y + placed.drawnY, -edgeY, edgeY);
            if (placed.col || placed.row) ++shifted;
        }
        std::copy(next, next + MaxMarkers, previous);
        return shifted;
    }
};

}
