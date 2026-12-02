#ifndef ENDURANCE_PROCEDURAL_COLOSSUS_HPP
#define ENDURANCE_PROCEDURAL_COLOSSUS_HPP

#include <glm/glm.hpp>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

// Isolated mountain-creature authoring. Metres, +Y up, radial six-leg layout.
// Density and marching cubes run on the GPU; CPU work prepares the shared skin.
namespace EnduranceColossus
{
constexpr std::uint32_t GeneratorVersion = 4; // Fractured soles and irregular supporting rims.
constexpr std::size_t LodCount = 3;
constexpr std::size_t LegCount = 6;

struct Params
{
    std::uint32_t seed = 74631;
    float height = 1.0f;           // Final height shared by all LODs and the rig.
    int resolution = 512;         // Samples per axis of ONE complete GPU field.
    float baseRadius = 1.0f;       // Ratios before the common height normalization.
    float mountainHeight = 0.85f;
    float baseThickness = 0.20f;
    float legHeight = 0.55f;
    float legThickness = 0.16f;
    float legInset = 0.28f;        // Hip radius = baseRadius * (1 - legInset).
    float legSplay = 0.22f;        // Sole radius = baseRadius * (1 + legSplay).
    float strataScale = 1.0f;
    float fractureStrength = 0.65f;
    float erosionStrength = 0.45f;
    float detailStrength = 0.55f;
    int noiseOctaves = 6;
    glm::vec3 rockLow{0.20f, 0.185f, 0.16f};
    glm::vec3 rockHigh{0.49f, 0.465f, 0.41f};
};

struct Vertex
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f,1.0f,0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 color{1.0f};
    std::array<std::uint16_t,4> joints{{0,0,0,0}};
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
    int parent = -1;
    glm::mat4 restLocal{1.0f};
    glm::mat4 inverseBind{1.0f};
};
struct LegChain
{
    std::array<std::uint16_t,3> joints{}; // Hip, knee, ankle; two-bone IK.
    glm::vec3 pole{0.0f};
    glm::vec3 footOffset{0.0f};
};
struct LegLayout
{
    glm::vec3 hip{0.0f}, knee{0.0f}, ankle{0.0f}, sole{0.0f}, pole{0.0f};
};
struct Layout
{
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
    std::array<LegLayout,LegCount> legs;
};
struct Statistics
{
    std::array<std::uint32_t,LodCount> triangles{};
    std::array<int,LodCount> resolutions{};
    double generationMilliseconds = 0.0;
    double gpuMilliseconds = 0.0;
    std::uint64_t densitySamples = 0;
    std::uint64_t peakGpuBytes = 0;
    std::uint64_t readbackBytes = 0;
};
// Explicit 20-byte GPU interchange, independent of GLM alignment flags.
// edgeKey is the canonical (lattice minimum endpoint, axis) within each LOD.
struct SurfaceVertex
{
    float x=0, y=0, z=0;
    std::uint32_t normalOct=0, edgeKey=0;
};
static_assert(sizeof(SurfaceVertex)==20,"GPU colossus vertex layout changed");
struct RawLod
{
    std::vector<SurfaceVertex> vertices; // Triangle soup produced by GPU MC.
    int resolution = 0;
};
struct GpuSurface
{
    Params params;
    Layout layout;
    std::array<RawLod,LodCount> lods;
    Statistics statistics;
};
struct Colossus
{
    Params params;
    std::array<Mesh,LodCount> lods;
    std::vector<Bone> bones;
    std::array<LegChain,LegCount> legs; // Counterclockwise around +Y, 60° apart.
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
    Statistics statistics;
    bool cancelled = false;
};

Params sanitize(Params params);
Layout makeLayout(const Params& params);
// Worker-thread stage after GPU completion. No CPU density or isosurface path.
// Consumes GPU storage, welds shared edges, calculates weights and one common rig.
// Cancellation returns an empty asset with cancelled=true, never partial LODs.
Colossus buildColossus(GpuSurface&& surface,const std::atomic_bool* cancel=nullptr);
}
#endif
