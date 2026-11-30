#include "EnduranceSpeedTrailHistory.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace EnduranceCharacter
{
namespace
{
// The game builds with fast-math; arithmetic isfinite checks can be optimized
// away there. Inspect the IEEE exponent before doing arithmetic on user input.
bool finite(float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & UINT64_C(0x7ff0000000000000)) != UINT64_C(0x7ff0000000000000);
}
template<class V> bool finiteVector(const V& v) { return finite(v.x) && finite(v.y) && finite(v.z); }

glm::vec3 unit(const glm::vec3& v, const glm::vec3& fallback)
{
    const float lengthSquared = glm::dot(v, v);
    return finite(lengthSquared) && lengthSquared > 1.0e-12f ? v / std::sqrt(lengthSquared) : fallback;
}
void frame(glm::vec3& right, glm::vec3& up)
{
    right = unit(right, {1, 0, 0});
    const glm::vec3 fallback = std::abs(right.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
    up = unit(up - right * glm::dot(right, up), unit(fallback - right * glm::dot(right, fallback), {0, 1, 0}));
}
float strength(float speed, float maximumSpeed)
{
    const double lower = .95 * static_cast<double>(maximumSpeed);
    if (static_cast<double>(speed) <= lower) return 0.0f;
    const double t = std::clamp((static_cast<double>(speed) - lower) / (.05 * maximumSpeed), 0.0, 1.0);
    return static_cast<float>(t * t * (3.0 - 2.0 * t));
}
}

void SpeedTrailEmitter::reset()
{
    m_offset = {};
    m_initialized = false;
}

glm::vec3 SpeedTrailEmitter::update(const glm::vec3& localHeadMetres, float deltaSeconds)
{
    if (!finiteVector(localHeadMetres))
    { reset(); return {}; }
    if (!m_initialized || !finite(deltaSeconds) || deltaSeconds < 0.0f || deltaSeconds > .25f)
    {
        m_offset = localHeadMetres;
        m_initialized = true;
        return m_offset;
    }

    // Doubles keep differences/lengths finite even for extreme finite inputs.
    const glm::dvec3 target(localHeadMetres);
    const double alpha = 1.0 - std::exp(-20.0 * static_cast<double>(deltaSeconds));
    glm::dvec3 filtered = glm::mix(glm::dvec3(m_offset), target, alpha);
    const glm::dvec3 lag = filtered - target;
    const double lagSquared = glm::dot(lag, lag);
    constexpr double MaximumLag = .02;
    if (lagSquared > MaximumLag * MaximumLag)
        filtered = target + lag * (MaximumLag / std::sqrt(lagSquared));
    m_offset = glm::vec3(filtered);
    return m_offset;
}

void SpeedTrailHistory::clear()
{
    m_first = m_count = 0;
    m_seconds = m_previousSeconds = m_distance = m_nextSampleDistance = 0.0;
    m_strength = m_previousStrength = 0.0f;
    m_active = m_liveHead = false;
    m_previous = {};
}

bool SpeedTrailHistory::append(Point next)
{
    if (m_count)
    {
        const glm::dvec3 delta = next.position - point(m_count - 1).position;
        // A tight turn can return to the same spatial sample despite consuming
        // arc length. Never manufacture a zero-length connected segment.
        if (next.connectedToPrevious && glm::dot(delta, delta) <= 1.0e-14) return false;
    }
    if (m_count == MaxPoints)
    {
        m_first = (m_first + 1) % MaxPoints;
        --m_count;
    }
    next.connectedToPrevious = next.connectedToPrevious && m_count != 0;
    m_points[(m_first + m_count++) % MaxPoints] = next;
    m_points[m_first].connectedToPrevious = false;
    return true;
}

void SpeedTrailHistory::prune()
{
    while (m_count && (m_seconds - point(0).birthSeconds >= settings.lifetime ||
        m_distance - point(0).distance >= settings.maxLength))
    {
        m_first = (m_first + 1) % MaxPoints;
        --m_count;
    }
    if (m_count) m_points[m_first].connectedToPrevious = false;
    else m_liveHead = false;
}

void SpeedTrailHistory::rebase()
{
    // GPU timestamps are uploaded as point ages. Keep CPU subtraction precise
    // over long sessions without changing the age or relative path distance.
    if (m_seconds > 4096.0)
    {
        const double offset = m_seconds;
        for (std::size_t i = 0; i < m_count; ++i)
            m_points[(m_first + i) % MaxPoints].birthSeconds -= offset;
        m_previousSeconds -= offset;
        m_seconds = 0.0;
    }
    if (m_distance > 4096.0)
    {
        const double offset = m_distance;
        for (std::size_t i = 0; i < m_count; ++i)
            m_points[(m_first + i) % MaxPoints].distance -= offset;
        m_nextSampleDistance -= offset;
        m_distance = 0.0;
    }
}

void SpeedTrailHistory::startRun(const SpeedTrailInput& input, double spacing)
{
    append({input.position, input.right, input.up, m_seconds, m_distance, m_strength, false});
    m_nextSampleDistance = m_distance + spacing;
    m_previous = input;
    m_previousSeconds = m_seconds;
    m_previousStrength = m_strength;
    m_active = true;
    m_liveHead = false;
}

void SpeedTrailHistory::update(const SpeedTrailInput& rawInput, float deltaSeconds)
{
    if (!finite(deltaSeconds) || deltaSeconds < 0.0f || deltaSeconds > .25f)
    { clear(); return; }
    if (deltaSeconds == 0.0f) return;
    if (!finiteVector(rawInput.position) || !finiteVector(rawInput.right) || !finiteVector(rawInput.up) ||
        !finite(rawInput.speed) || rawInput.speed < 0.0f || !finite(rawInput.maximumSpeed) || rawInput.maximumSpeed <= 0.0f ||
        !finite(settings.lifetime) || settings.lifetime <= 0.0f ||
        !finite(settings.maxLength) || settings.maxLength <= 0.0f ||
        !finite(settings.sampleSpacing) || settings.sampleSpacing <= 0.0f)
    { clear(); return; }

    m_seconds += deltaSeconds;
    rebase();
    prune();
    m_strength = rawInput.emit ? strength(rawInput.speed, rawInput.maximumSpeed) : 0.0f;
    if (m_strength == 0.0f)
    {
        // Preserve the final live endpoint and all earlier points while they
        // fade. The next emission must begin a separate connected component.
        m_active = m_liveHead = false;
        return;
    }

    SpeedTrailInput input = rawInput;
    frame(input.right, input.up);
    const double spacing = (std::max)(static_cast<double>(settings.sampleSpacing),
        static_cast<double>(settings.maxLength) / (MaxPoints - 2));
    if (!m_active || !m_count) { startRun(input, spacing); return; }

    const glm::dvec3 delta = input.position - m_previous.position;
    const double travelSquared = glm::dot(delta, delta);
    const double reportedSpeed = (std::max)({static_cast<double>(input.speed),
        static_cast<double>(m_previous.speed), static_cast<double>(input.maximumSpeed)});
    const double teleportLimit = (std::min)(256.0,
        (std::max)(3.0, 2.0 * reportedSpeed * deltaSeconds + 2.0 * spacing));
    if (!finiteVector(delta) || !finite(travelSquared) || travelSquared > teleportLimit * teleportLimit)
    {
        clear();
        m_strength = strength(input.speed, input.maximumSpeed);
        startRun(input, spacing);
        return;
    }
    const double travel = std::sqrt(travelSquared);
    if (travel <= 1.0e-7)
    {
        // No fresh lifetime for stationary points, even if a caller reports a
        // high speed. This also prevents a stack of coincident samples.
        m_previous = input;
        m_previousSeconds = m_seconds;
        m_previousStrength = m_strength;
        return;
    }

    // Only this uncommitted endpoint moves. All spatial samples retain their
    // original world position, basis, strength and birth time.
    if (m_liveHead && m_count) --m_count;
    m_liveHead = false;
    const double previousDistance = m_distance;
    m_distance += travel;
    prune();

    // Skip samples already outside the visible tail before entering the loop.
    // Effective spacing reserves room for a seed and the exact live endpoint.
    const double earliest = m_distance - settings.maxLength;
    if (m_nextSampleDistance < earliest)
        m_nextSampleDistance += (std::floor((earliest - m_nextSampleDistance) / spacing) + 1.0) * spacing;
    for (std::size_t inserted = 0; inserted < MaxPoints && m_nextSampleDistance <= m_distance; ++inserted)
    {
        const double t = std::clamp((m_nextSampleDistance - previousDistance) / travel, 0.0, 1.0);
        const float blend = static_cast<float>(t);
        Point sample;
        sample.position = m_previous.position + delta * t;
        sample.right = glm::mix(m_previous.right, input.right, blend);
        sample.up = glm::mix(m_previous.up, input.up, blend);
        frame(sample.right, sample.up);
        sample.birthSeconds = m_previousSeconds + (m_seconds - m_previousSeconds) * t;
        sample.distance = m_nextSampleDistance;
        sample.strength = m_previousStrength + (m_strength - m_previousStrength) * blend;
        sample.connectedToPrevious = true;
        append(sample);
        m_nextSampleDistance += spacing;
    }
    m_liveHead = append({input.position, input.right, input.up, m_seconds, m_distance, m_strength, true});
    m_previous = input;
    m_previousSeconds = m_seconds;
    m_previousStrength = m_strength;
    prune();
}
}
