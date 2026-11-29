#include "EnduranceCharacterAnimation.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "ShapeBufferBase.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <set>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

namespace Ge
{
void Debug::Warn(const char* format, ...)
{
    va_list arguments; va_start(arguments, format);
    std::vfprintf(stderr, format, arguments); va_end(arguments); std::fputc('\n', stderr);
}
void Debug::Info(const char*, ...) {}
ShapeBufferBase::ShapeBufferBase(std::vector<Vertex>&, std::vector<std::uint32_t>&, GraphicsDataMisc*)
{ throw std::runtime_error("Animation fixture must not allocate GPU meshes"); }
ShapeBufferBase::~ShapeBufferBase() = default;
void ShapeBufferBase::SetupVAO(unsigned int) {}
unsigned int ShapeBufferBase::getIndiceSize() const { return 0; }
}

using namespace EnduranceCharacter;
namespace
{
void require(bool success, const char* message)
{ if (!success) throw std::runtime_error(message); }
LocomotionState ground(float speed = 0)
{
    LocomotionState state;
    state.grounded = true; state.waitingForCollision = state.spawnPending = false;
    state.mode = LocomotionMode::Grounded;
    state.velocity = state.relativeVelocity = {0, 0, speed};
    state.inputAmount = speed > 0 ? 1 : 0;
    return state;
}
void step(CharacterAnimation& player, LocomotionState state, float duration, float fps = 120)
{
    const int frames = static_cast<int>(std::lround(duration * fps));
    for (int i = 0; i < frames; ++i) require(player.update(state, 1 / fps), "Animation update failed");
}
float difference(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b)
{
    float maximum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (unsigned col = 0; col < 4; ++col)
            for (unsigned row = 0; row < 4; ++row)
                maximum = std::max(maximum, std::abs(a[i][col][row] - b[i][col][row]));
    return maximum;
}
void validate(const CharacterAnimation& player, const Skeleton& skeleton)
{
    require(player.pose().size() == skeleton.bones.size(), "Pose lost skeleton bones");
    for (const auto& matrix : player.pose())
        for (unsigned col = 0; col < 4; ++col)
            for (unsigned row = 0; row < 4; ++row)
                require(std::isfinite(matrix[col][row]), "Non-finite authored pose");
}
}

int main()
{
    try
    {
        const char* path = "ENDURANCE/Ressources/Model/Character/Endurance.fbx";
        Skeleton skeleton;
        const auto asset = Ge::ModelManager::loadFBXSkinnedData(skeleton, path, false);
        require(!asset.meshVertexList.empty(), "Character FBX missing");
        std::vector<std::vector<Vertex>> vertices;
        std::vector<std::vector<std::uint32_t>> indices;
        Ge::ShapeBufferSkeleton buffer(vertices, indices, skeleton, nullptr);
        require(buffer.loadAnimation(path), "FBX clips missing");
        const auto& clips = buffer.getAnimations();
        CharacterAnimation player;
        require(player.bind(skeleton, clips), "Unable to bind shipped authored clips");
        require(player.missingClips().empty(), "Required named clip not recognized");
        require(!player.update(ground(), std::numeric_limits<float>::infinity()) &&
            !player.update(ground(), std::numeric_limits<float>::quiet_NaN()),
            "Non-finite frame time entered the animation clock");
        player.settings.maximumRunSpeed = std::numeric_limits<float>::quiet_NaN();
        require(!player.update(ground(40), .01f), "Invalid animation settings entered the sampler");
        player.settings = {};

        // Idle selection happens only at cycle boundaries, and a long idle
        // eventually gives way to the authored look-around before returning.
        std::set<std::string> idleClips;
        bool sawLook = false, returnedFromLook = false;
        for (int i = 0; i < 120 * 65; ++i)
        {
            require(player.update(ground(), 1.0f / 120), "Idle update failed");
            const auto& d = player.diagnostics();
            if (d.mode == CharacterAnimationMode::Idle)
            { idleClips.insert(d.activeClip); returnedFromLook |= sawLook; }
            sawLook |= d.mode == CharacterAnimationMode::LookAround;
            require(d.activeClip.find("Arise") == std::string::npos, "Unused Arise was selected");
        }
        require(idleClips.size() == 2 && sawLook && returnedFromLook, "Random idle / delayed look-around incomplete");

        for (const auto& example : std::vector<std::pair<float, const char*>>{{2, "Quick_Walk"}, {8, "Running"}, {22, "Lean_Forward_Sprint"}})
        {
            player.reset(); step(player, ground(example.first), 1);
            require(player.diagnostics().activeClip.find(example.second) != std::string::npos, "Wrong authored speed tier");
            validate(player, skeleton);
        }
        auto backwards = ground(2); backwards.backward = true;
        player.reset(); step(player, backwards, 1);
        require(player.diagnostics().activeClip.find("Walk_Backward") != std::string::npos, "Backward state uses a forward clip");
        require(!player.warnings().empty(), "Frozen exported backward pose was not reported");

        // Rotating the character or camera does not restart the running clock.
        CharacterAnimation turned, straight;
        require(turned.bind(skeleton, clips) && straight.bind(skeleton, clips), "Clock fixture bind failed");
        for (int i = 0; i < 240; ++i)
        {
            auto state = ground(18);
            straight.update(state, 1.0f / 120);
            state.forward = {std::sin(i * .03f), 0, std::cos(i * .03f)};
            state.aimDirection = -state.forward;
            turned.update(state, 1.0f / 120);
        }
        require(std::abs(turned.diagnostics().normalizedPhase - straight.diagnostics().normalizedPhase) < 1e-6f,
            "Turning restarted or altered the animation clock");

        // The confirmed right-foot range crosses 35 -> 0. Contact timing and
        // fast playback must remain active on both sides of this seam.
        player.reset(); bool rightBefore = false, rightAfter = false, fastContact = false, slowFlight = false;
        for (int i = 0; i < 1200; ++i)
        {
            player.update(ground(40), 1.0f / 240);
            const auto& d = player.diagnostics();
            require(!d.sprintContactRangeMismatch && !d.measuredSprintContacts, "Valid wrapped sprint range was rejected");
            if (d.sprintReferenceFrame > 33.5f && d.contactWeights[1] > .3f) rightBefore = true;
            if (d.sprintReferenceFrame < 4.5f && d.contactWeights[1] > .3f) rightAfter = true;
            fastContact |= d.playbackRate > 2.4f;
            slowFlight |= d.playbackRate < 1.02f && d.sprintReferenceFrame > 26 && d.sprintReferenceFrame < 30;
            validate(player, skeleton);
        }
        require(rightBefore && rightAfter && fastContact && slowFlight,
            "Sprint does not accelerate contacts while preserving slower flight");

        // The sprint export contains 35 unique frames. Its missing duplicate
        // endpoint is supplied by interpolation, not a pose discontinuity.
        player.reset(); step(player, ground(22), .5f);
        const int leftFoot = skeleton.nameToID.at("J_Bip_L_Foot");
        const int rightFoot = skeleton.nameToID.at("J_Bip_R_Foot");
        float previousFrame = player.diagnostics().sprintReferenceFrame;
        auto previousPose = player.pose(); bool crossedSeam = false;
        for (int i = 0; i < 1200; ++i)
        {
            player.update(ground(22), 1.0f / 1200);
            const float frame = player.diagnostics().sprintReferenceFrame;
            if (previousFrame > 34 && frame < 1)
            {
                crossedSeam = true;
                for (int foot : {leftFoot, rightFoot})
                    require(glm::length(glm::vec3(player.pose()[foot][3] - previousPose[foot][3])) < 2.0f,
                        "Sprint last-to-first seam causes a foot teleport");
            }
            previousFrame = frame; previousPose = player.pose();
        }
        require(crossedSeam, "Sprint seam fixture did not cross the loop boundary");

        CharacterAnimation lowFps, highFps;
        lowFps.bind(skeleton, clips); highFps.bind(skeleton, clips);
        step(lowFps, ground(40), 3, 30); step(highFps, ground(40), 3, 120);
        require(std::abs(lowFps.diagnostics().normalizedPhase - highFps.diagnostics().normalizedPhase) < .02f,
            "Contact time warping depends too strongly on render frame rate");

        // An explicit mismatch can be inspected/fixed, or use measured contacts;
        // it must never silently wrap a malformed authoring frame reference.
        player.settings.sprintContactFrames[1] = {300, 400};
        player.settings.allowMeasuredSprintContacts = false;
        player.update(ground(40), .01f);
        require(player.diagnostics().sprintContactRangeMismatch && !player.diagnostics().hasContactWeights,
            "Out-of-range contact timing was silently accepted");
        player.settings.allowMeasuredSprintContacts = true;
        player.update(ground(40), .01f);
        require(player.diagnostics().measuredSprintContacts && player.diagnostics().hasContactWeights,
            "Measured contact fallback was not available");
        player.settings = {};

        // High-speed opposing input plays entry once, holds the slide at 45,
        // then recovers only to 91 before returning to the normal locomotion.
        player.reset(); step(player, ground(30), .5f);
        auto braking = ground(25); braking.braking = true;
        step(player, braking, 1.4f);
        require(player.diagnostics().mode == CharacterAnimationMode::SlideHold &&
            std::abs(player.diagnostics().frame - 45) < .01f, "Slide did not hold authored frame45");
        const auto slidePose = player.pose(); step(player, braking, .5f);
        require(difference(slidePose, player.pose()) < .001f, "Held slide pose kept moving");
        bool sawRecovery = false;
        for (int i = 0; i < 240; ++i)
        {
            player.update(ground(), 1.0f / 120);
            if (player.diagnostics().mode == CharacterAnimationMode::SlideRecovery)
            {
                sawRecovery = true;
                require(player.diagnostics().frame <= 91.001f, "Slide played into the running tail");
            }
        }
        require(sawRecovery && player.diagnostics().mode == CharacterAnimationMode::Idle,
            "Slide did not recover into idle");

        player.reset(); step(player, ground(8), .3f);
        auto mediumBrake = ground(7); mediumBrake.braking = true;
        player.update(mediumBrake, .01f);
        require(player.diagnostics().mode == CharacterAnimationMode::RunToWalk, "Medium brake skipped run-to-walk");
        player.reset(); step(player, ground(5), .3f);
        player.update(ground(4.6f), .01f);
        require(player.diagnostics().mode == CharacterAnimationMode::RunToWalk, "Coasting through walk tier skipped transition");

        // Missing airborne clips preserve the last authored pose, rather than
        // resurrecting the removed procedural jump/fall animation.
        player.reset(); step(player, ground(12), .5f);
        const auto takeoff = player.pose();
        auto air = ground(12); air.grounded = false; air.mode = LocomotionMode::Airborne;
        step(player, air, 1);
        require(player.diagnostics().mode == CharacterAnimationMode::Airborne && difference(takeoff, player.pose()) < .0001f,
            "Airborne state invented a procedural pose");

        // Root movement can be nonlinear; remove it without deleting the
        // vertical Hips motion or changing the child limb's length.
        Skeleton travelSkeleton;
        travelSkeleton.bones.resize(3);
        travelSkeleton.bones[0].name = "Root";
        travelSkeleton.bones[1].name = "J_Bip_C_Hips";
        travelSkeleton.bones[1].parent = 0;
        travelSkeleton.bones[1].bindPose = glm::translate(glm::mat4(1), {0, 1, 0});
        travelSkeleton.bones[2].name = "Child"; travelSkeleton.bones[2].parent = 1;
        travelSkeleton.bones[2].bindPose = glm::translate(glm::mat4(1), {0, 2, 0});
        Animation travel;
        travel.name = "Idle_6"; travel.sampleRate = 2; travel.sampleCount = 3; travel.max_duration = 1;
        travel.samples.resize(9);
        for (unsigned frame = 0; frame < 3; ++frame)
        {
            travel.samples[frame * 3].translation = {float(frame * frame) * 5, 0, 0};
            travel.samples[frame * 3 + 1].translation = {float(frame) * 5, frame == 1 ? 1.2f : 1.0f, 0};
            travel.samples[frame * 3 + 2].translation = {0, 1, 0};
        }
        const std::vector<Animation> travelClips{travel}; CharacterAnimation travelPlayer;
        require(travelPlayer.bind(travelSkeleton, travelClips), "Travel normalization fixture bind failed");
        step(travelPlayer, ground(), .5f, 4);
        const glm::vec3 hips(travelPlayer.pose()[1][3]), child(travelPlayer.pose()[2][3]);
        require(std::abs(hips.x) < .0001f && std::abs(hips.y - 1.2f) < .0001f &&
            std::abs(glm::length(child - hips) - 1) < .0001f,
            "In-place conversion removed vertical bounce or altered limb lengths");
        std::puts("Authored animation: real FBX, idle variation, gait tiers, phase continuity, wrapped sprint contacts, slide hold/recovery and airborne fallback passed.");
        return 0;
    }
    catch (const std::exception& error)
    { std::fprintf(stderr, "Authored animation FAILED: %s\n", error.what()); return 1; }
}
