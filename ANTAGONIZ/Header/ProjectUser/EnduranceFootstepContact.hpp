#pragma once

#include "EnduranceCharacterAnimation.hpp"
#include "EnduranceLocomotionPose.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace EnduranceCharacter
{
struct FootstepContact
{
    glm::vec3 point{}, normal{0, 1, 0};
};

// The authored contact is only a candidate: a swept/probed terrain surface
// and a low, corrected foot must agree before a dust puff is allowed. This
// consumes the existing physics snapshot, with no render-thread raycast.
inline bool footstepContact(const FootstepEvent& event, const LocomotionState& state,
    const LocomotionPoseDiagnostics& pose, FootstepContact& result)
{
    const auto finite = [](float v)
    {
        std::uint32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        return (bits & 0x7f800000u) != 0x7f800000u;
    };
    const auto finite3 = [&](const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); };
    if (event.foot >= 2 || !finite(event.ageSeconds) || event.ageSeconds < 0 || event.ageSeconds > .10f ||
        !state.grounded || state.spawnPending || state.waitingForCollision ||
        state.mode != LocomotionMode::Grounded || !finite3(state.relativeVelocity) ||
        glm::dot(state.relativeVelocity, state.relativeVelocity) < .35f * .35f)
        return false;
    const auto& probe = state.footProbes[event.foot];
    const auto& hit = probe.surface;
    const auto& ankle = pose.feetWorld[event.foot];
    const float clearance = pose.footClearance[event.foot];
    if (!probe.valid || !hit.anchor.id || hit.kind != Ge::SurfaceKind::ProceduralTerrain ||
        !finite3(ankle) || !finite3(hit.point) || !finite3(hit.normal) ||
        !finite(clearance) || clearance < 0 || clearance > .3f)
        return false;
    const float lengthSquared = glm::dot(hit.normal, hit.normal);
    if (!finite(lengthSquared) || lengthSquared < .5f || lengthSquared > 1.5f) return false;
    const glm::vec3 normal = hit.normal / std::sqrt(lengthSquared);
    if (normal.y < .45f) return false;
    const glm::vec3 sole = ankle - glm::vec3(0, clearance, 0);
    const float lift = glm::dot(sole - hit.point, normal);
    // Permit the small authored/IK clearance, but never a raised swing foot.
    if (lift < -.14f || lift > .16f) return false;
    const glm::vec3 point = sole - normal * lift;
    // The probe is based on the preceding pose; allow one stride's lateral
    // movement, not arbitrary extrapolation across a ledge or missing terrain.
    if (glm::dot(point - hit.point, point - hit.point) > .8f * .8f) return false;
    result = {point + normal * .012f, normal};
    return true;
}

struct FootstepScrape
{
    FootstepEvent event;
    FootstepContact contact;
    float strength = 0;
};
struct FootstepScrapeBatch
{
    std::array<FootstepScrape, 2> emissions{};
    unsigned count = 0;
};

// A sliding foot has no repeating gait impacts. Emit from its validated sole
// at a bounded, simulation-time cadence instead. No additional collision query
// or allocation, and no deferred burst after a missing surface or a pause.
class FootstepScrapeEmitter
{
public:
    void reset() { m_phase = 0; m_active = false; m_nextFoot = 0; }
    FootstepScrapeBatch update(CharacterAnimationMode mode, const LocomotionState& state,
        const LocomotionPoseDiagnostics& pose, float dt)
    {
        FootstepScrapeBatch batch;
        const bool slide = mode == CharacterAnimationMode::SlideEntry ||
            mode == CharacterAnimationMode::SlideHold || mode == CharacterAnimationMode::SlideRecovery;
        const bool slowing = mode == CharacterAnimationMode::RunToWalk;
        std::uint32_t bits;
        std::memcpy(&bits, &dt, sizeof(bits));
        if (!state.braking || (!slide && !slowing) || (bits & 0x7f800000u) == 0x7f800000u || dt < 0)
        { reset(); return batch; }
        std::array<FootstepContact, 2> contacts;
        std::array<bool, 2> valid{};
        for (unsigned side = 0; side < 2; ++side)
        {
            FootstepEvent event; event.foot = side;
            valid[side] = footstepContact(event, state, pose, contacts[side]);
        }
        if (!valid[0] && !valid[1]) { reset(); return batch; }
        const float speed = glm::length(state.relativeVelocity);
        if (speed < .75f)
        { reset(); return batch; }
        if (dt == 0) return batch;
        const float strength = std::clamp(speed / 40.0f, 0.0f, 1.0f);
        const float rate = slide ? 10.0f + 8.0f * strength : 4.0f + 4.0f * strength;
        if (!m_active) { m_phase = 1; m_active = true; }
        m_phase += (std::min)(dt, .1f) * rate;
        const unsigned due = static_cast<unsigned>(m_phase);
        m_phase -= float(due); // Never replay excess events after a slow frame.
        batch.count = (std::min)(due, unsigned(batch.emissions.size()));
        for (unsigned i = 0; i < batch.count; ++i)
        {
            const unsigned side = valid[m_nextFoot] ? m_nextFoot : 1u - m_nextFoot;
            auto& emission = batch.emissions[i];
            emission.event.foot = side;
            emission.event.sequence = ++m_sequence;
            emission.contact = contacts[side];
            emission.strength = strength;
            m_nextFoot = 1u - side;
        }
        return batch;
    }
private:
    float m_phase = 0;
    unsigned m_nextFoot = 0;
    std::uint64_t m_sequence = 0;
    bool m_active = false;
};
}
