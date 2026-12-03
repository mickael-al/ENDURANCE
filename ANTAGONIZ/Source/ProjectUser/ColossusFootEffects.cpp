#include "ColossusFootEffects.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace EnduranceColossus
{
namespace
{
constexpr float CameraReachMultiplier = 3.0f;
constexpr float CameraStrengthMultiplier = 1.5f;
bool finite(double v)
{
    std::uint64_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}
bool finite(const glm::dvec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
}

bool FootImpactPolicy::accept(const FootImpactEffect& input, const glm::dvec3& listener, FootEffectRecipe& out)
{
    out = {};
    if (input.leg >= m_sequences.size() || input.sequence <= m_sequences[input.leg] ||
        !finite(input.position) || !finite(listener) || !finite(glm::dvec3(input.normal)) ||
        !finite(glm::dvec3(input.wind)) || !finite(input.footRadius) || input.footRadius <= 0.0f ||
        !finite(input.strength) || input.strength <= 0.0f) return false;
    m_sequences[input.leg] = input.sequence;
    const float radius = std::clamp(input.footRadius, 1.0f, 600.0f);
    const float range = std::clamp(radius * 32.0f, 500.0f, 1800.0f);
    const float cameraRange = range * CameraReachMultiplier;
    const double distance = glm::length(input.position - listener);
    if (!finite(distance) || distance >= cameraRange) return false;
    const double normalLength = glm::length(glm::dvec3(input.normal));
    if (!finite(normalLength) || normalLength < .001) return false;
    const float strength = std::clamp(input.strength, .1f, 1.5f);
    out.camera.position = input.position;
    out.camera.radius = cameraRange;
    out.camera.strength = strength * CameraStrengthMultiplier;
    out.camera.duration = 2.8f;
    out.camera.frequency = 2.7f;
    out.camera.seed = input.seed;
    // A distant footfall can shake the camera without adding any particles.
    // Keep the original particle range and LOD gate to preserve the GPU budget.
    if (input.lod > 1 || distance >= range) return true;
    const glm::vec3 normal(glm::dvec3(input.normal) / normalLength);
    const glm::vec3 axis = std::abs(normal.y) < .95f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    const glm::vec3 tangent = glm::normalize(glm::cross(axis, normal));
    const glm::vec3 bitangent = glm::cross(normal, tangent);
    const float fade = 1.0f - glm::smoothstep(range * .7f, range, float(distance));
    out.count = input.lod == 0 ? 3u : 2u;
    for (unsigned i = 0; i < out.count; ++i)
    {
        const float angle = float(input.seed % 1024u) * .00613592315f +
            float(i) * (6.28318530718f / float(out.count));
        const glm::vec3 radial = tangent * std::cos(angle) + bitangent * std::sin(angle);
        auto& burst = out.bursts[i];
        // Emit at the rim, not inside the buried sole. The existing cone
        // sampler kicks outward, then drag and ambient wind carry each cloud.
        burst.point = glm::vec3(input.position + glm::dvec3(radial * (radius * .92f) + normal * .2f));
        burst.normal = normal;
        burst.travelVelocity = radial;
        burst.sliding = true;
        burst.wind = input.wind;
        burst.seed = input.seed ^ (0x9e3779b9u * (i + 1u));
        burst.color = glm::vec3(.39f, .37f, .32f);
        burst.opacity = .24f * strength * fade;
        burst.lifeSeconds = 2.0f;
        burst.initialRadius = .10f;
        burst.finalRadius = .45f;
        burst.spatialScale = (std::min)(radius * .8f, 128.0f);
        burst.timeScale = 2.5f;
        burst.lift = .25f;
        burst.spread = .45f;
        burst.speedStrength = .8f * strength;
        burst.density = 1.0f; // 80 billows per group (4x); count stays independent of giant size.
        burst.grains = 0;
    }
    return true;
}
}
