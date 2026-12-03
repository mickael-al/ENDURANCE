#pragma once

#include "ProceduralColossusRig.hpp"
#include <array>
#include <cstdint>
#include <glm/gtc/quaternion.hpp>

namespace EnduranceColossus
{
// Pure CPU controller. World distances are metres regardless of authoring scale.
struct MotionSettings
{
    float speed = 4.0f;
    float stride = 60.0f;
    float stepSeconds = 6.0f;
    float lift = 35.0f;
    float footEmbed = 20.0f;
    float bodyResponse = 0.35f;
    float bodyCrouch = 20.0f; // A small bend reserve without a wide, crouched stance.
    float footSpread = 0.90f; // Horizontal sole radius relative to the authored rig.
    float maximumTiltDegrees = 12.0f;
    float minimumGroundNormalY = 0.35f;
};
struct GroundContact
{
    glm::dvec3 position{0.0}; // Unembedded surface; not a height-zero fallback.
    glm::vec3 normal{0,1,0};
    bool available = false;
};
struct StepPlan
{
    std::uint64_t id = 0;
    std::size_t leg = 0;
    glm::dvec3 probe{0.0}; // XZ sample position, Y is the previous surface height.
};
struct FootImpact
{
    std::size_t leg = 0;
    glm::dvec3 position{0.0}; // Original surface before the 20 m embedding.
    glm::vec3 normal{0,1,0};
};
struct MotionFoot
{
    glm::dvec3 sole{0.0}; // Animated sole, embedded in world metres when planted.
    glm::dvec3 anchor{0.0};
    GroundContact surface;
    bool swinging = false;
};

// Probe centres for the six feet in the same angular order as asset.legs.
// Uses the same radial stance as Motion; meshes are never read.
bool bindFootLocations(const Colossus& asset,const glm::dvec3& centre,
    float yawRadians,float scale,std::array<glm::dvec3,LegCount>& feet,
    float footSpread=MotionSettings{}.footSpread);

class Motion
{
public:
    // Copies the small rig, not the multi-million-triangle meshes. Failure leaves
    // this controller uninitialized. Height and initial tilt fit the six supports.
    bool initialize(const Colossus& asset,const glm::dvec3& centre,float yawRadians,
        float scale,const std::array<GroundContact,LegCount>& contacts,
        const MotionSettings& settings,std::string& error);
    // Called at the caller's bounded planning cadence. A failed/missing contact
    // can be retried through this function; no work is submitted by update().
    bool makeStepPlan(StepPlan& plan);
    bool acceptStepPlan(std::uint64_t id,const GroundContact& contact);
    // Missing resident support freezes body AND the in-flight step without
    // teleportation or re-planting. The caller checks residency at low frequency.
    void update(float seconds,bool residentSupports);
    bool takeImpact(FootImpact& impact);

    bool ready() const { return m_ready; }
    bool waitingForGround() const { return m_waiting; }
    bool blocked() const { return m_blocked || !m_resident; }
    bool movingFoot() const { return m_activeLeg<LegCount; }
    const StepPlan& pendingPlan() const { return m_plan; }
    const std::array<MotionFoot,LegCount>& feet() const { return m_feet; }
    const Pose& pose() const { return m_pose; }
    const glm::dvec3& position() const { return m_position; }
    const glm::quat& rotation() const { return m_rotation; }
    float scale() const { return m_scale; }
    const MotionSettings& settings() const { return m_settings; }
    // Active landing point (unembedded), or pending probe, for residency checks.
    bool nextSupport(glm::dvec3& point) const;

private:
    bool solvePose(const glm::dvec3& position,const glm::quat& rotation,
        const std::array<MotionFoot,LegCount>& feet,Pose& output) const;
    void supportTransform(const glm::dvec3& position,
        glm::quat& rotation,double& height) const;
    bool validContact(const GroundContact& contact) const;
    bool remainingArcReachable(const glm::dvec3& position,const glm::quat& rotation) const;

    Colossus m_rig; // LOD arrays intentionally empty.
    Pose m_rest,m_pose,m_scratch;
    std::array<glm::vec3,LegCount> m_bindSoles{};
    std::array<float,LegCount> m_reach{},m_minimumReach{};
    std::array<MotionFoot,LegCount> m_feet{};
    glm::dvec3 m_position{0.0},m_stepFrom{0.0},m_stepTo{0.0};
    glm::quat m_yaw{1,0,0,0},m_rotation{1,0,0,0};
    glm::dvec3 m_direction{0,0,1};
    float m_scale=1.0f,m_stepTime=0.0f,m_stepLift=0.0f;
    MotionSettings m_settings;
    StepPlan m_plan;
    GroundContact m_landing;
    std::size_t m_activeLeg=LegCount,m_retryLeg=LegCount;
    std::uint64_t m_sequence=0;
    bool m_ready=false,m_waiting=false,m_blocked=false,m_resident=true;
    std::array<FootImpact,LegCount> m_impacts{};
    unsigned m_impactCount=0,m_impactRead=0;
};
}
