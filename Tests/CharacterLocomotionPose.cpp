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
    const auto clearances = pose.diagnostics().footClearance;
    for (unsigned side = 0; side < 2; ++side)
        require(clearances[side] >= .02f && clearances[side] <= .14f,
            "Published ankle-to-sole clearance is not in normalized world metres");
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
        {
            require(glm::length(pose.diagnostics().feetWorld[i] - glm::vec3(platform * glm::vec4(platformFeet[i], 1))) < .003f,
                "Idle locks follow platform translation and rotation");
            require(std::abs(pose.diagnostics().footClearance[i] - clearances[i]) < .0001f,
                "Moving support height leaked into ankle-to-sole clearance used for footstep positioning");
        }
    }
}
void idleStanceReplant(const Asset& asset, bool sloped = false)
{
    // A Landing->Idle blend can move the authored footprint by tens of
    // centimetres without lifting it first. The old lock must visibly release,
    // not silently acquire a new anchor while still reported as planted.
    LocomotionPose pose; require(pose.bind(asset.rig), "Bind idle stance transition");
    auto state = grounded();
    if (sloped)
    {
        state.groundNormal = state.support.normal = glm::normalize(glm::vec3(-.15f, 1, 0));
        for (auto& foot : state.footProbes) foot.surface = state.support;
    }
    require(pose.update(asset.base, state, asset.model, 0), "Acquire initial stance anchors");
    require(pose.diagnostics().planted[0] && pose.diagnostics().planted[1],
        "Stance regression requires initial planted feet");
    const auto originalSequence = pose.diagnostics().footfallSequence;
    const auto originalFeet = pose.diagnostics().feetWorld;
    auto previous = pose.diagnostics();
    auto previousAnchors = pose.footProbeAnchors();
    std::array<bool, 2> released{{false, false}}, replanted{{false, false}};
    const int hips = asset.bone("J_Bip_C_Hips");
    for (int frame = 1; frame <= 150; ++frame)
    {
        const float shift = .30f * (std::min)(1.0f, frame / 30.0f);
        const auto base = asset.shiftSubtree(hips, {shift, 0, 0});
        require(pose.update(base, state, asset.model, 1.0f / 60), "Blend to a different idle footprint");
        const auto& current = pose.diagnostics();
        const auto anchors = pose.footProbeAnchors();
        for (int side = 0; side < 2; ++side)
        {
            const glm::vec3 delta = current.feetWorld[side] - previous.feetWorld[side];
            require(glm::length(glm::vec2(delta.x, delta.z)) < .08f,
                "Idle anchor release snapped a foot instead of easing its correction");
            if (previous.planted[side] && current.planted[side])
                require(anchors[side].id == previousAnchors[side].id &&
                    glm::length(anchors[side].localPoint - previousAnchors[side].localPoint) < .0001f,
                    "An idle anchor was replaced while the foot remained continuously planted");
            if (!current.planted[side]) released[side] = true;
            if (released[side] && !previous.planted[side] && current.planted[side])
            {
                replanted[side] = true;
                require(current.footfallSequence > previous.footfallSequence,
                    "Reacquiring an idle anchor did not publish a new contact event");
            }
            if (current.planted[side])
                require(std::abs(glm::dot(anchors[side].localPoint - state.support.point,
                    state.support.normal)) < .0001f,
                    "An idle replant retained an off-plane height after its horizontal release correction");
            require(current.footImpact[side] == 0.0f,
                "Idle replant generated a running foot-impact pulse");
        }
        asset.check(pose);
        previous = current; previousAnchors = anchors;
    }
    require(released[0] && released[1] && replanted[0] && replanted[1] &&
        pose.diagnostics().planted[0] && pose.diagnostics().planted[1] &&
        pose.diagnostics().footfallSequence > originalSequence,
        "Changed idle stance did not release and eventually reacquire both stable anchors");
    const auto settledFeet = pose.diagnostics().feetWorld;
    const auto settledSequence = pose.diagnostics().footfallSequence;
    const auto finalBase = asset.shiftSubtree(hips, {.30f, 0, 0});
    for (int side = 0; side < 2; ++side)
    {
        const auto authored = asset.world(finalBase, asset.bone(side ? "J_Bip_R_Foot" : "J_Bip_L_Foot"));
        const auto offset = settledFeet[side] - authored;
        const auto moved = settledFeet[side] - originalFeet[side];
        require(glm::length(glm::vec2(offset.x, offset.z)) < .16f &&
            glm::length(glm::vec2(moved.x, moved.z)) > .14f,
            "Replanted idle foot remained attached to its obsolete footprint");
    }
    for (int frame = 0; frame < 120; ++frame)
    {
        const auto base = asset.shiftSubtree(hips, {.30f + .006f * std::sin(frame * .07f), 0, 0});
        require(pose.update(base, state, asset.model, 1.0f / 60), "Hold new stance during breathing");
        for (int side = 0; side < 2; ++side)
            require(pose.diagnostics().planted[side] &&
                glm::length(pose.diagnostics().feetWorld[side] - settledFeet[side]) < .003f,
                "New idle anchor slipped after the transition settled");
        require(pose.diagnostics().footfallSequence == settledSequence,
            "Small idle breathing repeatedly reacquired the same anchor");
        asset.check(pose);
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
void checkTorsoLean(const Asset& asset, const LocomotionPose& pose,
    const glm::mat4& actor, glm::vec3 forward, float degrees)
{
    const int head = asset.bone("J_Bip_C_Head"), hips = asset.bone("J_Bip_C_Hips");
    const glm::mat4 toWorld = actor * asset.rig.inverseBindTransform;
    const glm::mat3 delta = glm::mat3(toWorld * pose.pose()[head]) *
        glm::inverse(glm::mat3(toWorld * asset.base[head]));
    const auto leanedUp = glm::normalize(delta * glm::vec3(0, 1, 0));
    const float angle = glm::radians(degrees);
    require(glm::length(leanedUp - (glm::vec3(0, std::cos(angle), 0) + forward * std::sin(angle))) < .0001f,
        "Torso chain must add the total requested forward angle, not one angle per bone or backward");
    for (std::size_t bone = 0; bone < asset.base.size(); ++bone)
    {
        bool leg = false;
        for (int parent = int(bone); parent >= 0; parent = asset.rig.bones[parent].parent)
            leg |= parent == asset.bone("J_Bip_L_UpperLeg") || parent == asset.bone("J_Bip_R_UpperLeg");
        if (leg || int(bone) == hips)
            require(difference(pose.pose()[bone], asset.base[bone]) < .002f,
                "Additional torso lean modified the pelvis, legs or feet");
        const int parent = asset.rig.bones[bone].parent;
        if (parent >= 0)
        {
            const float before = glm::length(glm::vec3(toWorld * (asset.base[bone][3] - asset.base[parent][3])));
            const float after = glm::length(glm::vec3(toWorld * (pose.pose()[bone][3] - pose.pose()[parent][3])));
            require(std::abs(before - after) < .0001f, "Torso lean stretched a bone or detached a hair descendant");
        }
    }
    asset.check(pose);
}
void sprintLean(const Asset& asset)
{
    auto state = grounded(); state.relativeVelocity = state.velocity = {0, 0, 40};
    for (auto& foot : state.footProbes) foot.valid = false; // Isolate the torso layer from ground IK.
    const auto advance = [&](LocomotionPose& pose, const LocomotionState& movement, float seconds, int rate)
    {
        for (int frame = 0; frame < int(std::round(seconds * rate)); ++frame)
            require(pose.update(asset.base, movement, asset.model, 1.0f / rate), "Sprint lean update");
        asset.check(pose);
    };
    const auto make = [&](float seconds, int rate)
    {
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind sprint torso layer");
        pose.setSprintLeanEnabled(true); advance(pose, state, seconds, rate);
        return pose;
    };
    const int head = asset.bone("J_Bip_C_Head");
    const auto full = make(2, 120);
    require(std::abs(full.diagnostics().sprintLeanDegrees - 8) < .001f, "Vmax must reach the requested eight-degree lean");
    checkTorsoLean(asset, full, asset.model, {0, 0, 1}, 8);
    require(asset.world(full.pose(), head).z > asset.world(asset.base, head).z + .01f,
        "The torso must actually move forward above the hips");
    const auto thirty = make(.5f, 30), sixty = make(.5f, 60), oneTwenty = make(.5f, 120);
    require(difference(thirty.pose()[head], oneTwenty.pose()[head]) < .002f &&
        difference(sixty.pose()[head], oneTwenty.pose()[head]) < .002f,
        "Sprint lean smoothing depends on render rate");
    require(thirty.diagnostics().sprintLeanDegrees < full.diagnostics().sprintLeanDegrees,
        "Sprint lean snapped immediately to its target");

    LocomotionPose rotated; require(rotated.bind(asset.rig), "Bind turned sprint");
    rotated.setSprintLeanEnabled(true);
    auto turned = state; turned.forward = {1, 0, 0}; turned.relativeVelocity = turned.velocity = {40, 0, 0};
    const auto turnedActor = glm::rotate(glm::mat4(1), glm::radians(90.0f), {0, 1, 0}) * asset.model;
    for (int frame = 0; frame < 240; ++frame)
        require(rotated.update(asset.base, turned, turnedActor, 1.0f / 120), "Turned sprint update");
    checkTorsoLean(asset, rotated, turnedActor, turned.forward, 8);

    for (const float speed : {0.0f, 25.0f, 32.5f})
    {
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind sprint speed progression");
        pose.setSprintLeanEnabled(true);
        auto movement = state; movement.relativeVelocity = movement.velocity = {0, 0, speed};
        advance(pose, movement, 2, 60);
        require(std::abs(pose.diagnostics().sprintLeanDegrees - (speed > 25 ? 4.0f : 0.0f)) < .001f,
            "Torso lean must progress only across the final 25-to-40 m/s sprint stage");
        if (speed <= 25) unchanged(asset, pose, asset.base);
    }
    for (int exit = 0; exit < 5; ++exit)
    {
        auto pose = make(2, 120);
        auto movement = state;
        if (exit == 0) movement.braking = true;
        if (exit == 1) { movement.grounded = false; movement.mode = LocomotionMode::Airborne; }
        if (exit == 2) movement.relativeVelocity = movement.velocity = glm::vec3(0);
        if (exit == 3) pose.setSprintLeanEnabled(false);
        if (exit == 4) movement.waitingForCollision = true;
        advance(pose, movement, .05f, 120);
        require(pose.diagnostics().sprintLeanDegrees > 0 && pose.diagnostics().sprintLeanDegrees < 6,
            "Leaving sprint must smoothly release the lean rather than snapping or retaining it");
        advance(pose, movement, 2, 120);
        require(pose.diagnostics().sprintLeanDegrees < .001f, "Idle, braking and airborne poses must release sprint lean");
        unchanged(asset, pose, asset.base);
    }
    auto reset = make(2, 120);
    require(reset.update(asset.base, state, asset.model, 0, true), "Teleport resets sprint lean");
    require(reset.diagnostics().sprintLeanDegrees == 0, "Teleport retained old sprint lean state");
    unchanged(asset, reset, asset.base);

    auto fallbackRig = asset.rig;
    fallbackRig.bones[asset.bone("J_Bip_C_Chest")].name = "NoChest";
    fallbackRig.bones[asset.bone("J_Bip_C_UpperChest")].name = "NoUpperChest";
    LocomotionPose fallback; require(fallback.bind(fallbackRig), "Spine-only rig may bind sprint lean");
    fallback.setSprintLeanEnabled(true); advance(fallback, state, 2, 60);
    checkTorsoLean(asset, fallback, asset.model, {0, 0, 1}, 8);
    fallbackRig.bones[asset.bone("J_Bip_C_Spine")].name = "NoSpine";
    require(fallback.bind(fallbackRig), "Missing optional torso chain must not prevent normal animation");
    fallback.setSprintLeanEnabled(true); advance(fallback, state, 2, 60);
    require(fallback.diagnostics().sprintLeanDegrees == 0, "No torso chain must report no applied lean");
    unchanged(asset, fallback, asset.base);
}
void landingLean(const Asset& asset)
{
    auto state = grounded(); state.grounded = false; state.spawnPending = false;
    state.mode = LocomotionMode::Airborne; state.relativeVelocity = state.velocity = {0, -30, 40};
    for (auto& foot : state.footProbes) foot.valid = false;
    const auto advance = [&](LocomotionPose& pose, const LocomotionState& movement, float seconds, int rate)
    {
        for (int frame = 0; frame < int(std::round(seconds * rate)); ++frame)
            require(pose.update(asset.base, movement, asset.model, 1.0f / rate), "Landing lean update");
        asset.check(pose);
    };
    const auto make = [&](float seconds, int rate)
    {
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind landing preparation layer");
        pose.setLandingLeanEnabled(true); advance(pose, state, seconds, rate);
        return pose;
    };
    const auto full = make(2, 120);
    require(std::abs(full.diagnostics().landingLeanDegrees - 8) < .001f &&
        full.diagnostics().sprintLeanDegrees == 0,
        "Fast landing preparation must reach eight backward degrees without introducing sprint lean");
    checkTorsoLean(asset, full, asset.model, state.forward, -8);
    const int head = asset.bone("J_Bip_C_Head");
    const auto thirty = make(.5f, 30), sixty = make(.5f, 60), oneTwenty = make(.5f, 120);
    require(difference(thirty.pose()[head], oneTwenty.pose()[head]) < .002f &&
        difference(sixty.pose()[head], oneTwenty.pose()[head]) < .002f,
        "Landing preparation lean smoothing depends on render rate");
    const auto first = make(1.0f / 120, 120);
    require(first.diagnostics().landingLeanDegrees > 0 && first.diagnostics().landingLeanDegrees < .8f,
        "Landing preparation snapped immediately to full lean");

    for (const float speed : {0.0f, 4.0f, 20.0f, 40.0f, 80.0f})
    {
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind landing speed scaling");
        pose.setLandingLeanEnabled(true);
        auto movement = state; movement.relativeVelocity = movement.velocity = {0, -1000, speed};
        advance(pose, movement, 2, 60);
        const float expected = 8 * (std::min)(speed / 40, 1.0f);
        require(std::abs(pose.diagnostics().landingLeanDegrees - expected) < .001f,
            "Landing lean must scale with horizontal speed only and remain capped at eight backward degrees");
        checkTorsoLean(asset, pose, asset.model, movement.forward, -expected);
        if (speed == 0) unchanged(asset, pose, asset.base);
    }

    // Airborne travel is world-space momentum; an old support-relative value
    // must not hide the preparation tilt after leaving a moving platform.
    auto airborne = state; airborne.relativeVelocity = glm::vec3(0);
    LocomotionPose worldSpeed; require(worldSpeed.bind(asset.rig), "Bind world-space landing velocity");
    worldSpeed.setLandingLeanEnabled(true); advance(worldSpeed, airborne, 2, 60);
    checkTorsoLean(asset, worldSpeed, asset.model, airborne.forward, -8);
    for (const auto values : {glm::vec2(0, 0), glm::vec2(3, 3), glm::vec2(-5, 0),
        glm::vec2(100, 10), glm::vec2(std::numeric_limits<float>::quiet_NaN(), 8)})
    {
        LocomotionPose configured; require(configured.bind(asset.rig), "Bind configurable landing tilt");
        configured.settings.landingLeanDegrees = values.x;
        configured.setLandingLeanEnabled(true); advance(configured, state, 2, 60);
        const float expected = values.y;
        require(std::abs(configured.diagnostics().landingLeanDegrees - expected) < .001f,
            "Landing tilt settings must remain configurable with finite bounded fallback");
        checkTorsoLean(asset, configured, asset.model, state.forward, -expected);
    }

    LocomotionPose rotated; require(rotated.bind(asset.rig), "Bind turned landing");
    rotated.setLandingLeanEnabled(true);
    auto turned = state; turned.forward = {1, 0, 0}; turned.relativeVelocity = turned.velocity = {40, -30, 0};
    const auto turnedActor = glm::rotate(glm::mat4(1), glm::radians(90.0f), {0, 1, 0}) * asset.model;
    for (int frame = 0; frame < 240; ++frame)
        require(rotated.update(asset.base, turned, turnedActor, 1.0f / 120), "Turned landing update");
    checkTorsoLean(asset, rotated, turnedActor, turned.forward, -8);

    for (int exit = 0; exit < 7; ++exit)
    {
        auto pose = make(2, 120); auto movement = state;
        if (exit == 0) { movement.grounded = true; movement.mode = LocomotionMode::Grounded; }
        if (exit == 1) movement.waitingForCollision = true;
        if (exit == 2) movement.spawnPending = true;
        if (exit == 3) movement.mode = LocomotionMode::Hanging;
        if (exit == 4) movement.relativeVelocity.y = movement.velocity.y = 10;
        if (exit == 5) pose.setLandingLeanEnabled(false);
        if (exit == 6) movement.relativeVelocity = movement.velocity = {0, -30, 0};
        advance(pose, movement, .05f, 120);
        require(pose.diagnostics().landingLeanDegrees > 0 && pose.diagnostics().landingLeanDegrees < 6,
            "Leaving landing preparation must smoothly release the previous lean");
        advance(pose, movement, 2, 120);
        require(pose.diagnostics().landingLeanDegrees < .001f,
            "Ground contact, disabled preparation, ascent, zero speed or invalid motion retained landing lean");
        unchanged(asset, pose, asset.base);
    }
    auto reset = make(2, 120);
    require(reset.update(asset.base, state, asset.model, 0, true), "Teleport resets landing lean");
    require(reset.diagnostics().landingLeanDegrees == 0 && reset.diagnostics().sprintLeanDegrees == 0,
        "Teleport retained old torso lean state");
    unchanged(asset, reset, asset.base);

    // Both switches may be set around an animation transition, but physical
    // states are exclusive. The signed angle must cross smoothly from +8 to -8.
    LocomotionPose transition; require(transition.bind(asset.rig), "Bind sprint and landing transition");
    transition.setSprintLeanEnabled(true); transition.setLandingLeanEnabled(true);
    auto running = state; running.grounded = true; running.mode = LocomotionMode::Grounded;
    running.relativeVelocity = running.velocity = {0, 0, 40};
    advance(transition, running, 2, 120);
    require(std::abs(transition.diagnostics().sprintLeanDegrees - 8) < .001f &&
        transition.diagnostics().landingLeanDegrees == 0, "Sprint must exclude the landing lean target");
    float previousAngle = 8;
    for (const auto movement : {state, running})
    {
        for (int frame = 0; frame < 240; ++frame)
        {
            advance(transition, movement, 1.0f / 120, 120);
            const float total = transition.diagnostics().sprintLeanDegrees - transition.diagnostics().landingLeanDegrees;
            require(std::abs(total) <= 8.001f && std::abs(total - previousAngle) < 1.3f,
                "Sprint and landing smoothing exceeded the signed angle bound or snapped across neutral");
            previousAngle = total;
            checkTorsoLean(asset, transition, asset.model, movement.forward, total);
        }
        checkTorsoLean(asset, transition, asset.model, movement.forward, movement.grounded ? 8 : -8);
    }

    auto fallbackRig = asset.rig;
    fallbackRig.bones[asset.bone("J_Bip_C_Chest")].name = "NoChest";
    fallbackRig.bones[asset.bone("J_Bip_C_UpperChest")].name = "NoUpperChest";
    LocomotionPose fallback; require(fallback.bind(fallbackRig), "Spine-only rig may bind landing lean");
    fallback.setLandingLeanEnabled(true); advance(fallback, state, 2, 60);
    checkTorsoLean(asset, fallback, asset.model, state.forward, -8);
    fallbackRig.bones[asset.bone("J_Bip_C_Spine")].name = "NoSpine";
    require(fallback.bind(fallbackRig), "Missing optional torso chain may still play landing animation");
    fallback.setLandingLeanEnabled(true); advance(fallback, state, 2, 60);
    require(fallback.diagnostics().landingLeanDegrees == 0, "No torso chain must report no applied landing lean");
    unchanged(asset, fallback, asset.base);
}

}
int main(int argc, char** argv)
{
    try
    {
        const Asset asset(argc > 1 ? argv[1] : "ENDURANCE/Ressources/Model/Character/Endurance.fbx");
        authoredPreservation(asset); idleAnchors(asset); idleStanceReplant(asset); idleStanceReplant(asset, true); movingContact(asset); headSmoothing(asset); sprintLean(asset); landingLean(asset);
        LocomotionPose pose; require(pose.bind(asset.rig), "Bind validation rig");
        auto state = grounded();
        auto invalid = asset.base; invalid[0][0][0] = std::numeric_limits<float>::quiet_NaN();
        require(!pose.update(invalid, state, asset.model, .01f), "Reject invalid authored matrix");
        require(!pose.update(asset.base, state, glm::mat4(0), .01f), "Reject singular actor transform");
        state.velocity.x = std::numeric_limits<float>::infinity();
        require(!pose.update(asset.base, state, asset.model, .01f), "Reject invalid movement velocity");
        auto cyclic = asset.rig; cyclic.bones[0].parent = 0;
        require(!pose.bind(cyclic), "Reject cyclic skeleton");
        std::cout << "Hybrid IK: real FBX, authored-pose preservation, idle anchors/replant transitions, moving supports, bounded stance correction, swing preservation, additive sprint/landing torso lean and 30/60/120Hz smoothing passed.\n";
    }
    catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
