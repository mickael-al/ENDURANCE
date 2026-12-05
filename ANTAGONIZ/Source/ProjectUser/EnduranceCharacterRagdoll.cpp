#include "EnduranceCharacterRagdoll.hpp"
#include "ShapeBufferSkeleton.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>

namespace EnduranceCharacter
{
namespace
{
constexpr float FixedStep = 1.0f / 120.0f;
constexpr unsigned MaximumSteps = 12;
bool finite(float v)
{
    std::uint32_t bits; std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
bool finite(const glm::mat4& m)
{
    for (unsigned c = 0; c < 4; ++c)
        for (unsigned r = 0; r < 4; ++r) if (!finite(m[c][r])) return false;
    return true;
}
glm::vec3 limited(glm::vec3 v, float maximum)
{
    const float squared = glm::dot(v, v);
    if (!finite(squared)) return glm::vec3(0);
    return squared > maximum * maximum ? v * (maximum / std::sqrt(squared)) : v;
}
bool split(const glm::mat4& matrix, glm::vec3& position, glm::quat& rotation, glm::vec3& scale)
{
    if (!finite(matrix)) return false;
    glm::mat3 axes(matrix);
    for (unsigned i = 0; i < 3; ++i)
    {
        scale[i] = glm::length(axes[i]);
        if (!finite(scale[i]) || scale[i] < 1.e-7f) return false;
        axes[i] /= scale[i];
    }
    if (glm::determinant(axes) < 0) { axes[0] = -axes[0]; scale.x = -scale.x; }
    rotation = glm::normalize(glm::quat_cast(axes));
    position = glm::vec3(matrix[3]);
    return finite(glm::vec3(rotation.x, rotation.y, rotation.z)) && finite(rotation.w);
}
glm::quat rotation(const glm::mat4& matrix)
{
    glm::vec3 position, scale; glm::quat result(1, 0, 0, 0);
    split(matrix, position, result, scale);
    return result;
}
glm::vec3 rotationVector(glm::quat q)
{
    if (q.w < 0) q = -q;
    const glm::vec3 vector(q.x, q.y, q.z);
    const float sine = glm::length(vector);
    return sine > 1.e-7f ? vector * (2 * std::atan2(sine, std::clamp(q.w, 0.0f, 1.0f)) / sine) : vector * 2.0f;
}
glm::quat rotationFromVector(glm::vec3 vector)
{
    const float angle = glm::length(vector);
    return angle > 1.e-7f ? glm::angleAxis(angle, vector / angle) : glm::quat(1, 0, 0, 0);
}
std::string shortName(const std::string& value)
{
    const auto at = value.find_last_of(":|");
    return value.substr(at == std::string::npos ? 0 : at + 1);
}
}

bool RagdollPose::bind(const Skeleton& skeleton)
{
    *this = RagdollPose{};
    const auto count = skeleton.bones.size();
    if (!count || !finite(skeleton.inverseBindTransform)) return false;
    m_inverseBind = skeleton.inverseBindTransform;
    for (const auto& bone : skeleton.bones)
    {
        if (!finite(bone.bindPose) || std::abs(glm::determinant(bone.bindPose)) < 1.e-12f) return false;
        m_parents.push_back(bone.parent);
    }
    std::vector<unsigned char> visited(count);
    std::function<bool(std::size_t)> visit = [&](std::size_t bone)
    {
        if (visited[bone] == 2) return true;
        if (visited[bone] == 1) return false;
        visited[bone] = 1;
        const int parent = m_parents[bone];
        if (parent >= 0 && (std::size_t(parent) >= count || !visit(std::size_t(parent)))) return false;
        visited[bone] = 2; m_order.push_back(bone); return true;
    };
    for (std::size_t i = 0; i < count; ++i) if (!visit(i)) { *this = RagdollPose{}; return false; }
    const auto find = [&](const char* name)
    {
        for (std::size_t i = 0; i < count; ++i)
            if (shortName(skeleton.bones[i].name) == name) return int(i);
        return -1;
    };
    m_hips = find("J_Bip_C_Hips");
    if (m_hips < 0) return false;
    const auto below = [&](int bone, int ancestor)
    {
        for (int p = bone; p >= 0; p = m_parents[p]) if (p == ancestor) return true;
        return false;
    };
    m_jointByBone.assign(count, -1);
    const auto add = [&](const char* name, const char* child, float mass, float degrees, bool hinge)
    {
        Joint j; j.bone = find(name); j.child = find(child);
        if (j.bone < 0 || j.child < 0 || !below(j.bone, m_hips) || !below(j.child, j.bone)) return;
        j.mass = mass; j.angleLimit = glm::radians(degrees); j.hinge = hinge;
        j.knee = std::string(name).find("LowerLeg") != std::string::npos;
        m_jointByBone[j.bone] = int(m_joints.size()); m_joints.push_back(j);
    };
    add("J_Bip_C_Spine", "J_Bip_C_Chest", 8, 24, false);
    add("J_Bip_C_Chest", "J_Bip_C_UpperChest", 7, 20, false);
    add("J_Bip_C_Neck", "J_Bip_C_Head", 4, 28, false);
    for (const char* side : {"L", "R"})
    {
        const std::string prefix = std::string("J_Bip_") + side + "_";
        add((prefix + "UpperArm").c_str(), (prefix + "LowerArm").c_str(), 2.2f, 75, false);
        add((prefix + "LowerArm").c_str(), (prefix + "Hand").c_str(), 1.2f, 65, true);
        add((prefix + "UpperLeg").c_str(), (prefix + "LowerLeg").c_str(), 6, 55, false);
        add((prefix + "LowerLeg").c_str(), (prefix + "Foot").c_str(), 3.5f, 60, true);
        add((prefix + "Foot").c_str(), (prefix + "ToeBase").c_str(), .8f, 25, false);
    }
    if (m_joints.size() < 7) { *this = RagdollPose{}; return false; }
    for (std::size_t i : m_order) if (below(int(i), m_hips)) m_body.push_back(i);
    m_pose.resize(count); m_launchLocal.resize(count); m_targetLocal.resize(count);
    m_diagnostics.joints = unsigned(m_joints.size());
    return true;
}

void RagdollPose::reset()
{
    m_active = false; m_accumulator = 0; m_bodyVelocity = glm::vec3(0);
    m_diagnostics.substeps = 0; m_diagnostics.recoveryBlend = 0; m_diagnostics.maximumJointAngle = 0;
}

bool RagdollPose::capture(const std::vector<glm::mat4>& global, std::vector<Transform>& local) const
{
    if (global.size() != m_parents.size()) return false;
    for (std::size_t i : m_order)
    {
        if (!finite(global[i]) || std::abs(glm::determinant(global[i])) < 1.e-12f) return false;
        const int parent = m_parents[i];
        const auto matrix = parent < 0 ? global[i] : glm::inverse(global[parent]) * global[i];
        if (!split(matrix, local[i].translation, local[i].rotation, local[i].scale)) return false;
    }
    return true;
}

bool RagdollPose::launch(const std::vector<glm::mat4>& current, const glm::mat4& actor,
    const glm::vec3& deltaVelocityWorld)
{
    if (m_hips < 0 || !finite(actor) || !finite(deltaVelocityWorld) || !capture(current, m_launchLocal)) return false;
    // Translation never enters the rotational solver, including a distant world
    // origin or a fast capsule. Only the normalized rig's metre-space basis does.
    m_frame = actor * m_inverseBind; m_frame[3] = {0, 0, 0, 1};
    if (std::abs(glm::determinant(m_frame)) < 1.e-12f) return false;
    m_inverseFrame = glm::inverse(m_frame);
    m_bodyRotation = rotation(m_frame);
    const glm::vec3 impulse = limited(deltaVelocityWorld, 80);
    m_bodyVelocity = limited(glm::cross(glm::vec3(0, 1, 0), impulse) * .065f +
        (m_bodyRotation * glm::vec3(.3f, .08f, 0)), 4.0f);
    for (auto& joint : m_joints)
    {
        joint.offset = glm::quat(1, 0, 0, 0);
        const glm::mat4 world = m_frame * current[joint.bone];
        const glm::vec3 fullLever = glm::vec3(m_frame * (current[joint.child][3] - current[joint.bone][3]));
        const float length = glm::length(fullLever);
        if (!finite(length) || length < .005f) { reset(); return false; }
        const glm::quat axes = rotation(world);
        joint.lever = glm::inverse(axes) * fullLever * .5f;
        // A rigid rod about its proximal joint: I = mass * length^2 / 3.
        joint.inverseInertia = 3.0f / (joint.mass * length * length);
        joint.angularVelocity = limited(glm::inverse(axes) *
            glm::cross(fullLever * .5f, -impulse * joint.mass * .024f) * joint.inverseInertia, 7.0f);
        if (joint.hinge)
        {
            // Infer the actual elbow/knee bend plane from the launch pose.
            // Using torso-right for every joint would twist a T-pose forearm
            // along its own length. Straight limbs instead use forward elbow
            // flexion / backward lower-leg flexion as their stable fallback.
            const int parent = m_parents[joint.bone];
            const glm::vec3 incoming = glm::vec3(m_frame * (current[joint.bone][3] - current[parent][3]));
            const float parentLength = glm::length(incoming);
            if (!finite(parentLength) || parentLength < .005f) { reset(); return false; }
            const glm::vec3 direction = fullLever / length;
            const glm::vec3 parentDirection = incoming / parentLength;
            const float flexion = std::acos(std::clamp(glm::dot(parentDirection, direction), -1.0f, 1.0f));
            glm::vec3 axis = glm::cross(parentDirection, direction);
            if (glm::dot(axis, axis) < 1.e-4f)
                axis = glm::cross(direction, m_bodyRotation * glm::vec3(0, 0, joint.knee ? -1.0f : 1.0f));
            if (glm::dot(axis, axis) < 1.e-4f) axis = glm::cross(direction, m_bodyRotation * glm::vec3(0, 1, 0));
            joint.hingeAxis = glm::normalize(glm::inverse(axes) * axis);
            const float maximumFlexion = glm::radians(joint.knee ? 145.0f : 150.0f);
            // Keep the supplied authored pose, while preventing simulated
            // extension beyond a straight joint or implausible over-folding.
            joint.hingeMinimum = -(std::min)(joint.angleLimit, flexion);
            joint.hingeMaximum = (std::min)(joint.angleLimit, (std::max)(0.0f, maximumFlexion - flexion));
            joint.angularVelocity = joint.hingeAxis * glm::dot(joint.angularVelocity, joint.hingeAxis);
        }
    }
    m_pose = current; m_targetLocal = m_launchLocal;
    m_accumulator = 0; m_active = true; m_diagnostics.substeps = 0;
    m_diagnostics.recoveryBlend = 0; m_diagnostics.maximumJointAngle = 0;
    return true;
}

void RagdollPose::build(float blend, const glm::quat& frameRotation)
{
    for (std::size_t bone : m_order)
    {
        const auto& a = m_launchLocal[bone]; const auto& b = m_targetLocal[bone];
        glm::vec3 position = glm::mix(a.translation, b.translation, blend);
        // Rotation interpolation, never matrix lerp: limb axes retain their
        // length and all non-simulated finger/hair/clothing descendants follow.
        glm::quat q = glm::normalize(glm::slerp(a.rotation, b.rotation, blend));
        const int joint = m_jointByBone[bone];
        if (joint >= 0) q *= glm::slerp(m_joints[joint].offset, glm::quat(1, 0, 0, 0), blend);
        const glm::mat4 local = glm::translate(glm::mat4(1), position) * glm::mat4_cast(q) *
            glm::scale(glm::mat4(1), glm::mix(a.scale, b.scale, blend));
        const int parent = m_parents[bone];
        m_pose[bone] = parent < 0 ? local : m_pose[parent] * local;
    }
    const glm::quat delta = glm::slerp(glm::normalize(m_bodyRotation * glm::inverse(frameRotation)),
        glm::quat(1, 0, 0, 0), blend);
    const glm::vec3 pivot(m_frame * m_pose[m_hips][3]);
    const glm::mat4 correction = m_inverseFrame * glm::translate(glm::mat4(1), pivot) *
        glm::mat4_cast(delta) * glm::translate(glm::mat4(1), -pivot) * m_frame;
    for (std::size_t bone : m_body) m_pose[bone] = correction * m_pose[bone];
}

void RagdollPose::integrate(float dt, const glm::vec3& velocityWorld, const glm::quat& frameRotation)
{
    m_bodyVelocity *= std::exp(-.65f * dt);
    m_bodyRotation = glm::normalize(rotationFromVector(m_bodyVelocity * dt) * m_bodyRotation);
    build(0, frameRotation);
    for (auto& joint : m_joints)
    {
        const glm::quat axes = rotation(m_frame * m_pose[joint.bone]);
        const glm::quat restAxes = axes * glm::inverse(joint.offset);
        const glm::vec3 lever = axes * joint.lever;
        // Aerodynamic drag supplies an external torque. Uniform gravity moves
        // with the ballistic capsule, so it is not incorrectly applied a second
        // time as downward limb acceleration in this co-moving frame.
        const glm::vec3 force = -limited(velocityWorld, 70) * joint.mass * .018f;
        const glm::vec3 torque = glm::inverse(restAxes) * glm::cross(lever, force);
        const glm::vec3 displacement = rotationVector(joint.offset);
        joint.angularVelocity += (torque * joint.inverseInertia - displacement * 3.0f -
            joint.angularVelocity * 1.8f) * dt;
        if (joint.hinge) joint.angularVelocity = joint.hingeAxis * glm::dot(joint.angularVelocity, joint.hingeAxis);
        joint.angularVelocity = limited(joint.angularVelocity, 7);
        joint.offset = glm::normalize(rotationFromVector(joint.angularVelocity * dt) * joint.offset);
        glm::vec3 angle = rotationVector(joint.offset);
        if (joint.hinge)
        {
            const float bend = glm::dot(angle, joint.hingeAxis);
            const float bounded = std::clamp(bend, joint.hingeMinimum, joint.hingeMaximum);
            joint.offset = rotationFromVector(joint.hingeAxis * bounded);
            if (bounded != bend) joint.angularVelocity = glm::vec3(0);
            continue;
        }
        const float length = glm::length(angle);
        if (length > joint.angleLimit)
        {
            const glm::vec3 outward = angle / length;
            joint.offset = rotationFromVector(outward * joint.angleLimit);
            const float outwardSpeed = glm::dot(joint.angularVelocity, outward);
            if (outwardSpeed > 0) joint.angularVelocity -= outward * outwardSpeed;
        }
    }
}

bool RagdollPose::update(const std::vector<glm::mat4>& target, const glm::mat4& actor,
    const glm::vec3& velocityWorld, float deltaSeconds, float recoveryBlend)
{
    if (!m_active) return false;
    m_diagnostics.substeps = 0;
    if (!finite(actor) || !finite(velocityWorld) || !finite(deltaSeconds) || deltaSeconds < 0 ||
        !finite(recoveryBlend) || !capture(target, m_targetLocal)) return false;
    const float blend = std::clamp(recoveryBlend, 0.0f, 1.0f);
    if (blend >= 1)
    {
        m_pose = target; reset(); m_diagnostics.recoveryBlend = 1; return true;
    }
    m_frame = actor * m_inverseBind; m_frame[3] = {0, 0, 0, 1};
    if (std::abs(glm::determinant(m_frame)) < 1.e-12f) return false;
    m_inverseFrame = glm::inverse(m_frame);
    const auto frameRotation = rotation(m_frame);
    m_accumulator += (std::min)(deltaSeconds, .1f);
    while (m_accumulator + 1.e-7f >= FixedStep && m_diagnostics.substeps < MaximumSteps)
    {
        integrate(FixedStep, velocityWorld, frameRotation);
        m_accumulator = (std::max)(0.0f, m_accumulator - FixedStep);
        ++m_diagnostics.substeps;
    }
    if (m_diagnostics.substeps == MaximumSteps) m_accumulator = 0;
    build(blend, frameRotation);
    m_diagnostics.recoveryBlend = blend; m_diagnostics.maximumJointAngle = 0;
    for (const auto& joint : m_joints)
        m_diagnostics.maximumJointAngle = (std::max)(m_diagnostics.maximumJointAngle, glm::length(rotationVector(joint.offset)));
    return true;
}
}
