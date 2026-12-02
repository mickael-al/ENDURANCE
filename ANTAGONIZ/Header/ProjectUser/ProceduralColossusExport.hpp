#ifndef ENDURANCE_PROCEDURAL_COLOSSUS_EXPORT_HPP
#define ENDURANCE_PROCEDURAL_COLOSSUS_EXPORT_HPP

#include "ProceduralColossus.hpp"

namespace EnduranceColossus
{
// Standard glTF 2.0 binary, in metres with +Y up. One skin is shared by three
// separate scenes (LOD0 selected by default); LOD meshes never overlap.
// Includes joint weights, inverse binds and the authoring/IK recipe in extras.
// Validates before writing, publishes atomically, and preserves an existing
// destination if generation/validation/writing fails.
bool saveModel(const Colossus& asset, const std::string& path, std::string& error);
}
#endif
