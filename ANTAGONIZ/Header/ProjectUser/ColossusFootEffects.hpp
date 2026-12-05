#pragma once

#include "EnduranceFootstepParticles.hpp"
#include "EnduranceCameraEffects.hpp"
#include <array>

namespace EnduranceColossus
{
struct FootImpactEffect
{
    // Visible terrain surface, BEFORE the 20m foot embed. World metres.
    glm::dvec3 position{0.0};
    glm::vec3 normal{0, 1, 0};
    glm::vec3 wind{0};
    float footRadius = 45.0f;
    float strength = 1.0f;
    unsigned lod = 2, leg = 0;
    std::uint64_t sequence = 1; // Monotonic contact edge per leg, starting at1.
    std::uint32_t seed = 1;
};

struct FootEffectRecipe
{
    std::array<EnduranceCharacter::FootstepBurst, 3> bursts;
    unsigned count = 0;
    Endurance::CameraImpact camera;
};

// Pure admission/recipe policy: at most3 compact groups per footplant, no
// per-particle CPU simulation. Camera reach is independent of the shorter
// dust range/LOD budget. Culled impacts are consumed, never replayed.
class FootImpactPolicy
{
public:
    bool accept(const FootImpactEffect& impact, const glm::dvec3& listener, FootEffectRecipe& out);
    void clear() { m_sequences = {}; }
private:
    std::array<std::uint64_t, 6> m_sequences{};
};

// Own this on the event's render thread; initialize once when its asset is
// ready, update while its residual clouds live, release when the event ends.
class ColossusFootEffects
{
public:
    bool initialize(const ptrClass* engine);
    bool plant(const FootImpactEffect& impact, const glm::dvec3& listener);
    void update(float seconds, const glm::vec3& wind);
    void clear();
    void release();
    const EnduranceCharacter::FootstepParticleDiagnostics& diagnostics() const;
    const std::string& error() const;
private:
    FootImpactPolicy m_policy;
    EnduranceFootstepParticles m_particles;
};
}
