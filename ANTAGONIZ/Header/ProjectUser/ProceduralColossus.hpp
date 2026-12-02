#ifndef ENDURANCE_PROCEDURAL_COLOSSUS_HPP
#define ENDURANCE_PROCEDURAL_COLOSSUS_HPP

#include <glm/glm.hpp>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

// CPU-only authoring; metres, +Y up, +Z forward. All three LODs share one rig.
namespace EnduranceColossus
{
constexpr std::uint32_t GeneratorVersion = 1;
constexpr std::size_t LodCount = 3;

struct Params
{
    std::uint32_t seed = 74631;
    float height = 1.0f;          // Full generated height, including the mountain.
    int resolution = 64;         // Finest grid cells per reference unit, 32..112.
    float bodyLength = 1.0f;     // Ratios in the anatomical authoring space.
    float bodyWidth = 0.72f;
    float legThickness = 0.145f;
    float mountainHeight = 0.47f;
    float headLength = 0.32f;
    float strataScale = 1.0f;
    float fractureStrength = 0.65f;
    float erosionStrength = 0.45f;
    glm::vec3 rockLow{0.20f, 0.185f, 0.16f}; // Linear RGB, no baked lighting.
    glm::vec3 rockHigh{0.49f, 0.465f, 0.41f};
};

struct Vertex
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 color{1.0f};
    std::array<std::uint16_t, 4> joints{{0,0,0,0}};
    glm::vec4 weights{1.0f,0.0f,0.0f,0.0f};
};
struct Mesh
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices; // CCW outside, triangles.
};
struct Bone
{
    std::string name;
    int parent = -1;                 // Parent precedes child; root = -1.
    glm::mat4 restLocal{1.0f};        // Parent-relative bind transform.
    glm::mat4 inverseBind{1.0f};      // Inverse model-space bind transform.
};
struct LegChain
{
    std::array<std::uint16_t,3> joints{}; // Hip, knee, ankle; two-bone IK.
    glm::vec3 pole{0.0f};                // Model-space bind pole target.
    glm::vec3 footOffset{0.0f};          // Ankle-local offset to sole contact.
};
struct Statistics
{
    std::array<std::uint32_t,LodCount> triangles{};
    std::array<int,LodCount> resolutions{};
    double generationMilliseconds = 0.0;
};
struct Colossus
{
    Params params;
    std::array<Mesh,LodCount> lods;
    std::vector<Bone> bones;
    std::array<LegChain,4> legs;       // Front left, front right, rear left/right.
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
    Statistics statistics;
    bool cancelled = false;
};

Params sanitize(Params params);
// Deterministic and reentrant. No graphics, files, shared RNG or nested workers.
// Cancellation returns an empty asset with cancelled=true (never partial LODs).
Colossus generate(const Params& params, const std::atomic_bool* cancel=nullptr);
}
#endif
