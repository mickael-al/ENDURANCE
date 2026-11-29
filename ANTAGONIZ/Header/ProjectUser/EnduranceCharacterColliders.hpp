#pragma once

#include "ShapeBufferSkeleton.hpp"
#include "Physics/ClothSimulation.hpp"
#include <vector>

namespace EnduranceCharacter
{
// Body envelope used by the belt. Resolve names once when the rig is bound;
// frame updates only transform the ten capsule endpoints into world space.
// This render-thread snapshot is copied by SkinnedCloth before worker use.
class BodyColliders
{
public:
    void bind(const Skeleton& skeleton, float heightMetres)
    {
        m_bindings.clear();
        m_boneCount = skeleton.bones.size();
        m_inverseBind = skeleton.inverseBindTransform;
        struct Spec { const char* from; const char* to; float radius; };
        static constexpr Spec specs[] = {
            {"J_Bip_C_Hips", "J_Bip_C_UpperChest", .105f},
            // Loose belt ends collide with the trouser envelope.
            {"J_Bip_L_UpperLeg", "J_Bip_R_UpperLeg", .135f},
            {"J_Bip_L_UpperLeg", "J_Bip_L_LowerLeg", .130f},
            {"J_Bip_L_LowerLeg", "J_Bip_L_Foot", .043f},
            {"J_Bip_L_UpperArm", "J_Bip_L_LowerArm", .040f},
            {"J_Bip_L_LowerArm", "J_Bip_L_Hand", .032f},
            {"J_Bip_R_UpperLeg", "J_Bip_R_LowerLeg", .130f},
            {"J_Bip_R_LowerLeg", "J_Bip_R_Foot", .043f},
            {"J_Bip_R_UpperArm", "J_Bip_R_LowerArm", .040f},
            {"J_Bip_R_LowerArm", "J_Bip_R_Hand", .032f}
        };
        const auto find = [&](const char* name) {
            for (std::size_t i = 0; i < m_boneCount; ++i)
                if (skeleton.bones[i].name == name) return i;
            return m_boneCount;
        };
        const float scale = heightMetres / 1.70f;
        m_bindings.reserve(10);
        for (const auto& spec : specs)
        {
            const auto a = find(spec.from), b = find(spec.to);
            if (a < m_boneCount && b < m_boneCount)
                m_bindings.push_back({a, b, spec.radius * scale});
        }
        m_capsules.resize(m_bindings.size());
    }

    const std::vector<ClothCapsule>& update(const std::vector<glm::mat4>& pose,
        const glm::mat4& model)
    {
        if (pose.size() != m_boneCount) { m_capsules.clear(); return m_capsules; }
        m_capsules.resize(m_bindings.size());
        const glm::mat4 sourceToWorld = model * m_inverseBind;
        for (std::size_t i = 0; i < m_bindings.size(); ++i)
        {
            const auto& binding = m_bindings[i];
            auto& capsule = m_capsules[i];
            capsule.a = glm::vec3(sourceToWorld * pose[binding.a][3]);
            capsule.b = glm::vec3(sourceToWorld * pose[binding.b][3]);
            capsule.radius = binding.radius;
            capsule.response = ClothContactResponse::SeparationOnly;
        }
        return m_capsules;
    }

private:
    struct Binding { std::size_t a, b; float radius; };
    std::size_t m_boneCount = 0;
    glm::mat4 m_inverseBind{1.0f};
    std::vector<Binding> m_bindings;
    std::vector<ClothCapsule> m_capsules;
};
}
