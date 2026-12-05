#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

// Offline isolated lunar fragments. No terrain, graphics context or global RNG.
namespace EnduranceMeteorite
{
constexpr std::size_t LodCount = 3;
struct Params
{
    std::uint32_t seed = 73421;
    float diameter = 20.0f; // Longest model-space extent, metres.
    int subdivisions = 6;  // Finest icosphere level; three nested levels, 4..7.
    float elongation = 1.35f;
    float fractureStrength = .65f;
    float erosionStrength = .065f;
    int noiseOctaves = 6;
    int craterCount = 14;
    float craterStrength = .24f;
    glm::vec3 rockLow{.22f, .215f, .20f};
    glm::vec3 rockHigh{.60f, .59f, .56f};
};
struct Vertex
{
    glm::vec3 position{0}, normal{0,1,0};
    glm::vec2 uv{0};
    glm::vec4 color{1}; // Linear material color, not baked lighting.
};
struct Mesh
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    glm::vec3 boundsMin{0}, boundsMax{0};
};
struct Meteorite
{
    Params params;
    std::array<Mesh, LodCount> lods;
    glm::vec3 boundsMin{0}, boundsMax{0};
    bool cancelled = false;
};
Params sanitize(Params params);
// Bounded deterministic geometry; cancellation returns no partially usable LODs.
// A positive radial field makes each LOD one closed connected rock. Nested LOD
// vertices share the same field/material samples and one common metre scale.
Meteorite generate(const Params&, const std::atomic_bool* cancel = nullptr);
}
