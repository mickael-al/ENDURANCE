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
bool validHit(const Ge::SurfaceHit& hit)
{ return finite(hit.point) && finite(hit.normal) && finite(hit.fraction) && glm::dot(hit.normal, hit.normal) > .1f; }
bool visible(Ge::CharacterSurfaceQuery& query, const glm::vec3& from, const glm::vec3& target,
    const Ge::SurfaceAnchor& anchor)
{
    Ge::SurfaceHit obstacle;
    const float distance = glm::length(target - from);
    if (distance < .02f) return true;
    if (!query.raycast(from, target, obstacle)) return true;
    if (!validHit(obstacle)) return false;
    // A ray may hit the target's surface just before its contact point. Another
    // point on that same concave collider is still an obstruction.
    return obstacle.fraction >= 1.0f - .035f / distance ||
        (obstacle.anchor.id == anchor.id && glm::length(obstacle.point - target) < .05f);
}
glm::vec3 shoulder(const LocomotionState& state, const LocomotionSettings& settings, unsigned hand)
{
    const glm::vec3 right = unit(glm::cross(Up, state.forward), {1, 0, 0});
    return state.position + Up * (settings.height * .801f) +
        right * ((hand ? -1.0f : 1.0f) * settings.height * .0641f);
}
}

void Locomotion::reset(const glm::vec3& feet, const glm::vec3& velocity, bool findGround)
{
    m_state = {};
    m_state.position = finite(feet) ? feet : glm::vec3(0);
    m_state.velocity = finite(velocity) ? velocity : glm::vec3(0);
    m_state.waitingForCollision = findGround;
    m_state.spawnPending = findGround;
    m_state.mode = findGround ? LocomotionMode::WaitingForCollision : LocomotionMode::Airborne;
    m_spawnPending = findGround;
    m_accumulator = m_groundGrace = m_grabCooldown = 0.0f;
    m_previousGrappleHeld = m_pendingJump = m_pendingBoost = m_pendingRelease = m_pendingGrapple = false;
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
    settings.brakeAcceleration = bounded(settings.brakeAcceleration, 12, 0, 100);
    settings.coastDeceleration = bounded(settings.coastDeceleration, 1.8f, 0, 100);
    settings.turnAcceleration = bounded(settings.turnAcceleration, 18, 0, 200);
    settings.airAcceleration = bounded(settings.airAcceleration, 4, 0, 50);
    settings.gravity = bounded(settings.gravity, 18, 0, 100);
    settings.jumpSpeed = bounded(settings.jumpSpeed, 7.5f, 0, 30);
    settings.hillTractionFullSpeed = bounded(settings.hillTractionFullSpeed, 4, 0, 30);
    settings.hillTractionEndSpeed = bounded(settings.hillTractionEndSpeed,
        (std::max)(10.0f, settings.hillTractionFullSpeed + .1f),
        settings.hillTractionFullSpeed + .1f, 50);
    settings.walkableDegrees = bounded(settings.walkableDegrees, 58, 1, 80);
    settings.groundSnap = bounded(settings.groundSnap, .18f, .02f, .5f);
    settings.idleSpeed = bounded(settings.idleSpeed, .12f, .01f, 1);
    settings.spawnSearchAbove = bounded(settings.spawnSearchAbove, 4096, 1, 16384);
    settings.spawnSearchBelow = bounded(settings.spawnSearchBelow, 4096, 1, 16384);
    settings.grappleRange = bounded(settings.grappleRange, 120, 2, 1000);
    settings.grappleBoost = bounded(settings.grappleBoost, 25, 0, 100);
    settings.maximumBoostSpeed = bounded(settings.maximumBoostSpeed, 110, settings.maximumRunSpeed, 500);
    settings.grappleMinimumLength = bounded(settings.grappleMinimumLength, 1.8f, .5f, 5);
    settings.handReach = bounded(settings.handReach, .44f, .15f, settings.height * .5f);
    settings.handSpacing = bounded(settings.handSpacing, .34f, .1f, settings.height * .4f);
    settings.ledgeSearchDistance = bounded(settings.ledgeSearchDistance, .72f, .1f, 2);
    settings.maximumGrabSpeed = bounded(settings.maximumGrabSpeed, 55, 1, 150);
    m_pendingJump |= input.jumpPressed;
    m_pendingBoost |= input.boostPressed;
    m_pendingRelease |= input.releasePressed;
    m_pendingGrapple |= input.grappleHeld && !m_previousGrappleHeld;
    m_previousGrappleHeld = input.grappleHeld;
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
        m_accumulator = 0;
        m_pendingJump = m_pendingBoost = m_pendingRelease = m_pendingGrapple = false;
        ++m_state.sequence;
        return;
    }
    m_state.waitingForCollision = false;
    m_accumulator += (std::min)(deltaSeconds, settings.fixedSeconds * settings.maxSubsteps);
    for (unsigned count = 0; count < settings.maxSubsteps && m_accumulator + 1e-7f >= settings.fixedSeconds; ++count)
    {
        LocomotionInput next = input;
        next.jumpPressed = m_pendingJump;
        next.boostPressed = m_pendingBoost;
        next.releasePressed = m_pendingRelease;
        if (m_pendingGrapple && !next.releasePressed) attachGrapple(next, query);
        m_pendingJump = m_pendingBoost = m_pendingRelease = m_pendingGrapple = false;
        tick(settings.fixedSeconds, next, query);
        m_accumulator = (std::max)(0.0f, m_accumulator - settings.fixedSeconds);
    }
    probes(input, query);
    ++m_state.sequence;
}

bool Locomotion::ground(Ge::CharacterSurfaceQuery& query, float distance, bool snap)
{
    Ge::SurfaceHit hit;
    const glm::vec3 from = m_state.position + Up * (settings.skin * 2);
    const glm::vec3 to = m_state.position - Up * distance;
    if (!query.sweepCapsule(from, to, settings.radius, settings.height, hit) || !validHit(hit) ||
        unit(hit.normal).y < std::cos(glm::radians(settings.walkableDegrees))) return false;
    const glm::vec3 normal = unit(hit.normal);
    const glm::vec3 surfaceVelocity = finite(hit.surfaceVelocity) ? hit.surfaceVelocity : glm::vec3(0);
    if (glm::dot(m_state.velocity - surfaceVelocity, normal) > .35f) return false;
    // Keep XZ fixed when snapping. Adding normal*skin each frame otherwise
    // makes an idle capsule creep sideways down a slope despite static friction.
    if (snap) m_state.position = glm::mix(from, to, std::clamp(hit.fraction, 0.0f, 1.0f)) +
        Up * (settings.skin / (std::max)(normal.y, .1f));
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

glm::vec3 Locomotion::beltPoint() const { return m_state.position + Up * (settings.height * .60f); }

void Locomotion::attachGrapple(const LocomotionInput& input, Ge::CharacterSurfaceQuery& query)
{
    if (!input.grappleHeld || !finite(input.aimOrigin) || !finite(input.aimDirection)) return;
    Ge::SurfaceHit target;
    const glm::vec3 direction = unit(input.aimDirection, m_state.forward);
    if (!query.raycast(input.aimOrigin, input.aimOrigin + direction * settings.grappleRange, target) ||
        !validHit(target) || !target.anchor.id) return;
    const float distance = glm::length(target.point - beltPoint());
    if (distance < settings.grappleMinimumLength || distance > settings.grappleRange ||
        !visible(query, beltPoint(), target.point, target.anchor)) return;
    auto& rope = m_state.grapple;
    rope.attached = true;
    rope.anchor = target.anchor;
    rope.point = target.point;
    rope.velocity = target.surfaceVelocity;
    rope.length = distance;
    rope.taut = true;
    rope.tension = 0;
    ++rope.attachmentSequence;
    m_state.hands = {};
    m_grabCooldown = .25f;
}

void Locomotion::updateGrapple(float dt, bool boost, Ge::CharacterSurfaceQuery& query)
{
    auto& rope = m_state.grapple;
    if (!rope.attached) return;
    glm::vec3 normal;
    if (!query.resolveAnchor(rope.anchor, rope.point, normal, rope.velocity) ||
        !finite(rope.point) || !finite(rope.velocity) || !visible(query, beltPoint(), rope.point, rope.anchor))
    { rope.attached = rope.taut = false; rope.tension = 0; return; }
    glm::vec3 delta = beltPoint() - rope.point;
    float distance = glm::length(delta);
    if (!(distance > .001f) || distance > settings.grappleRange * 1.5f)
    { rope.attached = rope.taut = false; return; }
    glm::vec3 outward = delta / distance;
    if (boost && glm::length(m_state.velocity) < settings.maximumBoostSpeed)
    {
        const glm::vec3 direction = -outward;
        const float along = glm::dot(m_state.velocity, direction);
        const float available = -along + std::sqrt((std::max)(0.0f,
            along * along + settings.maximumBoostSpeed * settings.maximumBoostSpeed - glm::dot(m_state.velocity, m_state.velocity)));
        const float impulse = (std::min)(settings.grappleBoost, available);
        if (impulse > 0)
        {
            m_state.velocity += direction * impulse;
            m_state.grounded = false;
            ++rope.boostSequence;
        }
    }
    // Take up slack as the player approaches; never teleport to a shorter
    // commanded length. The impulse is the only powered launch operation.
    rope.length = (std::max)(settings.grappleMinimumLength, (std::min)(rope.length, distance));
    if (distance > rope.length)
    {
        move(-outward * (distance - rope.length), query, dt);
        delta = beltPoint() - rope.point;
        distance = glm::length(delta);
        outward = unit(delta, outward);
        if (distance > rope.length + .25f)
        { rope.attached = rope.taut = false; rope.tension = 0; return; }
    }
    const glm::vec3 relative = m_state.velocity - rope.velocity;
    const float radialSpeed = glm::dot(relative, outward);
    rope.taut = distance >= rope.length - .015f && radialSpeed >= -.05f;
    rope.tension = rope.taut ? (std::max)(0.0f, radialSpeed / dt) +
        glm::dot(tangent(relative, outward), tangent(relative, outward)) / (std::max)(rope.length, .5f) : 0;
    if (rope.taut && radialSpeed > 0) m_state.velocity -= outward * radialSpeed;
}

void Locomotion::acquireHands(Ge::CharacterSurfaceQuery& query)
{
    if (m_state.grounded || m_state.grapple.attached || m_grabCooldown > 0 ||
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
    if (input.releasePressed || !input.grappleHeld)
    { m_state.grapple.attached = m_state.grapple.taut = false; m_state.grapple.tension = 0; }
    if (input.releasePressed || !input.grabHeld)
    {
        if (hanging()) m_grabCooldown = .25f;
        m_state.hands = {};
    }
    const bool suspended = hanging() || m_state.grapple.attached;
    m_state.grounded = !suspended && ground(query, previouslyGrounded ? settings.groundSnap : .025f, true);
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
    if (input.jumpPressed && (m_state.grounded || m_groundGrace > 0 || hanging()))
    {
        if (hanging()) m_state.velocity += -m_state.forward * 3.0f;
        const glm::vec3 supportVelocity = m_state.grounded ? m_state.support.surfaceVelocity : glm::vec3(0);
        m_state.velocity = tangent(m_state.velocity - supportVelocity, Up) + supportVelocity + Up * settings.jumpSpeed;
        m_state.grounded = false;
        m_state.hands = {};
        m_groundGrace = 0;
        m_grabCooldown = .25f;
    }
    glm::vec3 wish = finite(input.wishMove) ? horizontal(input.wishMove) : glm::vec3(0);
    const float wishLength = glm::length(wish);
    const float amount = (std::min)(wishLength, 1.0f);
    if (wishLength > 1e-6f) wish /= wishLength;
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
            if (glm::dot(direction, desired) < -.2f && speed > .2f)
                speed = (std::max)(0.0f, speed - settings.brakeAcceleration * dt * amount);
            else
            {
                direction = rotateToward(direction, desired, normal, settings.turnAcceleration / (std::max)(speed, .5f) * dt);
                const float desiredSpeed = settings.maximumRunSpeed * amount;
                if (speed < desiredSpeed)
                    speed = (std::min)(desiredSpeed, speed + settings.maximumRunSpeed / settings.accelerationSeconds * amount * dt);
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
        if (amount > .001f)
        {
            // Steering is bounded acceleration; it never replaces flight momentum.
            const float along = glm::dot(m_state.velocity, wish);
            if (along < settings.maximumRunSpeed)
                m_state.velocity += wish * ((std::min)(settings.airAcceleration * amount * dt,
                    settings.maximumRunSpeed - along));
        }
    }
    updateGrapple(dt, input.boostPressed, query);
    const bool movedWithSupport = m_state.grounded && carriedSupport &&
        previousSupport.anchor.id == m_state.support.anchor.id;
    move((m_state.velocity - (movedWithSupport ? carriedVelocity : glm::vec3(0))) * dt, query, dt);
    updateGrapple(dt, false, query);
    if (input.grabHeld && !input.releasePressed && !input.jumpPressed) acquireHands(query);
    updateHands(dt, query);
    if (!hanging() && !m_state.grapple.attached)
    {
        // Do not snap a fast body down a convex crest when its velocity points
        // away from the new ground. ground() checks the contact-normal velocity.
        const float snapDistance = previouslyGrounded ? settings.groundSnap : .025f;
        m_state.grounded = ground(query, snapDistance, true);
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
    else if (m_state.grapple.attached) supportVelocity = m_state.grapple.velocity;
    else if (hanging())
    {
        unsigned count = 0;
        for (const auto& hand : m_state.hands) if (hand.valid) { supportVelocity += hand.velocity; ++count; }
        supportVelocity /= float(count);
    }
    m_state.relativeVelocity = m_state.velocity - supportVelocity;
    const glm::vec3 planar = horizontal(m_state.relativeVelocity);
    const float planarSpeed = glm::length(planar);
    if (!hanging() && (planarSpeed > .3f || amount > .001f))
    {
        const glm::vec3 desired = planarSpeed > .3f ? planar / planarSpeed : wish;
        m_state.forward = unit(rotateToward(m_state.forward, desired, Up, (planarSpeed > 5 ? 3.0f : 8.0f) * dt), m_state.forward);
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
    m_state.mode = hanging() ? LocomotionMode::Hanging : m_state.grapple.attached ? LocomotionMode::Grappling :
        m_state.grounded ? LocomotionMode::Grounded : LocomotionMode::Airborne;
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
