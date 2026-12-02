#include "ProceduralTerrainResidentSurface.hpp"
#include <algorithm>
#include <cmath>

namespace ProceduralTerrain
{
namespace
{
bool valid(const ResidentSurfaceQuery& q) noexcept
{
    return finiteFieldValue(q.xz.x) && finiteFieldValue(q.xz.y)
        && finiteFieldValue(q.minimumHeight) && finiteFieldValue(q.maximumHeight)
        && q.minimumHeight <= q.maximumHeight;
}
}
glm::dvec3 residentMeshOrigin(const MeshHandle& mesh) noexcept
{
    // Same finest-lattice origin as rendering. Avoid recovering an origin
    // from already-rounded large-world floats in MeshHandle::origin.
    const double baseExtent = std::ldexp(double(mesh.extent), -int((std::min)(mesh.lod, 30u)));
    return glm::dvec3(mesh.baseChunkCoordinate[0], mesh.baseChunkCoordinate[1],
        mesh.baseChunkCoordinate[2]) * baseExtent;
}

bool residentSurfaceOverlaps(const MeshHandle& mesh, const ResidentSurfaceQuery& q) noexcept
{
    if (!valid(q) || !mesh.vertexCount || mesh.slot == UINT32_MAX || mesh.lod > 30
        || !finiteFieldValue(mesh.extent) || mesh.extent <= 0.0f) return false;
    const glm::dvec3 o = residentMeshOrigin(mesh);
    const double extent = mesh.extent;
    return q.xz.x >= o.x && q.xz.x <= o.x + extent
        && q.xz.y >= o.z && q.xz.y <= o.z + extent
        && q.maximumHeight >= o.y && q.minimumHeight <= o.y + extent;
}

bool residentSurfaceAvailable(const std::vector<MeshHandle>& published,
    const ResidentSurfaceQuery& q) noexcept
{
    for (const auto& mesh : published) if (residentSurfaceOverlaps(mesh, q)) return true;
    return false;
}

}
