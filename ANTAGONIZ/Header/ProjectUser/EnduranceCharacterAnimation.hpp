#pragma once

#include "EnduranceLocomotion.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

struct Skeleton;
struct Animation;

namespace EnduranceCharacter
{
enum class CharacterAnimationMode
{
    Idle, LookAround, Walk, Run, Sprint, RunToWalk,
    SlideEntry, SlideHold, SlideRecovery, Hanging, Airborne,
    Takeoff, Flip, Fall, FallTuck, DiveTransition, Dive, LandingPrepare, Landing
};

struct CharacterAnimationSettings
{
    float maximumRunSpeed = 40.0f;
    float walkToRunSpeed = 4.5f, runToSprintSpeed = 13.0f;
    float gaitBlendWidth = 1.5f, blendSeconds = .22f;
    float idleBlendMultiplier = 2.5f;
    float idleSpeed = .16f, idleLookDelay = 14.0f;
    float slideMinimumSpeed = 14.0f, slideRecoverySpeed = 1.2f;
    float slideHoldFrame = 45.0f, slideRecoveryEndFrame = 91.0f;
    float fastContactStartSpeed = 25.0f, fastContactMultiplier = 2.8f;
    // Authoring frames; an interval whose end precedes its start crosses the
    // loop seam. The current export is a 35-frame cycle, with frame 35 = 0.
    std::array<glm::vec2, 2> sprintContactFrames{{{13.0f, 24.0f}, {33.0f, 5.0f}}};
    float sprintReferenceFps = 0.0f; // Zero uses the imported FBX frame rate.
    float sprintReferenceFirstFrame = 0.0f;
    bool allowMeasuredSprintContacts = true;
    // These are authoring frames, independent of FBX resampling frequency.
    float aerialReferenceFps = 60.0f, aerialReferenceFirstFrame = 0.0f;
    float aerialBlendSeconds = .18f, landingLeadSeconds = .65f;
    float offGroundBlendSeconds = .5f;
    float landingMoveBlendSeconds = .06f;
    float landingRecoverySeconds = .32f, diveLoopBlendSeconds = .10f;
    float leapTakeoffStart = 3, leapTakeoffEnd = 25, leapFlipEnd = 79;
    float leapFlatEnd = 128, leapTuckEnd = 160, leapEnd = 187;
    float diveCrouchEnd = 32, diveTransitionEnd = 97;
};

struct FootstepEvent
{
    // Shared monotonically increasing identity for both feet; restarts on reset().
    std::uint64_t sequence = 0;
    unsigned foot = 0; // Anatomical left = 0, right = 1.
    float ageSeconds = 0.0f; // Time from the crossing to the end of this update.
};

struct CharacterAnimationDiagnostics
{
    CharacterAnimationMode mode = CharacterAnimationMode::Idle;
    std::string activeClip;
    float frame = 1.0f, normalizedPhase = 0.0f, playbackRate = 1.0f;
    float sprintReferenceFrame = 0.0f;
    float authoringFrame = 0.0f;
    float blendWeight = 1.0f, speed = 0.0f;
    float locomotionPhase = 0.0f, offGroundBlendWeight = 0.0f;
    std::array<float, 2> contactWeights{{0.0f, 0.0f}};
    std::array<glm::vec2, 2> sprintContactFrames{};
    bool hasContactWeights = false, measuredSprintContacts = false;
    bool sprintContactRangeMismatch = false, missingClip = false;
    bool offGroundTransition = false;
    std::uint64_t footfallSequence = 0;
    // Authored contact crossings, not IK locks. Valid only for this update;
    // the caller must still validate a physical surface before emitting effects.
    std::array<FootstepEvent, 8> footsteps{};
    unsigned footstepCount = 0;
};

// CPU-only authored pose player. Call after movement and before additive IK
// and secondary motion. Skeleton/animation storage must outlive this player
// and remain unchanged after bind(). Physics selects authored aerial segments;
// unsupported states retain the last authored pose.
class CharacterAnimation
{
public:
    bool bind(const Skeleton& skeleton, const std::vector<Animation>& animations);
    bool update(const LocomotionState& state, float deltaSeconds, bool forceReset = false);
    void reset();
    const std::vector<glm::mat4>& pose() const { return m_global; }
    const CharacterAnimationDiagnostics& diagnostics() const { return m_diagnostics; }
    const std::vector<std::string>& missingClips() const { return m_missing; }
    CharacterAnimationSettings settings;

private:
    enum class ClipId : unsigned { IdleA, IdleB, Look, Walk, Run, Sprint, Slow, Slide, Hang, Rope,
        Leap, DiveStart, DiveLoop, Count };
    struct LocalPose
    {
        glm::vec3 position{0.0f};
        glm::quat rotation{1, 0, 0, 0};
        glm::vec3 scale{1.0f};
    };
    struct Clip
    {
        int index = -1;
        double duration = 0.0, cycleStart = 0.0, cycleDuration = 0.0;
        float fps = 60.0f, phaseOffset = 0.0f;
        glm::vec3 hipStart{}, hipTravel{};
        bool loopSeam = false;
        std::vector<glm::vec3> rootStart;
        std::array<glm::vec2, 2> measuredContactFrames{};
        std::array<float, 2> footstepFrames{{0.0f, 0.0f}};
    };
    static constexpr std::size_t ClipCount = static_cast<std::size_t>(ClipId::Count);
    const Clip& clip(ClipId id) const { return m_clips[static_cast<unsigned>(id)]; }
    bool available(ClipId id) const { return clip(id).index >= 0; }
    ClipId fallbackIdle() const;
    ClipId chooseIdle();
    void switchTo(CharacterAnimationMode mode, ClipId id, bool resetTime = true);
    void sample(ClipId id, double time, std::vector<LocalPose>& output, CharacterAnimationMode poseMode) const;
    // Optional selections keep bind-time contact analysis restricted to the
    // feet and their ancestors. Other output entries are intentionally unused.
    void sampleRaw(const Clip& entry, double time, std::vector<LocalPose>& output,
        const std::vector<std::size_t>* selectedBones = nullptr) const;
    void globals(const std::vector<LocalPose>& input, std::vector<glm::mat4>& output,
        const std::vector<std::size_t>* selectedOrder = nullptr) const;
    void mixPoses(const std::vector<LocalPose>& first, const std::vector<LocalPose>& second,
        float amount, std::vector<LocalPose>& output) const;
    double cycleTime(ClipId id, double phase) const;
    float contactWeight(float frame, const glm::vec2& interval, float lastFrame) const;
    std::array<glm::vec2, 2> sprintContacts(bool& measured, bool& mismatch) const;
    void evaluateGait(float speed, float dt, ClipId& dominant, double& dominantTime,
        CharacterAnimationMode mode, bool publishDiagnostics = true);
    void evaluateOffGroundSource(float speed, float dt);
    bool evaluateAirborne(const LocomotionState& state, float dt, bool jumpEdge, bool launchEdge);
    void beginAerial(CharacterAnimationMode mode, ClipId id, float frame);
    double authorTime(ClipId id, float frame) const;
    glm::mat4 boneGlobal(const std::vector<LocalPose>& pose, int bone) const;
    void describe(ClipId active, double time, float speed);
    float randomUnit();
    const Skeleton* m_skeleton = nullptr;
    const std::vector<Animation>* m_animations = nullptr;
    std::array<Clip, ClipCount> m_clips;
    std::vector<int> m_parents;
    std::vector<std::size_t> m_order, m_roots;
    std::vector<LocalPose> m_bind, m_local, m_from, m_target, m_transitionPose, m_a, m_b, m_offGroundPose, m_offGroundFrom;
    std::vector<glm::mat4> m_global;
    std::vector<std::string> m_missing;
    CharacterAnimationDiagnostics m_diagnostics;
    ClipId m_active = ClipId::IdleA;
    CharacterAnimationMode m_mode = CharacterAnimationMode::Idle;
    ClipId m_offGroundClip = ClipId::IdleA;
    CharacterAnimationMode m_offGroundMode = CharacterAnimationMode::Idle;
    int m_hips = -1;
    glm::vec3 m_bindHip{};
    std::array<int, 2> m_feet{{-1, -1}};
    double m_time = 0.0, m_phase = 0.0, m_idleSeconds = 0.0, m_nextLook = 14.0;
    float m_blendAge = 0.0f, m_previousSpeed = 0.0f, m_slowAge = 0.0f;
    float m_blendDuration = .22f, m_landingAge = 0, m_predictionLostAge = 0;
    float m_bindFootHeight = 0;
    float m_offGroundAge = 0;
    float m_offGroundSourceBlendAge = 0, m_offGroundSourceBlendDuration = .22f;
    double m_offGroundTime = 0;
    std::uint64_t m_lastJumpSequence = 0, m_lastLandingSequence = 0, m_lastExternalLaunchSequence = 0;
    std::array<bool, 2> m_contactDown{{false, false}};
    std::uint64_t m_gaitCycle = 0, m_footstepSequence = 0;
    std::array<std::uint64_t, 2> m_lastFootstepCycle{{UINT64_MAX, UINT64_MAX}};
    std::array<double, 2> m_lastFootstepPhase{{-1.0, -1.0}};
    bool m_publishFootsteps = false;
    std::uint32_t m_random = 0x7d48a9b3u;
    bool m_initialized = false, m_wasBraking = false, m_slideRecoverRequested = false;
    bool m_wasAirborne = false, m_wasGrounded = false, m_offGroundActive = false;
};
}
