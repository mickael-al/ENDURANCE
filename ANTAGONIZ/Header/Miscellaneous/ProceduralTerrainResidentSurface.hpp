#ifndef ENDURANCE_PROCEDURAL_TERRAIN_RESIDENT_SURFACE_HPP
#define ENDURANCE_PROCEDURAL_TERRAIN_RESIDENT_SURFACE_HPP

#include "ProceduralTerrainGpu.hpp"
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <memory>
#include <vector>

namespace ProceduralTerrain
{
struct ResidentSurfaceQuery
{
    glm::dvec2 xz{};
    double minimumHeight = -1000000.0, maximumHeight = 1000000.0;
};
struct ResidentSurfaceHit
{
    bool available = false;
    glm::dvec3 position{};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    std::uint32_t lod = 0;
};
struct ResidentSurfaceBatch
{
    std::uint64_t token = 0;
    std::vector<ResidentSurfaceHit> hits;
    // A whole query is refused if its complete column exceeds the work budget.
    // A partial scan must never mistake a lower cave floor for the top surface.
    bool budgetLimited = false;
};

// CPU broad phase against published, nonempty mesh metadata. It does NOT prove
// there is a triangle under this point; only a completed probe proves that.
glm::dvec3 residentMeshOrigin(const MeshHandle& mesh) noexcept;
bool residentSurfaceOverlaps(const MeshHandle& mesh, const ResidentSurfaceQuery& query) noexcept;
bool residentSurfaceAvailable(const std::vector<MeshHandle>& published,
    const ResidentSurfaceQuery& query) noexcept;

// Read-only sparse queries of the existing GPU terrain mesh. No field sampling,
// density/mesh readback, collider creation, loading interest or terrain mutation.
// All calls/destruction run on the owning GL thread. One batch in flight, at
// most 16 points, 256 intersecting mesh/point pairs and 2M triangle tests. The
// only readback is <=4 KiB of height/normal results behind a nonblocking fence.
class ResidentSurfaceSampler
{
public:
    ResidentSurfaceSampler();
    ~ResidentSurfaceSampler();
    ResidentSurfaceSampler(const ResidentSurfaceSampler&) = delete;
    ResidentSurfaceSampler& operator=(const ResidentSurfaceSampler&) = delete;
    bool initialize(const std::string& shaderPath, std::string& error);
    bool initialized() const noexcept;
    bool submit(unsigned vertexBuffer, const std::vector<MeshHandle>& published,
        const std::vector<ResidentSurfaceQuery>& queries, std::uint64_t token);
    bool poll(const std::vector<MeshHandle>& published, ResidentSurfaceBatch& result);
    // Cancels delivery, not queued GPU commands. Poll (or a later submit)
    // retires an abandoned batch before buffers are reused; never waits.
    void cancel() noexcept;
    void shutdown() noexcept;
    bool busy() const noexcept;
    const std::string& lastError() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
#endif
