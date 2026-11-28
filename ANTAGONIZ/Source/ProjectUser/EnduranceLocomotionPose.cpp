#include "EnduranceLocomotionPose.hpp"
#include "ShapeBufferSkeleton.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>

namespace
{
constexpr float Pi = 3.14159265358979323846f;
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
float smoother(float x)
{ x = std::clamp(x, 0.0f, 1.0f); return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f); }
float fraction(double x) { return static_cast<float>(x - std::floor(x)); }
float impactEnvelope(float age, float release)
{
    // Fast, finite attack followed by a much longer recovery; impact timing is
    // deliberately different from the smooth return of the swinging limb.
    return age < .025f ? smooth(age / .025f) : std::exp(-(age - .025f) / release);
}
glm::mat3 basis(const glm::mat4& matrix)
{
    glm::vec3 x = direction(glm::vec3(matrix[0]), {1, 0, 0});
    glm::vec3 y = direction(glm::vec3(matrix[1]) - x * glm::dot(x, glm::vec3(matrix[1])), {0, 1, 0});
    glm::vec3 z = direction(glm::cross(x, y), {0, 0, 1});
    if (glm::dot(z, glm::vec3(matrix[2])) < 0.0f) { z = -z; x = -x; }
    return glm::mat3(x, y, z);
}
std::string shortName(const std::string& name)
{
    const auto split = name.find_last_of(":|");
    return name.substr(split == std::string::npos ? 0 : split + 1);
}
glm::vec3 planePoint(glm::vec3 requested, const Ge::SurfaceHit& surface,
    const glm::vec3& fallbackPoint, const glm::vec3& fallbackNormal)
{
    const glm::vec3 n = direction(surface.anchor.id ? surface.normal : fallbackNormal, {0, 1, 0});
    const glm::vec3 point = surface.anchor.id && finite(surface.point) ? surface.point : fallbackPoint;
    // Foot queries are vertical. Preserve the requested horizontal footprint.
    if (n.y > .15f) requested.y += glm::dot(point - requested, n) / n.y;
    else requested -= n * glm::dot(requested - point, n);
    return requested;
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
        m_pose.push_back(bone.bindPose);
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
    m_hips = find("J_Bip_C_Hips"); m_spine = find("J_Bip_C_Spine");
    m_chest = find("J_Bip_C_UpperChest"); m_neck = find("J_Bip_C_Neck"); m_head = find("J_Bip_C_Head");
    if (m_hips < 0 || m_spine < 0 || m_head < 0) return false;
    for (int side = 0; side < 2; ++side)
    {
        const std::string prefix = side == 0 ? "J_Bip_L_" : "J_Bip_R_";
        m_legs[side] = {find(prefix + "UpperLeg"), find(prefix + "LowerLeg"), find(prefix + "Foot"), find(prefix + "ToeBase")};
        m_arms[side] = {find(prefix + "UpperArm"), find(prefix + "LowerArm"), find(prefix + "Hand"), -1};
        for (const auto& limb : {m_legs[side], m_arms[side]})
        {
            if (limb.upper < 0 || limb.lower < 0 || limb.end < 0) return false;
            const auto contains = [&](int ancestor, int child)
            {
                const auto& below = m_descendants[ancestor];
                return std::find(below.begin(), below.end(), child) != below.end();
            };
            if (!contains(limb.upper, limb.lower) || !contains(limb.lower, limb.end)) return false;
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
    m_initialized = false; m_wasGrounded = false; m_wasMoving = false;
    m_phase = 0.0; m_seconds = 0.0; m_lean = glm::vec3(0.0f);
    m_landingAge = 100.0f; m_landingStrength = 0.0f; m_previousLandingImpact = 0.0f;
    m_yankAge = 100.0f; m_previousBoost = 0; m_previousLandingSequence = 0;
    m_feet = {}; m_diagnostics = {};
}

void LocomotionPose::translate(int root, const glm::vec3& displacement)
{
    if (root < 0) return;
    for (std::size_t bone : m_descendants[root]) m_world[bone][3] += glm::vec4(displacement, 0.0f);
}

void LocomotionPose::rotate(int root, const glm::quat& rotation)
{
    if (root < 0) return;
    const glm::vec3 pivot(m_world[root][3]);
    const glm::mat4 correction = glm::translate(glm::mat4(1), pivot) *
        glm::mat4_cast(glm::normalize(rotation)) * glm::translate(glm::mat4(1), -pivot);
    for (std::size_t bone : m_descendants[root]) m_world[bone] = correction * m_world[bone];
}

void LocomotionPose::orient(int root, const glm::mat3& rotation)
{ rotate(root, glm::quat_cast(rotation * glm::transpose(basis(m_world[root])))); }

glm::vec3 LocomotionPose::solve(const Limb& limb, const glm::vec3& requested, const glm::vec3& pole)
{
    const glm::vec3 first(m_world[limb.upper][3]), middle(m_world[limb.lower][3]), end(m_world[limb.end][3]);
    const float upperLength = glm::length(middle - first), lowerLength = glm::length(end - middle);
    if (upperLength < .001f || lowerLength < .001f) return end;
    const glm::vec3 axis = direction(requested - first, direction(end - first, {0, -1, 0}));
    const bool leg = limb.end == m_legs[0].end || limb.end == m_legs[1].end;
    const float maximumFlexion = glm::radians(leg ? 150.0f : 155.0f);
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
        !finite(state.position) || !finite(state.velocity) || !finite(state.acceleration) ||
        !finite(state.relativeVelocity) || !finite(state.forward)) return false;
    const glm::mat4 sourceToWorld = actorModelMatrix * m_inverseBind;
    const float determinant = glm::determinant(sourceToWorld);
    if (!finite(determinant) || std::abs(determinant) < 1.e-12f) return false;
    for (const auto& matrix : base) if (!finite(matrix)) return false;
    if (forceReset) reset();
    const float dt = bound(deltaSeconds, 0.0f, 0.0f, .1f);
    const glm::vec3 up(0, 1, 0);
    const glm::vec3 forward = direction(glm::vec3(state.forward.x, 0, state.forward.z), {0, 0, 1});
    const glm::vec3 right = direction(glm::cross(up, forward), {1, 0, 0});
    const glm::vec3 groundNormal = direction(state.groundNormal, up);
    const glm::vec3 tangentVelocity = state.relativeVelocity - groundNormal * glm::dot(state.relativeVelocity, groundNormal);
    const float speed = glm::length(tangentVelocity);
    const bool suspended = state.hands[0].valid || state.hands[1].valid || state.mode == LocomotionMode::Hanging;
    const bool grounded = state.grounded && !suspended && !state.waitingForCollision;
    const bool moving = grounded && speed > bound(settings.idleSpeed, .12f, .01f, .5f);
    const glm::vec3 travel = direction(tangentVelocity, forward);
    for (std::size_t i = 0; i < base.size(); ++i) m_baseWorld[i] = m_world[i] = sourceToWorld * base[i];
    if (!m_initialized)
    {
        m_previousPosition = state.position; m_previousForward = forward;
        m_previousBoost = state.grapple.boostSequence;
        m_previousLandingSequence = state.landingSequence;
        m_wasGrounded = grounded; m_wasMoving = moving;
    }
    m_seconds += dt;
    m_landingAge += dt; m_yankAge += dt;
    const bool newLanding = state.landingSequence != m_previousLandingSequence;
    const float landing = bound(newLanding ? state.lastLandingImpact : state.landingImpact, 0.0f, 0.0f, 1000.0f);
    if (grounded && (newLanding || (!m_wasGrounded && landing > .1f) || landing > m_previousLandingImpact + .5f))
    { m_landingAge = 0.0f; m_landingStrength = std::clamp(landing / 15.0f, .05f, 1.0f); }
    m_previousLandingSequence = state.landingSequence;
    m_previousLandingImpact = landing;
    if (state.grapple.boostSequence != m_previousBoost)
    { m_yankAge = 0.0f; m_previousBoost = state.grapple.boostSequence; }

    std::array<float, 2> legLength{}, clearance{}, side{};
    float averageLeg = 0.0f;
    for (int i = 0; i < 2; ++i)
    {
        const auto& leg = m_legs[i];
        legLength[i] = glm::length(glm::vec3(m_baseWorld[leg.lower][3] - m_baseWorld[leg.upper][3])) +
            glm::length(glm::vec3(m_baseWorld[leg.end][3] - m_baseWorld[leg.lower][3]));
        averageLeg += .5f * legLength[i];
        clearance[i] = std::clamp(glm::vec3(m_baseWorld[leg.end][3]).y - state.position.y, .025f, .16f);
        side[i] = glm::dot(glm::vec3(m_baseWorld[leg.upper][3]) - state.position, right) >= 0.0f ? 1.0f : -1.0f;
    }
    if (!(averageLeg > .05f) || !finite(averageLeg)) return false;
    const float bodyScale = averageLeg / .85f;
    const float run = smooth((speed - 1.5f) / 4.5f);
    const float fast = smooth((speed - 8.0f) / 25.0f);
    const float cadence = moving ? std::clamp(.85f + .20f * std::sqrt(speed), .8f,
        bound(settings.maximumCadence, 3.25f, 1.0f, 5.0f)) : 0.0f;
    // A finite leg cannot keep a foot locked for half a cycle at 40 m/s.
    // Shorten contact, not the bone, and leave a long smooth aerial recovery.
    const float halfStride = (std::min)(.36f * averageLeg, moving ? speed * .30f / cadence : 0.0f);
    const float stance = moving ? (std::min)(glm::mix(.62f, .30f, run),
        2.0f * halfStride * cadence / (std::max)(speed, .01f)) : 1.0f;
    const double previousPhase = m_phase;
    if (moving) m_phase += double(dt) * cadence;
    else if (!grounded) m_phase += double(dt) * .35f;
    m_diagnostics.phase = fraction(m_phase);
    m_diagnostics.cadence = cadence; m_diagnostics.stanceFraction = stance;
    m_diagnostics.landingCompression = bound(settings.landingCompression, .11f, 0.0f, .2f) *
        bodyScale * m_landingStrength * impactEnvelope(m_landingAge, .15f);

    glm::vec3 wantedLean(0.0f);
    if (grounded)
    {
        wantedLean.x = std::clamp(glm::dot(state.acceleration, forward) * .014f + run * .12f -
            glm::dot(groundNormal, forward) * .28f, -.28f, .5f);
        wantedLean.z = std::clamp(-glm::dot(state.acceleration, right) * .014f, -.40f, .40f);
    }
    else
    {
        wantedLean.x = .12f * smooth(glm::length(glm::vec2(state.velocity.x, state.velocity.z)) / 25.0f);
        if (state.grapple.taut)
        {
            const glm::vec3 tether = direction(state.grapple.point - glm::vec3(m_world[m_hips][3]), up);
            wantedLean.x += std::clamp(glm::dot(tether, forward) * .40f, -.40f, .40f);
            wantedLean.z -= std::clamp(glm::dot(tether, right) * .35f, -.35f, .35f);
        }
    }
    if (state.wallImpact > .1f && finite(state.wallNormal))
    {
        const float response = std::clamp(state.wallImpact / 18.0f, 0.0f, .35f);
        wantedLean.x += glm::dot(state.wallNormal, forward) * response;
        wantedLean.z -= glm::dot(state.wallNormal, right) * response;
    }
    if (suspended)
    {
        glm::vec3 target(0.0f); int count = 0;
        for (const auto& hand : state.hands) if (hand.valid && finite(hand.point)) { target += hand.point; ++count; }
        if (count)
        {
            const glm::vec3 axis = direction(target / float(count) - glm::vec3(m_world[m_hips][3]), up);
            wantedLean.x = std::clamp(glm::dot(axis, forward) * .6f, -.45f, .45f);
            wantedLean.z = std::clamp(-glm::dot(axis, right) * .6f, -.4f, .4f);
        }
    }
    const float limit = glm::radians(bound(settings.maximumTorsoLeanDegrees, 38.0f, 0.0f, 60.0f));
    wantedLean = glm::clamp(wantedLean, glm::vec3(-limit), glm::vec3(limit));
    m_lean = glm::mix(m_lean, wantedLean, 1.0f - std::exp(-dt * 9.0f));
    const float gaitWave = std::sin(2.0f * Pi * fraction(m_phase));
    const float breathing = .002f * bodyScale * std::sin(float(m_seconds) * 2.1f);
    float stepCompression = 0.0f, flightLift = 0.0f;
    if (moving)
    {
        const float stepPhase = fraction(m_phase * 2.0);
        const float stepAge = stepPhase / (2.0f * cadence);
        const float contactSeconds = stance / cadence;
        const float attack = (std::min)(.018f, contactSeconds * .35f);
        const float strike = stepAge < attack ? smooth(stepAge / (std::max)(attack, .001f)) :
            std::exp(-(stepAge - attack) / .045f);
        stepCompression = .022f * bodyScale * glm::mix(.4f, 1.0f, run) * strike;
        const float contactShare = (std::min)(1.0f, 2.0f * stance);
        if (contactShare < .999f && stepPhase > contactShare)
        {
            const float aerial = (stepPhase - contactShare) / (1.0f - contactShare);
            flightLift = (.014f + .018f * fast) * bodyScale * (4.0f * aerial * (1.0f - aerial));
        }
    }
    float drop = grounded ? (.018f + .057f * smooth(speed / .8f) + .025f * run + .012f * fast) * bodyScale : .015f * bodyScale;
    drop += m_diagnostics.landingCompression + stepCompression;
    translate(m_hips, up * (breathing + flightLift - drop) + right * (moving ? .012f * bodyScale * gaitWave : 0.0f));
    rotate(m_hips, glm::angleAxis(m_lean.x * .18f, right) * glm::angleAxis(m_lean.z * .25f, forward));
    rotate(m_spine, glm::angleAxis(m_lean.x * .62f, right) * glm::angleAxis(m_lean.z * .65f, forward));
    if (m_chest >= 0) rotate(m_chest, glm::angleAxis(moving ? -.035f * run * gaitWave : 0.0f, up));
    const float yank = impactEnvelope(m_yankAge, .20f);
    if (yank > .001f) rotate(m_spine, glm::angleAxis(-.16f * yank, right));

    std::array<glm::vec3, 2> footTargets{}, footNormals{};
    std::array<float, 2> footPitches{};
    for (int i = 0; i < 2; ++i)
    {
        auto& foot = m_feet[i]; const auto& leg = m_legs[i];
        foot.impactAge += dt;
        const auto& probe = state.footProbes[i];
        const Ge::SurfaceHit& surface = probe.valid ? probe.surface : state.support;
        const glm::vec3 normal = direction(surface.anchor.id ? surface.normal : groundNormal, up);
        const glm::vec3 neutral = glm::vec3(m_baseWorld[leg.end][3]) - state.position - up * clearance[i];
        const float phase = fraction(m_phase + .5 * i);
        const bool crossed = moving && std::floor(m_phase + .5 * i) > std::floor(previousPhase + .5 * i);
        // A capsule support plane does not prove that a separate foot over an
        // edge has ground beneath it. Only actual per-foot hits create locks.
        if (crossed && !probe.valid) foot.valid = false;
        const bool wantsPlant = grounded && (probe.valid || foot.valid) && (!moving || phase < stance);
        // Resolve old locks against a copied current support transform; no
        // physics object, dangling pointer or world-only platform anchor.
        if (foot.valid && foot.surface)
        {
            const Ge::SurfaceHit* resolved = state.support.anchor.id == foot.surface ? &state.support : nullptr;
            for (const auto& candidate : state.footProbes)
                if (candidate.valid && candidate.surface.anchor.id == foot.surface) resolved = &candidate.surface;
            if (resolved && finite(resolved->localToWorld) && std::abs(glm::determinant(resolved->localToWorld)) > 1.e-10f)
            {
                foot.point = glm::vec3(resolved->localToWorld * glm::vec4(foot.localPoint, 1));
                foot.normal = direction(glm::transpose(glm::inverse(glm::mat3(resolved->localToWorld))) * foot.localNormal, up);
            }
            else foot.valid = false;
        }
        glm::vec3 nextPlant = state.position + neutral + (moving ? travel * halfStride : glm::vec3(0));
        m_probePositions[i] = nextPlant;
        nextPlant = planePoint(nextPlant, surface, state.position, groundNormal);
        if (moving && crossed && probe.valid)
        {
            const double span = m_phase - previousPhase;
            const double crossing = std::floor(m_phase + .5 * i) - .5 * i;
            const float at = span > 1.e-10 ? float((crossing - previousPhase) / span) : 1.0f;
            const glm::vec3 eventRoot = glm::mix(m_previousPosition, state.position, std::clamp(at, 0.0f, 1.0f));
            glm::vec3 eventPlant = eventRoot + neutral + travel * halfStride;
            eventPlant += surface.surfaceVelocity * (dt * (1.0f - std::clamp(at, 0.0f, 1.0f)));
            foot.point = planePoint(eventPlant, surface, state.position, groundNormal);
            foot.normal = normal; foot.valid = true;
            foot.impactAge = dt * (1.0f - std::clamp(at, 0.0f, 1.0f));
            ++m_diagnostics.footfallSequence;
            foot.surface = surface.anchor.id;
            if (foot.surface && finite(surface.localToWorld) && std::abs(glm::determinant(surface.localToWorld)) > 1.e-10f)
            {
                foot.localPoint = glm::vec3(glm::inverse(surface.localToWorld) * glm::vec4(foot.point, 1));
                foot.localNormal = glm::transpose(glm::mat3(surface.localToWorld)) * normal;
            }
            else foot.surface = 0;
        }
        if (!moving && grounded && m_wasMoving && !foot.planted)
        { foot.settleAge = 0.0f; foot.settleFrom = foot.lastTarget; foot.valid = false; }
        foot.settleAge += dt;
        if (wantsPlant && probe.valid && !foot.valid && (moving || foot.settleAge >= .14f))
        {
            foot.point = nextPlant; foot.normal = normal; foot.valid = true; foot.surface = surface.anchor.id;
            if (foot.surface && finite(surface.localToWorld) && std::abs(glm::determinant(surface.localToWorld)) > 1.e-10f)
            {
                foot.localPoint = glm::vec3(glm::inverse(surface.localToWorld) * glm::vec4(foot.point, 1));
                foot.localNormal = glm::transpose(glm::mat3(surface.localToWorld)) * normal;
            }
            else foot.surface = 0;
        }
        foot.planted = wantsPlant && foot.valid;
        glm::vec3 target;
        float footPitch = 0.0f;
        if (foot.planted)
            target = foot.point + foot.normal * clearance[i];
        else if (grounded && moving && probe.valid)
        {
            const float swing = std::clamp((phase - stance) / (1.0f - stance), 0.0f, 1.0f);
            const float lift = swing < .40f ? smooth(swing / .40f) :
                1.0f - std::pow((swing - .40f) / .60f, 2.0f);
            const float foreAft = glm::mix(-halfStride, halfStride, smoother(swing));
            target = planePoint(state.position + neutral + travel * foreAft, surface, state.position, groundNormal) +
                normal * clearance[i] + up * ((.09f + .16f * run) * bodyScale * (std::max)(lift, 0.0f));
            const float pushOff = swing < .18f ? std::sin(Pi * swing / .18f) : 0.0f;
            footPitch = glm::radians(18.0f) * pushOff - glm::radians(18.0f) *
                smooth((swing - .05f) / .35f) * (1.0f - smooth((swing - .65f) / .35f));
        }
        else if (grounded && probe.valid)
            target = glm::mix(foot.settleFrom, nextPlant + normal * clearance[i], smoother(foot.settleAge / .14f));
        else
        {
            foot.valid = false;
            const float falling = smooth((-state.velocity.y - 1.0f) / 14.0f);
            const float asymmetry = i == 0 ? 1.0f : -.65f;
            target = glm::vec3(m_world[leg.upper][3]) - up * (legLength[i] * (suspended ? .79f : .78f + .13f * falling)) +
                forward * ((suspended ? -.09f : -.11f + .12f * asymmetry * (1.0f - falling)) * bodyScale) +
                right * (side[i] * .025f * bodyScale);
            footPitch = glm::radians(suspended ? 12.0f : 8.0f);
        }
        footTargets[i] = target;
        footNormals[i] = grounded ? (foot.planted ? foot.normal : normal) : up;
        footPitches[i] = footPitch;
    }
    // Plan both contacts before solving either leg. A downhill foot can need
    // more reach than the upright capsule provides, so lower the visual pelvis
    // within a small budget instead of moving its locked ankle or stretching.
    float supportDrop = 0.0f;
    if (grounded)
        for (int i = 0; i < 2; ++i) if (m_feet[i].planted)
        {
            const glm::vec3 hip(m_world[m_legs[i].upper][3]);
            const glm::vec3 reach = footTargets[i] - hip;
            const float radius = (std::max)(.01f, legLength[i] - .004f * bodyScale);
            const float verticalSquare = radius * radius - reach.x * reach.x - reach.z * reach.z;
            if (verticalSquare > 0.0f)
                supportDrop = (std::max)(supportDrop, hip.y - footTargets[i].y - std::sqrt(verticalSquare));
        }
    translate(m_hips, -up * std::clamp(supportDrop, 0.0f, .22f * bodyScale));
    for (int i = 0; i < 2; ++i)
    {
        auto& foot = m_feet[i]; const auto& leg = m_legs[i];
        const glm::vec3 kneePole = forward + right * (side[i] * .06f);
        const glm::vec3 solved = solve(leg, footTargets[i], kneePole);
        const glm::quat slope = glm::rotation(up, direction(footNormals[i], up));
        orient(leg.end, glm::mat3_cast(slope * glm::angleAxis(footPitches[i], right)) * basis(m_baseWorld[leg.end]));
        foot.lastTarget = solved;
        m_diagnostics.footTargetError[i] = glm::length(solved - footTargets[i]);
        // A destroyed support or a genuinely unreachable target is not a
        // planted contact. Replan on the next update rather than claim a lock.
        if (foot.planted && m_diagnostics.footTargetError[i] > .008f * bodyScale)
            foot.planted = foot.valid = false;
        if (foot.planted) m_probePositions[i] = foot.point;
        m_diagnostics.planted[i] = foot.planted;
        m_diagnostics.feetWorld[i] = solved;
        m_diagnostics.footImpact[i] = moving ? impactEnvelope(foot.impactAge, .075f) * glm::mix(.35f, 1.0f, run) : 0.0f;
    }

    const glm::vec3 aim = direction(state.aimDirection, forward);
    if (state.aiming)
    {
        const float yaw = std::clamp(std::atan2(glm::dot(aim, right), glm::dot(aim, forward)), -.9f, .9f);
        if (m_chest >= 0) rotate(m_chest, glm::angleAxis(yaw * .30f, up));
        rotate(m_head, glm::angleAxis(yaw * .65f, up) *
            glm::angleAxis(-std::clamp(std::asin(std::clamp(aim.y, -1.0f, 1.0f)), -.6f, .6f) * .65f, right));
    }
    for (int i = 0; i < 2; ++i)
    {
        const auto& arm = m_arms[i];
        const glm::vec3 shoulder(m_world[arm.upper][3]);
        const float length = glm::length(glm::vec3(m_world[arm.lower][3]) - shoulder) +
            glm::length(glm::vec3(m_world[arm.end][3] - m_world[arm.lower][3]));
        const float armSide = glm::dot(shoulder - glm::vec3(m_world[m_hips][3]), right) >= 0.0f ? 1.0f : -1.0f;
        // The ipsilateral hand is behind the body at its foot's touchdown.
        const float armWave = -std::cos(2.0f * Pi * fraction(m_phase + .5 * i));
        glm::vec3 target = glm::vec3(m_world[arm.end][3]);
        if (grounded && moving)
        {
            const glm::vec3 active = shoulder - up * length * glm::mix(.87f, .56f, run) +
                forward * (armWave * length * glm::mix(.16f, .48f, run)) + right * (armSide * .04f * bodyScale);
            target = glm::mix(target, active, smooth(speed / .8f));
        }
        else if (!grounded)
            target = shoulder - up * (length * .65f) - forward * (.12f * bodyScale) +
                right * (armSide * .14f * bodyScale);
        if (state.aiming && !state.hands[i].valid && (i == 1 || state.hands[1].valid))
            target = shoulder + aim * (length * .90f) - up * (.025f * bodyScale);
        if (state.hands[i].valid && finite(state.hands[i].point)) target = state.hands[i].point;
        const glm::vec3 pole = -forward * .35f - up * .55f + right * (armSide * .22f);
        const glm::vec3 hand = solve(arm, target, pole);
        m_diagnostics.handsWorld[i] = hand;
        m_diagnostics.handTargetError[i] = state.hands[i].valid ? glm::length(hand - target) : 0.0f;
    }

    m_diagnostics.maximumLimbLengthError = 0.0f;
    for (const auto& limb : {m_legs[0], m_legs[1], m_arms[0], m_arms[1]})
        for (const auto pair : {std::array<int, 2>{{limb.upper, limb.lower}}, std::array<int, 2>{{limb.lower, limb.end}}})
        {
            const float original = glm::length(glm::vec3(m_baseWorld[pair[1]][3] - m_baseWorld[pair[0]][3]));
            const float current = glm::length(glm::vec3(m_world[pair[1]][3] - m_world[pair[0]][3]));
            m_diagnostics.maximumLimbLengthError = (std::max)(m_diagnostics.maximumLimbLengthError, std::abs(current - original));
        }
    const glm::mat4 worldToSource = glm::inverse(sourceToWorld);
    for (std::size_t i = 0; i < m_world.size(); ++i)
    {
        if (!finite(m_world[i])) return false;
        m_pose[i] = worldToSource * m_world[i];
    }
    m_previousPosition = state.position; m_previousForward = forward;
    m_wasGrounded = grounded; m_wasMoving = moving; m_initialized = true;
    return true;
}
}
