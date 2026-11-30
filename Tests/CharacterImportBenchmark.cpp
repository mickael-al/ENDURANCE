#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "ShapeBufferBase.hpp"
#include "Debug.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <stdexcept>

// Exercise the real CPU import without creating an OpenGL context.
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
{ throw std::runtime_error("Import benchmark must not allocate graphics meshes"); }
ShapeBufferBase::~ShapeBufferBase() = default;
void ShapeBufferBase::SetupVAO(unsigned int) {}
unsigned int ShapeBufferBase::getIndiceSize() const { return 0; }
}

namespace
{
using Clock = std::chrono::steady_clock;
double milliseconds(Clock::time_point start, Clock::time_point end)
{ return std::chrono::duration<double, std::milli>(end - start).count(); }

// Serialize individual fields to avoid compiler padding in exact comparisons.
// Include the original curves and timing as well as every full-rate pose.
template<class T> void write(std::ofstream& output, const T& value)
{ output.write(reinterpret_cast<const char*>(&value), sizeof(value)); }
void write(std::ofstream& output, const std::string& value)
{
    write(output, static_cast<std::uint64_t>(value.size()));
    output.write(value.data(), static_cast<std::streamsize>(value.size()));
}
void write(std::ofstream& output, const glm::vec3& value)
{ write(output, value.x); write(output, value.y); write(output, value.z); }
void snapshot(const char* path, const std::vector<Animation>& animations)
{
    std::ofstream output(path, std::ios::binary);
    if (!output) throw std::runtime_error("Cannot create import snapshot");
    write(output, static_cast<std::uint64_t>(animations.size()));
    for (const auto& clip : animations)
    {
        write(output, clip.name);
        write(output, clip.min_duration); write(output, clip.max_duration);
        write(output, clip.sampleRate); write(output, clip.sampleCount);
        write(output, static_cast<std::uint64_t>(clip.bones.size()));
        for (const auto& bone : clip.bones)
            for (const auto* property : {&bone.T, &bone.R, &bone.S})
            {
                write(output, static_cast<std::uint64_t>(property->size()));
                for (const auto& curve : *property)
                {
                    write(output, static_cast<std::uint64_t>(curve.size()));
                    for (const auto& key : curve) { write(output, key.x); write(output, key.y); }
                }
            }
        write(output, static_cast<std::uint64_t>(clip.samples.size()));
        for (const auto& pose : clip.samples)
        {
            write(output, pose.translation);
            write(output, pose.rotation.x); write(output, pose.rotation.y);
            write(output, pose.rotation.z); write(output, pose.rotation.w);
            write(output, pose.scale);
        }
    }
    if (!output) throw std::runtime_error("Cannot write import snapshot");
}
}

int main(int argc, char** argv)
{
    try
    {
        const char* path = argc > 1 ? argv[1] : "ENDURANCE/Ressources/Model/Character/Endurance.fbx";
        const auto begin = Clock::now();
        Skeleton skeleton;
        const auto geometry = Ge::ModelManager::loadFBXSkinnedData(skeleton, path, false);
        const auto geometryEnd = Clock::now();
        if (geometry.meshVertexList.empty() || skeleton.bones.empty())
            throw std::runtime_error("No skinned geometry imported");
        std::vector<std::vector<Vertex>> vertices;
        std::vector<std::vector<std::uint32_t>> indices;
        Ge::ShapeBufferSkeleton buffer(vertices, indices, skeleton, nullptr);
        if (!buffer.loadAnimation(path)) throw std::runtime_error("No animations imported");
        const auto animationEnd = Clock::now();
        std::size_t poses = 0;
        for (const auto& clip : buffer.getAnimations()) poses += clip.samples.size();
        std::printf("geometry_ms=%.3f animation_ms=%.3f total_ms=%.3f meshes=%zu bones=%zu clips=%zu poses=%zu\n",
            milliseconds(begin, geometryEnd), milliseconds(geometryEnd, animationEnd),
            milliseconds(begin, animationEnd), geometry.meshVertexList.size(), skeleton.bones.size(),
            buffer.getAnimations().size(), poses);
        if (argc > 2) snapshot(argv[2], buffer.getAnimations());
        return 0;
    }
    catch (const std::exception& error)
    { std::fprintf(stderr, "Character import benchmark FAILED: %s\n", error.what()); return 1; }
}
