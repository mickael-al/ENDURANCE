#ifndef ENDURANCE_COLOSSUS_ENGINE_BRIDGE_HPP
#define ENDURANCE_COLOSSUS_ENGINE_BRIDGE_HPP

#include "ProceduralColossus.hpp"
#include "ShapeBufferSkeleton.hpp"
#include <array>
#include <string>
#include <vector>

namespace EnduranceColossus
{
struct EngineMesh
{
    std::vector<::Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
struct EngineAsset
{
    ::Skeleton skeleton;
    std::array<EngineMesh,LodCount> lods;
};

// CPU-only conversion for ShapeBufferSkeleton and applyProceduralGlobalPose.
// Each LOD is an alternative mesh, not a simultaneous submesh. Keep one shared
// skeleton/pose and activate only the chosen LOD in the future runtime owner.
// Engine Vertex.color stores packed skin indices/weights, NOT visual colour.
// The runtime material must provide rock colour; the lab/GLB retain COLOR_0.
// Failure leaves output untouched. No GL calls, model registration or IO.
bool makeEngineAsset(const Colossus& source,EngineAsset& output,std::string& error);
}
#endif
