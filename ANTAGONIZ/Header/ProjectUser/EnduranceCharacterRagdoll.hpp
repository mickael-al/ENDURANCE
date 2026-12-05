#pragma once

#include <cstddef>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

struct Skeleton;

namespace EnduranceCharacter
{
struct RagdollDiagnostics
{
    unsigned joints = 0, substeps = 0;
    float recoveryBlend = 0, maximumJointAngle = 0;
};

// Airborne articulated pose. The swept gameplay capsule remains responsible
// for world motion/collision; this solver gives the torso and limbs rotational
// inertia while projected. It is not a persistent ground-body simulation.
// Input/output are global FBX matrices, as for LocomotionPose and hair Pose.
// No GL/Bullet world, terrain query, task dispatch or work while inactive.
class RagdollPose
{
public:
    bool bind(const Skeleton& skeleton);
    bool launch(const std::vector<glm::mat4>& currentGlobalPose,
        const glm::mat4& actorModelMatrix, const glm::vec3& deltaVelocityWorld);
    // Caller requests recovery before contact using its existing ground
    // prediction. At blend=1 the authored pose is returned exactly and the
    // solver deactivates. A later impact may launch again from any current pose.
    bool update(const std::vector<glm::mat4>& authoredGlobalPose,
        const glm::mat4& actorModelMatrix, const glm::vec3& velocityWorld,
        float deltaSeconds, float recoveryBlend);
    void reset();
    bool active() const { return m_active; }
    const std::vector<glm::mat4>& pose() const { return m_pose; }
    const RagdollDiagnostics& diagnostics() const { return m_diagnostics; }

private:
    struct Transform
    {
        glm::vec3 translation{}, scale{1};
        glm::quat rotation{1, 0, 0, 0};
    };
    struct Joint
    {
        int bone = -1, child = -1;
        float mass = 1, angleLimit = 1, inverseInertia = 1;
        float hingeMinimum = 0, hingeMaximum = 0;
        bool hinge = false, knee = false;
        glm::vec3 lever{}, hingeAxis{1, 0, 0}, angularVelocity{};
        glm::quat offset{1, 0, 0, 0};
    };
    bool capture(const std::vector<glm::mat4>& global, std::vector<Transform>& local) const;
    void build(float blend, const glm::quat& frameRotation);
    void integrate(float dt, const glm::vec3& velocityWorld, const glm::quat& frameRotation);
    std::vector<int> m_parents, m_jointByBone;
    std::vector<std::size_t> m_order, m_body;
    std::vector<Joint> m_joints;
    std::vector<Transform> m_launchLocal, m_targetLocal;
    std::vector<glm::mat4> m_pose;
    glm::mat4 m_inverseBind{1}, m_frame{1}, m_inverseFrame{1};
    glm::quat m_bodyRotation{1, 0, 0, 0};
    glm::vec3 m_bodyVelocity{};
    float m_accumulator = 0;
    int m_hips = -1;
    bool m_active = false;
    RagdollDiagnostics m_diagnostics;
};
}
