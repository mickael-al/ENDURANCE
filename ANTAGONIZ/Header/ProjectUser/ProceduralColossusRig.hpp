#ifndef ENDURANCE_PROCEDURAL_COLOSSUS_RIG_HPP
#define ENDURANCE_PROCEDURAL_COLOSSUS_RIG_HPP

#include "ProceduralColossus.hpp"

namespace EnduranceColossus
{
struct Pose
{
    std::vector<glm::mat4> global;  // Model-space joint transforms.
    std::vector<glm::mat4> palette; // global[joint] * inverseBind[joint].
};

// CPU-only helpers. Failed calls leave the output pose unchanged.
bool restPose(const Colossus& asset, Pose& pose);
bool validateRig(const Colossus& asset, std::string& error);

// Diagnostic two-bone IK, starting from the bind pose on every call.
// Target is the ANKLE in model-space metres, not the sole or a world position.
// The foot keeps its bind orientation; its local footOffset still locates the
// sole. An exact bind target preserves the exact bind pose (no IK drift).
bool solveLegPose(const Colossus& asset, std::size_t leg,
    const glm::vec3& ankleTarget, Pose& pose);
}
#endif
