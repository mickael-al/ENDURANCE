#pragma once

#include "ProceduralMeteorite.hpp"
#include <string>

namespace EnduranceMeteorite
{
// CPU-only reader for the isolated laboratory's three-LOD GLB export. It
// retains authored metre coordinates and colors; no graphics context or
// procedural generation is required. Failure/cancellation preserves output.
bool loadBakedMeteorite(const std::string& path, Meteorite& output,
    std::string& error, const std::atomic_bool* cancel = nullptr);
}
