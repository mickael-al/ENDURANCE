#include "ProjectUser/EnduranceCharacterColliders.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
// Previous frame path retained only as a differential benchmark reference.
int boneIndex(const Skeleton& skeleton, const char* name)
{
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
        if (skeleton.bones[i].name == name) return static_cast<int>(i);
    return -1;
}

std::vector<ClothCapsule> referenceCapsules(const Skeleton& skeleton,
    const std::vector<glm::mat4>& pose, const glm::mat4& model, float height)
{
    std::vector<ClothCapsule> result;
    const glm::mat4 sourceToWorld = model * skeleton.inverseBindTransform;
    const float scale = height / 1.70f;
    auto add = [&](const char* from, const char* to, float radius)
    {
        const int a = boneIndex(skeleton, from), b = boneIndex(skeleton, to);
        if (a < 0 || b < 0 || pose.size() != skeleton.bones.size()) return;
        ClothCapsule c;
        c.a = glm::vec3(sourceToWorld * pose[a][3]);
        c.b = glm::vec3(sourceToWorld * pose[b][3]);
        c.radius = radius * scale;
        c.response = ClothContactResponse::SeparationOnly;
        result.push_back(c);
    };
    add("J_Bip_C_Hips", "J_Bip_C_UpperChest", .105f);
    // The loose belt ends collide with the trouser envelope.
    add("J_Bip_L_UpperLeg", "J_Bip_R_UpperLeg", .135f);
    for (const char* side : {"L", "R"})
    {
        const std::string prefix = std::string("J_Bip_") + side + "_";
        add((prefix + "UpperLeg").c_str(), (prefix + "LowerLeg").c_str(), .130f);
        add((prefix + "LowerLeg").c_str(), (prefix + "Foot").c_str(), .043f);
        add((prefix + "UpperArm").c_str(), (prefix + "LowerArm").c_str(), .040f);
        add((prefix + "LowerArm").c_str(), (prefix + "Hand").c_str(), .032f);
    }
    return result;
}
void compare(const std::vector<ClothCapsule>& a, const std::vector<ClothCapsule>& b)
{
    require(a.size() == b.size(), "capsule count");
    for (std::size_t i = 0; i < a.size(); ++i)
        require(a[i].a == b[i].a && a[i].b == b[i].b &&
            a[i].radius == b[i].radius && a[i].friction == b[i].friction &&
            a[i].response == b[i].response, "exact capsule output and contact response");
}
volatile double checksum = 0.0;
template<class F> double measure(F&& function)
{
    double sum = 0.0;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < 120000; ++i)
    {
        const auto& capsules = function(i % 64);
        sum += capsules[i % capsules.size()].a.x + capsules[0].b.z;
    }
    checksum = sum;
    return std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - start).count() / 120000.0;
}
}
int main()
{
    Skeleton rig;
    for (unsigned i = 0; i < 128; ++i)
    {
        Bone b; b.name = "other_" + std::to_string(i);
        rig.bones.push_back(b);
    }
    const char* names[] = {"J_Bip_C_Hips", "J_Bip_C_UpperChest",
        "J_Bip_L_UpperLeg", "J_Bip_L_LowerLeg", "J_Bip_L_Foot",
        "J_Bip_L_UpperArm", "J_Bip_L_LowerArm", "J_Bip_L_Hand",
        "J_Bip_R_UpperLeg", "J_Bip_R_LowerLeg", "J_Bip_R_Foot",
        "J_Bip_R_UpperArm", "J_Bip_R_LowerArm", "J_Bip_R_Hand"};
    for (unsigned i = 0; i < 14; ++i) rig.bones[7 + i * 8].name = names[i];
    rig.inverseBindTransform = glm::translate(glm::mat4(1), {2, -90, 3}) *
        glm::rotate(glm::mat4(1), .7f, glm::vec3(1, 0, 0));
    std::array<std::vector<glm::mat4>, 64> poses;
    std::array<glm::mat4, 64> models;
    for (unsigned frame = 0; frame < poses.size(); ++frame)
    {
        models[frame] = glm::translate(glm::mat4(1), glm::vec3(frame, -3, 120)) *
            glm::rotate(glm::mat4(1), frame * .13f, glm::vec3(0, 1, 0)) *
            glm::scale(glm::mat4(1), glm::vec3(.01f));
        for (unsigned bone = 0; bone < rig.bones.size(); ++bone)
            poses[frame].push_back(glm::translate(glm::mat4(1),
                glm::vec3(std::sin(frame + bone), bone, std::cos(frame - bone))));
    }
    EnduranceCharacter::BodyColliders cached;
    for (float height : {1.2f, 1.7f, 2.3f})
    {
        cached.bind(rig, height);
        const ClothCapsule* storage = cached.update(poses[0], models[0]).data();
        for (unsigned frame = 0; frame < poses.size(); ++frame)
        {
            const auto& output = cached.update(poses[frame], models[frame]);
            compare(referenceCapsules(rig, poses[frame], models[frame], height), output);
            require(output.data() == storage, "stable output storage after bind");
        }
        require(cached.update({}, models[0]).empty(), "bad pose rejects stale capsules");
        compare(referenceCapsules(rig, poses[0], models[0], height), cached.update(poses[0], models[0]));
    }
    Skeleton partial = rig;
    partial.bones[7].name = "missing_hips";
    cached.bind(partial, 1.7f);
    compare(referenceCapsules(partial, poses[0], models[0], 1.7f), cached.update(poses[0], models[0]));
    cached.bind({}, 1.7f);
    require(cached.update({}, glm::mat4(1)).empty(), "empty rebind");
    cached.bind(rig, 1.7f);
    std::array<double, 7> before, after;
    const auto oldPath = [&](unsigned frame) { return referenceCapsules(rig, poses[frame], models[frame], 1.7f); };
    const auto newPath = [&](unsigned frame) -> const auto& { return cached.update(poses[frame], models[frame]); };
    for (unsigned trial = 0; trial < before.size(); ++trial)
    {
        if (trial % 2) { after[trial] = measure(newPath); before[trial] = measure(oldPath); }
        else { before[trial] = measure(oldPath); after[trial] = measure(newPath); }
    }
    std::sort(before.begin(), before.end()); std::sort(after.begin(), after.end());
    std::cout << "{\"benchmark\":\"body_colliders_128_bones\",\"baseline_us\":" << before[3]
        << ",\"optimized_us\":" << after[3] << ",\"exact_output\":true}\n";
}
