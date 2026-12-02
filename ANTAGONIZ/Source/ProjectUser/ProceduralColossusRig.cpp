#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include "ProceduralColossusRig.hpp"
#include "ProceduralIK.hpp"

#include <cmath>
#include <cstring>
#include <unordered_set>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>

namespace EnduranceColossus
{
namespace
{
bool finite(float value)
{
    std::uint32_t bits=0;
    std::memcpy(&bits,&value,sizeof(bits));
    return (bits&0x7f800000u)!=0x7f800000u;
}
bool finite(const glm::vec3& value)
{ return finite(value.x) && finite(value.y) && finite(value.z); }
bool finite(const glm::mat4& value)
{
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        if (!finite(value[c][r])) return false;
    return true;
}
bool near(const glm::mat4& a, const glm::mat4& b, float tolerance)
{
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        if (std::abs(a[c][r]-b[c][r])>tolerance) return false;
    return true;
}
bool below(const Colossus& asset, std::size_t bone, std::size_t ancestor)
{
    for (std::size_t guard=0;guard<asset.bones.size();++guard)
    {
        if (bone==ancestor) return true;
        const int parent=asset.bones[bone].parent;
        if (parent<0 || static_cast<std::size_t>(parent)>=bone) return false;
        bone=static_cast<std::size_t>(parent);
    }
    return false;
}
bool buildPalette(const Colossus& asset, Pose& pose)
{
    pose.palette.resize(asset.bones.size());
    for (std::size_t i=0;i<asset.bones.size();++i)
    {
        pose.palette[i]=pose.global[i]*asset.bones[i].inverseBind;
        if (!finite(pose.palette[i])) return false;
    }
    return true;
}
}

bool restPose(const Colossus& asset, Pose& pose)
{
    if (asset.cancelled || asset.bones.empty() || asset.bones.size()>255) return false;
    Pose candidate;
    candidate.global.reserve(asset.bones.size());
    for (std::size_t i=0;i<asset.bones.size();++i)
    {
        const auto& bone=asset.bones[i];
        if (bone.parent < -1 || (bone.parent>=0 && static_cast<std::size_t>(bone.parent)>=i) ||
            !finite(bone.restLocal) || !finite(bone.inverseBind)) return false;
        candidate.global.push_back(bone.parent<0 ? bone.restLocal :
            candidate.global[static_cast<std::size_t>(bone.parent)]*bone.restLocal);
        if (!finite(candidate.global.back())) return false;
    }
    if (!buildPalette(asset,candidate)) return false;
    pose=std::move(candidate);
    return true;
}

bool validateRig(const Colossus& asset, std::string& error)
{
    error.clear();
    Pose bind;
    if (!restPose(asset,bind)) { error="Invalid skeleton hierarchy or nonfinite bind transform."; return false; }
    std::unordered_set<std::string> names;
    std::size_t roots=0;
    for (std::size_t i=0;i<asset.bones.size();++i)
    {
        const auto& bone=asset.bones[i];
        roots+=bone.parent<0;
        if (bone.name.empty() || !names.insert(bone.name).second)
        { error="Bone names must be nonempty and unique."; return false; }
        if (!near(bind.palette[i],glm::mat4(1.0f),0.001f))
        { error="Inverse bind transform does not match the skeleton rest pose."; return false; }
        const float determinant=glm::determinant(glm::mat3(bone.restLocal));
        if (std::abs(bone.restLocal[0][3])+std::abs(bone.restLocal[1][3])+
            std::abs(bone.restLocal[2][3])+std::abs(bone.restLocal[3][3]-1.0f)>0.0001f ||
            !finite(determinant) || determinant<=0.0f)
        { error="Joint transforms must be affine and preserve orientation."; return false; }
    }
    if (roots!=1) { error="The colossus rig must have exactly one root."; return false; }
    for (const auto& leg:asset.legs)
    {
        const auto& j=leg.joints;
        if (j[0]>=asset.bones.size() || j[1]>=asset.bones.size() || j[2]>=asset.bones.size() ||
            j[0]==j[1] || j[1]==j[2] || j[0]==j[2] ||
            !below(asset,j[1],j[0]) || !below(asset,j[2],j[1]) ||
            !finite(leg.pole) || !finite(leg.footOffset))
        { error="Invalid quadruped leg chain or contact metadata."; return false; }
        const glm::vec3 a(bind.global[j[0]][3]),b(bind.global[j[1]][3]),c(bind.global[j[2]][3]);
        if (glm::length(b-a)<0.00001f || glm::length(c-b)<0.00001f)
        { error="A leg has a zero-length IK segment."; return false; }
    }
    return true;
}

bool solveLegPose(const Colossus& asset, std::size_t legIndex,
    const glm::vec3& ankleTarget, Pose& pose)
{
    if (legIndex>=asset.legs.size() || !finite(ankleTarget)) return false;
    Pose candidate;
    if (!restPose(asset,candidate)) return false;
    const auto& leg=asset.legs[legIndex];
    const auto& j=leg.joints;
    if (!finite(leg.pole) || !finite(leg.footOffset) ||
        j[0]>=asset.bones.size() || j[1]>=asset.bones.size() || j[2]>=asset.bones.size() ||
        j[0]==j[1] || j[1]==j[2] || j[0]==j[2] ||
        !below(asset,j[1],j[0]) || !below(asset,j[2],j[1])) return false;
    const std::array<glm::vec3,3> joints{{glm::vec3(candidate.global[j[0]][3]),
        glm::vec3(candidate.global[j[1]][3]),glm::vec3(candidate.global[j[2]][3])}};
    const float tolerance=1e-7f*(std::max)(1.0f,glm::length(joints[2]-joints[0]));
    if (glm::length2(ankleTarget-joints[2])<=tolerance*tolerance)
    { pose=std::move(candidate); return true; }
    std::array<glm::vec3,3> solved;
    if (!ProceduralIK::SolveTwoBone(joints,ankleTarget,leg.pole,solved)) return false;
    const glm::mat3 restFoot(candidate.global[j[2]]);
    const auto transformDescendants=[&](std::size_t ancestor,const glm::mat4& correction)
    {
        for (std::size_t i=ancestor;i<asset.bones.size();++i)
            if (below(asset,i,ancestor)) candidate.global[i]=correction*candidate.global[i];
    };
    const auto rotateTowards=[&](std::size_t joint,glm::vec3 from,glm::vec3 to)
    {
        if (glm::length2(from)<1e-12f || glm::length2(to)<1e-12f) return false;
        const glm::vec3 pivot(candidate.global[joint][3]);
        const glm::quat rotation=glm::rotation(glm::normalize(from),glm::normalize(to));
        const glm::mat4 correction=glm::translate(glm::mat4(1.0f),pivot)*
            glm::mat4_cast(rotation)*glm::translate(glm::mat4(1.0f),-pivot);
        transformDescendants(joint,correction);
        return true;
    };
    if (!rotateTowards(j[0],joints[1]-joints[0],solved[1]-solved[0])) return false;
    const glm::vec3 knee(candidate.global[j[1]][3]),ankle(candidate.global[j[2]][3]);
    if (!rotateTowards(j[1],ankle-knee,solved[2]-knee)) return false;
    // Keep the sole horizontal in this diagnostic, independent of shin bend.
    const glm::mat4 oldFoot=candidate.global[j[2]];
    glm::mat4 desiredFoot(restFoot);
    desiredFoot[3]=oldFoot[3];
    transformDescendants(j[2],desiredFoot*glm::inverse(oldFoot));
    if (!buildPalette(asset,candidate)) return false;
    pose=std::move(candidate);
    return true;
}
}
