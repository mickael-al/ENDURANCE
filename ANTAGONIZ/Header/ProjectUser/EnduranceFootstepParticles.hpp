#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <glm/glm.hpp>

struct ptrClass;

namespace EnduranceCharacter
{
struct FootstepBurst
{
    glm::vec3 point{0}, normal{0, 1, 0}, wind{0}, surfaceVelocity{0};
    glm::vec3 travelVelocity{0}; // Support-relative motion sets the launch cone, never the anchor.
    glm::vec3 color{.5f};
    std::uint32_t seed = 0;
    float opacity = .3f, lifeSeconds = .8f;
    float initialRadius = .025f, finalRadius = .28f;
    float lift = .25f, spread = .35f; // Metres per second.
    float speedStrength = 1.0f, density = 1.0f;
    // Scale a recipe for a giant contact without multiplying particle counts.
    // Character footsteps retain their existing behaviour with both at1.
    float spatialScale = 1.0f, timeScale = 1.0f;
    unsigned grains = 4;
    bool sliding = false;
};
struct FootstepParticleDiagnostics
{
    unsigned liveBursts = 0, liveParticles = 0;
    std::uint64_t emitted = 0, reused = 0, dropped = 0;
};
}

// Render-thread cosmetic adapter. A fixed pool keeps GPU allocations stable;
// each immutable birth anchor is independent of subsequent character movement.
class EnduranceFootstepParticles
{
public:
    // Global art direction over the base biome recipes. Counts multiply after
    // rounding so even sparse wetland bursts receive exactly ten times as many
    // particles. Twice the slots preserve admission with twice the lifetime.
    static constexpr unsigned QuantityMultiplier = 10;
    static constexpr float LifetimeMultiplier = 2.0f, SizeMultiplier = 2.0f;
    static constexpr unsigned MaxBillows = 8 * QuantityMultiplier, MaxGrains = 4 * QuantityMultiplier;
    static constexpr unsigned MaxBursts = 32, ParticlesPerBurst = MaxBillows + MaxGrains;
    static constexpr unsigned MaxParticles = MaxBursts * ParticlesPerBurst;
    EnduranceFootstepParticles();
    ~EnduranceFootstepParticles();
    EnduranceFootstepParticles(const EnduranceFootstepParticles&) = delete;
    EnduranceFootstepParticles& operator=(const EnduranceFootstepParticles&) = delete;
    bool initialize(const ptrClass* engine);
    void update(float dt);
    // Ambient air can change after birth; integrate its displacement per burst
    // so an old cloud bends continuously instead of teleporting to a new wind.
    void update(float dt, const glm::vec3& wind);
    bool emit(const EnduranceCharacter::FootstepBurst& burst);
    // Clear live effects on teleport/stop without rebuilding the pool. Counters
    // remain available until release/initialize, and dormant slots never draw.
    void clear();
    void release();
    const EnduranceCharacter::FootstepParticleDiagnostics& diagnostics() const;
    const std::string& error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
