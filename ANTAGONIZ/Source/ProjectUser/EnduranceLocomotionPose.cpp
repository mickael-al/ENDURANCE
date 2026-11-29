#include "EnduranceLocomotionPose.hpp"
#include "ShapeBufferSkeleton.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>

namespace
{
bool finite(float v)
{
    std::uint32_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
bool finite(const glm::mat4& m)
{
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        if (!finite(m[c][r])) return false;
    return true;
}
float bound(float v, float fallback, float lo, float hi)
{ return finite(v) ? std::clamp(v, lo, hi) : fallback; }
glm::vec3 direction(glm::vec3 v, glm::vec3 fallback)
{
    const float square = glm::dot(v, v);
    return finite(v) && finite(square) && square > 1.e-12f ? v / std::sqrt(square) : fallback;
}
float smooth(float x)
{ x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
glm::mat3 basis(const glm::mat4& matrix)
{
    glm::vec3 x = direction(glm::vec3(matrix[0]), {1, 0, 0});
    glm::vec3 y = direction(glm::vec3(matrix[1]) - x * glm::dot(x, glm::vec3(matrix[1])), {0, 1, 0});
    glm::vec3 z = direction(glm::cross(x, y), {0, 0, 1});
    if (glm::dot(z, glm::vec3(matrix[2])) < 0) { z = -z; x = -x; }
    return glm::mat3(x, y, z);
}
std::string shortName(const std::string& name)
{
    const auto split = name.find_last_of(":|");
    return name.substr(split == std::string::npos ? 0 : split + 1);
}
glm::vec3 planePoint(glm::vec3 requested, const Ge::SurfaceHit& surface)
{
    const glm::vec3 normal = direction(surface.normal, {0, 1, 0});
    if (normal.y > .15f) requested.y += glm::dot(surface.point - requested, normal) / normal.y;
    return requested;
}
glm::quat limitedSlope(const glm::vec3& normal, float maximumAngle)
{
    const glm::quat tilt = glm::rotation(glm::vec3(0, 1, 0), normal);
    const float angle = 2.0f * std::acos(std::clamp(std::abs(tilt.w), 0.0f, 1.0f));
    return angle > maximumAngle ? glm::slerp(glm::quat(1, 0, 0, 0), tilt, maximumAngle / angle) : tilt;
}
bool identity(const glm::quat& rotation)
{
    // Exact identity only: small smoothing tails must retain their full response.
    return rotation.x == 0 && rotation.y == 0 && rotation.z == 0 && std::abs(rotation.w) == 1;
}
glm::mat4 rotationAround(const glm::quat& rotation, const glm::vec3& pivot)
{
    auto correction = glm::mat4_cast(glm::normalize(rotation));
    correction[3] = glm::vec4(pivot - glm::mat3(correction) * pivot, 1);
    return correction;
}

}

namespace EnduranceCharacter
{
bool LocomotionPose::bind(const Skeleton& skeleton)
{
    *this = LocomotionPose{};
    if (skeleton.bones.empty() || !finite(skeleton.inverseBindTransform)) return false;
    m_inverseBind = skeleton.inverseBindTransform;
    const std::size_t count = skeleton.bones.size();
    m_parents.reserve(count);
    for (const auto& bone : skeleton.bones)
    {
        if (!finite(bone.bindPose) || std::abs(glm::determinant(bone.bindPose)) < 1.e-12f) return false;
        m_parents.push_back(bone.parent);
        m_pose.push_back(bone.bindPose); m_bindPose.push_back(bone.bindPose);
    }
    std::vector<unsigned char> visited(count, 0);
    std::function<bool(std::size_t)> visit = [&](std::size_t i)
    {
        if (visited[i] == 2) return true;
        if (visited[i] == 1) return false;
        visited[i] = 1;
        const int parent = m_parents[i];
        if (parent >= 0 && (static_cast<std::size_t>(parent) >= count || !visit(parent))) return false;
        visited[i] = 2;
        return true;
    };
    for (std::size_t i = 0; i < count; ++i) if (!visit(i)) { *this = LocomotionPose{}; return false; }
    m_descendants.resize(count);
    for (std::size_t i = 0; i < count; ++i)
        for (int parent = static_cast<int>(i); parent >= 0; parent = m_parents[parent])
            m_descendants[parent].push_back(i);
    const auto find = [&](const std::string& name)
    {
        for (std::size_t i = 0; i < count; ++i)
            if (shortName(skeleton.bones[i].name) == name) return static_cast<int>(i);
        return -1;
    };
    m_hips = find("J_Bip_C_Hips");
    m_neck = find("J_Bip_C_Neck"); m_head = find("J_Bip_C_Head");
    if (m_hips < 0 || m_head < 0) return false;
    const auto contains = [&](int ancestor, int child)
    {
        const auto& below = m_descendants[ancestor];
        return std::find(below.begin(), below.end(), child) != below.end();
    };
    for (int side = 0; side < 2; ++side)
    {
        const std::string prefix = side == 0 ? "J_Bip_L_" : "J_Bip_R_";
        m_legs[side] = {find(prefix + "UpperLeg"), find(prefix + "LowerLeg"), find(prefix + "Foot"), find(prefix + "ToeBase")};
        m_arms[side] = {find(prefix + "UpperArm"), find(prefix + "LowerArm"), find(prefix + "Hand"), -1};
        for (const auto& limb : {m_legs[side], m_arms[side]})
        {
            if (limb.upper < 0 || limb.lower < 0 || limb.end < 0) return false;
            if (!contains(limb.upper, limb.lower) || !contains(limb.lower, limb.end)) return false;
        }
    }
    // Optional: missing chest bones redistribute the angle over the remaining
    // torso chain. Never accept a bone whose descendants include the legs.
    for (const auto* name : {"J_Bip_C_Spine", "J_Bip_C_Chest", "J_Bip_C_UpperChest"})
    {
        const int bone = find(name);
        if (bone < 0 || bone == m_hips || bone == m_head ||
            !contains(m_hips, bone) || !contains(bone, m_head) ||
            contains(bone, m_legs[0].upper) || contains(bone, m_legs[1].upper) ||
            (!m_spine.empty() && !contains(m_spine.back(), bone))) continue;
        m_spine.push_back(bone);
    }
    m_spineBranches.resize(m_spine.size());
    for (std::size_t i = 0; i < m_spine.size(); ++i)
    {
        const auto& descendants = m_descendants[m_spine[i]];
        if (i + 1 == m_spine.size()) m_spineBranches[i] = descendants;
        else
        {
            // Descendant lists follow bone index order and the accepted spine is
            // an ancestor chain, so this subtraction partitions its whole subtree.
            const auto& below = m_descendants[m_spine[i + 1]];
            std::set_difference(descendants.begin(), descendants.end(), below.begin(), below.end(),
                std::back_inserter(m_spineBranches[i]));
        }
    }
    m_world.resize(count); m_baseWorld.resize(count);
    return true;
}

std::array<Ge::SurfaceAnchor, 2> LocomotionPose::footProbeAnchors() const
{
    std::array<Ge::SurfaceAnchor, 2> anchors{};
    for (std::size_t i = 0; i < m_feet.size(); ++i)
        if (m_feet[i].planted && m_feet[i].valid)
            anchors[i] = {m_feet[i].surface, m_feet[i].localPoint, m_feet[i].localNormal};
    return anchors;
}

void LocomotionPose::reset()
{
    m_headAngles = glm::vec2(0); m_pelvisCorrection = 0;
    m_sprintLeanDegrees = m_landingLeanDegrees = 0;
    m_feet = {}; m_diagnostics = {}; m_probePositions = {};
}

void LocomotionPose::setFootContactWeights(const std::array<float, 2>& weights, bool enabled)
{
    m_hasContactWeights = enabled;
    for (int i = 0; i < 2; ++i) m_contactWeights[i] = bound(weights[i], 0, 0, 1);
}

void LocomotionPose::translate(int root, const glm::vec3& displacement)
{
    if (root < 0) return;
    for (std::size_t bone : m_descendants[root]) m_world[bone][3] += glm::vec4(displacement, 0.0f);
}

void LocomotionPose::rotate(int root, const glm::quat& rotation)
{
    if (root < 0 || identity(rotation)) return;
    const glm::vec3 pivot(m_world[root][3]);
    const glm::mat4 correction = rotationAround(rotation, pivot);
    for (std::size_t bone : m_descendants[root]) m_world[bone] = correction * m_world[bone];
}

void LocomotionPose::rotateSpine(const glm::quat& rotation)
{
    if (identity(rotation)) return;
    glm::mat4 cumulative(1);
    for (std::size_t i = 0; i < m_spine.size(); ++i)
    {
        // Deeper branches have not yet been touched. Transform their pivot by
        // earlier spine corrections before adding this joint's rotation.
        const glm::vec3 pivot(cumulative * m_world[m_spine[i]][3]);
        cumulative = rotationAround(rotation, pivot) * cumulative;
        for (const std::size_t bone : m_spineBranches[i]) m_world[bone] = cumulative * m_world[bone];
    }
}

glm::vec3 LocomotionPose::solve(const Limb& limb, const glm::vec3& requested, const glm::vec3& pole)
{
    const glm::vec3 first(m_world[limb.upper][3]), middle(m_world[limb.lower][3]), end(m_world[limb.end][3]);
    const float upperLength = glm::length(middle - first), lowerLength = glm::length(end - middle);
    if (upperLength < .001f || lowerLength < .001f) return end;
    const glm::vec3 axis = direction(requested - first, direction(end - first, {0, -1, 0}));
    const float maximumFlexion = glm::radians(155.0f);
    const float minimumReach = std::sqrt((std::max)(1.e-8f, upperLength * upperLength +
        lowerLength * lowerLength + 2.0f * upperLength * lowerLength * std::cos(maximumFlexion)));
    const float distance = std::clamp(glm::length(requested - first),
        minimumReach, upperLength + lowerLength - .001f);
    const glm::vec3 target = first + axis * distance;
    glm::vec3 bend = pole - axis * glm::dot(pole, axis);
    if (glm::dot(bend, bend) < 1.e-8f) bend = middle - first - axis * glm::dot(middle - first, axis);
    if (glm::dot(bend, bend) < 1.e-8f) bend = glm::cross(axis, std::abs(axis.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
    bend = direction(bend, {0, 0, 1});
    const float cosine = std::clamp((distance * distance + upperLength * upperLength - lowerLength * lowerLength) /
        (2.0f * distance * upperLength), -.99999f, .99999f);
    const glm::vec3 desiredMiddle = first + upperLength *
        (axis * cosine + bend * std::sqrt((std::max)(0.0f, 1.0f - cosine * cosine)));
    rotate(limb.upper, glm::rotation(direction(middle - first, axis), direction(desiredMiddle - first, axis)));
    const glm::vec3 movedMiddle(m_world[limb.lower][3]), movedEnd(m_world[limb.end][3]);
    rotate(limb.lower, glm::rotation(direction(movedEnd - movedMiddle, axis), direction(target - movedMiddle, axis)));
    return glm::vec3(m_world[limb.end][3]);
}

bool LocomotionPose::update(const std::vector<glm::mat4>& base,
    const LocomotionState& state, const glm::mat4& actorModelMatrix, float deltaSeconds, bool forceReset)
{
    if (m_parents.empty() || base.size() != m_parents.size() || !finite(actorModelMatrix) ||
        !finite(state.position) || !finite(state.velocity) || !finite(state.relativeVelocity) ||
        !finite(state.forward)) return false;
    const glm::mat4 sourceToWorld = actorModelMatrix * m_inverseBind;
    const float determinant = glm::determinant(sourceToWorld);
    if (!finite(determinant) || std::abs(determinant) < 1.e-12f) return false;
    for (const auto& matrix : base) if (!finite(matrix)) return false;
    if (forceReset) reset();
    const float dt = bound(deltaSeconds, 0, 0, .1f);
    const glm::vec3 up(0, 1, 0);
    const glm::vec3 forward = direction(glm::vec3(state.forward.x, 0, state.forward.z), {0, 0, 1});
    const glm::vec3 right = direction(glm::cross(up, forward), {1, 0, 0});
    const bool grounded = state.grounded && !state.waitingForCollision && state.mode != LocomotionMode::Hanging;
    const float speed = glm::length(state.relativeVelocity);
    const bool idle = grounded && speed <= bound(settings.idleSpeed, .18f, .01f, .5f);
    const float maxCorrection = bound(settings.maximumFootCorrection, .10f, 0, .20f);
    const float footAlpha = 1.0f - std::exp(-dt * bound(settings.footResponse, 18, 1, 60));
    for (std::size_t i = 0; i < base.size(); ++i) m_baseWorld[i] = m_world[i] = sourceToWorld * base[i];
    std::array<glm::vec3, 2> targets;
    std::array<float, 2> clearances;

    for (int i = 0; i < 2; ++i)
    {
        auto& foot = m_feet[i];
        const auto& leg = m_legs[i];
        const auto& probe = state.footProbes[i];
        const auto& surface = probe.surface;
        const glm::vec3 authored(m_baseWorld[leg.end][3]);
        // Derive the ankle-to-sole offset from the actual rig and its normalized
        // model transform, rather than assuming a bone-local axis or FBX units.
        clearances[i] = std::clamp(glm::vec3(sourceToWorld * m_bindPose[leg.end][3]).y - state.position.y, .02f, .14f);
        m_diagnostics.footClearance[i] = clearances[i];
        m_probePositions[i] = authored - up * clearances[i];
        foot.impactAge += dt;
        foot.replantDelay = (std::max)(0.0f, foot.replantDelay - dt);
        bool usable = grounded && probe.valid && finite(surface.point) && finite(surface.normal) &&
            direction(surface.normal, up).y > .15f;
        glm::vec3 surfacePoint = usable ? planePoint(authored, surface) : m_probePositions[i];
        glm::vec3 normal = usable ? direction(surface.normal, up) : up;
        const float authoredLift = authored.y - surfacePoint.y - clearances[i];
        // Only compensate ground height around a low authored foot. Lifting the
        // foot in the clip must never be cancelled by the IK pass.
        float contact = usable ? 1.0f - smooth((authoredLift - .015f) / .10f) : 0.0f;
        if (!idle && m_hasContactWeights) contact *= m_contactWeights[i];

        if (!idle || !usable || contact < .5f) foot.valid = false;
        if (foot.valid)
        {
            const Ge::SurfaceHit* support = nullptr;
            if (state.support.anchor.id == foot.surface) support = &state.support;
            for (const auto& hit : state.footProbes)
                if (hit.valid && hit.surface.anchor.id == foot.surface) support = &hit.surface;
            if (support && finite(support->localToWorld) && std::abs(glm::determinant(support->localToWorld)) > 1.e-10f)
            {
                foot.point = glm::vec3(support->localToWorld * glm::vec4(foot.localPoint, 1));
                foot.normal = direction(glm::transpose(glm::inverse(glm::mat3(support->localToWorld))) * foot.localNormal, up);
                // A new idle clip may deliberately reposition a foot. Release
                // it rather than pulling the knee sideways out of that pose.
                const auto offset = foot.point - surfacePoint;
                if (glm::length(glm::vec2(offset.x, offset.z)) > .16f)
                {
                    foot.valid = false;
                    foot.replantDelay = .18f;
                }
            }
            else foot.valid = false;
        }
        // An authored change of stance must release the old anchor first.
        // Let its horizontal correction decay before acquiring another one;
        // replacing it in this same update would snap the foot to the new pose.
        const bool canReplant = foot.replantDelay <= 0 &&
            glm::length(glm::vec2(foot.correction.x, foot.correction.z)) < .01f;
        if (idle && usable && contact >= .5f && !foot.valid && canReplant && surface.anchor.id &&
            finite(surface.localToWorld) && std::abs(glm::determinant(surface.localToWorld)) > 1.e-10f)
        {
            foot.point = planePoint(surfacePoint + glm::vec3(foot.correction.x, 0, foot.correction.z), surface);
            foot.normal = normal; foot.surface = surface.anchor.id;
            foot.localPoint = glm::vec3(glm::inverse(surface.localToWorld) * glm::vec4(foot.point, 1));
            foot.localNormal = glm::transpose(glm::mat3(surface.localToWorld)) * foot.normal;
            foot.valid = true;
            ++m_diagnostics.footfallSequence;
        }
        foot.planted = idle && foot.valid;
        if (foot.planted) { surfacePoint = foot.point; normal = foot.normal; m_probePositions[i] = foot.point; }
        glm::vec3 desiredCorrection(0);
        if (usable)
        {
            desiredCorrection.y = std::clamp(surfacePoint.y + clearances[i] - authored.y, -maxCorrection, maxCorrection) * contact;
            if (foot.planted)
            {
                desiredCorrection.x = surfacePoint.x - authored.x;
                desiredCorrection.z = surfacePoint.z - authored.z;
            }
        }
        // Horizontal corrections are reserved for idle anchors. In a moving
        // clip the authored stride owns XZ, including 40 m/s sprint contacts.
        if (!idle) { foot.correction.x = 0; foot.correction.z = 0; }
        foot.correction = glm::mix(foot.correction, desiredCorrection, footAlpha);
        if (foot.planted)
        {
            foot.correction.x = desiredCorrection.x;
            foot.correction.z = desiredCorrection.z;
        }
        targets[i] = authored + foot.correction;
        const glm::quat wantedSlope = glm::slerp(glm::quat(1, 0, 0, 0),
            limitedSlope(normal, glm::radians(bound(settings.maximumFootTiltDegrees, 22, 0, 45))), contact);
        foot.slope = glm::normalize(glm::slerp(foot.slope, wantedSlope, footAlpha));
        const bool isContact = usable && contact > .5f;
        if (isContact && !foot.wasContact && !idle)
        { foot.impactAge = 0; ++m_diagnostics.footfallSequence; }
        foot.wasContact = isContact;
        m_diagnostics.footImpact[i] = idle ? 0.0f : std::exp(-foot.impactAge / .065f);
    }

    // A small shared pelvis lowering allows low ankles to reach a slope without
    // lengthening bones. It is ground adaptation, not a generated run bounce.
    float desiredDrop = 0;
    for (int i = 0; i < 2; ++i)
    {
        const auto& leg = m_legs[i];
        if (!grounded || glm::length(m_feet[i].correction) < 1.e-6f) continue;
        const glm::vec3 hip(m_world[leg.upper][3]);
        const float length = glm::length(glm::vec3(m_world[leg.lower][3]) - hip) +
            glm::length(glm::vec3(m_world[leg.end][3] - m_world[leg.lower][3]));
        const glm::vec3 reach = targets[i] - hip;
        const float verticalSquare = length * length - reach.x * reach.x - reach.z * reach.z;
        if (verticalSquare > 0) desiredDrop = (std::max)(desiredDrop, hip.y - targets[i].y - std::sqrt(verticalSquare));
    }
    desiredDrop = std::clamp(desiredDrop, 0.0f, bound(settings.maximumPelvisCorrection, .04f, 0, .08f));
    m_pelvisCorrection = glm::mix(m_pelvisCorrection, desiredDrop, footAlpha);
    if (m_pelvisCorrection > 1.e-6f) translate(m_hips, -up * m_pelvisCorrection);
    for (int i = 0; i < 2; ++i)
    {
        const auto& leg = m_legs[i];
        glm::vec3 solved(m_world[leg.end][3]);
        if (glm::length(targets[i] - solved) > 1.e-5f)
        {
            const glm::vec3 hip(m_world[leg.upper][3]), knee(m_world[leg.lower][3]);
            const glm::vec3 authoredAxis = direction(glm::vec3(m_baseWorld[leg.end][3]) - hip, -up);
            const glm::vec3 kneePole = knee - hip - authoredAxis * glm::dot(knee - hip, authoredAxis);
            solved = solve(leg, targets[i], glm::dot(kneePole, kneePole) > 1.e-8f ? kneePole : forward);
        }
        // Restore the authored foot orientation after the leg rotations, then
        // apply the limited slope tilt. Rotations propagate to its toe children.
        const glm::quat authoredRotation = glm::normalize(glm::quat_cast(basis(m_baseWorld[leg.end])));
        const glm::quat currentRotation = glm::normalize(glm::quat_cast(basis(m_world[leg.end])));
        rotate(leg.end, m_feet[i].slope * authoredRotation * glm::inverse(currentRotation));
        m_diagnostics.footTargetError[i] = glm::length(solved - targets[i]);
        if (m_diagnostics.footTargetError[i] > .025f) m_feet[i].planted = m_feet[i].valid = false;
        m_diagnostics.planted[i] = m_feet[i].planted;
        m_diagnostics.feetWorld[i] = solved;
    }

    // A small additive torso tilt leaves the physical capsule, pelvis and the
    // corrected legs untouched. The fixed world axis follows character facing,
    // not the camera; sharing the angle avoids a single sharp spine hinge.
    float wantedLean = 0;
    const float maximumSpeed = bound(settings.maximumRunSpeed, 40, 1, 200);
    if (m_sprintLeanEnabled && !m_spine.empty() && grounded &&
        state.mode == LocomotionMode::Grounded && !state.braking)
    {
        const float startSpeed = bound(settings.sprintLeanStartSpeed,
            (std::min)(25.0f, maximumSpeed - .001f), 0, maximumSpeed - .001f);
        wantedLean = bound(settings.sprintLeanDegrees, 8, 0, 20) *
            std::clamp((speed - startSpeed) / (maximumSpeed - startSpeed), 0.0f, 1.0f);
    }
    float wantedLandingLean = 0;
    if (m_landingLeanEnabled && !m_spine.empty() && !state.grounded &&
        !state.waitingForCollision && !state.spawnPending &&
        state.mode == LocomotionMode::Airborne && state.velocity.y <= .1f)
    {
        // Falling straight down must keep the authored pose, even after a
        // very high jump. Only horizontal travel anticipates a running landing.
        const float horizontalSpeed = glm::length(glm::vec2(state.velocity.x, state.velocity.z));
        wantedLandingLean = bound(settings.landingLeanDegrees, 8, 0, 10) *
            std::clamp(horizontalSpeed / maximumSpeed, 0.0f, 1.0f);
    }
    // Mutually exclusive targets and an identical response crossfade smoothly
    // from forward sprint lean to backward landing anticipation. The feet stay
    // authored while the upper body moves back, preparing for the impact.
    const float leanAlpha = 1.0f - std::exp(-dt * bound(settings.sprintLeanResponse, 10, 1, 30));
    m_sprintLeanDegrees = glm::mix(m_sprintLeanDegrees, wantedLean, leanAlpha);
    m_landingLeanDegrees = glm::mix(m_landingLeanDegrees, wantedLandingLean, leanAlpha);
    if (!m_spine.empty())
    {
        const glm::quat lean = glm::angleAxis(glm::radians(m_sprintLeanDegrees - m_landingLeanDegrees) /
            static_cast<float>(m_spine.size()), right);
        rotateSpine(lean);
    }
    m_diagnostics.sprintLeanDegrees = m_sprintLeanDegrees;
    m_diagnostics.landingLeanDegrees = m_landingLeanDegrees;

    glm::vec2 wantedLook(0);
    if (state.aiming && finite(state.aimDirection))
    {
        const glm::vec3 look = direction(state.aimDirection, forward);
        const float yaw = std::atan2(glm::dot(look, right), glm::dot(look, forward));
        const float behindFade = 1.0f - smooth((std::abs(yaw) - 1.6f) / 1.2f);
        wantedLook.x = std::clamp(yaw, -glm::radians(bound(settings.maximumHeadYawDegrees, 40, 0, 70)),
            glm::radians(bound(settings.maximumHeadYawDegrees, 40, 0, 70))) * behindFade;
        wantedLook.y = std::clamp(std::asin(std::clamp(look.y, -1.0f, 1.0f)),
            -glm::radians(bound(settings.maximumHeadPitchDegrees, 20, 0, 40)),
            glm::radians(bound(settings.maximumHeadPitchDegrees, 20, 0, 40))) * behindFade;
    }
    m_headAngles = glm::mix(m_headAngles, wantedLook, 1.0f - std::exp(-dt * bound(settings.headResponse, 7, .5f, 30)));
    const float neckShare = m_neck >= 0 ? .25f : 0.0f;
    if (m_neck >= 0) rotate(m_neck, glm::angleAxis(m_headAngles.x * neckShare, up) *
        glm::angleAxis(-m_headAngles.y * neckShare, right));
    rotate(m_head, glm::angleAxis(m_headAngles.x * (1 - neckShare), up) *
        glm::angleAxis(-m_headAngles.y * (1 - neckShare), right));

    m_diagnostics.maximumLimbLengthError = 0;
    for (const auto& limb : {m_legs[0], m_legs[1], m_arms[0], m_arms[1]})
    {
        for (const auto pair : {std::array<int, 2>{{limb.upper, limb.lower}}, std::array<int, 2>{{limb.lower, limb.end}}})
        {
            const float original = glm::length(glm::vec3(m_baseWorld[pair[1]][3] - m_baseWorld[pair[0]][3]));
            const float current = glm::length(glm::vec3(m_world[pair[1]][3] - m_world[pair[0]][3]));
            m_diagnostics.maximumLimbLengthError = (std::max)(m_diagnostics.maximumLimbLengthError, std::abs(current - original));
        }
    }
    for (int i = 0; i < 2; ++i) m_diagnostics.handsWorld[i] = glm::vec3(m_world[m_arms[i].end][3]);
    const glm::mat4 worldToSource = glm::inverse(sourceToWorld);
    for (std::size_t i = 0; i < m_world.size(); ++i)
    {
        if (!finite(m_world[i])) return false;
        m_pose[i] = worldToSource * m_world[i];
    }
    return true;
}
}
