#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Endurance
{
struct CameraImpact
{
    glm::dvec3 position{0.0};
    float radius = 1500.0f;
    float duration = 2.4f;
    float strength = 1.0f;
    float frequency = 3.2f;
    std::uint32_t seed = 1;
    // Applied after the legacy strength limit; 1 preserves existing effects.
    // The total offset limit scales with the strongest contributing multiplier.
    float intensityMultiplier = 1.0f;
};

struct CameraEffectOffset
{
    glm::quat rotation{1, 0, 0, 0}; // Camera-local offset, never accumulated.
    glm::vec3 translation{0};
};

// Render-thread mixer, independent of cameras and game entities. Its fixed
// pool combines smooth, deterministic impulses; there is no per-frame random
// jitter or allocation. Sample AFTER composing the camera's unshaken pose.
class CameraEffects
{
public:
    static constexpr std::size_t MaxImpacts = 16;
    bool emitImpact(const CameraImpact& impact);
    void advance(float seconds);
    CameraEffectOffset sample(const glm::dvec3& listener,
        const glm::quat& cameraRotation) const;
    void clear();
    std::size_t liveCount() const;
private:
    struct Impulse { CameraImpact settings; double age = -1.0; };
    std::array<Impulse, MaxImpacts> m_impulses{};
};

// Scene presentation service, consumed by the player camera once per update.
// Clear when that camera leaves the scene; do not call from physics workers.
CameraEffects& sceneCameraEffects();
}
