#include "ProjectUser/EnduranceLocomotionPose.hpp"
#include "ReferenceLocomotionPose.hpp"
#include "ProjectUser/EnduranceCharacterPose.hpp"
#include "ProjectUser/EnduranceCharacterAsset.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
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
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }

struct Asset
{
    Skeleton rig;
    std::vector<glm::mat4> base;
    glm::mat4 model{1};
    Asset()
    {
        const auto data = Ge::ModelManager::loadFBXSkinnedData(rig,
            "ENDURANCE/Ressources/Model/Character/Endurance.fbx", false);
        require(!rig.bones.empty() && !data.meshMetadata.empty(), "Real FBX import failed");
        std::vector<AssetMeshView> views;
        for (std::size_t i = 0; i < data.meshVertexList.size(); ++i)
            views.push_back({classify(data.meshMetadata[i].meshName, data.meshMetadata[i].materialName),
                &data.meshVertexList[i]});
        const auto normalization = normalizeCharacter(views, rig.bindTransform, 1.7f);
        require(normalization.valid, "Character normalization failed");
        model = normalization.meshToCharacter;
        Pose rest; require(rest.bind(rig), "Base pose bind failed");
        base = rest.relaxedPose();
    }
};

struct Frame
{
    LocomotionState movement;
    glm::mat4 actor{1};
    std::vector<glm::mat4> base;
    std::array<float, 2> contacts{{1, 1}};
    bool sprint = false, landing = false, reset = false;
};

std::vector<Frame> scenario(const Asset& asset, int kind)
{
    std::vector<Frame> frames(360);
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        auto& frame = frames[i];
        const float time = float(i) / 120;
        auto& state = frame.movement;
        frame.reset = i == 0;
        frame.base = asset.base;
        state.grounded = true; state.waitingForCollision = false; state.spawnPending = false;
        state.mode = LocomotionMode::Grounded;
        state.support.anchor.id = 1;
        frame.actor = asset.model;
        if (kind == 1)
        {
            // Both feet share a translating/turning slope; authored sway exercises IK.
            const auto platform = glm::translate(glm::mat4(1), {.08f * time, .02f * time, 0}) *
                glm::rotate(glm::mat4(1), .13f * time, {0, 1, 0});
            state.position = glm::vec3(platform[3]);
            state.forward = glm::vec3(platform * glm::vec4(0, 0, 1, 0));
            state.support.localToWorld = platform;
            state.support.point = state.position;
            state.support.normal = glm::normalize(glm::vec3(platform * glm::vec4(-.15f, 1, .08f, 0)));
            frame.actor = platform * asset.model;
            const glm::vec4 offset = glm::inverse(frame.actor * asset.rig.inverseBindTransform) *
                glm::vec4(.009f * std::sin(time * 4), 0, 0, 0);
            for (auto& bone : frame.base) bone[3] += offset;
        }
        for (auto& foot : state.footProbes) { foot.valid = true; foot.surface = state.support; }
        if (kind >= 2)
        {
            state.relativeVelocity = state.velocity = {0, 0, 40};
            for (auto& foot : state.footProbes) foot.valid = false;
            frame.sprint = kind == 2 || kind == 5;
            frame.landing = kind == 3 || (kind == 5 && i >= 120 && i < 240);
            if (frame.landing || kind == 4)
            {
                state.grounded = false; state.mode = LocomotionMode::Airborne;
                state.velocity.y = -15;
            }
            if (kind == 4 || kind == 5)
            {
                state.aiming = i < 240;
                state.aimDirection = glm::normalize(glm::vec3(.6f * std::cos(time), .25f, .8f));
            }
        }
        frame.contacts = {{.5f + .5f * std::sin(time * 9), .5f - .5f * std::sin(time * 9)}};
    }
    return frames;
}

template<class Layer> bool update(Layer& layer, const Frame& frame)
{
    layer.setSprintLeanEnabled(frame.sprint);
    layer.setLandingLeanEnabled(frame.landing);
    layer.setFootContactWeights(frame.contacts);
    return layer.update(frame.base, frame.movement, frame.actor, 1.0f / 120, frame.reset);
}

float difference(const glm::mat4& first, const glm::mat4& second)
{
    float result = 0;
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        result = (std::max)(result, std::abs(first[c][r] - second[c][r]));
    return result;
}

struct Error { float source = 0, world = 0, diagnostics = 0; };
Error equivalent(const Asset& asset, const std::vector<Frame>& frames)
{
    ReferenceLocomotionPose reference; LocomotionPose current;
    require(reference.bind(asset.rig) && current.bind(asset.rig), "Comparison bind failed");
    Error error;
    for (const auto& frame : frames)
    {
        require(update(reference, frame) && update(current, frame), "Comparison update failed");
        const auto toWorld = frame.actor * asset.rig.inverseBindTransform;
        for (std::size_t bone = 0; bone < asset.base.size(); ++bone)
        {
            error.source = (std::max)(error.source, difference(reference.pose()[bone], current.pose()[bone]));
            error.world = (std::max)(error.world, difference(toWorld * reference.pose()[bone], toWorld * current.pose()[bone]));
        }
        const auto& before = reference.diagnostics(); const auto& after = current.diagnostics();
        require(before.planted == after.planted && before.footfallSequence == after.footfallSequence,
            "Contact state or event count changed");
        const auto check = [&](float value) { error.diagnostics = (std::max)(error.diagnostics, std::abs(value)); };
        check(before.sprintLeanDegrees - after.sprintLeanDegrees);
        check(before.landingLeanDegrees - after.landingLeanDegrees);
        check(before.maximumLimbLengthError - after.maximumLimbLengthError);
        for (int side = 0; side < 2; ++side)
        {
            check(glm::length(before.feetWorld[side] - after.feetWorld[side]));
            check(glm::length(before.handsWorld[side] - after.handsWorld[side]));
            check(glm::length(reference.footProbePositions()[side] - current.footProbePositions()[side]));
            check(before.footClearance[side] - after.footClearance[side]);
            check(before.footImpact[side] - after.footImpact[side]);
            check(before.footTargetError[side] - after.footTargetError[side]);
            const auto a = reference.footProbeAnchors()[side], b = current.footProbeAnchors()[side];
            require(a.id == b.id, "Foot anchor identity changed");
            check(glm::length(a.localPoint - b.localPoint));
            check(glm::length(a.localNormal - b.localNormal));
        }
    }
    require(error.source < .002f && error.world < .00002f && error.diagnostics < .00002f,
        "Reference replay exceeds pose/diagnostic tolerance");
    return error;
}

volatile float checksum = 0;
template<class Layer> double measure(const Asset& asset, const std::vector<Frame>& frames, int repeats)
{
    Layer layer; require(layer.bind(asset.rig), "Timing bind failed");
    for (const auto& frame : frames) require(update(layer, frame), "Timing warmup failed");
    const auto begin = std::chrono::steady_clock::now();
    for (int repeat = 0; repeat < repeats; ++repeat)
        for (const auto& frame : frames)
            if (!update(layer, frame)) throw std::runtime_error("Timing update failed");
    const auto end = std::chrono::steady_clock::now();
    checksum += layer.pose().back()[3].y + layer.diagnostics().sprintLeanDegrees;
    return std::chrono::duration<double, std::micro>(end - begin).count() / (repeats * frames.size());
}
}

int main(int argc, char** argv)
{
    try
    {
        const int repeats = argc > 1 ? std::max(1, std::stoi(argv[1])) : 40;
        const Asset asset;
        const char* names[] = {"idle", "moving_slope", "sprint_8_degrees", "landing_8_degrees", "head_look", "sprint_landing_look"};
        std::cout << "Real FBX bones=" << asset.rig.bones.size() << ", median of 7 alternating paired runs, "
            << repeats * 360 << " updates/run\n";
        std::cout << "scenario,before_us,after_us,speedup,max_source_error,max_world_error,max_diagnostic_error\n";
        for (int kind = 0; kind < 6; ++kind)
        {
            const auto frames = scenario(asset, kind);
            const auto error = equivalent(asset, frames);
            std::array<double, 7> before{}, after{};
            for (std::size_t run = 0; run < before.size(); ++run)
            {
                if (run % 2 == 0)
                {
                    before[run] = measure<ReferenceLocomotionPose>(asset, frames, repeats);
                    after[run] = measure<LocomotionPose>(asset, frames, repeats);
                }
                else
                {
                    after[run] = measure<LocomotionPose>(asset, frames, repeats);
                    before[run] = measure<ReferenceLocomotionPose>(asset, frames, repeats);
                }
            }
            std::sort(before.begin(), before.end()); std::sort(after.begin(), after.end());
            std::cout << names[kind] << ',' << std::setprecision(7) << before[3] << ',' << after[3] << ','
                << before[3] / after[3] << ',' << error.source << ',' << error.world << ',' << error.diagnostics << '\n';
        }
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
