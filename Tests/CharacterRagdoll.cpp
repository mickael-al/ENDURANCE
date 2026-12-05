#include "ProjectUser/EnduranceCharacterRagdoll.hpp"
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
void require(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); }
float difference(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b)
{
    require(a.size() == b.size(), "Pose sizes differ");
    float result = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
            result = (std::max)(result, std::abs(a[i][c][r] - b[i][c][r]));
    return result;
}
struct Asset
{
    Skeleton rig;
    std::vector<glm::mat4> base;
    glm::mat4 model{1};
    explicit Asset(const char* path)
    {
        const auto data = Ge::ModelManager::loadFBXSkinnedData(rig, path, false);
        require(!rig.bones.empty() && !data.meshMetadata.empty(), "Actual animated character imports");
        std::vector<AssetMeshView> views;
        for (std::size_t i = 0; i < data.meshVertexList.size(); ++i)
            views.push_back({classify(data.meshMetadata[i].meshName, data.meshMetadata[i].materialName), &data.meshVertexList[i]});
        const auto norm = normalizeCharacter(views, rig.bindTransform, 1.7f);
        require(norm.valid, "Actual character normalizes to metres");
        model = norm.meshToCharacter;
        for (const auto& bone : rig.bones) base.push_back(bone.bindPose);
    }
    glm::vec3 point(const std::vector<glm::mat4>& pose, std::size_t bone) const
    { return glm::vec3(model * rig.inverseBindTransform * pose[bone][3]); }
    void check(const RagdollPose& pose) const
    {
        require(pose.pose().size() == base.size(), "All character bones are published");
        for (std::size_t i = 0; i < base.size(); ++i)
        {
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
                require(std::isfinite(pose.pose()[i][c][r]), "Finite articulated matrices");
            const int parent = rig.bones[i].parent;
            if (parent < 0) continue;
            const float length = glm::length(point(base, i) - point(base, parent));
            require(std::abs(glm::length(point(pose.pose(), i) - point(pose.pose(), parent)) - length) < .0003f,
                "Hierarchy reconstruction preserves all limb, finger and hair segment lengths");
        }
        require(pose.diagnostics().maximumJointAngle <= glm::radians(75.01f), "Anatomical joint limits are bounded");
    }
    std::vector<glm::mat4> bentAuthoredPose() const
    {
        auto result = base;
        for (const char* name : {"J_Bip_L_LowerLeg", "J_Bip_R_LowerArm"})
        {
            int bone = -1;
            for (std::size_t i = 0; i < rig.bones.size(); ++i)
                if (rig.bones[i].name == name) { bone = int(i); break; }
            require(bone >= 0, "Bending test joint exists");
            const auto pivot = glm::vec3(base[bone][3]);
            const glm::vec3 axis = std::strstr(name, "LowerLeg") ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
            const auto rotate = glm::translate(glm::mat4(1), pivot) *
                glm::rotate(glm::mat4(1), .6f, axis) * glm::translate(glm::mat4(1), -pivot);
            for (std::size_t i = 0; i < rig.bones.size(); ++i)
                for (int p = int(i); p >= 0; p = rig.bones[p].parent)
                    if (p == bone) { result[i] = rotate * result[i]; break; }
        }
        return result;
    }
};

void inactiveAndRecovery(const Asset& asset)
{
    RagdollPose rag;
    require(!rag.update({}, glm::mat4(1), {}, .02f, 0), "Inactive update needs no pose and does no work");
    require(rag.bind(asset.rig), "Actual character has sufficient articulated joints");
    require(rag.diagnostics().joints == 13, "Both arms, legs, ankles and spine are articulated");
    require(!rag.active(), "Binding does not activate simulation");
    require(rag.launch(asset.base, asset.model, {25, 18, 8}), "Launch character");
    require(difference(rag.pose(), asset.base) == 0, "Launch starts from supplied pose without a pop");
    for (int i = 0; i < 90; ++i)
    {
        require(rag.update(asset.base, asset.model, {25, 18 - i * .2f, 8}, 1.0f / 60, 0), "Advance physical airborne pose");
        asset.check(rag);
    }
    require(difference(rag.pose(), asset.base) > 2, "Impulse visibly rotates the skeleton");
    const auto frozen = rag.pose();
    require(rag.update(asset.base, asset.model, {25, 0, 8}, 0, 0), "Zero delta time accepts current pose");
    require(rag.diagnostics().substeps == 0 && difference(frozen, rag.pose()) < .0001f,
        "Paused physics does not advance or twitch");
    require(!rag.update(asset.base, asset.model, {}, std::numeric_limits<float>::quiet_NaN(), 0), "Reject NaN delta time");
    require(!rag.update(asset.base, asset.model, {}, -1, 0), "Reject negative delta time");
    require(difference(frozen, rag.pose()) < .0001f, "Invalid update leaves visible pose intact");
    const auto landing = asset.bentAuthoredPose();
    for (int i = 1; i < 60; ++i)
    {
        require(rag.update(landing, asset.model, {25, -5, 8}, 1.0f / 120, i / 60.0f), "Blend to a different authored landing pose");
        asset.check(rag);
    }
    require(rag.update(landing, asset.model, {}, 0, 1), "Explicit recovery completes even while physics is paused");
    require(!rag.active(), "Recovered ragdoll shuts off");
    require(std::memcmp(rag.pose().data(), landing.data(), landing.size() * sizeof(glm::mat4)) == 0,
        "Recovery returns the exact authored matrices, without accumulated numerical error");
    require(!rag.update({}, glm::mat4(1), {}, .02f, 0), "After recovery the inactive path is immediate");
    require(rag.launch(asset.base, asset.model, {0, 10, -20}), "Another impact reuses the already bound solver");
    require(rag.update(asset.base, asset.model, {}, 10, 0), "Handle a long frame");
    require(rag.diagnostics().substeps <= 12, "Frame hitch cannot create an unbounded physics catch-up");
    asset.check(rag);
    rag.reset();
    require(!rag.active() && rag.diagnostics().substeps == 0, "Respawn reset disables the solver immediately");
    require(rag.launch(landing, asset.model, {-15, 20, 3}), "Launch can start from an already bent authored pose");
    for (int i = 0; i < 120; ++i)
    {
        require(rag.update(landing, asset.model, {-15, -3, 3}, 1.0f / 120, 0), "Advance a non-rest launch");
        asset.check(rag);
    }
}

std::vector<glm::mat4> simulate(const Asset& asset, int fps, glm::vec3 translation = glm::vec3(0), float impulseSign = 1)
{
    RagdollPose rag;
    require(rag.bind(asset.rig), "Bind deterministic run");
    const auto actor = glm::translate(glm::mat4(1), translation) * asset.model;
    require(rag.launch(asset.base, actor, {22 * impulseSign, 17, 7}), "Launch deterministic run");
    for (int i = 0; i < fps; ++i)
        require(rag.update(asset.base, actor, {22, -9, 7}, 1.0f / fps, 0), "Advance deterministic run");
    asset.check(rag);
    return rag.pose();
}

void invalidRig(const Asset& asset)
{
    RagdollPose rag;
    Skeleton empty;
    require(!rag.bind(empty) && !rag.active(), "Empty rig is rejected");
    auto invalid = asset.rig;
    invalid.bones[0].parent = 0;
    require(!rag.bind(invalid), "Cyclic rig is rejected rather than traversed forever");
    require(!rag.launch(asset.base, asset.model, {10, 10, 0}), "A failed bind cannot launch");
    require(rag.bind(asset.rig), "Valid rig can bind after failure");
    require(!rag.launch(asset.base, glm::mat4(0), {10, 10, 0}), "A singular actor basis cannot launch");
    require(!rag.launch({}, asset.model, {10, 10, 0}), "Mismatching pose is rejected");
}

void actorOrientation(const Asset& asset)
{
    RagdollPose rag;
    require(rag.bind(asset.rig) && rag.launch(asset.base, asset.model, {22, 17, 7}), "Launch orientation test");
    for (unsigned i = 0; i < 30; ++i) rag.update(asset.base, asset.model, {22, -9, 7}, 1.0f / 60, 0);
    const auto previous = rag.pose();
    const auto turn = glm::rotate(glm::mat4(1), glm::radians(135.0f), {0, 1, 0});
    const auto newActor = turn * asset.model;
    require(rag.update(asset.base, newActor, {22, -9, 7}, 0, 0), "Reproject a changed actor heading without advancing physics");
    int hips = -1;
    for (std::size_t i = 0; i < asset.rig.bones.size(); ++i)
        if (asset.rig.bones[i].name == "J_Bip_C_Hips") hips = int(i);
    require(hips >= 0, "Orientation test finds the hips");
    const auto oldBasis = asset.model * asset.rig.inverseBindTransform;
    const auto newBasis = newActor * asset.rig.inverseBindTransform;
    const glm::vec3 oldPivot(oldBasis * previous[hips][3]);
    const glm::vec3 newPivot(newBasis * rag.pose()[hips][3]);
    for (std::size_t i = 0; i < asset.rig.bones.size(); ++i)
        for (int ancestor = int(i); ancestor >= 0; ancestor = asset.rig.bones[ancestor].parent)
            if (ancestor == hips)
            {
                const glm::vec3 before = glm::vec3(oldBasis * previous[i][3]) - oldPivot;
                const glm::vec3 after = glm::vec3(newBasis * rag.pose()[i][3]) - newPivot;
                require(glm::length(before - after) < .0003f,
                    "Actor yaw cannot rotate the airborne physical body a second time");
                break;
            }
    const auto stable = rag.pose();
    require(rag.update(asset.base, newActor, {22, -9, 7}, 0, 0), "Repeat a paused reprojected frame");
    require(difference(stable, rag.pose()) < .0001f, "Paused actor basis is stable on repeated frames");
    require(rag.update(asset.base, newActor, {}, 0, 1) && difference(rag.pose(), asset.base) == 0,
        "Recovery follows the new actor heading exactly");
}

void timing(const Asset& asset)
{
    // Informational only: no environment-dependent performance assertion.
    RagdollPose rag;
    require(rag.bind(asset.rig) && rag.launch(asset.base, asset.model, {22, 17, 7}), "Bind timing run");
    for (unsigned i = 0; i < 32; ++i) rag.update(asset.base, asset.model, {22, -9, 7}, 1.0f / 60, 0);
    const auto begin = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < 1200; ++i) rag.update(asset.base, asset.model, {22, -9, 7}, 1.0f / 60, 0);
    const auto end = std::chrono::steady_clock::now();
    const double microseconds = std::chrono::duration<double, std::micro>(end - begin).count() / 1200;
    std::cout << "Active airborne pose CPU: " << microseconds << " us/frame at 60 fps (informational).\n";
}
}

int main()
{
    try
    {
        Asset asset("ENDURANCE/Ressources/Model/Character/Endurance.fbx");
        inactiveAndRecovery(asset);
        const auto at120 = simulate(asset, 120);
        require(difference(at120, simulate(asset, 60)) < .0002f, "Fixed-step articulation agrees at 60 and 120 fps");
        require(difference(at120, simulate(asset, 30)) < .0002f, "Fixed-step articulation agrees at 30 and 120 fps");
        require(difference(at120, simulate(asset, 120, {100000000, -300000000, 900000000})) < .0002f,
            "Distant world translation cannot corrupt skeletal impulse precision");
        require(difference(at120, simulate(asset, 120, {}, -1)) > 1, "Impulse direction determines the tumble");
        invalidRig(asset);
        actorOrientation(asset);
        timing(asset);
        std::cout << "Character airborne ragdoll: all checks passed (actual FBX, 13 joints).\n";
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
