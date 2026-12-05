#pragma once

#include "Behaviour.hpp"
#include "EnduranceLocomotion.hpp"
#include "EnduranceLocomotionPose.hpp"
#include "EnduranceCharacterAnimation.hpp"
#include "EnduranceFootstepParticles.hpp"
#include "EnduranceCharacterAudio.hpp"
#include "EnduranceSpeedTrail.hpp"
#include "CameraRelativeModelFrame.hpp"
#include <array>
#include <memory>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#ifndef JS_STL_ARRAY
#define JS_STL_ARRAY
#endif
#include "json_struct.h"

// Game policy over the engine's shared skeleton, physics tasks and worker pool.
class EnduranceCharacterComponent final : public Behaviour
{
public:
    EnduranceCharacterComponent();
    ~EnduranceCharacterComponent() override;
    void start() override;
    void stop() override;
    void update() override;
    void fixedUpdate() override {}
    void onGUI() override;
    std::string serialize() override;
    void load(std::string data) override;

    // Render-thread entry points for tools and IK. A true teleport
    // explicitly resets secondary motion; ordinary rapid movement does not.
    void setRootPosition(const glm::vec3& position, bool teleport = false);
    // Precise render anchor; physics and terrain retain their existing float API.
    void setRootPositionD(const glm::dvec3& position, bool teleport = false);
    bool setBasePose(const std::vector<glm::mat4>& sourceGlobalPose);
    void clearBasePoseOverride();
    void resetSecondaryMotion();
    // Render-thread input injection for replays, automated fixtures and future
    // input remapping. Button edges are consumed once by the physics task.
    void setMovementInputOverride(const EnduranceCharacter::LocomotionInput& input);
    void clearMovementInputOverride();
    EnduranceCharacter::LocomotionState locomotionState() const;
    EnduranceCharacter::LocomotionPoseDiagnostics locomotionPoseDiagnostics() const;
    EnduranceCharacter::CharacterAnimationDiagnostics animationDiagnostics() const;
    EnduranceCharacter::FootstepParticleDiagnostics footstepDiagnostics() const;
    EnduranceCharacterAudio::Diagnostics audioDiagnostics() const;
    EnduranceSpeedTrail::Stats speedTrailDiagnostics() const;
    Ge::CameraRelativeModelFrame::Stats precisionDiagnostics() const;
    bool ready() const;
    const std::string& error() const;
    std::size_t meshCount() const;
    std::size_t clothParticleCount() const;
    std::size_t hairBoneCount() const;
    std::size_t readyClothCount() const;
    float importedBodyHeight() const;

    bool enabled = true, hairPhysics = true, clothPhysics = true;
    bool preciseRendering = true; // Selected at start; false restores legacy shaders.
    bool movementEnabled = false;
    bool failureEnabled = true;
    float checkpointDelay = .75f, failureFadeOut = .35f, failureFadeIn = .50f;
    float ragdollRecoveryLead = .65f;
    bool footstepParticles = true;
    float footstepDensity = 1.0f;
    int footstepBiomeOverride = -1; // -1 samples the terrain; other values preview a biome recipe.
    bool characterAudio = true;
    std::string soundEffectRoot = "../ENDURANCE/Ressources/Sound/Effect";
    float characterVolume = .70f, footstepVolume = .45f, characterVoiceVolume = .35f;
    bool speedTrail = true;
    float speedTrailLifetime = .60f, speedTrailLength = 8.0f;
    float speedTrailWidth = .014f, speedTrailIntensity = .5f;
    float maximumRunSpeed = 40.0f, accelerationSeconds = 15.0f;
    float jumpHeight = 20.0f;
    float airTurnRateDegrees = 45.0f, airTurnAcceleration = 18.0f;
    float groundSupportMargin = .08f, groundSnap = .28f;
    float speedFovIncrease = 8.0f;
    float cameraOrbitResponse = 10.0f, facingResponse = 12.0f;
    // The right contact crosses the loop boundary: [33, 35) then [0, 5].
    std::array<float, 4> sprintContactFrames{{13.0f, 24.0f, 33.0f, 5.0f}};
    float sprintReferenceFps = 0.0f, sprintReferenceFirstFrame = 0.0f;
    float sprintContactMultiplier = 2.8f, sprintContactStartSpeed = 25.0f;
    float sprintForwardLeanDegrees = 8.0f, idleBlendMultiplier = 2.5f;
    float offGroundBlendSeconds = .5f;
    float aerialReferenceFps = 60.0f, aerialReferenceFirstFrame = 0.0f;
    float landingLeadSeconds = .65f, landingRecoverySeconds = .32f;
    float landingMoveBlendSeconds = .06f;
    // Legacy serialized name retained; this positive magnitude now tilts backward.
    float landingForwardLeanDegrees = 8.0f;
    bool measuredSprintContacts = true;
    bool useEnvironmentWind = true;
    std::string modelFile = "../ENDURANCE/Ressources/Model/Character/Endurance.fbx";
    float height = 1.70f;
    std::array<float, 3> spawnPosition{{0.0f, 0.0f, 0.0f}};
    float cameraDistance = 3.0f, cameraYaw = 180.0f, cameraPitch = -8.0f;
    float cameraTargetHeight = 1.30f, cameraFov = 55.0f;
    std::array<float, 3> wind{{3.0f, 0.0f, 1.0f}};
    float windStrength = 1.0f;
    float hairMovementWindInfluence = .25f;
    float waistHeight = -1.0f;
    unsigned beltParticles = 240;
private:
    void updateRecovery(float dt, EnduranceCharacter::LocomotionState& state);
    void afterPose(float deltaSeconds);
    struct Impl;
    std::unique_ptr<Impl> m;
};
