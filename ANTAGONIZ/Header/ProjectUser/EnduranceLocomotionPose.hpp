#pragma once

#include "EnduranceLocomotion.hpp"
#include <array>
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

struct Skeleton;

namespace EnduranceCharacter
{
struct LocomotionPoseSettings
{
    float maximumCadence = 3.25f; // Complete left/right cycles per second.
    float idleSpeed = .12f;
    float landingCompression = .11f;
    float maximumTorsoLeanDegrees = 38.0f;
};

struct LocomotionPoseDiagnostics
{
    std::array<bool, 2> planted{{false, false}};
    std::array<glm::vec3, 2> feetWorld{}, handsWorld{};
    std::array<float, 2> footImpact{{0.0f, 0.0f}};
    std::array<float, 2> footTargetError{{0.0f, 0.0f}};
    std::array<float, 2> handTargetError{{0.0f, 0.0f}};
    std::uint64_t footfallSequence = 0;
    float phase = 0.0f, cadence = 0.0f, stanceFraction = 0.0f;
    float landingCompression = 0.0f, maximumLimbLengthError = 0.0f;
};

// Generates a complete pose without clips, GL, scene objects or worker access.
// actorModelMatrix has the same meaning as in EnduranceCharacter::Pose: the
// normalized shared mesh-to-world transform. Input/output matrices are global
// FBX source bone matrices. Physical capsule motion remains authoritative.
class LocomotionPose
{
public:
    bool bind(const Skeleton& skeleton);
    void reset();
    bool update(const std::vector<glm::mat4>& baseGlobalPose,
        const LocomotionState& state, const glm::mat4& actorModelMatrix,
        float deltaSeconds, bool forceReset = false);
    const std::vector<glm::mat4>& pose() const { return m_pose; }
    const LocomotionPoseDiagnostics& diagnostics() const { return m_diagnostics; }
    // Submit these to the next physics step as the per-foot surface probes.
    const std::array<glm::vec3, 2>& footProbePositions() const { return m_probePositions; }
    std::array<Ge::SurfaceAnchor, 2> footProbeAnchors() const;
    LocomotionPoseSettings settings;

private:
    struct Limb { int upper = -1, lower = -1, end = -1, tip = -1; };
    struct Foot
    {
        bool planted = false, valid = false;
        std::uint64_t surface = 0;
        glm::vec3 localPoint{}, localNormal{0, 1, 0};
        glm::vec3 point{}, normal{0, 1, 0};
        glm::vec3 lastTarget{}, settleFrom{};
        float settleAge = 1.0f;
        float impactAge = 100.0f;
    };
    void translate(int root, const glm::vec3& displacement);
    void rotate(int root, const glm::quat& rotation);
    void orient(int root, const glm::mat3& rotation);
    glm::vec3 solve(const Limb& limb, const glm::vec3& target, const glm::vec3& pole);
    std::vector<int> m_parents;
    std::vector<std::vector<std::size_t>> m_descendants;
    std::vector<glm::mat4> m_pose, m_world, m_baseWorld;
    std::array<Limb, 2> m_legs, m_arms;
    std::array<Foot, 2> m_feet;
    std::array<glm::vec3, 2> m_probePositions{};
    glm::mat4 m_inverseBind{1.0f};
    glm::vec3 m_previousPosition{}, m_previousForward{0, 0, 1}, m_lean{};
    LocomotionPoseDiagnostics m_diagnostics;
    int m_hips = -1, m_spine = -1, m_chest = -1, m_neck = -1, m_head = -1;
    double m_phase = 0.0, m_seconds = 0.0;
    float m_landingAge = 100.0f, m_landingStrength = 0.0f;
    float m_previousLandingImpact = 0.0f, m_yankAge = 100.0f;
    std::uint64_t m_previousBoost = 0, m_previousLandingSequence = 0;
    bool m_initialized = false, m_wasGrounded = false, m_wasMoving = false;
};
}
