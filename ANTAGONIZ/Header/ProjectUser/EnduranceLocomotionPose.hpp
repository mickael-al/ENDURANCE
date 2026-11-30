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
    float idleSpeed = .18f;
    float maximumFootCorrection = .10f; // Metres, never replaces an authored stride.
    float maximumPelvisCorrection = .04f;
    float footResponse = 18.0f;
    float maximumFootTiltDegrees = 22.0f;
    float maximumRunSpeed = 40.0f, sprintLeanStartSpeed = 25.0f;
    float sprintLeanDegrees = 8.0f; // Total extra torso angle, shared by the spine chain.
    float landingLeanDegrees = 8.0f; // Backward pre-landing angle at maximum horizontal run speed.
    float sprintLeanResponse = 10.0f;
    float headResponse = 7.0f;
    float maximumHeadYawDegrees = 40.0f, maximumHeadPitchDegrees = 20.0f;
};

struct LocomotionPoseDiagnostics
{
    std::array<bool, 2> planted{{false, false}};
    std::array<glm::vec3, 2> feetWorld{}, handsWorld{};
    // Rig-derived vertical distance from the ankle bone to its sole, in metres.
    std::array<float, 2> footClearance{{0.0f, 0.0f}};
    std::array<float, 2> footImpact{{0.0f, 0.0f}};
    std::array<float, 2> footTargetError{{0.0f, 0.0f}};
    std::uint64_t footfallSequence = 0;
    float maximumLimbLengthError = 0.0f;
    float sprintLeanDegrees = 0.0f;
    float landingLeanDegrees = 0.0f; // Positive magnitude, applied backward relative to facing.
};

// Adds small ground corrections, optional torso lean and smoothed head look to an authored pose.
// No gait, idle, landing, arm swing or airborne animation is synthesized.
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
    // Optional authored contact metadata (left, right). Without it, proximity
    // to the actual sampled ground gates corrections; swing feet stay authored.
    void setFootContactWeights(const std::array<float, 2>& weights, bool enabled = true);
    // The animation controller enables this only for its authored sprint state.
    // Disabling eases the previous angle out; reset clears it immediately.
    void setSprintLeanEnabled(bool enabled) { m_sprintLeanEnabled = enabled; }
    // Only the authored LandingPrepare state enables this; horizontal speed
    // scales the angle. Both lean contributions share one transition response.
    void setLandingLeanEnabled(bool enabled) { m_landingLeanEnabled = enabled; }
    LocomotionPoseSettings settings;

private:
    struct Limb { int upper = -1, lower = -1, end = -1, tip = -1; };
    struct Foot
    {
        bool planted = false, valid = false, wasContact = false;
        std::uint64_t surface = 0;
        glm::vec3 localPoint{}, localNormal{0, 1, 0};
        glm::vec3 point{}, normal{0, 1, 0}, correction{};
        glm::quat slope{1, 0, 0, 0};
        float impactAge = 100.0f, replantDelay = 0.0f;
    };
    void translate(int root, const glm::vec3& displacement);
    void rotate(int root, const glm::quat& rotation);
    void rotateSpine(const glm::quat& rotation);
    glm::vec3 solve(const Limb& limb, const glm::vec3& target, const glm::vec3& pole);
    std::vector<int> m_parents;
    std::vector<int> m_spine;
    std::vector<std::vector<std::size_t>> m_descendants;
    // Disjoint torso branches: each bone receives its cumulative spine rotation once.
    std::vector<std::vector<std::size_t>> m_spineBranches;
    std::vector<glm::mat4> m_pose, m_world, m_baseWorld, m_bindPose;
    std::array<Limb, 2> m_legs, m_arms;
    std::array<Foot, 2> m_feet;
    std::array<glm::vec3, 2> m_probePositions{};
    std::array<float, 2> m_contactWeights{{1, 1}};
    glm::mat4 m_inverseBind{1.0f};
    glm::vec2 m_headAngles{0};
    float m_pelvisCorrection = 0.0f;
    float m_sprintLeanDegrees = 0.0f;
    float m_landingLeanDegrees = 0.0f;
    LocomotionPoseDiagnostics m_diagnostics;
    int m_hips = -1, m_neck = -1, m_head = -1;
    bool m_hasContactWeights = false;
    bool m_sprintLeanEnabled = false;
    bool m_landingLeanEnabled = false;
};
}
