#include "EnduranceCameraEffects.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Endurance
{
namespace
{
bool finite(double v)
{
    std::uint64_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}
bool finite(const glm::dvec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
float smooth(float v) { v = std::clamp(v, 0.0f, 1.0f); return v * v * (3.0f - 2.0f * v); }
glm::vec3 limit(glm::vec3 v, float maximum)
{
    const float length = glm::length(v);
    return length > maximum ? v * (maximum / length) : v;
}
}

bool CameraEffects::emitImpact(const CameraImpact& input)
{
    if (!finite(input.position) || !finite(input.radius) || input.radius <= 0.0f ||
        !finite(input.duration) || input.duration <= 0.0f || !finite(input.strength) ||
        input.strength <= 0.0f || !finite(input.frequency) ||
        !finite(input.intensityMultiplier) || input.intensityMultiplier <= 0.0f) return false;
    auto free = std::find_if(m_impulses.begin(), m_impulses.end(),
        [](const Impulse& impulse) { return impulse.age < 0.0; });
    if (free == m_impulses.end()) return false;
    free->settings = input;
    free->settings.radius = std::clamp(input.radius, 1.0f, 100000.0f);
    free->settings.duration = std::clamp(input.duration, .15f, 24.0f);
    free->settings.strength = std::clamp(input.strength, 0.0f, 2.0f);
    free->settings.intensityMultiplier = std::clamp(input.intensityMultiplier, 0.0f, 2.0f);
    free->settings.frequency = std::clamp(input.frequency, .5f, 12.0f);
    free->age = 0.0;
    return true;
}

void CameraEffects::advance(float seconds)
{
    if (!finite(seconds) || seconds <= 0.0f) return;
    for (auto& impulse : m_impulses)
        if (impulse.age >= 0.0)
        {
            impulse.age += seconds;
            if (impulse.age >= impulse.settings.duration) impulse.age = -1.0;
        }
}

CameraEffectOffset CameraEffects::sample(const glm::dvec3& listener,
    const glm::quat& cameraRotation) const
{
    CameraEffectOffset output;
    if (!finite(listener) || !finite(cameraRotation.w) || !finite(cameraRotation.x) ||
        !finite(cameraRotation.y) || !finite(cameraRotation.z) ||
        glm::dot(cameraRotation, cameraRotation) < 1.e-8f) return output;
    const glm::quat inverseRotation = glm::conjugate(glm::normalize(cameraRotation));
    glm::vec3 rotation(0), translation(0);
    float limitMultiplier = 1.0f;
    for (const auto& impulse : m_impulses)
    {
        if (impulse.age < 0.0) continue;
        const auto& p = impulse.settings;
        const glm::dvec3 delta = p.position - listener;
        // Double subtraction keeps distance attenuation stable far from zero.
        const double distance = glm::length(delta);
        if (!finite(distance) || distance >= p.radius) continue;
        const float reach = 1.0f - smooth(float(distance / p.radius));
        const float t = float(impulse.age / p.duration);
        const float envelope = smooth(float(impulse.age / .10)) *
            std::exp(-2.2f * t) * (1.0f - t) * (1.0f - t);
        const float amplitude = p.strength * reach * reach * envelope * p.intensityMultiplier;
        if (amplitude > 0.0f)
            limitMultiplier = (std::max)(limitMultiplier, p.intensityMultiplier);
        // Low frequency ground motion with two incommensurate harmonics.
        // Seed offsets phases, never frequency/noise at a frame boundary.
        const double phase = double(p.seed % 1024u) * .006135923151542565;
        const double clock = impulse.age * p.frequency * 6.283185307179586;
        const float heave = float(.76 * std::sin(clock) + .24 * std::sin(clock * 1.63 + phase));
        const float sway = float(.72 * std::sin(clock * .71 + phase) + .28 * std::sin(clock * 1.29));
        const glm::vec3 localDirection = distance > .001
            ? inverseRotation * glm::vec3(delta / distance) : glm::vec3(0, -1, 0);
        rotation += amplitude * glm::vec3(heave * .010f,
            sway * .0035f, (sway * .4f + localDirection.x * heave * .6f) * .006f);
        translation += amplitude * glm::vec3(sway * .004f, heave * .012f, 0.0f);
    }
    // Existing effects keep their 1.5 degree / 2.5 cm combined limit. A
    // stronger event may request at most twice that, regardless of overlap.
    output.rotation = glm::quat(limit(rotation, .026179939f * limitMultiplier));
    output.translation = limit(translation, .025f * limitMultiplier);
    return output;
}

void CameraEffects::clear() { m_impulses = {}; }
std::size_t CameraEffects::liveCount() const
{
    return std::count_if(m_impulses.begin(), m_impulses.end(),
        [](const Impulse& impulse) { return impulse.age >= 0.0; });
}
CameraEffects& sceneCameraEffects() { static CameraEffects effects; return effects; }
}
