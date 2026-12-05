#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace EnduranceMeteor
{
constexpr std::size_t MaxMeteors = 96;
constexpr std::size_t VariantCount = 3;
constexpr std::size_t MaxWave = 4;

struct MotionSettings
{
    float duration = 90.0f;          // Emission interval; flights finish afterwards.
    float waveInterval = 3.0f;
    float minimumDiameter = 20.0f, maximumDiameter = 1000.0f;
    float minimumSpeed = 540.0f, maximumSpeed = 660.0f;
    float minimumDistance = 400.0f, spawnRadius = 4500.0f;
    float launchHeight = 3500.0f, maximumRayDistance = 30000.0f;
    float planTimeout = 8.0f, fadeSeconds = 12.0f;
};

// Both geometry and motion use bounds-centred models, scaled by the authored
// longest extent. The centre follows the incoming ray into the surface, then
// stops there, burying half the bounds without a separate vertical settling phase.
struct Instance
{
    std::uint64_t id = 0;
    unsigned variant = 0;
    glm::dvec3 position{0}, previousPosition{0};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 velocity{0};
    float diameter = 20.0f, heat = 0.0f, visibility = 0.0f;
    bool airborne = false;
};

struct SpawnPlan
{
    std::uint64_t id = 0;
    unsigned variant = 0;
    glm::dvec3 rayOrigin{0};
    glm::vec3 direction{0, -1, 0};
    float maxDistance = 0, diameter = 20, speed = 600;
    std::uint32_t seed = 1;
};
struct GroundContact
{
    glm::dvec3 position{0};
    glm::vec3 normal{0, 1, 0};
    bool available = false;
};
struct Impact
{
    std::uint64_t id = 0;
    glm::dvec3 position{0};
    glm::vec3 normal{0, 1, 0}, velocity{0};
    float diameter = 20;
    std::uint32_t seed = 1;
};

// Fixed-size deterministic simulation. No resources, terrain work, allocation
// or execution while dormant. The owner resolves only the sparse spawn rays
// against already-published terrain; missing contacts never invent a floor.
class Motion
{
public:
    void start(MotionSettings settings, std::uint32_t seed, const glm::vec3& direction,
        const std::array<glm::vec3, VariantCount>& normalizedHalfExtents =
            {{glm::vec3(.5f), glm::vec3(.5f), glm::vec3(.5f)}});
    void clear();
    void update(float seconds);
    // launchFloorY is the highest resident surface bound + a clear-air margin.
    // Missed waves do not accumulate; a call emits at most MaxWave plans.
    std::size_t makePlans(const glm::dvec3& observer, double launchFloorY,
        SpawnPlan* output, std::size_t capacity);
    // Consume a reservation once. An unavailable/invalid hit cancels it.
    // Valid contacts must be the nearest hit along the corresponding ray.
    bool resolvePlan(std::uint64_t id, const GroundContact& contact);
    bool takeImpact(Impact& output);
    // Drop a vanished resident contact without producing a phantom impact.
    bool discard(std::uint64_t id);
    const std::array<Instance, MaxMeteors>& instances() const { return m_instances; }
    const MotionSettings& settings() const { return m_settings; }
    const glm::vec3& direction() const { return m_direction; }
    bool active() const { return m_active; }
    bool emitting() const { return m_active && m_clock < m_settings.duration; }
    bool finished() const { return m_finished; }
    double elapsed() const { return m_clock; }
    std::size_t liveCount() const;
    std::size_t pendingCount() const;
private:
    struct Body
    {
        SpawnPlan plan;
        GroundContact contact;
        glm::dvec3 from{0}, impactPosition{0};
        glm::quat initial{1, 0, 0, 0}, landingRotation{1, 0, 0, 0};
        glm::vec3 spinAxis{0, 1, 0};
        float spinSpeed = 0;
        double requestedAt = 0, launchedAt = 0, flightSeconds = 0, contactSeconds = 0;
        bool pending = false, impacted = false;
    };
    float randomUnit();
    glm::quat rotationAt(const Body& body, double age) const;
    void emitImpact(std::size_t index);
    MotionSettings m_settings;
    std::array<Instance, MaxMeteors> m_instances{};
    std::array<Body, MaxMeteors> m_bodies{};
    std::array<Impact, MaxMeteors> m_impacts{};
    std::array<glm::vec3, VariantCount> m_halfExtents{};
    glm::vec3 m_direction{0, -1, 0};
    std::uint32_t m_random = 1;
    std::uint64_t m_sequence = 0;
    double m_clock = 0, m_nextWave = 0, m_drainStarted = -1;
    std::size_t m_impactRead = 0, m_impactCount = 0;
    bool m_active = false, m_finished = false;
};
}
