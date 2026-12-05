#pragma once

#include "Physics/CharacterMotionQuery.hpp"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace EnduranceCharacter
{
struct LocomotionSettings
{
    float fixedSeconds = 1.0f / 120.0f;
    unsigned maxSubsteps = 12;
    float height = 1.70f, radius = .22f, skin = .006f;
    float maximumRunSpeed = 40.0f, accelerationSeconds = 15.0f;
    float brakeAcceleration = 26.0f, coastDeceleration = 6.0f;
    float turnAcceleration = 45.0f, turnResponse = 8.0f, facingResponse = 10.0f;
    float airAcceleration = 4.0f, airControlSpeed = 6.0f;
    // Turn existing flight momentum without adding lateral energy. Both the
    // angular rate and lateral acceleration bound steering authority.
    float airTurnAcceleration = 18.0f, airTurnRateDegrees = 45.0f, airTurnResponse = 4.0f;
    // Apex above takeoff on a stationary support; launch speed follows gravity.
    float gravity = 18.0f, jumpHeight = 20.0f;
    float hillTractionFullSpeed = 4.0f, hillTractionEndSpeed = 10.0f;
    float walkableDegrees = 58.0f, groundSnap = .28f, groundReacquire = .06f;
    // Extra footprint only when the normal capsule misses valid support.
    float groundSupportMargin = .08f, groundSeparationSpeed = 2.5f;
    float idleSpeed = .12f, spawnSearchAbove = 4096.0f, spawnSearchBelow = 4096.0f;
    float handReach = .44f, handSpacing = .34f, ledgeSearchDistance = .72f;
    float maximumGrabSpeed = 55.0f;
    float landingPredictionHorizon = 1.0f, landingPredictionInterval = 1.0f / 30.0f;
};

struct LocomotionInput
{
    // World-space desired movement, horizontal; magnitude is analog input.
    glm::vec3 wishMove{0.0f};
    glm::vec3 aimDirection{0.0f, 0.0f, 1.0f};
    std::array<glm::vec3, 2> poseFootProbePositions{{glm::vec3(0), glm::vec3(0)}};
    std::array<bool, 2> poseFootProbeLocked{{false, false}};
    std::array<Ge::SurfaceAnchor, 2> poseFootProbeAnchors;
    glm::vec3 poseProbeReferencePosition{0.0f};
    bool usePoseFootProbes = false;
    // A new directional press near idle turns and starts ordinary locomotion.
    // Holding a braking input stays stopped until a fresh directional press.
    bool aiming = false, movePressed = false, jumpPressed = false;
    bool grabHeld = false, releasePressed = false;
    // Terrain streaming owns this gate. False preserves momentum while waiting,
    // and never advances or charges the character through missing geometry.
    bool collisionReady = true;
};

struct FootProbe
{
    bool valid = false;
    Ge::SurfaceHit surface;
};

struct HandContact
{
    bool valid = false;
    Ge::SurfaceAnchor anchor;
    glm::vec3 point{0.0f}, normal{0.0f, 0.0f, 1.0f}, velocity{0.0f};
};

enum class LocomotionMode { WaitingForCollision, Grounded, Airborne, Hanging };

struct LocomotionState
{
    glm::vec3 position{0.0f}; // Upright capsule feet, world metres.
    glm::vec3 velocity{0.0f}, acceleration{0.0f}, relativeVelocity{0.0f};
    glm::vec3 forward{0.0f, 0.0f, 1.0f}, groundNormal{0.0f, 1.0f, 0.0f};
    glm::vec3 wallNormal{0.0f}, aimDirection{0.0f, 0.0f, 1.0f};
    bool grounded = false, waitingForCollision = true, spawnPending = true, aiming = false;
    bool braking = false;
    // Hazard impulses use ordinary swept flight, while the presentation may
    // temporarily replace the authored pose with a ragdoll.
    bool externallyLaunched = false;
    float inputAmount = 0.0f;
    float landingImpact = 0.0f, wallImpact = 0.0f;
    float lastLandingImpact = 0.0f;
    float airborneSeconds = 0.0f, fallDistance = 0.0f, takeoffSpeed = 0.0f;
    // Negative distance/time means no usable upcoming landing. Prediction is
    // advisory animation data; the swept capsule remains the physical authority.
    float groundDistance = -1.0f, predictedLandingSeconds = -1.0f;
    bool landingPredicted = false;
    Ge::SurfaceHit support;
    std::array<HandContact, 2> hands;
    std::array<FootProbe, 2> footProbes;
    LocomotionMode mode = LocomotionMode::WaitingForCollision;
    std::uint64_t sequence = 0, landingSequence = 0, jumpSequence = 0;
    std::uint64_t externalLaunchSequence = 0;
    double seconds = 0.0;
};

// Pure CPU gameplay controller. Call only from the physics task, with a query
// valid for that task. Publish a copy of state() to the render/animation thread.
class Locomotion
{
public:
    using Settings = LocomotionSettings;
    using Input = LocomotionInput;
    using State = LocomotionState;
    LocomotionSettings settings;
    void reset(const glm::vec3& feet, const glm::vec3& velocity = glm::vec3(0.0f), bool findGround = true,
        const glm::vec3& forward = glm::vec3(0.0f, 0.0f, 1.0f));
    // Physics-task only, once per accepted impact. Adds world-space momentum
    // without resetting the simulation clock or inventing a voluntary jump.
    // A streaming pause retains the impulse until collision geometry is ready.
    bool launch(const glm::vec3& addedVelocity);
    void step(float deltaSeconds, const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    const LocomotionState& state() const { return m_state; }

private:
    void tick(float dt, const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    bool spawn(Ge::CharacterSurfaceQuery& query);
    bool ground(Ge::CharacterSurfaceQuery& query, float distance, bool snap, bool continuousSupport);
    void move(const glm::vec3& displacement, Ge::CharacterSurfaceQuery& query, float dt);
    void acquireHands(Ge::CharacterSurfaceQuery& query);
    void updateHands(float dt, Ge::CharacterSurfaceQuery& query);
    void probes(const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    void updateAirborne(float dt, bool previouslyGrounded, Ge::CharacterSurfaceQuery& query);
    void clearLandingPrediction();
    bool hanging() const { return m_state.hands[0].valid || m_state.hands[1].valid; }
    LocomotionState m_state;
    float m_accumulator = 0.0f, m_groundGrace = 0.0f, m_grabCooldown = 0.0f;
    float m_airPeak = 0.0f, m_predictionAge = 0.0f;
    glm::vec3 m_predictionPoint{0.0f}, m_predictionVelocity{0.0f};
    bool m_spawnPending = true;
    bool m_pendingJump = false, m_pendingRelease = false, m_pendingMovePress = false;
    bool m_inputWasActive = false, m_brakeNeedsPress = false;
};
}
