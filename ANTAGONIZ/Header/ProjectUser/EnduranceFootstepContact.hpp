#pragma once

#include "EnduranceCharacterAnimation.hpp"
#include "EnduranceLocomotionPose.hpp"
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
}
