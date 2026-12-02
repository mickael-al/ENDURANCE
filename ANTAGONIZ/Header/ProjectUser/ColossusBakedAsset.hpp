#ifndef ENDURANCE_COLOSSUS_BAKED_ASSET_HPP
#define ENDURANCE_COLOSSUS_BAKED_ASSET_HPP

#include "ProceduralColossus.hpp"

namespace EnduranceColossus
{
// CPU-only loader for the laboratory's ENDURANCE.StoneColossus GLB recipe.
// This is deliberately not a generic glTF importer. Reads all three LODs and
// their shared rig; safe on a worker thread. Failure/cancellation preserves
// output. An LFS pointer produces a diagnostic instead of an empty creature.
bool loadBakedColossus(const std::string& path, Colossus& output,
    std::string& error, const std::atomic_bool* cancel=nullptr);
}
#endif
