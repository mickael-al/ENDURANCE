#include "ProjectUser/EnduranceLocomotionPose.hpp"
#include "ProjectUser/EnduranceCharacterPose.hpp"
#include "ProjectUser/EnduranceCharacterAsset.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

namespace Ge { void Debug::Warn(const char* format, ...)
{
    va_list arguments; va_start(arguments, format);
    std::vfprintf(stderr, format, arguments); va_end(arguments);
    std::fputc('\n', stderr);
} }

namespace
{
using namespace EnduranceCharacter;
void require(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
bool finite(float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
void checkPose(const LocomotionPose& pose)
{
    require(pose.pose().size() == 128, "All real FBX bones are published");
    for (const auto& matrix : pose.pose())
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
            require(finite(matrix[c][r]), "Every output bone is finite");
    require(pose.diagnostics().maximumLimbLengthError < .002f,
        "Procedural motion preserves limb segment lengths");
}
struct Asset
{
    Skeleton rig;
    std::vector<glm::mat4> base;
    glm::mat4 model{1};
    explicit Asset(const char* path)
    {
        const auto data = Ge::ModelManager::loadFBXSkinnedData(rig, path, false);
        require(rig.bones.size() == 128 && data.meshMetadata.size() == 15, "Real asset loaded");
        std::vector<AssetMeshView> views;
        for (std::size_t i = 0; i < data.meshVertexList.size(); ++i)
            views.push_back({classify(data.meshMetadata[i].meshName, data.meshMetadata[i].materialName), &data.meshVertexList[i]});
        const auto norm = normalizeCharacter(views, rig.bindTransform, 1.7f);
        require(norm.valid, "Real character normalized to metres");
        model = norm.meshToCharacter;
        Pose rest;
        require(rest.bind(rig), "Relaxed body pose generated without a clip");
        base = rest.relaxedPose();
    }
    int bone(const char* name) const
    {
        for (std::size_t i = 0; i < rig.bones.size(); ++i) if (rig.bones[i].name == name) return int(i);
        throw std::runtime_error("Missing actual rig bone");
    }
    glm::mat4 actor(glm::vec3 position) const { return glm::translate(glm::mat4(1), position) * model; }
};
LocomotionState ground(glm::vec3 position = glm::vec3(0))
{
    LocomotionState state;
    state.position = position; state.grounded = true; state.waitingForCollision = false;
    state.mode = LocomotionMode::Grounded;
    state.support.anchor.id = 1; state.support.point = glm::vec3(position.x, 0, position.z);
    for (auto& foot : state.footProbes) { foot.valid = true; foot.surface = state.support; }
    return state;
}
LocomotionPose running(const Asset& asset, float speed, float dt, float duration)
{
    LocomotionPose pose;
    require(pose.bind(asset.rig), "Bind real gait rig");
    LocomotionState state = ground();
    state.velocity = state.relativeVelocity = glm::vec3(0, 0, speed);
    require(pose.update(asset.base, state, asset.actor(state.position), 0), "Initialize running pose");
    auto previous = pose.diagnostics();
    unsigned plants = 0, lockedPairs = 0;
    float minimumPelvis = 100, maximumPelvis = -100;
    for (int frame = 1; frame <= int(std::round(duration / dt)); ++frame)
    {
        state.position.z = speed * float(frame) * dt;
        state.seconds = double(frame) * dt; ++state.sequence;
        for (int i = 0; i < 2; ++i)
        {
            state.footProbes[i].surface.point = pose.footProbePositions()[i];
            state.footProbes[i].surface.point.y = 0;
        }
        require(pose.update(asset.base, state, asset.actor(state.position), dt), "Update running pose");
        checkPose(pose);
        const auto& result = pose.diagnostics();
        const glm::vec3 pelvis(asset.actor(state.position) * asset.rig.inverseBindTransform *
            pose.pose()[asset.bone("J_Bip_C_Hips")][3]);
        minimumPelvis = (std::min)(minimumPelvis, pelvis.y);
        maximumPelvis = (std::max)(maximumPelvis, pelvis.y);
        require(result.cadence <= pose.settings.maximumCadence + .0001f, "Cadence remains bounded at fantasy speed");
        for (int i = 0; i < 2; ++i)
        {
            plants += result.planted[i] ? 1 : 0;
            const auto anchor = pose.footProbeAnchors()[i];
            if (result.planted[i])
            {
                const auto probe = pose.footProbePositions()[i];
                require(glm::length(glm::vec2(probe.x - result.feetWorld[i].x,
                    probe.z - result.feetWorld[i].z)) < .004f && std::abs(probe.y) < .001f,
                    "An exposed planted probe stays at the actual contact until lift-off");
                require(anchor.id == 1 && glm::length(anchor.localPoint - probe) < .001f,
                    "A planted probe publishes its own local support anchor");
            }
            else require(anchor.id == 0, "An airborne probe must not retain a planted support anchor");
            if (result.planted[i] && previous.planted[i] && result.footfallSequence == previous.footfallSequence)
            {
                if (glm::length(result.feetWorld[i] - previous.feetWorld[i]) >= .004f)
                    std::cerr << "Foot drift speed=" << speed << " frame=" << frame << " side=" << i
                        << " phase=" << result.phase << " stance=" << result.stanceFraction
                        << " drift=" << glm::length(result.feetWorld[i] - previous.feetWorld[i]) << '\n';
                require(glm::length(result.feetWorld[i] - previous.feetWorld[i]) < .004f,
                    "A planted foot does not skate with the moving root");
                ++lockedPairs;
            }
        }
        previous = result;
    }
    require(plants > 0 && pose.diagnostics().footfallSequence > 4, "Gait actually alternates contacts");
    if (speed < 10) require(lockedPairs > 10, "Ordinary gait includes persistent planted stance");
    if (speed >= 40) require(pose.diagnostics().stanceFraction < .1f,
        "40m/s uses brief contact and long return, not impossible stretched stance");
    if (speed >= 40) require(maximumPelvis - minimumPelvis > .025f,
        "Fast bounds visibly compress and rise, instead of a floating static torso");
    return pose;
}

void startingAcrossChunks(const Asset& asset)
{
    LocomotionPose pose;
    require(pose.bind(asset.rig), "Bind chunk-boundary pose");
    auto state = ground();
    require(pose.update(asset.base, state, asset.model, 0), "Initialize chunk feet");
    const auto sample = [&state](int i, glm::vec3 goal)
    {
        auto& hit = state.footProbes[i].surface;
        state.footProbes[i].valid = true;
        hit.point = {goal.x, 0, goal.z}; hit.normal = {0, 1, 0};
        hit.anchor = {goal.x < 0 ? 1u : 2u, hit.point, hit.normal};
        hit.localToWorld = glm::mat4(1);
    };
    for (int i = 0; i < 2; ++i) sample(i, pose.footProbePositions()[i]);
    require(pose.update(asset.base, state, asset.model, 0, true), "Initialize split chunk contacts");
    auto previous = pose.diagnostics();
    unsigned held = 0, lifted = 0;
    for (unsigned frame = 1; frame <= 30; ++frame)
    {
        const float dt = 1.0f / 60;
        const glm::vec3 previousRoot = state.position;
        state.velocity = state.relativeVelocity = {frame * dt * (40.0f / 15.0f), 0, 0};
        state.position += state.velocity * dt;
        state.support.anchor.id = state.position.x < 0 ? 1 : 2;
        for (int i = 0; i < 2; ++i)
        {
            auto goal = pose.footProbePositions()[i];
            if (!previous.planted[i]) goal += state.position - previousRoot;
            sample(i, goal);
        }
        require(pose.update(asset.base, state, asset.actor(state.position), dt), "Start across adjacent chunks");
        const auto current = pose.diagnostics();
        for (int i = 0; i < 2; ++i)
        {
            if (previous.planted[i] && current.planted[i] && previous.footfallSequence == current.footfallSequence)
            {
                require(glm::length(previous.feetWorld[i] - current.feetWorld[i]) < .004f,
                    "Starting across terrain chunk IDs must not replant an already locked foot");
                ++held;
            }
            if (previous.planted[i] && !current.planted[i]) ++lifted;
        }
        previous = current;
    }
    require(held > 6 && lifted > 0, "Chunk test must cover persistent contact followed by lift-off");
}
}

int main(int argc, char** argv)
{
    try
    {
        const Asset asset(argc > 1 ? argv[1] : "ENDURANCE/Ressources/Model/Character/Endurance.fbx");
        LocomotionPose pose;
        require(pose.bind(asset.rig), "Bind actual J_Bip hierarchy");
        auto state = ground();
        require(pose.update(asset.base, state, asset.model, 0), "Initialize idle");
        const auto idleFeet = pose.diagnostics().feetWorld;
        for (int frame = 0; frame < 240; ++frame)
        {
            require(pose.update(asset.base, state, asset.model, 1.0f / 120), "Idle update");
            checkPose(pose);
            for (int i = 0; i < 2; ++i)
                require(glm::length(pose.diagnostics().feetWorld[i] - idleFeet[i]) < .001f,
                    "Breathing and balance do not slide idle feet");
        }
        require(pose.diagnostics().planted[0] && pose.diagnostics().planted[1], "Idle has two support feet");
        startingAcrossChunks(asset);

        pose.reset(); state = ground(); state.footProbes[0].valid = false;
        require(pose.update(asset.base, state, asset.model, 0), "Idle at a ledge");
        require(!pose.diagnostics().planted[0] && pose.diagnostics().planted[1],
            "Capsule support does not invent ground beneath a foot over an edge");

        // Translation AND rotation of a support must transport its foot locks.
        pose.reset();
        state = ground(); state.support.anchor.id = 77;
        for (auto& foot : state.footProbes) foot.surface = state.support;
        require(pose.update(asset.base, state, asset.model, 0), "Initialize platform feet");
        const auto platformFeet = pose.diagnostics().feetWorld;
        for (int frame = 1; frame <= 120; ++frame)
        {
            const float seconds = frame / 120.0f;
            const auto platform = glm::translate(glm::mat4(1), {seconds * .8f, seconds * .2f, 0}) *
                glm::rotate(glm::mat4(1), seconds * .3f, {0, 1, 0});
            state.position = glm::vec3(platform[3]); state.forward = glm::vec3(platform * glm::vec4(0, 0, 1, 0));
            state.velocity = {.8f, .2f, 0}; state.relativeVelocity = glm::vec3(0);
            state.support.localToWorld = platform; state.support.point = state.position;
            for (auto& foot : state.footProbes) foot.surface = state.support;
            require(pose.update(asset.base, state, platform * asset.model, 1.0f / 120), "Moving platform pose");
            for (int i = 0; i < 2; ++i)
                require(glm::length(pose.diagnostics().feetWorld[i] - glm::vec3(platform * glm::vec4(platformFeet[i], 1))) < .002f,
                    "Idle anchors follow support rotation and translation");
        }
        for (float speed : {1.4f, 6.0f, 40.0f})
        {
            const auto sixty = running(asset, speed, 1.0f / 60, 3.0f);
            const auto oneTwenty = running(asset, speed, 1.0f / 120, 3.0f);
            const auto thirty = running(asset, speed, 1.0f / 30, 3.0f);
            for (int i = 0; i < 2; ++i)
            {
                require(glm::length(sixty.diagnostics().feetWorld[i] - oneTwenty.diagnostics().feetWorld[i]) < .008f,
                    "Gait phase and contact event placement agree at 60/120Hz");
                require(glm::length(sixty.diagnostics().feetWorld[i] - thirty.diagnostics().feetWorld[i]) < .008f,
                    "Brief contact events survive a 30Hz render loop");
            }
        }

        // Unequal foot heights on a steep cross-slope require pelvis reach
        // adaptation before either leg is solved.
        for (float slopeAngle : {-40.0f, 40.0f})
        {
            pose.reset(); state = ground();
            state.groundNormal = glm::normalize(glm::vec3(0, 1, -std::tan(glm::radians(slopeAngle))));
            state.support.normal = state.groundNormal;
            state.velocity = state.relativeVelocity = glm::normalize(glm::vec3(0, std::tan(glm::radians(slopeAngle)), 1)) * 6.0f;
            unsigned slopeContacts = 0;
            for (int frame = 0; frame < 240; ++frame)
            {
                state.position = state.velocity * (frame / 120.0f);
                for (auto& foot : state.footProbes) foot.surface = state.support;
                require(pose.update(asset.base, state, asset.actor(state.position), 1.0f / 120), "Steep-ground gait");
                checkPose(pose);
                for (int i = 0; i < 2; ++i) if (pose.diagnostics().planted[i])
                {
                    require(pose.diagnostics().footTargetError[i] < .004f, "Slope contact remains within physical leg reach");
                    ++slopeContacts;
                }
            }
            require(slopeContacts > 30, "Steep slopes still have actual planted contacts");
        }

        pose.reset(); state = ground(); state.grounded = false; state.mode = LocomotionMode::Airborne;
        state.velocity = {10, -15, 0};
        require(pose.update(asset.base, state, asset.model, 1.0f / 60), "Free fall pose");
        require(!pose.diagnostics().planted[0] && !pose.diagnostics().planted[1], "Air releases foot anchors");
        state.grounded = true; state.mode = LocomotionMode::Grounded; state.velocity = glm::vec3(0); state.landingImpact = 15;
        float strongestCompression = 0;
        for (int frame = 0; frame < 120; ++frame)
        {
            require(pose.update(asset.base, state, asset.model, 1.0f / 120), "Landing compression update");
            strongestCompression = (std::max)(strongestCompression, pose.diagnostics().landingCompression);
            checkPose(pose);
        }
        require(strongestCompression > .075f && pose.diagnostics().landingCompression < .002f,
            "Real landing impact has a short attack and a finite recovery");
        // A render frame may miss the transient impact value between multiple
        // physics ticks. The persistent sequence still publishes it once.
        state.landingImpact = 0; state.lastLandingImpact = 15; ++state.landingSequence;
        require(pose.update(asset.base, state, asset.model, 1.0f / 120), "Consume delayed landing event");
        require(pose.update(asset.base, state, asset.model, 1.0f / 60), "Recover delayed landing event");
        require(pose.diagnostics().landingCompression > .06f, "Persistent landing event survives missed physics pulse");

        state = ground(); state.grounded = false; state.mode = LocomotionMode::Hanging;
        const glm::mat4 sourceToWorld = asset.model * asset.rig.inverseBindTransform;
        for (int i = 0; i < 2; ++i)
        {
            const char* name = i == 0 ? "J_Bip_L_UpperArm" : "J_Bip_R_UpperArm";
            state.hands[i].point = glm::vec3(sourceToWorld * asset.base[asset.bone(name)][3]) + glm::vec3(0, .29f, .10f);
            state.hands[i].valid = i == 0;
        }
        pose.reset();
        require(pose.update(asset.base, state, asset.model, 1.0f / 60), "One-hand suspension");
        require(pose.diagnostics().handTargetError[0] < .002f, "First wrist holds its reachable anchor");
        state.hands[1].valid = true;
        require(pose.update(asset.base, state, asset.model, 1.0f / 60), "Two-hand suspension");
        require(pose.diagnostics().handTargetError[0] < .002f && pose.diagnostics().handTargetError[1] < .002f,
            "Both wrists hold their reachable anchors");
        state.hands[0].point += glm::vec3(0, 10, 0);
        require(pose.update(asset.base, state, asset.model, 1.0f / 60), "Impossible anchor remains bounded");
        require(pose.diagnostics().handTargetError[0] > 9, "Unreachable grip reports error instead of stretching bones");
        checkPose(pose);

        state = ground(); state.grounded = false; state.mode = LocomotionMode::Grappling;
        state.aiming = true; state.aimDirection = {.4f, .6f, .7f}; state.velocity = {35, 20, 10};
        state.grapple.attached = state.grapple.taut = true; state.grapple.point = {4, 8, 15};
        ++state.grapple.boostSequence;
        require(pose.update(asset.base, state, asset.model, 1.0f / 60), "Aimed grapple impulse pose");
        checkPose(pose);
        state = ground({1000, 0, -500});
        require(pose.update(asset.base, state, asset.actor(state.position), 0, true), "Explicit teleport resets planted feet");
        for (const auto& ankle : pose.diagnostics().feetWorld)
            require(glm::length(ankle - state.position) < .3f, "Teleport cannot leave old foot anchors behind");
        auto invalid = asset.base; invalid[0][0][0] = std::numeric_limits<float>::quiet_NaN();
        require(!pose.update(invalid, state, asset.actor(state.position), .01f), "Reject invalid base bone");
        require(!pose.update(asset.base, state, glm::mat4(0), .01f), "Reject singular world transform");
        state.velocity.x = std::numeric_limits<float>::infinity();
        require(!pose.update(asset.base, state, asset.model, .01f), "Reject invalid physical velocity");
        auto cyclic = asset.rig; cyclic.bones[0].parent = 0;
        require(!pose.bind(cyclic), "Reject cyclic hierarchy");
        std::cout << "Character locomotion pose: actual FBX, idle locks, moving supports, gait through 40m/s, slopes, 30/60/120Hz agreement, landing, hands, grapple and invalid-input checks passed.\n";
    }
    catch (const std::exception& error)
    { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
