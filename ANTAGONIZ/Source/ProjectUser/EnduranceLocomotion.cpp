#include "EnduranceLocomotion.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace EnduranceCharacter
{
namespace
{
const glm::vec3 Up(0.0f, 1.0f, 0.0f);
bool finite(float x)
{
    std::uint32_t bits;
    std::memcpy(&bits, &x, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(const glm::vec3& x) { return finite(x.x) && finite(x.y) && finite(x.z); }
float bounded(float x, float fallback, float lo, float hi)
{ return finite(x) ? std::clamp(x, lo, hi) : fallback; }
glm::vec3 unit(const glm::vec3& v, const glm::vec3& fallback = Up)
{
    const float d = glm::dot(v, v);
    return finite(v) && finite(d) && d > 1.0e-12f ? v / std::sqrt(d) : fallback;
}
glm::vec3 horizontal(const glm::vec3& v) { return {v.x, 0.0f, v.z}; }
glm::vec3 tangent(const glm::vec3& v, const glm::vec3& n) { return v - n * glm::dot(v, n); }
glm::vec3 rotateToward(const glm::vec3& from, const glm::vec3& to, const glm::vec3& axis, float limit)
{
    const float angle = std::atan2(glm::dot(glm::cross(from, to), axis), std::clamp(glm::dot(from, to), -1.0f, 1.0f));
    return glm::vec3(glm::rotate(glm::mat4(1), std::clamp(angle, -limit, limit), axis) * glm::vec4(from, 0));
}
glm::vec3 smoothDirection(const glm::vec3& from, const glm::vec3& to,
    const glm::vec3& axis, float response, float maxRate, float dt)
{
    const float angle = std::atan2(glm::dot(glm::cross(from, to), axis),
        std::clamp(glm::dot(from, to), -1.0f, 1.0f));
    const float step = std::abs(angle) * (1.0f - std::exp(-response * dt));
    return rotateToward(from, to, axis, (std::min)(step, maxRate * dt));
}
float acceleratedSpeed(float speed, float target, float maximum, float seconds, float amount, float dt)
{
    // Integrate a(v)=3*V/T/(1+4*v/V) analytically. Starting promptly does not
    // compromise the full 15-second speed build-up. Acceleration depends on
    // actual velocity, so pushing against a wall can never charge a hidden motor.
    const double v = maximum, old = speed;
    const double a = 3.0 * v / seconds * amount;
    const double root = 1.0 + 4.0 * old / v;
    const double next = v * .25 * (std::sqrt(root * root + 8.0 * a * dt / v) - 1.0);
    return (std::min)(target, static_cast<float>(next));
}
bool validHit(const Ge::SurfaceHit& hit)
{ return finite(hit.point) && finite(hit.normal) && finite(hit.fraction) && glm::dot(hit.normal, hit.normal) > .1f; }
glm::vec3 shoulder(const LocomotionState& state, const LocomotionSettings& settings, unsigned hand)
{
    const glm::vec3 right = unit(glm::cross(Up, state.forward), {1, 0, 0});
    return state.position + Up * (settings.height * .801f) +
        right * ((hand ? -1.0f : 1.0f) * settings.height * .0641f);
}
}

void Locomotion::reset(const glm::vec3& feet, const glm::vec3& velocity, bool findGround,
    const glm::vec3& forward)
{
    // Arguments may refer to state() itself (for example an in-place recovery).
    // Preserve them before clearing that state.
    const glm::vec3 position = finite(feet) ? feet : glm::vec3(0);
    const glm::vec3 initialVelocity = finite(velocity) ? velocity : glm::vec3(0);
    const glm::vec3 initialForward = unit(horizontal(forward), {0, 0, 1});
    m_state = {};
    m_state.position = position;
    m_state.velocity = initialVelocity;
    m_state.forward = initialForward;
    m_state.waitingForCollision = findGround;
    m_state.spawnPending = findGround;
    m_state.mode = findGround ? LocomotionMode::WaitingForCollision : LocomotionMode::Airborne;
    m_spawnPending = findGround;
    m_accumulator = m_groundGrace = m_grabCooldown = 0.0f;
    m_pendingJump = m_pendingRelease = m_pendingMovePress = false;
    m_inputWasActive = m_brakeNeedsPress = false;
    m_airPeak = m_state.position.y;
    clearLandingPrediction();
}

bool Locomotion::launch(const glm::vec3& addedVelocity)
{
    const glm::vec3 velocity = m_state.velocity + addedVelocity;
    if (m_spawnPending || !finite(addedVelocity) || !finite(velocity) ||
        !finite(glm::dot(velocity, velocity)) || glm::dot(addedVelocity, addedVelocity) <= 1.e-12f)
        return false;
    m_state.velocity = m_state.relativeVelocity = velocity;
    m_state.acceleration = glm::vec3(0);
    m_state.grounded = m_state.braking = false;
    m_state.support = {};
    m_state.hands = {};
    m_state.footProbes = {};
    m_state.inputAmount = 0;
    m_state.landingImpact = m_state.wallImpact = 0;
    m_state.wallNormal = glm::vec3(0);
    m_state.externallyLaunched = true;
    ++m_state.externalLaunchSequence;
    m_state.mode = m_state.waitingForCollision ? LocomotionMode::WaitingForCollision : LocomotionMode::Airborne;
    m_state.airborneSeconds = m_state.fallDistance = 0;
    m_state.takeoffSpeed = glm::length(horizontal(velocity));
    m_airPeak = m_state.position.y;
    m_groundGrace = 0;
    m_grabCooldown = .25f;
    m_pendingJump = m_pendingRelease = m_pendingMovePress = false;
    m_inputWasActive = m_brakeNeedsPress = false;
    clearLandingPrediction();
    return true;
}

bool Locomotion::spawn(Ge::CharacterSurfaceQuery& query)
{
    Ge::SurfaceHit hit;
    if (!query.raycast(m_state.position + Up * settings.spawnSearchAbove,
        m_state.position - Up * settings.spawnSearchBelow, hit) || !validHit(hit) ||
        unit(hit.normal).y < std::cos(glm::radians(settings.walkableDegrees))) return false;
    m_state.position = hit.point + Up * settings.skin;
    for (unsigned i = 0; i < 4; ++i)
    {
        glm::vec3 correction(0);
        if (!query.recoverCapsule(m_state.position, settings.radius, settings.height, correction)) break;
        if (!finite(correction) || glm::length(correction) > settings.height) return false;
        m_state.position += correction;
    }
    m_state.velocity = finite(hit.surfaceVelocity) ? hit.surfaceVelocity : glm::vec3(0);
    m_state.support = hit;
    m_state.groundNormal = unit(hit.normal);
    m_state.grounded = true;
    m_spawnPending = false;
    m_state.spawnPending = false;
    return true;
}

void Locomotion::step(float deltaSeconds, const LocomotionInput& input, Ge::CharacterSurfaceQuery& query)
{
    if (!finite(deltaSeconds) || deltaSeconds <= 0.0f) return;
    settings.fixedSeconds = bounded(settings.fixedSeconds, 1.0f / 120, 1.0f / 240, 1.0f / 30);
    settings.maxSubsteps = std::clamp(settings.maxSubsteps, 1u, 32u);
    settings.height = bounded(settings.height, 1.70f, .5f, 5.0f);
    settings.radius = bounded(settings.radius, .22f, .05f, settings.height * .4f);
    settings.skin = bounded(settings.skin, .006f, .001f, .03f);
    settings.maximumRunSpeed = bounded(settings.maximumRunSpeed, 40, 1, 200);
    settings.accelerationSeconds = bounded(settings.accelerationSeconds, 15, .25f, 60);
    settings.brakeAcceleration = bounded(settings.brakeAcceleration, 26, 0, 100);
    settings.coastDeceleration = bounded(settings.coastDeceleration, 6, 0, 100);
    settings.turnAcceleration = bounded(settings.turnAcceleration, 45, 0, 200);
    settings.turnResponse = bounded(settings.turnResponse, 8, .1f, 40);
    settings.facingResponse = bounded(settings.facingResponse, 10, .1f, 40);
    settings.airAcceleration = bounded(settings.airAcceleration, 4, 0, 50);
    settings.airControlSpeed = bounded(settings.airControlSpeed,
        (std::min)(6.0f, settings.maximumRunSpeed), 0, settings.maximumRunSpeed);
    settings.airTurnAcceleration = bounded(settings.airTurnAcceleration, 18, 0, 100);
    settings.airTurnRateDegrees = bounded(settings.airTurnRateDegrees, 45, 0, 180);
    settings.airTurnResponse = bounded(settings.airTurnResponse, 4, .1f, 30);
    settings.gravity = bounded(settings.gravity, 18, 0, 100);
    settings.jumpHeight = bounded(settings.jumpHeight, 20, 0, 200);
    settings.hillTractionFullSpeed = bounded(settings.hillTractionFullSpeed, 4, 0, 30);
    settings.hillTractionEndSpeed = bounded(settings.hillTractionEndSpeed,
        (std::max)(10.0f, settings.hillTractionFullSpeed + .1f),
        settings.hillTractionFullSpeed + .1f, 50);
    settings.walkableDegrees = bounded(settings.walkableDegrees, 58, 1, 80);
    settings.groundSnap = bounded(settings.groundSnap, .28f, .02f, .5f);
    settings.groundReacquire = bounded(settings.groundReacquire, .06f, .01f, .15f);
    settings.groundSupportMargin = bounded(settings.groundSupportMargin, .08f, 0, .12f);
    settings.groundSeparationSpeed = bounded(settings.groundSeparationSpeed, 2.5f, .35f, 3.0f);
    settings.idleSpeed = bounded(settings.idleSpeed, .12f, .01f, 1);
    settings.spawnSearchAbove = bounded(settings.spawnSearchAbove, 4096, 1, 16384);
    settings.spawnSearchBelow = bounded(settings.spawnSearchBelow, 4096, 1, 16384);
    settings.handReach = bounded(settings.handReach, .44f, .15f, settings.height * .5f);
    settings.handSpacing = bounded(settings.handSpacing, .34f, .1f, settings.height * .4f);
    settings.ledgeSearchDistance = bounded(settings.ledgeSearchDistance, .72f, .1f, 2);
    settings.maximumGrabSpeed = bounded(settings.maximumGrabSpeed, 55, 1, 150);
    settings.landingPredictionHorizon = bounded(settings.landingPredictionHorizon, 1, .2f, 2);
    settings.landingPredictionInterval = bounded(settings.landingPredictionInterval, 1.0f / 30, 1.0f / 60, .1f);
    m_pendingJump |= input.jumpPressed;
    m_pendingRelease |= input.releasePressed;
    m_pendingMovePress |= input.movePressed;
    m_state.landingImpact = m_state.wallImpact = 0;
    m_state.wallNormal = glm::vec3(0);
    m_state.aiming = input.aiming;
    m_state.aimDirection = unit(input.aimDirection, m_state.forward);
    // Searching the spawn column must run even before the capsule corridor is
    // ready: a discovered surface can be kilometres above/below the requested
    // origin. Publishing that feet position lets streaming request its region.
    const bool awaitingSpawn = m_spawnPending && !spawn(query);
    if (!input.collisionReady || awaitingSpawn)
    {
        m_state.waitingForCollision = true;
        m_state.mode = LocomotionMode::WaitingForCollision;
        m_state.acceleration = glm::vec3(0);
        m_state.braking = false;
        m_state.inputAmount = 0.0f;
        m_accumulator = 0;
        m_pendingJump = m_pendingRelease = m_pendingMovePress = false;
        m_inputWasActive = finite(input.wishMove) && glm::length(horizontal(input.wishMove)) > .001f;
        clearLandingPrediction();
        ++m_state.sequence;
        return;
    }
    m_state.waitingForCollision = false;
    m_accumulator += (std::min)(deltaSeconds, settings.fixedSeconds * settings.maxSubsteps);
    for (unsigned count = 0; count < settings.maxSubsteps && m_accumulator + 1e-7f >= settings.fixedSeconds; ++count)
    {
        LocomotionInput next = input;
        next.jumpPressed = m_pendingJump;
        next.releasePressed = m_pendingRelease;
        next.movePressed = m_pendingMovePress;
        m_pendingJump = m_pendingRelease = m_pendingMovePress = false;
        tick(settings.fixedSeconds, next, query);
        m_accumulator = (std::max)(0.0f, m_accumulator - settings.fixedSeconds);
    }
    probes(input, query);
    ++m_state.sequence;
}

bool Locomotion::ground(Ge::CharacterSurfaceQuery& query, float distance, bool snap, bool continuousSupport)
{
    Ge::SurfaceHit hit;
    const glm::vec3 from = m_state.position + Up * (settings.skin * 2);
    const glm::vec3 to = m_state.position - Up * distance;
    const float minimumNormal = std::cos(glm::radians(settings.walkableDegrees));
    bool widened = false;
    // The body query must retain blocking walls. Filtering them here could
    // choose a floor behind a steep wall and snap the capsule through it.
    if (!query.sweepCapsule(from, to, settings.radius, settings.height, hit) ||
        !validHit(hit) || unit(hit.normal).y < minimumNormal)
    {
        // A small foot-sized sphere can still find the edge of a valid support
        // when the body capsule misses. Prefer the body query on ordinary slopes
        // so the wider footprint never permanently lifts the character.
        const float radius = settings.radius + settings.groundSupportMargin;
        if (!query.sweepGroundSupport(from, to, radius, radius * 2, minimumNormal, hit) ||
            !validHit(hit) || unit(hit.normal).y < minimumNormal) return false;
        widened = true;
    }
    const glm::vec3 normal = unit(hit.normal);
    const glm::vec3 surfaceVelocity = finite(hit.surfaceVelocity) ? hit.surfaceVelocity : glm::vec3(0);
    const float separation = continuousSupport ? settings.groundSeparationSpeed : .35f;
    if (glm::dot(m_state.velocity - surfaceVelocity, normal) > separation) return false;
    // Keep XZ fixed when snapping. Adding normal*skin each frame otherwise
    // makes an idle capsule creep sideways down a slope despite static friction.
    if (snap)
    {
        const glm::vec3 candidate = glm::mix(from, to, std::clamp(hit.fraction, 0.0f, 1.0f)) +
            Up * (settings.skin / (std::max)(normal.y, .1f));
        Ge::SurfaceHit obstruction;
        if (widened && glm::length(candidate - m_state.position) > 1.e-6f &&
            query.sweepCapsule(m_state.position, candidate, settings.radius, settings.height, obstruction) &&
            (!validHit(obstruction) || obstruction.fraction < 1.0f - 1.e-4f)) return false;
        m_state.position = candidate;
    }
    m_state.support = hit;
    m_state.support.surfaceVelocity = surfaceVelocity;
    m_state.groundNormal = normal;
    return true;
}

void Locomotion::move(const glm::vec3& displacement, Ge::CharacterSurfaceQuery& query, float)
{
    if (!finite(displacement)) return;
    glm::vec3 remaining = displacement;
    std::array<glm::vec3, 5> planes;
    unsigned planeCount = 0;
    for (unsigned iteration = 0; iteration < 6 && glm::dot(remaining, remaining) > 1e-12f; ++iteration)
    {
        Ge::SurfaceHit hit;
        if (!query.sweepCapsule(m_state.position, m_state.position + remaining, settings.radius, settings.height, hit))
        { m_state.position += remaining; return; }
        if (!validHit(hit)) return;
        const glm::vec3 normal = unit(hit.normal);
        const float fraction = std::clamp(hit.fraction, 0.0f, 1.0f);
        const float length = glm::length(remaining);
        m_state.position += remaining * (std::max)(0.0f, fraction - settings.skin / length);
        const glm::vec3 surfaceVelocity = finite(hit.surfaceVelocity) ? hit.surfaceVelocity : glm::vec3(0);
        const float incoming = glm::dot(m_state.velocity - surfaceVelocity, normal);
        if (incoming < 0.0f)
        {
            m_state.velocity -= normal * incoming;
            if (normal.y >= std::cos(glm::radians(settings.walkableDegrees)))
            {
                if (!m_state.grounded) m_state.landingImpact = (std::max)(m_state.landingImpact, -incoming);
                m_state.grounded = true;
                m_state.support = hit;
                m_state.groundNormal = normal;
            }
            else
            {
                m_state.wallImpact = (std::max)(m_state.wallImpact, -incoming);
                m_state.wallNormal = normal;
            }
        }
        remaining *= 1.0f - fraction;
        if (planeCount < planes.size()) planes[planeCount++] = normal;
        for (unsigned pass = 0; pass < 3; ++pass)
            for (unsigned p = 0; p < planeCount; ++p)
                remaining -= planes[p] * (std::min)(0.0f, glm::dot(remaining, planes[p]));
        if (fraction < 1e-6f && glm::dot(remaining, normal) < -1e-6f) return;
    }
}

void Locomotion::acquireHands(Ge::CharacterSurfaceQuery& query)
{
    if (m_state.grounded || m_grabCooldown > 0 ||
        glm::length(m_state.velocity) > settings.maximumGrabSpeed) return;
    const glm::vec3 right = unit(glm::cross(Up, m_state.forward), {1, 0, 0});
    for (unsigned hand = 0; hand < 2; ++hand)
    {
        if (m_state.hands[hand].valid) continue;
        const glm::vec3 origin = m_state.position + Up * (settings.height * .80f) +
            right * ((hand ? -1.0f : 1.0f) * settings.handSpacing * .5f);
        Ge::SurfaceHit wall, ledge;
        if (!query.raycast(origin, origin + m_state.forward * settings.ledgeSearchDistance, wall) ||
            !validHit(wall) || std::abs(unit(wall.normal).y) > .5f) continue;
        const glm::vec3 above = wall.point - unit(wall.normal) * .045f + Up * settings.handReach;
        if (!query.raycast(above, above - Up * (settings.handReach + .15f), ledge) ||
            !validHit(ledge) || !ledge.anchor.id || unit(ledge.normal).y < .65f ||
            glm::length(ledge.point - shoulder(m_state, settings, hand)) > settings.handReach ||
            ledge.point.y < origin.y - .08f) continue;
        auto& contact = m_state.hands[hand];
        contact.valid = true;
        contact.anchor = ledge.anchor;
        contact.anchor.localNormal = unit(glm::inverse(glm::mat3(ledge.localToWorld)) * unit(wall.normal));
        contact.point = ledge.point;
        contact.normal = unit(wall.normal);
        contact.velocity = ledge.surfaceVelocity;
        m_state.forward = unit(horizontal(-wall.normal), m_state.forward);
    }
}

void Locomotion::updateHands(float dt, Ge::CharacterSurfaceQuery& query)
{
    glm::vec3 velocityChange(0);
    unsigned resolvedHands = 0;
    for (unsigned hand = 0; hand < 2; ++hand)
    {
        auto& contact = m_state.hands[hand];
        if (!contact.valid) continue;
        const glm::vec3 previousVelocity = contact.velocity;
        glm::vec3 surfaceNormal;
        if (!query.resolveAnchor(contact.anchor, contact.point, surfaceNormal, contact.velocity) ||
            !finite(contact.point) || !finite(contact.velocity) ||
            glm::length(contact.point - shoulder(m_state, settings, hand)) > settings.handReach + 1.0f)
            contact.valid = false;
        else
        {
            contact.normal = unit(surfaceNormal, contact.normal);
            velocityChange += contact.velocity - previousVelocity;
            ++resolvedHands;
        }
    }
    if (resolvedHands) m_state.velocity += velocityChange / float(resolvedHands);
    for (unsigned iteration = 0; iteration < 3; ++iteration)
        for (unsigned hand = 0; hand < 2; ++hand)
        {
            auto& contact = m_state.hands[hand];
            if (!contact.valid) continue;
            const glm::vec3 delta = shoulder(m_state, settings, hand) - contact.point;
            const float distance = glm::length(delta);
            const glm::vec3 outward = unit(delta, -Up);
            if (distance > settings.handReach)
                move(-outward * (distance - settings.handReach), query, dt);
            if (glm::length(shoulder(m_state, settings, hand) - contact.point) > settings.handReach + .08f)
            { contact.valid = false; continue; }
            if (distance >= settings.handReach - .01f)
                m_state.velocity -= outward * (std::max)(0.0f, glm::dot(m_state.velocity - contact.velocity, outward));
        }
    if (hanging())
    {
        m_state.grounded = false;
        glm::vec3 face(0);
        for (const auto& contact : m_state.hands) if (contact.valid) face -= contact.normal;
        m_state.forward = unit(horizontal(face), m_state.forward);
    }
}

void Locomotion::tick(float dt, const LocomotionInput& input, Ge::CharacterSurfaceQuery& query)
{
    const glm::vec3 previousVelocity = m_state.velocity;
    const bool previouslyGrounded = m_state.grounded;
    const Ge::SurfaceHit previousSupport = m_state.support;
    glm::vec3 carriedVelocity(0);
    bool carriedSupport = false;
    m_state.seconds += dt;
    m_grabCooldown = (std::max)(0.0f, m_grabCooldown - dt);
    if (previouslyGrounded && previousSupport.anchor.id)
    {
        glm::vec3 point, normal, velocity;
        if (query.resolveAnchor(previousSupport.anchor, point, normal, velocity) && finite(point) && finite(velocity))
        {
            const glm::vec3 carry = point - previousSupport.point;
            if (glm::length(carry) < settings.height * 4)
            {
                move(carry, query, dt);
                m_state.velocity += velocity - previousSupport.surfaceVelocity;
                carriedVelocity = velocity;
                carriedSupport = true;
            }
        }
    }
    // Refresh moving grips before processing release, so a released character
    // retains the current support velocity rather than the previous snapshot.
    if (hanging()) updateHands(dt, query);
    for (unsigned i = 0; i < 3; ++i)
    {
        glm::vec3 correction(0);
        if (!query.recoverCapsule(m_state.position, settings.radius, settings.height, correction)) break;
        if (!finite(correction) || glm::length(correction) > settings.height) break;
        m_state.position += correction;
    }
    if (input.releasePressed || !input.grabHeld)
    {
        if (hanging()) m_grabCooldown = .25f;
        m_state.hands = {};
    }
    const bool suspended = hanging();
    m_state.grounded = !suspended && ground(query,
        previouslyGrounded ? settings.groundSnap : settings.groundReacquire, true, previouslyGrounded);
    if (!previouslyGrounded && m_state.grounded)
        m_state.landingImpact = (std::max)(m_state.landingImpact,
            (std::max)(0.0f, -glm::dot(m_state.velocity - m_state.support.surfaceVelocity, m_state.groundNormal)));
    if (m_state.grounded && carriedSupport && previousSupport.anchor.id == m_state.support.anchor.id)
    {
        const glm::mat3 rotation = glm::mat3(m_state.support.localToWorld) * glm::inverse(glm::mat3(previousSupport.localToWorld));
        m_state.forward = unit(horizontal(rotation * m_state.forward), m_state.forward);
    }
    if (m_state.grounded) m_groundGrace = .08f;
    else m_groundGrace = (std::max)(0.0f, m_groundGrace - dt);
    bool jumped = false;
    if (input.jumpPressed && settings.jumpHeight > 0 && settings.gravity > 0 &&
        (m_state.grounded || m_groundGrace > 0 || hanging()))
    {
        if (hanging()) m_state.velocity += -m_state.forward * 3.0f;
        const glm::vec3 supportVelocity = m_state.grounded ? m_state.support.surfaceVelocity : glm::vec3(0);
        // Gravity is applied before displacement below. Compensate that half
        // fixed-step so the sampled ballistic apex matches the authored height
        // rather than losing altitude as a function of the integration rate.
        const float launchSpeed = std::sqrt(2.0f * settings.gravity * settings.jumpHeight) +
            .5f * settings.gravity * dt;
        m_state.velocity = tangent(m_state.velocity - supportVelocity, Up) + supportVelocity + Up * launchSpeed;
        m_state.grounded = false;
        jumped = true;
        m_state.hands = {};
        ++m_state.jumpSequence;
        m_state.takeoffSpeed = glm::length(horizontal(m_state.velocity));
        m_state.airborneSeconds = m_state.fallDistance = 0.0f;
        m_airPeak = m_state.position.y;
        clearLandingPrediction();
        m_groundGrace = 0;
        m_grabCooldown = .25f;
    }
    glm::vec3 wish = finite(input.wishMove) ? horizontal(input.wishMove) : glm::vec3(0);
    const float wishLength = glm::length(wish);
    float amount = (std::min)(wishLength, 1.0f);
    if (wishLength > 1e-6f) wish /= wishLength;
    const bool inputActive = amount > .001f;
    const bool freshMove = input.movePressed || (inputActive && !m_inputWasActive);
    m_inputWasActive = inputActive;
    m_state.inputAmount = amount;
    m_state.braking = false;
    if (m_state.grounded)
    {
        const glm::vec3 normal = m_state.groundNormal;
        const glm::vec3 supportVelocity = m_state.support.surfaceVelocity;
        glm::vec3 relative = tangent(m_state.velocity - supportVelocity, normal);
        float speed = glm::length(relative);
        const glm::vec3 desired = unit(tangent(wish, normal), m_state.forward);
        if (amount > .001f)
        {
            glm::vec3 direction = speed > .01f ? relative / speed : desired;
            const bool opposing = glm::dot(direction, desired) < -.25f && speed > settings.idleSpeed;
            const bool nearIdle = speed <= (std::max)(settings.idleSpeed, .3f);
            // Camera-relative wish already expresses the intended world
            // direction. Every direction starts the same forward locomotion;
            // the body rotates toward it after braking has completed.
            const bool restart = freshMove && nearIdle;
            if (opposing && !restart)
            {
                // Keep facing and momentum direction during the stopping clip.
                // Reversing the held input never snaps the body through 180 degrees.
                m_state.braking = true;
                m_brakeNeedsPress = true;
                speed = (std::max)(0.0f, speed - settings.brakeAcceleration * dt * amount);
                if (speed < settings.idleSpeed) speed = 0.0f;
                if (speed == 0.0f)
                {
                    m_state.braking = false;
                    amount = m_state.inputAmount = 0.0f;
                }
            }
            else if (nearIdle && m_brakeNeedsPress && !freshMove)
            {
                // Completing a stop must settle into idle. In particular a
                // press made earlier during braking cannot queue a reversal.
                speed = 0.0f;
                amount = m_state.inputAmount = 0.0f;
            }
            else
            {
                m_brakeNeedsPress = false;
                if (restart) speed = 0.0f;
                if (speed < settings.idleSpeed) direction = desired;
                else direction = smoothDirection(direction, desired, normal, settings.turnResponse,
                    settings.turnAcceleration / (std::max)(speed, .5f), dt);
                const float desiredSpeed = settings.maximumRunSpeed * amount;
                if (speed < desiredSpeed)
                    speed = acceleratedSpeed(speed, desiredSpeed, settings.maximumRunSpeed,
                        settings.accelerationSeconds, amount, dt);
            }
            relative = direction * speed;
        }
        else
        {
            speed = (std::max)(0.0f, speed - settings.coastDeceleration * dt);
            relative = speed > settings.idleSpeed ? unit(relative) * speed : glm::vec3(0);
        }
        if (amount > .001f || glm::dot(relative, relative) > settings.idleSpeed * settings.idleSpeed)
        {
            glm::vec3 slopeGravity = tangent(-Up * settings.gravity, normal);
            if (amount > .001f)
            {
                // Feet supply uphill traction at low speed: the intentionally
                // gentle 15-second motor must still start on a modest incline.
                // Only cancel gravity opposing the requested direction, fading
                // out with real speed so downhill gains and fast uphill losses
                // continue to come from the shape of the terrain.
                const float traction = std::clamp((settings.hillTractionEndSpeed - speed) /
                    (settings.hillTractionEndSpeed - settings.hillTractionFullSpeed), 0.0f, 1.0f);
                slopeGravity -= desired * ((std::min)(0.0f, glm::dot(slopeGravity, desired)) * traction);
            }
            relative += slopeGravity * dt;
        }
        m_state.velocity = relative + supportVelocity;
    }
    else
    {
        m_state.velocity -= Up * (settings.gravity * dt);
        if (amount > .001f && !hanging())
        {
            // Rotate horizontal momentum instead of adding an ever-growing
            // sideways velocity. Gravity and the jump's vertical arc remain
            // independent, and downhill/launch overspeed is retained in full.
            const glm::vec3 planar = horizontal(m_state.velocity);
            float speed = glm::length(planar);
            glm::vec3 direction = unit(planar, wish);
            if (speed > 1.e-5f)
            {
                const float rate = (std::min)(glm::radians(settings.airTurnRateDegrees),
                    settings.airTurnAcceleration / (std::max)(speed, .1f));
                direction = unit(smoothDirection(direction, wish, Up,
                    settings.airTurnResponse * amount, rate * amount, dt), direction);
            }
            // A jump from rest still admits a small correction. Once moving
            // faster than this cap, input only turns existing speed; diagonal
            // presses can neither boost the flight nor brake an opposite turn.
            const float target = settings.airControlSpeed * amount;
            if (speed < target)
                speed = (std::min)(target, speed + settings.airAcceleration * amount * dt *
                    (std::max)(0.0f, glm::dot(direction, wish)));
            m_state.velocity.x = direction.x * speed;
            m_state.velocity.z = direction.z * speed;
        }
    }
    const bool movedWithSupport = m_state.grounded && carriedSupport &&
        previousSupport.anchor.id == m_state.support.anchor.id;
    move((m_state.velocity - (movedWithSupport ? carriedVelocity : glm::vec3(0))) * dt, query, dt);
    if (input.grabHeld && !input.releasePressed && !input.jumpPressed) acquireHands(query);
    updateHands(dt, query);
    if (!hanging())
    {
        // Do not snap a fast body down a convex crest when its velocity points
        // away from the new ground. ground() checks the contact-normal velocity.
        const float snapDistance = previouslyGrounded ? settings.groundSnap : settings.groundReacquire;
        m_state.grounded = !jumped && ground(query, snapDistance, true, previouslyGrounded);
        if (m_state.grounded)
        {
            const float inward = glm::dot(m_state.velocity - m_state.support.surfaceVelocity, m_state.groundNormal);
            if (inward < 0)
            {
                if (!previouslyGrounded) m_state.landingImpact = (std::max)(m_state.landingImpact, -inward);
                m_state.velocity -= m_state.groundNormal * inward;
            }
        }
    }
    glm::vec3 supportVelocity(0);
    if (m_state.grounded) supportVelocity = m_state.support.surfaceVelocity;
    else if (hanging())
    {
        unsigned count = 0;
        for (const auto& hand : m_state.hands) if (hand.valid) { supportVelocity += hand.velocity; ++count; }
        supportVelocity /= float(count);
    }
    m_state.relativeVelocity = m_state.velocity - supportVelocity;
    const glm::vec3 planar = horizontal(m_state.relativeVelocity);
    const float planarSpeed = glm::length(planar);
    if (!hanging() && (planarSpeed > .3f || (!m_state.braking && amount > .001f)))
    {
        glm::vec3 desired = planarSpeed > .3f ? planar / planarSpeed : wish;
        // Velocity already turns smoothly under the steering acceleration cap.
        // A slow second heading response made the body visibly drift sideways
        // in sustained fast turns. Keep soft starts, but closely track actual
        // support-relative travel at speed, including deflection while braking.
        const float tracking = glm::smoothstep(2.0f, 12.0f, planarSpeed);
        const float response = glm::mix(settings.facingResponse,
            (std::max)(settings.facingResponse, 48.0f), tracking);
        m_state.forward = unit(smoothDirection(m_state.forward, desired, Up,
            response, 6.0f, dt), m_state.forward);
    }
    m_state.acceleration = (m_state.velocity - previousVelocity) / dt;
    if (!previouslyGrounded && m_state.grounded && m_state.landingImpact > .1f)
    {
        m_state.lastLandingImpact = m_state.landingImpact;
        ++m_state.landingSequence;
    }
    if (!finite(m_state.velocity) || !finite(m_state.position) || !finite(m_state.acceleration))
    {
        // Invalid inputs never escape into a bone palette or Bullet query.
        const glm::vec3 safePosition = finite(m_state.position) ? m_state.position : glm::vec3(0);
        reset(safePosition);
        return;
    }
    m_state.mode = hanging() ? LocomotionMode::Hanging :
        m_state.grounded ? LocomotionMode::Grounded : LocomotionMode::Airborne;
    updateAirborne(dt, previouslyGrounded, query);
}

void Locomotion::clearLandingPrediction()
{
    m_state.landingPredicted = false;
    m_state.groundDistance = m_state.predictedLandingSeconds = -1.0f;
    m_predictionAge = settings.landingPredictionInterval;
    m_predictionPoint = m_predictionVelocity = glm::vec3(0);
}

void Locomotion::updateAirborne(float dt, bool previouslyGrounded, Ge::CharacterSurfaceQuery& query)
{
    if (m_state.grounded || hanging())
    {
        m_state.externallyLaunched = false;
        m_state.airborneSeconds = 0.0f;
        clearLandingPrediction();
        return;
    }
    if (previouslyGrounded || m_state.airborneSeconds == 0.0f)
    {
        m_airPeak = m_state.position.y;
        m_state.fallDistance = 0.0f;
        m_state.takeoffSpeed = glm::length(horizontal(m_state.velocity));
        clearLandingPrediction();
    }
    m_state.airborneSeconds += dt;
    m_airPeak = (std::max)(m_airPeak, m_state.position.y);
    m_state.fallDistance = (std::max)(0.0f, m_airPeak - m_state.position.y);
    m_predictionAge += dt;
    if (m_state.landingPredicted)
    {
        m_state.predictedLandingSeconds -= dt;
        m_predictionPoint += m_predictionVelocity * dt;
        m_state.groundDistance = (std::max)(0.0f, m_state.position.y - m_predictionPoint.y);
        if (m_state.predictedLandingSeconds <= 0.0f) clearLandingPrediction();
    }
    if (m_predictionAge + 1e-6f < settings.landingPredictionInterval) return;
    clearLandingPrediction();
    m_predictionAge = 0.0f;
    // Four capsule sweeps, at most 30 Hz by default, approximate only the next
    // second of flight. A wall/ceiling terminates this candidate trajectory;
    // looking through it could trigger a landing pose for an unreachable floor.
    const float interval = settings.landingPredictionHorizon * .25f;
    glm::vec3 previous = m_state.position;
    for (unsigned segment = 0; segment < 4; ++segment)
    {
        const float time = (segment + 1) * interval;
        const glm::vec3 next = m_state.position + m_state.velocity * time - Up * (.5f * settings.gravity * time * time);
        if (!finite(next)) return;
        Ge::SurfaceHit hit;
        if (query.sweepCapsule(previous, next, settings.radius, settings.height, hit))
        {
            if (!validHit(hit) || unit(hit.normal).y < std::cos(glm::radians(settings.walkableDegrees))) return;
            const float impactTime = (segment + std::clamp(hit.fraction, 0.0f, 1.0f)) * interval;
            const glm::vec3 surfaceVelocity = finite(hit.surfaceVelocity) ? hit.surfaceVelocity : glm::vec3(0);
            const glm::vec3 impactVelocity = m_state.velocity - Up * (settings.gravity * impactTime) - surfaceVelocity;
            if (glm::dot(impactVelocity, unit(hit.normal)) >= -.05f) return;
            m_state.landingPredicted = true;
            m_state.predictedLandingSeconds = impactTime;
            m_predictionPoint = hit.point;
            m_predictionVelocity = surfaceVelocity;
            m_state.groundDistance = (std::max)(0.0f, m_state.position.y - hit.point.y);
            return;
        }
        previous = next;
    }
}

void Locomotion::probes(const LocomotionInput& input, Ge::CharacterSurfaceQuery& query)
{
    const glm::vec3 right = unit(glm::cross(Up, m_state.forward), {1, 0, 0});
    for (unsigned foot = 0; foot < 2; ++foot)
    {
        glm::vec3 goal = m_state.position + right * ((foot ? -1.0f : 1.0f) * settings.height * .060f) +
            unit(horizontal(m_state.relativeVelocity), m_state.forward) *
                (std::min)(.50f, glm::length(horizontal(m_state.relativeVelocity)) * .08f);
        if (input.usePoseFootProbes && finite(input.poseFootProbePositions[foot]) && finite(input.poseProbeReferencePosition) &&
            glm::length(input.poseFootProbePositions[foot] - input.poseProbeReferencePosition) < settings.height * 2)
        {
            if (input.poseFootProbeLocked[foot])
            {
                // Keep querying under the actual contact until lift-off. A
                // prospective target can already be on the next terrain chunk
                // while this foot is still planted on its previous collider.
                goal = input.poseFootProbePositions[foot];
                glm::vec3 point, normal, velocity;
                const auto& anchor = input.poseFootProbeAnchors[foot];
                if (anchor.id && query.resolveAnchor(anchor, point, normal, velocity) && finite(point))
                    goal = point;
            }
            else
                // Rebase only prospective goals from the sampled render root
                // to the current physics root. Locked goals follow their own
                // support (including its rotation), not the character's drift.
                goal = m_state.position + input.poseFootProbePositions[foot] - input.poseProbeReferencePosition;
        }
        auto& probe = m_state.footProbes[foot];
        probe.valid = query.raycast(goal + Up * .65f, goal - Up * 1.0f, probe.surface) &&
            validHit(probe.surface) && unit(probe.surface.normal).y > .35f;
    }
}
}
