#include "ProjectUser/EnduranceLocomotionPose.hpp"
#include "ProjectUser/EnduranceCharacterPose.hpp"
#include "ProjectUser/EnduranceCharacterAsset.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "Debug.hpp"
#include <algorithm>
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
void require(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); }
float difference(const glm::mat4& a, const glm::mat4& b)
{
    float maximum = 0;
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        maximum = (std::max)(maximum, std::abs(a[c][r] - b[c][r]));
    return maximum;
}
struct Asset
{
    Skeleton rig;
    std::vector<glm::mat4> base;
    glm::mat4 model{1};
    explicit Asset(const char* path)
    {
        const auto data = Ge::ModelManager::loadFBXSkinnedData(rig, path, false);
        require(!rig.bones.empty() && !data.meshMetadata.empty(), "Real animated FBX imports");
        std::vector<AssetMeshView> views;
        for (std::size_t i = 0; i < data.meshVertexList.size(); ++i)
            views.push_back({classify(data.meshMetadata[i].meshName, data.meshMetadata[i].materialName), &data.meshVertexList[i]});
        const auto norm = normalizeCharacter(views, rig.bindTransform, 1.7f);
        require(norm.valid, "Real character normalizes to metres");
        model = norm.meshToCharacter;
        Pose rest;
        require(rest.bind(rig), "Actual hair/body hierarchy binds");
        base = rest.relaxedPose();
    }
    int bone(const char* name) const
    {
        for (std::size_t i = 0; i < rig.bones.size(); ++i) if (rig.bones[i].name == name) return int(i);
        throw std::runtime_error("Missing expected character bone");
    }
    glm::mat4 actor(glm::vec3 position) const { return glm::translate(glm::mat4(1), position) * model; }
    glm::vec3 world(const std::vector<glm::mat4>& pose, int boneIndex, glm::vec3 position = glm::vec3(0)) const
    { return glm::vec3(actor(position) * rig.inverseBindTransform * pose[boneIndex][3]); }
    void check(const LocomotionPose& pose) const
    {
        require(pose.pose().size() == rig.bones.size(), "Hybrid publishes every imported bone");
        for (const auto& matrix : pose.pose())
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
                require(std::isfinite(matrix[c][r]), "Hybrid output remains finite");
        require(pose.diagnostics().maximumLimbLengthError < .001f, "Ground correction preserves limb lengths");
    }
    std::vector<glm::mat4> shiftSubtree(int ancestor, glm::vec3 worldOffset) const
    {
        auto result = base;
        const glm::vec3 sourceOffset(glm::inverse(model * rig.inverseBindTransform) * glm::vec4(worldOffset, 0));
        for (std::size_t i = 0; i < result.size(); ++i)
            for (int p = int(i); p >= 0; p = rig.bones[p].parent)
                if (p == ancestor) { result[i][3] += glm::vec4(sourceOffset, 0); break; }
        return result;
    }
};
LocomotionState grounded()
{
    LocomotionState state;
    state.grounded = true; state.waitingForCollision = false; state.mode = LocomotionMode::Grounded;
    state.support.anchor.id = 1;
    for (auto& foot : state.footProbes) { foot.valid = true; foot.surface = state.support; }
    return state;
}
void unchanged(const Asset& asset, const LocomotionPose& pose, const std::vector<glm::mat4>& base)
{
    for (std::size_t i = 0; i < base.size(); ++i)
        require(difference(pose.pose()[i], base[i]) < .002f, "No synthetic body/arm/leg cycle may replace the authored pose");
    asset.check(pose);
}
void authoredPreservation(const Asset& asset)
{
    LocomotionPose pose; require(pose.bind(asset.rig), "Bind hybrid layer");
    auto state = grounded();
    state.grounded = false; state.mode = LocomotionMode::Airborne;
    state.velocity = {40, -30, 10}; state.relativeVelocity = state.velocity;
    for (int frame = 0; frame < 240; ++frame)
        require(pose.update(asset.base, state, asset.model, 1.0f / 120), "Unanimated flight keeps authored pose");
    unchanged(asset, pose, asset.base);
    state = grounded(); state.relativeVelocity = {0, 0, 40}; state.velocity = state.relativeVelocity;
    for (auto& foot : state.footProbes) foot.valid = false;
    for (int frame = 0; frame < 240; ++frame)
        require(pose.update(asset.base, state, asset.model, 1.0f / 120), "Moving without ground probes preserves clip");
    unchanged(asset, pose, asset.base);
    require(!pose.diagnostics().planted[0] && !pose.diagnostics().planted[1], "No ground invented beyond a ledge");
}
void idleAnchors(const Asset& asset)
{
    LocomotionPose pose; require(pose.bind(asset.rig), "Bind idle layer");
    auto state = grounded();
    require(pose.update(asset.base, state, asset.model, 0), "Acquire idle contacts");
    const auto feet = pose.diagnostics().feetWorld;
    require(pose.diagnostics().planted[0] && pose.diagnostics().planted[1], "Idle locks both low feet");
    for (int frame = 0; frame < 240; ++frame)
    {
        auto base = asset.shiftSubtree(asset.bone("J_Bip_C_Hips"), {.012f * std::sin(frame * .03f), 0, 0});
        require(pose.update(base, state, asset.model, 1.0f / 120), "Idle authored sway with planted feet");
        for (int i = 0; i < 2; ++i)
            require(glm::length(pose.diagnostics().feetWorld[i] - feet[i]) < .003f, "Idle breathing cannot slide anchored feet");
        asset.check(pose);
    }
    state.footProbes[0].valid = false;
    require(pose.update(asset.base, state, asset.model, 1.0f / 60), "Lost foot ground");
    require(!pose.diagnostics().planted[0] && pose.diagnostics().planted[1], "Missing left support releases only left lock");

    pose.reset(); state = grounded();
    require(pose.update(asset.base, state, asset.model, 0), "Acquire platform contacts");
    const auto platformFeet = pose.diagnostics().feetWorld;
    for (int frame = 1; frame <= 120; ++frame)
    {
        const float time = frame / 120.0f;
        const auto platform = glm::translate(glm::mat4(1), {time * .8f, time * .2f, 0}) *
            glm::rotate(glm::mat4(1), time * .3f, {0, 1, 0});
        state.position = glm::vec3(platform[3]); state.forward = glm::vec3(platform * glm::vec4(0, 0, 1, 0));
        state.support.localToWorld = platform; state.support.point = state.position;
        for (auto& foot : state.footProbes) foot.surface = state.support;
        require(pose.update(asset.base, state, platform * asset.model, 1.0f / 120), "Moving platform correction");
        for (int i = 0; i < 2; ++i)
            require(glm::length(pose.diagnostics().feetWorld[i] - glm::vec3(platform * glm::vec4(platformFeet[i], 1))) < .003f,
                "Idle locks follow platform translation and rotation");
    }
}
void movingContact(const Asset& asset)
{
    LocomotionPose pose; require(pose.bind(asset.rig), "Bind stride layer");
    auto state = grounded(); state.relativeVelocity = state.velocity = {0, 0, 40};
    for (auto& foot : state.footProbes) foot.surface.point.y = .06f;
    pose.setFootContactWeights({{0, 0}});
    for (int frame = 0; frame < 120; ++frame)
        require(pose.update(asset.base, state, asset.model, 1.0f / 120), "No contact metadata leaves stride untouched");
    unchanged(asset, pose, asset.base);
    pose.setFootContactWeights({{1, 1}});
    for (int frame = 0; frame < 120; ++frame)
        require(pose.update(asset.base, state, asset.model, 1.0f / 120), "Contact metadata enables bounded ground correction");
    for (int i = 0; i < 2; ++i)
    {
        const int ankle = asset.bone(i == 0 ? "J_Bip_L_Foot" : "J_Bip_R_Foot");
        const auto authored = asset.world(asset.base, ankle), corrected = pose.diagnostics().feetWorld[i];
        require(corrected.y > authored.y + .04f && corrected.y < authored.y + .08f, "Low stance foot meets raised surface");
        require(glm::length(glm::vec2(corrected.x - authored.x, corrected.z - authored.z)) < .002f,
            "Fast running correction does not pull authored feet backward");
        require(!pose.diagnostics().planted[i] && pose.footProbeAnchors()[i].id == 0,
            "Fast strides never acquire impossible world foot locks");
    }
    asset.check(pose);
    pose.reset();
    const auto swing = asset.shiftSubtree(asset.bone("J_Bip_L_UpperLeg"), {0, .25f, 0});
    for (int frame = 0; frame < 120; ++frame)
        require(pose.update(swing, state, asset.model, 1.0f / 120), "Authored lifted foot stays in swing");
    require(glm::length(pose.diagnostics().feetWorld[0] - asset.world(swing, asset.bone("J_Bip_L_Foot"))) < .002f,
        "Contact windows never flatten a raised authored foot");
    asset.check(pose);
}
void headSmoothing(const Asset& asset)
{
    const auto evaluate = [&](float dt)
    {
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind look layer");
        auto state = grounded(); state.grounded = false; state.mode = LocomotionMode::Airborne;
        state.aiming = true; state.aimDirection = glm::normalize(glm::vec3(.8f, .3f, .7f));
        for (int i = 0; i < int(std::round(.5f / dt)); ++i)
            require(pose.update(asset.base, state, asset.model, dt), "Smoothed look update");
        return pose;
    };
    const auto thirty = evaluate(1.0f / 30), sixty = evaluate(1.0f / 60), oneTwenty = evaluate(1.0f / 120);
    const int head = asset.bone("J_Bip_C_Head");
    require(difference(thirty.pose()[head], oneTwenty.pose()[head]) < .002f &&
        difference(sixty.pose()[head], oneTwenty.pose()[head]) < .002f, "Look lerp is independent of render rate");
    require(difference(sixty.pose()[head], asset.base[head]) > .05f, "Look actually turns the authored head");
    LocomotionPose first; require(first.bind(asset.rig), "Bind first look frame");
    auto state = grounded(); state.grounded = false; state.aiming = true; state.aimDirection = glm::normalize(glm::vec3(.8f, .3f, .7f));
    require(first.update(asset.base, state, asset.model, 1.0f / 120), "First look sample");
    require(difference(first.pose()[head], asset.base[head]) < difference(sixty.pose()[head], asset.base[head]),
        "Looking does not snap to full target on first frame");
    state.aiming = false;
    for (int frame = 0; frame < 360; ++frame) require(first.update(asset.base, state, asset.model, 1.0f / 120), "Look recovery");
    unchanged(asset, first, asset.base);
}
}
int main(int argc, char** argv)
{
    try
    {
        const Asset asset(argc > 1 ? argv[1] : "ENDURANCE/Ressources/Model/Character/Endurance.fbx");
        authoredPreservation(asset); idleAnchors(asset); movingContact(asset); headSmoothing(asset);
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind validation rig");
        auto state = grounded();
        auto invalid = asset.base; invalid[0][0][0] = std::numeric_limits<float>::quiet_NaN();
        require(!pose.update(invalid, state, asset.model, .01f), "Reject invalid authored matrix");
        require(!pose.update(asset.base, state, glm::mat4(0), .01f), "Reject singular actor transform");
        state.velocity.x = std::numeric_limits<float>::infinity();
        require(!pose.update(asset.base, state, asset.model, .01f), "Reject invalid movement velocity");
        auto cyclic = asset.rig; cyclic.bones[0].parent = 0;
        require(!pose.bind(cyclic), "Reject cyclic skeleton");
        std::cout << "Hybrid IK: real FBX, authored-pose preservation, idle anchors, moving supports, bounded stance correction, swing preservation and 30/60/120Hz head smoothing passed.\n";
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
