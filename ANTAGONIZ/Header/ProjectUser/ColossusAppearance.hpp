#pragma once

#include "ProceduralTerrainGpu.hpp"
#include <glm/glm.hpp>
#include <vector>

namespace EnduranceColossus
{
// CPU-only event policy. Candidates come from published geometry, never from
// a guessed height field. Exact six-foot validation happens asynchronously.
struct AppearanceCandidate
{
    glm::dvec3 centre{0.0};
    float yaw = 0.0f;
    double distanceSquared = 0.0;
};
std::vector<AppearanceCandidate> appearanceCandidates(
    const std::vector<ProceduralTerrain::MeshHandle>& meshes,
    const glm::dvec3& observer,double footprintRadius,double minimumDistance,
    double maximumDistance,unsigned maximumCandidates=64);

// Distance from the conservative actor envelope, rather than its centre.
// Hysteresis prevents LOD flicker while orbiting near a threshold.
unsigned appearanceLod(unsigned previous,double surfaceDistance,float height);
}
