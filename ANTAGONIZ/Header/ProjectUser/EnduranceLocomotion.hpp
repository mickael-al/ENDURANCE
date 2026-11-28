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
    float brakeAcceleration = 12.0f, coastDeceleration = 1.8f;
    float turnAcceleration = 18.0f, airAcceleration = 4.0f;
    float gravity = 18.0f, jumpSpeed = 7.5f;
    float hillTractionFullSpeed = 4.0f, hillTractionEndSpeed = 10.0f;
    float walkableDegrees = 58.0f, groundSnap = .18f;
    float idleSpeed = .12f, spawnSearchAbove = 4096.0f, spawnSearchBelow = 4096.0f;
    float grappleRange = 120.0f, grappleBoost = 25.0f;
    float maximumBoostSpeed = 110.0f, grappleMinimumLength = 1.8f;
    float handReach = .44f, handSpacing = .34f, ledgeSearchDistance = .72f;
    float maximumGrabSpeed = 55.0f;
};

struct LocomotionInput
{
    // World-space desired movement, horizontal; magnitude is analog input.
    glm::vec3 wishMove{0.0f};
    glm::vec3 aimOrigin{0.0f}, aimDirection{0.0f, 0.0f, 1.0f};
    std::array<glm::vec3, 2> poseFootProbePositions{{glm::vec3(0), glm::vec3(0)}};
    std::array<bool, 2> poseFootProbeLocked{{false, false}};
    std::array<Ge::SurfaceAnchor, 2> poseFootProbeAnchors;
    glm::vec3 poseProbeReferencePosition{0.0f};
    bool usePoseFootProbes = false;
    bool aiming = false, jumpPressed = false, grappleHeld = false;
    bool boostPressed = false, grabHeld = false, releasePressed = false;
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

struct GrappleContact
{
    bool attached = false, taut = false;
    Ge::SurfaceAnchor anchor;
    glm::vec3 point{0.0f}, velocity{0.0f};
    float length = 0.0f, tension = 0.0f;
    std::uint64_t attachmentSequence = 0, boostSequence = 0;
};

enum class LocomotionMode { WaitingForCollision, Grounded, Airborne, Grappling, Hanging };

struct LocomotionState
{
    glm::vec3 position{0.0f}; // Upright capsule feet, world metres.
    glm::vec3 velocity{0.0f}, acceleration{0.0f}, relativeVelocity{0.0f};
    glm::vec3 forward{0.0f, 0.0f, 1.0f}, groundNormal{0.0f, 1.0f, 0.0f};
    glm::vec3 wallNormal{0.0f}, aimDirection{0.0f, 0.0f, 1.0f};
    bool grounded = false, waitingForCollision = true, spawnPending = true, aiming = false;
    float landingImpact = 0.0f, wallImpact = 0.0f;
    float lastLandingImpact = 0.0f;
    Ge::SurfaceHit support;
    GrappleContact grapple;
    std::array<HandContact, 2> hands;
    std::array<FootProbe, 2> footProbes;
    LocomotionMode mode = LocomotionMode::WaitingForCollision;
    std::uint64_t sequence = 0, landingSequence = 0;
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
    void reset(const glm::vec3& feet, const glm::vec3& velocity = glm::vec3(0.0f), bool findGround = true);
    void step(float deltaSeconds, const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    const LocomotionState& state() const { return m_state; }

private:
    void tick(float dt, const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    bool spawn(Ge::CharacterSurfaceQuery& query);
    bool ground(Ge::CharacterSurfaceQuery& query, float distance, bool snap);
    void move(const glm::vec3& displacement, Ge::CharacterSurfaceQuery& query, float dt);
    void attachGrapple(const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    void updateGrapple(float dt, bool boost, Ge::CharacterSurfaceQuery& query);
    void acquireHands(Ge::CharacterSurfaceQuery& query);
    void updateHands(float dt, Ge::CharacterSurfaceQuery& query);
    void probes(const LocomotionInput& input, Ge::CharacterSurfaceQuery& query);
    glm::vec3 beltPoint() const;
    bool hanging() const { return m_state.hands[0].valid || m_state.hands[1].valid; }
    LocomotionState m_state;
    float m_accumulator = 0.0f, m_groundGrace = 0.0f, m_grabCooldown = 0.0f;
    bool m_spawnPending = true, m_previousGrappleHeld = false;
    bool m_pendingJump = false, m_pendingBoost = false, m_pendingRelease = false;
    bool m_pendingGrapple = false;
};
}
