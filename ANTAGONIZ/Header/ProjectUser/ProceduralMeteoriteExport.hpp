#pragma once
#include "ProceduralMeteorite.hpp"
#include <string>
namespace EnduranceMeteorite
{
// One GLB with embedded material/vertex colors and three named LOD meshes.
// Only LOD0 belongs to the default scene; MSFT_lod links lower-detail nodes.
// Atomically publishes via a sibling temporary file, preserving old exports
// on failure. No runtime bake, textures, rig or external dependencies needed.
bool saveModel(const Meteorite&, const std::string& path, std::string& error);
}
