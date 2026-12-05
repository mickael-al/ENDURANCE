#include "EnduranceCharacterHazards.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Endurance
{
namespace
{
bool finite(double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}
template<class T> bool finiteVector(const T& value)
{
    return finite(value.x) && finite(value.y) && finite(value.z);
}
glm::vec3 horizontalDirection(const glm::vec3& input)
{
    if (!finiteVector(input)) return {0, 0, 1};
    const double lengthSquared = double(input.x) * input.x + double(input.z) * input.z;
    return lengthSquared > 1.e-10
        ? glm::vec3(double(input.x) / std::sqrt(lengthSquared), 0,
            double(input.z) / std::sqrt(lengthSquared)) : glm::vec3(0, 0, 1);
}
glm::vec3 surfaceNormal(const glm::vec3& input)
{
    if (!finiteVector(input)) return {0, 1, 0};
    const double lengthSquared = glm::dot(glm::dvec3(input), glm::dvec3(input));
    return lengthSquared > 1.e-10 ? glm::vec3(glm::dvec3(input) / std::sqrt(lengthSquared))
        : glm::vec3(0, 1, 0);
}
bool valid(const CharacterHazard& hazard)
{
    return finiteVector(hazard.position) && finiteVector(hazard.normal) &&
        finiteVector(hazard.direction) && finite(hazard.fatalRadius) && hazard.fatalRadius > 0 &&
        finite(hazard.fatalHeight) && hazard.fatalHeight > 0 && finite(hazard.shockRadius) &&
        hazard.shockRadius > hazard.fatalRadius && finite(hazard.launchSpeed) && hazard.launchSpeed > 0 &&
        finite(hazard.liftSpeed) && hazard.liftSpeed > 0;
}
float smooth(float value) { return value * value * (3.0f - 2.0f * value); }
bool insideFootprint(const CharacterHazard& hazard, const glm::dvec3& delta,
    float capsuleRadius, float capsuleHeight)
{
    const double fatalReach = double(hazard.fatalRadius) + capsuleRadius;
    return delta.x * delta.x + delta.z * delta.z <= fatalReach * fatalReach &&
        delta.y <= hazard.fatalHeight && delta.y + capsuleHeight >=
            -(std::max)(2.0, double(hazard.fatalRadius) * .05);
}
}

CharacterHazard meteorHazard(const glm::dvec3& position, const glm::vec3& normal,
    const glm::vec3& incomingVelocity, float diameter, std::uint64_t id)
{
    CharacterHazard output;
    output.kind = CharacterHazardKind::Meteor;
    output.position = position;
    output.id = id;
    output.normal = surfaceNormal(normal);
    output.direction = horizontalDirection(incomingVelocity);
    if (!finite(diameter) || diameter <= 0) return output;
    const float size = std::clamp(diameter, 1.0f, 1000.0f);
    const float scale = std::sqrt(size / 1000.0f);
    output.fatalRadius = size * .35f;
    output.fatalHeight = size * .8f;
    output.shockRadius = (std::max)(80.0f, size * 2.5f);
    output.launchSpeed = 24.0f + 36.0f * scale;
    output.liftSpeed = 17.0f + 23.0f * scale;
    return output;
}

CharacterHazard colossusHazard(const glm::dvec3& position, const glm::vec3& normal,
    float footRadius, std::uint64_t id)
{
    CharacterHazard output;
    output.kind = CharacterHazardKind::Colossus;
    output.position = position;
    output.id = id;
    output.normal = surfaceNormal(normal);
    if (!finite(footRadius) || footRadius <= 0) return output;
    const float radius = std::clamp(footRadius, 1.0f, 600.0f);
    const float scale = std::sqrt(radius / 600.0f);
    // The effect radius includes a dust rim; keep direct crushing inside it.
    output.fatalRadius = radius * .75f;
    output.fatalHeight = (std::max)(8.0f, radius);
    output.shockRadius = (std::max)(60.0f, radius * 4.0f);
    output.launchSpeed = 20.0f + 30.0f * scale;
    output.liftSpeed = 15.0f + 20.0f * scale;
    return output;
}

CharacterHazardResponse evaluateHazard(const CharacterHazard& hazard,
    const glm::dvec3& feetPosition, float capsuleRadius, float capsuleHeight)
{
    CharacterHazardResponse output;
    output.hazard = hazard.kind;
    if (!valid(hazard) || !finiteVector(feetPosition) || !finite(capsuleRadius) ||
        !finite(capsuleHeight) || capsuleRadius < 0 || capsuleHeight <= 0) return output;
    const glm::dvec3 delta = feetPosition - hazard.position;
    const double horizontalSquared = delta.x * delta.x + delta.z * delta.z;
    // A ground contact is not an infinite vertical kill cylinder: flying well
    // above a foot/meteor remains eligible for knockback, never direct crushing.
    if (insideFootprint(hazard, delta, capsuleRadius, capsuleHeight))
    {
        output.response = CharacterHazardResponseKind::Fatal;
        output.strength = 1;
        return output;
    }
    const glm::dvec3 centreDelta = delta + glm::dvec3(0, capsuleHeight * .5, 0);
    const double distanceSquared = glm::dot(centreDelta, centreDelta);
    const double reach = hazard.shockRadius;
    if (distanceSquared >= reach * reach) return output;
    const double distance = std::sqrt(distanceSquared);
    const float phase = std::clamp(float((distance - hazard.fatalRadius) /
        (hazard.shockRadius - hazard.fatalRadius)), 0.0f, 1.0f);
    const float strength = 1.0f - smooth(phase);
    // Do not repeatedly enter ragdoll for an imperceptible edge of the wave.
    if (strength < .04f) return output;
    glm::vec3 outward = hazard.direction;
    if (horizontalSquared > 1.e-10)
        outward = glm::vec3(delta.x / std::sqrt(horizontalSquared), 0,
            delta.z / std::sqrt(horizontalSquared));
    // Primarily radial. A small meteor travel bias reads as directional impact
    // without ever projecting a player back toward the blast centre.
    if (hazard.kind == CharacterHazardKind::Meteor)
        outward = horizontalDirection(outward + hazard.direction * .2f);
    output.response = CharacterHazardResponseKind::Launch;
    output.strength = strength;
    output.velocity = outward * (hazard.launchSpeed * strength) +
        glm::vec3(0, hazard.liftSpeed * std::sqrt(strength), 0);
    return output;
}

void CharacterHazards::setEnabled(bool enabled)
{
    if (m_enabled != enabled) clear();
    m_enabled = enabled;
}
bool CharacterHazards::emit(const CharacterHazard& hazard)
{
    if (!m_enabled || m_count == MaxPending || !valid(hazard)) return false;
    m_pending[(m_begin + m_count) % MaxPending] = hazard;
    ++m_count;
    const float lifetime = hazard.kind == CharacterHazardKind::Meteor ? 20.0f : 8.0f;
    // Normally at most a few waves coexist. If a debug burst fills the bounded
    // history, replace the region closest to expiry instead of allocating.
    std::size_t slot = m_unsafeCount;
    if (slot < MaxPending) ++m_unsafeCount;
    else
        slot = std::size_t(std::min_element(m_unsafe.begin(), m_unsafe.end(),
            [](const UnsafeRegion& a, const UnsafeRegion& b) { return a.remaining < b.remaining; }) - m_unsafe.begin());
    m_unsafe[slot] = {hazard, lifetime};
    return true;
}
bool CharacterHazards::take(CharacterHazard& hazard)
{
    if (!m_count) return false;
    hazard = m_pending[m_begin];
    m_begin = (m_begin + 1) % MaxPending;
    --m_count;
    return true;
}
void CharacterHazards::advance(float seconds)
{
    if (!m_unsafeCount || !finite(seconds) || seconds <= 0) return;
    for (std::size_t i = 0; i < m_unsafeCount;)
    {
        m_unsafe[i].remaining -= seconds;
        if (m_unsafe[i].remaining <= 0) m_unsafe[i] = m_unsafe[--m_unsafeCount];
        else ++i;
    }
}
bool CharacterHazards::isUnsafe(const glm::dvec3& feetPosition,
    float capsuleRadius, float capsuleHeight) const
{
    if (!finiteVector(feetPosition) || !finite(capsuleRadius) || capsuleRadius < 0 ||
        !finite(capsuleHeight) || capsuleHeight <= 0) return true;
    for (std::size_t i = 0; i < m_unsafeCount; ++i)
        if (insideFootprint(m_unsafe[i].hazard,
            feetPosition - m_unsafe[i].hazard.position, capsuleRadius, capsuleHeight)) return true;
    return false;
}
void CharacterHazards::clearPending() { m_begin = m_count = 0; }
void CharacterHazards::clear() { clearPending(); m_unsafeCount = 0; }
CharacterHazards& sceneCharacterHazards() { static CharacterHazards hazards; return hazards; }
}
