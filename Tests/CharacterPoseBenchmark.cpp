#include "EnduranceCharacterPose.hpp"
#include "EnduranceCharacterAsset.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "ShapeBufferBase.hpp"
#include "Debug.hpp"
#ifdef ENDURANCE_POSE_REFERENCE
#include "EnduranceCharacterPoseReference.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>

namespace
{
bool trackAllocations = false;
std::size_t allocations = 0;
void digest(std::uint64_t& hash, const void* data, std::size_t size)
{
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
}
}

// Only the single-threaded solver update is measured. Import, input generation,
// pose hashing and optional snapshot writes are outside the timed region.
void* operator new(std::size_t size)
{
    if (trackAllocations) ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace Ge
{
void Debug::Warn(const char* format, ...)
{
    va_list args; va_start(args, format);
    std::vfprintf(stderr, format, args); va_end(args); std::fputc('\n', stderr);
}
void Debug::Info(const char*, ...) {}
ShapeBufferBase::ShapeBufferBase(std::vector<Vertex>&, std::vector<std::uint32_t>&, GraphicsDataMisc*)
{ throw std::runtime_error("Hair benchmark must not allocate graphics meshes"); }
ShapeBufferBase::~ShapeBufferBase() = default;
void ShapeBufferBase::SetupVAO(unsigned int) {}
unsigned int ShapeBufferBase::getIndiceSize() const { return 0; }
}

int main(int argc, char** argv)
{
    if (argc > 2)
    {
        std::fprintf(stderr, "Usage: character-pose-benchmark [snapshots.bin]\n");
        return 2;
    }
    unsigned timedTrials = 3;
    if (const char* value = std::getenv("ENDURANCE_POSE_BENCH_TRIALS"))
    {
        char* end = nullptr;
        const unsigned long count = std::strtoul(value, &end, 10);
        if (end == value || *end != '\0' || count < 1 || count > 20)
            throw std::runtime_error("ENDURANCE_POSE_BENCH_TRIALS must be between 1 and 20");
        timedTrials = static_cast<unsigned>(count);
    }
    const char* path = "ENDURANCE/Ressources/Model/Character/Endurance.fbx";
    Skeleton skeleton;
    const auto model = Ge::ModelManager::loadFBXSkinnedData(skeleton, path, false);
    std::vector<EnduranceCharacter::AssetMeshView> views;
    for (std::size_t i = 0; i < model.meshVertexList.size(); ++i)
        views.push_back({EnduranceCharacter::classify(model.meshMetadata[i].meshName,
            model.meshMetadata[i].materialName), &model.meshVertexList[i]});
    const auto normalization = EnduranceCharacter::normalizeCharacter(views, skeleton.bindTransform, 1.7f);
    if (!normalization.valid) throw std::runtime_error(normalization.error);
    std::vector<std::vector<Vertex>> vertices;
    std::vector<std::vector<std::uint32_t>> indices;
    Ge::ShapeBufferSkeleton buffer(vertices, indices, skeleton, nullptr);
    if (!buffer.loadAnimation(path)) throw std::runtime_error("Animation load failed");

    std::vector<std::vector<glm::mat4>> frames;
    std::vector<std::string> frameClips;
    std::vector<std::size_t> clipFrames;
    for (const auto& clip : buffer.getAnimations())
        for (std::size_t frame = 0; frame < clip.sampleCount; ++frame)
        {
            std::vector<glm::mat4> globals(skeleton.bones.size());
            std::vector<bool> ready(globals.size(), false);
            for (std::size_t pass = 0; pass < globals.size(); ++pass)
                for (std::size_t bone = 0; bone < globals.size(); ++bone)
                {
                    const int parent = skeleton.bones[bone].parent;
                    if (ready[bone] || (parent >= 0 && !ready[parent])) continue;
                    const auto& pose = clip.samples[frame * globals.size() + bone];
                    const glm::mat4 local = glm::translate(glm::mat4(1), pose.translation) *
                        glm::mat4_cast(pose.rotation) * glm::scale(glm::mat4(1), pose.scale);
                    globals[bone] = parent < 0 ? local : globals[parent] * local;
                    ready[bone] = true;
                }
            if (!std::all_of(ready.begin(), ready.end(), [](bool value) { return value; }))
                throw std::runtime_error("Unresolved benchmark hierarchy");
            frames.push_back(std::move(globals));
            frameClips.push_back(clip.name);
            clipFrames.push_back(frame);
        }
    if (frames.empty()) throw std::runtime_error("No authored poses available");
    std::ofstream snapshots;
    if (argc == 2)
    {
        snapshots.open(argv[1], std::ios::binary);
        if (!snapshots) throw std::runtime_error("Cannot open snapshot output");
    }
    std::cout << "{\n  \"asset\": \"" << path << "\",\n"
        << "  \"frames\": " << frames.size() << ",\n"
        << "  \"bones\": " << skeleton.bones.size() << ",\n"
        << "  \"clips\": " << buffer.getAnimations().size() << ",\n"
        << "  \"source_to_metres\": " << std::setprecision(9) << normalization.sourceToMetres << ",\n"
        << "  \"timed_trials\": " << timedTrials << ",\n"
        << "  \"cases\": [\n";
    bool firstCase = true;
#ifdef ENDURANCE_POSE_REFERENCE
    bool allReferenceExact = true;
    const char* referenceMath = std::getenv("ENDURANCE_POSE_BENCH_REFERENCE_FAST");
    const bool legacyReferenceMath = referenceMath && std::strcmp(referenceMath, "1") == 0;
#endif
    for (float delta : {1.f / 60, 1.f / 30})
    {
        std::vector<double> measurements;
        std::size_t measuredAllocations = 0, simulatedBones = 0;
        unsigned substeps = 0;
        float maxLengthError = 0;
        std::uint64_t hash = 14695981039346656037ull;
        std::uint64_t inputHash = 14695981039346656037ull;
        digest(inputHash, &skeleton.inverseBindTransform, sizeof skeleton.inverseBindTransform);
#ifdef ENDURANCE_POSE_REFERENCE
        bool referenceExact = true;
        double maxMatrixDelta = 0.0, maxWorldDelta = 0.0, maxRotationDegrees = 0.0;
        std::size_t worstFrame = 0, worstBone = 0;
        std::vector<double> referenceMeasurements;
        std::size_t measuredReferenceAllocations = 0;
        float referenceLengthError = 0.0f;
#endif
        // One warm-up sequence followed by independently initialized timed
        // trials. Each covers all authored actions, rigid travel and turning.
        for (unsigned trial = 0; trial <= timedTrials; ++trial)
        {
            EnduranceCharacter::Pose hair;
            if (!hair.bind(skeleton)) throw std::runtime_error("Hair bind failed");
            simulatedBones = hair.simulatedBoneCount();
            if (!hair.update(frames.front(), normalization.meshToCharacter, {5, 0, -3}, 0, true))
                throw std::runtime_error("Hair initialization failed");
#ifdef ENDURANCE_POSE_REFERENCE
            EnduranceCharacterReference::Pose reference;
            if (!reference.bind(skeleton) ||
                !reference.update(frames.front(), normalization.meshToCharacter, {5, 0, -3}, 0, true))
                throw std::runtime_error("Reference hair initialization failed");
            double referenceElapsed = 0.0;
            std::size_t referenceAllocations = 0;
#endif
            double elapsed = 0;
            allocations = 0;
            for (std::size_t i = 0; i < frames.size(); ++i)
            {
                const glm::mat4 rotation = glm::rotate(glm::mat4(1), float(i) * .004f, glm::vec3(0, 1, 0));
                const glm::mat4 actor = glm::translate(glm::mat4(1),
                    glm::vec3(12000 + float(i) * .04f, 0, -8000)) * rotation * normalization.meshToCharacter;
                const glm::vec3 wind = glm::mat3(rotation) * glm::vec3(6 + 4 * std::sin(float(i) * .035f), 1, -8);
                trackAllocations = true;
                const auto start = std::chrono::steady_clock::now();
                const bool ok = hair.update(frames[i], actor, wind, delta);
                elapsed += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                trackAllocations = false;
                if (!ok) throw std::runtime_error("Hair update failed");
#ifdef ENDURANCE_POSE_REFERENCE
                const std::size_t currentAllocations = allocations;
                allocations = 0;
                trackAllocations = true;
                const auto referenceStart = std::chrono::steady_clock::now();
                const bool referenceOk = reference.update(frames[i], actor, wind, delta);
                referenceElapsed += std::chrono::duration<double>(std::chrono::steady_clock::now() - referenceStart).count();
                trackAllocations = false;
                referenceAllocations += allocations;
                allocations = currentAllocations;
                if (!referenceOk) throw std::runtime_error("Reference hair update failed");
#endif
                if (trial == 0)
                {
                    const std::size_t matrixBytes = hair.pose().size() * sizeof(glm::mat4);
                    const auto steps = hair.lastSubsteps();
                    const auto error = hair.maxLengthError();
#ifdef ENDURANCE_POSE_REFERENCE
                    if (reference.lastSubsteps() != steps)
                        throw std::runtime_error("Reference substep count differs");
                    referenceLengthError = std::max(referenceLengthError, reference.maxLengthError());
                    referenceExact = referenceExact &&
                        std::memcmp(hair.pose().data(), reference.pose().data(), matrixBytes) == 0 &&
                        error == reference.maxLengthError();
                    for (std::size_t bone = 0; bone < hair.pose().size(); ++bone)
                    {
                        const auto& a = hair.pose()[bone];
                        const auto& b = reference.pose()[bone];
                        if (std::memcmp(&a, &b, sizeof(glm::mat4)) == 0) continue;
                        for (unsigned c = 0; c < 4; ++c)
                            for (unsigned r = 0; r < 4; ++r)
                                maxMatrixDelta = std::max(maxMatrixDelta, std::abs(double(a[c][r]) - b[c][r]));
                        const double worldDelta = glm::length(glm::dvec3(a[3]) - glm::dvec3(b[3])) *
                            normalization.sourceToMetres;
                        if (worldDelta > maxWorldDelta)
                        { maxWorldDelta = worldDelta; worstFrame = i; worstBone = bone; }
                        glm::dmat3 axesA(a), axesB(b);
                        for (unsigned c = 0; c < 3; ++c)
                        { axesA[c] = glm::normalize(axesA[c]); axesB[c] = glm::normalize(axesB[c]); }
                        const double cosine = std::clamp(std::abs(glm::dot(
                            glm::normalize(glm::quat_cast(axesA)), glm::normalize(glm::quat_cast(axesB)))), 0.0, 1.0);
                        maxRotationDegrees = std::max(maxRotationDegrees, glm::degrees(2.0 * std::acos(cosine)));
                    }
#endif
                    digest(inputHash, frames[i].data(), matrixBytes);
                    digest(inputHash, &actor, sizeof actor);
                    digest(inputHash, &wind, sizeof wind);
                    digest(hash, hair.pose().data(), matrixBytes);
                    digest(hash, &steps, sizeof steps);
                    digest(hash, &error, sizeof error);
                    if (snapshots.is_open())
                    {
                        snapshots.write(reinterpret_cast<const char*>(hair.pose().data()), matrixBytes);
                        snapshots.write(reinterpret_cast<const char*>(&steps), sizeof steps);
                        snapshots.write(reinterpret_cast<const char*>(&error), sizeof error);
                    }
                    substeps += steps;
                    maxLengthError = std::max(maxLengthError, error);
                }
            }
            if (trial > 0) measurements.push_back(elapsed * 1e6 / double(frames.size()));
            measuredAllocations = allocations;
#ifdef ENDURANCE_POSE_REFERENCE
            if (trial > 0) referenceMeasurements.push_back(referenceElapsed * 1e6 / double(frames.size()));
            measuredReferenceAllocations = referenceAllocations;
#endif
        }
        std::sort(measurements.begin(), measurements.end());
        if (!firstCase) std::cout << ",\n";
        firstCase = false;
        std::ostringstream hashText;
        hashText << std::hex << std::setw(16) << std::setfill('0') << hash;
        std::ostringstream inputHashText;
        inputHashText << std::hex << std::setw(16) << std::setfill('0') << inputHash;
        std::cout << std::setprecision(9)
            << "    {\"delta_seconds\": " << delta
            << ", \"simulated_bones\": " << simulatedBones
            << ", \"median_us\": " << measurements[measurements.size() / 2]
            << ", \"range_us\": [" << measurements.front() << ", " << measurements.back() << "]"
            << ", \"allocations_per_sequence\": " << measuredAllocations
            << ", \"total_substeps\": " << substeps
            << ", \"max_length_error\": " << maxLengthError
            << ", \"input_fnv1a64\": \"" << inputHashText.str() << "\""
            << ", \"pose_fnv1a64\": \"" << hashText.str() << "\"";
#ifdef ENDURANCE_POSE_REFERENCE
        std::sort(referenceMeasurements.begin(), referenceMeasurements.end());
        allReferenceExact = allReferenceExact && referenceExact;
        std::cout << ", \"reference_bitwise_equal\": " << (referenceExact ? "true" : "false")
            << ", \"reference_math\": \"" << (legacyReferenceMath ? "legacy-fast" : "strict-no-contraction") << "\""
            << ", \"reference_median_us\": " << referenceMeasurements[referenceMeasurements.size() / 2]
            << ", \"reference_allocations_per_sequence\": " << measuredReferenceAllocations
            << ", \"reference_max_length_error\": " << referenceLengthError
            << ", \"max_matrix_delta\": " << maxMatrixDelta
            << ", \"max_world_position_delta_m\": " << maxWorldDelta
            << ", \"max_rotation_delta_degrees\": " << maxRotationDegrees
            << ", \"worst_position_frame\": " << worstFrame
            << ", \"worst_position_bone\": " << worstBone
            << ", \"worst_position_clip\": \"" << frameClips[worstFrame] << "\""
            << ", \"worst_position_clip_frame\": " << clipFrames[worstFrame];
#endif
        std::cout << "}" << std::flush;
    }
    std::cout << "\n  ]\n}\n";
    if (snapshots.is_open() && !snapshots) throw std::runtime_error("Snapshot write failed");
#ifdef ENDURANCE_POSE_REFERENCE
    if (!legacyReferenceMath && !allReferenceExact)
    {
        std::fprintf(stderr, "Strict reference pose comparison failed\n");
        return 3;
    }
#endif
}
