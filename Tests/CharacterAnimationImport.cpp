#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "ShapeBufferBase.hpp"
#include "Debug.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>

// This fixture exercises the real FBX and animation loaders without a graphics
// context. The buffer is deliberately created with no render meshes.
namespace Ge
{
void Debug::Warn(const char* format, ...)
{
    va_list arguments; va_start(arguments, format);
    std::vfprintf(stderr, format, arguments); va_end(arguments);
    std::fputc('\n', stderr);
}
void Debug::Info(const char*, ...) {}
ShapeBufferBase::ShapeBufferBase(std::vector<Vertex>&, std::vector<std::uint32_t>&, GraphicsDataMisc*)
{ throw std::runtime_error("Animation import fixture must not allocate graphics meshes"); }
ShapeBufferBase::~ShapeBufferBase() = default;
void ShapeBufferBase::SetupVAO(unsigned int) {}
unsigned int ShapeBufferBase::getIndiceSize() const { return 0; }
}

namespace
{
void require(bool value, const std::string& message)
{ if (!value) throw std::runtime_error(message); }
bool finite(const glm::vec3& value)
{ return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }
std::vector<glm::mat4> globals(const Animation& clip, const Skeleton& skeleton, unsigned frame)
{
    std::vector<glm::mat4> result(skeleton.bones.size());
    std::vector<bool> ready(result.size(), false);
    for (std::size_t pass = 0; pass < result.size(); ++pass)
        for (std::size_t bone = 0; bone < result.size(); ++bone)
        {
            const auto parent = skeleton.bones[bone].parent;
            if (ready[bone] || (parent >= 0 && !ready[parent])) continue;
            const BonePose& pose = clip.samples[frame * result.size() + bone];
            const glm::mat4 local = glm::translate(glm::mat4(1.0f), pose.translation) *
                glm::mat4_cast(pose.rotation) * glm::scale(glm::mat4(1.0f), pose.scale);
            result[bone] = parent < 0 ? local : result[parent] * local;
            ready[bone] = true;
        }
    require(std::all_of(ready.begin(), ready.end(), [](bool value) { return value; }),
        "Skeleton contains an unresolved hierarchy");
    return result;
}
}

int main(int argc, char** argv)
{
    try
    {
        const char* path = argc > 1 ? argv[1] : "ENDURANCE/Ressources/Model/Character/Endurance.fbx";
        Skeleton skeleton;
        const auto model = Ge::ModelManager::loadFBXSkinnedData(skeleton, path, false);
        require(model.meshVertexList.size() == 15 && skeleton.bones.size() == 128,
            "Animation import must retain the original separate meshes and hair skeleton");
        std::vector<std::vector<Vertex>> vertices;
        std::vector<std::vector<std::uint32_t>> indices;
        Ge::ShapeBufferSkeleton buffer(vertices, indices, skeleton, nullptr);
        require(buffer.loadAnimation(path), "Character FBX contains no usable animation");
        struct Expected { const char* name; unsigned samples; };
        const Expected expected[] = {
            {"Walk_Backward_inplace", 53}, {"Lean_Forward_Sprint_inplace", 35},
            {"Rope_Hang_Idle", 155}, {"Running", 39}, {"Idle_6", 443},
            {"Long_Breathe_and_Look_Around", 677}, {"Idle_7", 525},
            {"Run_to_Walk_Transition_inplace", 137}, {"T-Pose", 1},
            {"Quick_Walk", 181}, {"Bar_Hang_Idle", 281}, {"Arise", 111}, {"slide_stop", 91},
            {"Dive_Down_and_Land_0", 97},
            // The current export contains frames 0..44 at 60 fps.
            {"Dive_Down_and_Land_1", 45},
            {"Leap_of_Faith", 189}, {"Run_and_Leap_inplace", 161}
        };
        require(buffer.getAnimations().size() == std::size(expected), "An exported action was lost or duplicated");
        for (const auto& entry : expected)
        {
            const std::string name = std::string("Armature|") + entry.name;
            const int id = buffer.findAnimation(name);
            require(id >= 0, "Missing exported action: " + name);
            const auto& clip = buffer.getAnimations()[static_cast<std::size_t>(id)];
            require(clip.sampleCount == entry.samples && clip.sampleRate == 60.0f &&
                std::abs(clip.min_duration) < 1.e-8 &&
                std::abs(clip.duration() * clip.sampleRate - (entry.samples - 1u)) < 1.e-5,
                "Authored FBX sample rate or frame range changed: " + name);
            require(clip.samples.size() == clip.sampleCount * skeleton.bones.size(),
                "Incomplete sampled skeleton: " + name);
            float rotationMotion = 0.0f;
            for (std::size_t i = 0; i < clip.samples.size(); ++i)
            {
                const auto& pose = clip.samples[i];
                const float quaternionLength = glm::length(pose.rotation);
                require(finite(pose.translation) && finite(pose.scale) &&
                    std::isfinite(quaternionLength) && std::abs(quaternionLength - 1.0f) < .001f &&
                    std::abs(pose.scale.x * pose.scale.y * pose.scale.z) > 1.e-8f,
                    "Invalid sampled transform: " + name);
                rotationMotion = std::max(rotationMotion, 1.0f - std::abs(glm::dot(
                    clip.samples[i % skeleton.bones.size()].rotation, pose.rotation)));
            }
            const bool frozenBackward = name == "Armature|Walk_Backward_inplace" && rotationMotion <= 1.e-6f;
            if (frozenBackward)
            {
                float rawRange = 0.0f;
                for (const auto& bone : clip.bones)
                    for (const auto* property : {&bone.T, &bone.R, &bone.S})
                        for (const auto& curve : *property)
                            if (!curve.empty())
                            {
                                float minimum = curve.front().x, maximum = curve.front().x;
                                for (const auto& key : curve)
                                { minimum = std::min(minimum, key.x); maximum = std::max(maximum, key.x); }
                                rawRange = std::max(rawRange, maximum - minimum);
                            }
                require(rawRange < .0001f, "Backward clip lost motion during import rather than in the source asset");
                std::printf("WARNING: %s has constant source curves (maximum range %.9f); re-export needed.\n",
                    entry.name, rawRange);
            }
            else if (entry.samples > 1u)
                require(rotationMotion > 1.e-6f, "Exported action has no animated rotations: " + name);
            std::printf("%s: %u samples at %.0f fps, %.3fs\n", entry.name,
                clip.sampleCount, clip.sampleRate, clip.duration());
        }
        const auto& tpose = buffer.getAnimations()[buffer.findAnimation("Armature|T-Pose")];
        const auto rest = globals(tpose, skeleton, 0);
        for (std::size_t bone = 0; bone < rest.size(); ++bone)
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    require(std::abs(rest[bone][column][row] - skeleton.bones[bone].bindPose[column][row]) < .025f,
                        "Animation coordinate basis differs from mesh bind pose: " + skeleton.bones[bone].name);
        const auto& running = buffer.getAnimations()[buffer.findAnimation("Armature|Running")];
        const std::size_t hips = skeleton.nameToID.at("J_Bip_C_Hips");
        float low = 1.e10f, high = -1.e10f;
        for (unsigned frame = 0; frame < running.sampleCount; ++frame)
        {
            const float y = running.samples[frame * skeleton.bones.size() + hips].translation.y;
            low = std::min(low, y); high = std::max(high, y);
        }
        require(high - low > .05f, "In-place import removed authored hip bounce");
        std::puts("Character animation import passed: all clips, frame timing, original rig and authored motion.");
        return 0;
    }
    catch (const std::exception& error)
    { std::fprintf(stderr, "Character animation import FAILED: %s\n", error.what()); return 1; }
}
