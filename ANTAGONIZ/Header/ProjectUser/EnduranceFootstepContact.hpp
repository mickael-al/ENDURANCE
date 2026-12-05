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

namespace FootstepContactDetail
{
inline bool finite(float v)
{
    std::uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}
inline bool finite3(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }

// Common eligibility for an authored contact and an existing terrain probe.
// Never query, extrapolate or invent terrain on the render/audio thread.
inline bool surface(const FootstepEvent& event, const LocomotionState& state,
    FootstepContact& result)
{
    if (event.foot >= 2 || !finite(event.ageSeconds) || event.ageSeconds < 0 || event.ageSeconds > .10f ||
        !state.grounded || state.spawnPending || state.waitingForCollision ||
        state.mode != LocomotionMode::Grounded || !finite3(state.relativeVelocity) ||
        glm::dot(state.relativeVelocity, state.relativeVelocity) < .35f * .35f)
        return false;
    const auto& probe = state.footProbes[event.foot];
    const auto& hit = probe.surface;
    if (!probe.valid || !hit.anchor.id || hit.kind != Ge::SurfaceKind::ProceduralTerrain ||
        !finite3(hit.point) || !finite3(hit.normal))
        return false;
    const float lengthSquared = glm::dot(hit.normal, hit.normal);
    if (!finite(lengthSquared) || lengthSquared < .5f || lengthSquared > 1.5f) return false;
    const glm::vec3 normal = hit.normal / std::sqrt(lengthSquared);
    if (normal.y < .45f) return false;
    result = {hit.point, normal};
    return true;
}
}

// Sound follows the authored footfall, which may have crossed between renders.
// The latest physics probe is a real ground point; the displayed ankle belongs
// to a different instant and must not veto an already crossed contact at speed.
inline bool footstepAudioContact(const FootstepEvent& event, const LocomotionState& state,
    FootstepContact& result)
{
    if (!event.sequence || !FootstepContactDetail::finite3(state.position) ||
        !FootstepContactDetail::surface(event, state, result)) return false;
    // Bound stale/remote probes around the actor, not around the moving ankle.
    // Four metres cover the normalized character's reach and physics/display
    // offset at sprint speed without extrapolating across unqueried terrain.
    const glm::vec3 offset = result.point - state.position;
    const float distanceSquared = glm::dot(offset, offset);
    if (!FootstepContactDetail::finite(distanceSquared) || distanceSquared > 4.0f * 4.0f) return false;
    result.point += result.normal * .012f;
    return true;
}

// Dust/friction need a low displayed sole as well as a queried surface so that
// particles remain visibly attached to the foot. Audio uses the event above.
inline bool footstepContact(const FootstepEvent& event, const LocomotionState& state,
    const LocomotionPoseDiagnostics& pose, FootstepContact& result)
{
    FootstepContact surface;
    if (!FootstepContactDetail::surface(event, state, surface)) return false;
    const auto& ankle = pose.feetWorld[event.foot];
    const float clearance = pose.footClearance[event.foot];
    if (!FootstepContactDetail::finite3(ankle) || !FootstepContactDetail::finite(clearance) ||
        clearance < 0 || clearance > .3f) return false;
    const glm::vec3 normal = surface.normal;
    const glm::vec3 sole = ankle - glm::vec3(0, clearance, 0);
    const float lift = glm::dot(sole - surface.point, normal);
    // Permit the small authored/IK clearance, but never a raised swing foot.
    if (lift < -.14f || lift > .16f) return false;
    const glm::vec3 point = sole - normal * lift;
    // The probe is based on the preceding pose; allow one stride's lateral
    // movement, not arbitrary extrapolation across a ledge or missing terrain.
    if (glm::dot(point - surface.point, point - surface.point) > .8f * .8f) return false;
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
