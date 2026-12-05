#pragma once

#include "ProceduralTerrainGpu.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <vector>

namespace EnduranceMeteor
{
struct TerrainRay
{
    glm::dvec3 origin{0}, direction{0,-1,0};
    double distance = 10000.0;
};
struct TerrainRayHit
{
    bool available = false, stale = false;
    glm::dvec3 position{0};
    glm::vec3 normal{0,1,0};
    double distance = 0;
    std::uint32_t lod = 0;
};
struct TerrainRayBatch
{
    std::uint64_t token = 0;
    std::vector<TerrainRayHit> hits;
    bool budgetLimited = false;
};

// CPU broad phase only. Cached hits are retained through LOD replacement if
// published geometry still covers their world point; it never creates ground.
bool meteorSurfaceAvailable(const std::vector<ProceduralTerrain::MeshHandle>& meshes,
    const glm::dvec3& surface, double tolerance = 0.02) noexcept;

// Event-owned read-only ray casting against already published packed terrain.
// 8 rays, 256 ray/mesh pairs and 2M triangle tests maximum; one nonblocking batch.
// A changed/removed intersecting mesh invalidates its whole ray, preventing a
// stale near obstacle from being replaced by a farther ground hit. Unrelated
// chunk publication does not invalidate results. No terrain generation/load.
class MeteorTerrainSampler final
{
public:
    MeteorTerrainSampler();
    ~MeteorTerrainSampler();
    MeteorTerrainSampler(const MeteorTerrainSampler&) = delete;
    MeteorTerrainSampler& operator=(const MeteorTerrainSampler&) = delete;
    bool initialize(const std::string& shaderPath, std::string& error);
    bool initialized() const noexcept;
    bool submit(unsigned vertexBuffer, const std::vector<ProceduralTerrain::MeshHandle>& published,
        const std::vector<TerrainRay>& rays, std::uint64_t token);
    bool poll(const std::vector<ProceduralTerrain::MeshHandle>& published, TerrainRayBatch& result);
    void cancel() noexcept;
    void shutdown() noexcept;
    bool busy() const noexcept;
    const std::string& lastError() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
