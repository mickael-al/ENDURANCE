#include "EnduranceFootstepContact.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace EnduranceCharacter;
namespace
{
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }

struct Fixture
{
    FootstepEvent event;
    LocomotionState state;
    LocomotionPoseDiagnostics pose;
    Fixture()
    {
        event.sequence = 1;
        state.grounded = true;
        state.spawnPending = state.waitingForCollision = false;
        state.mode = LocomotionMode::Grounded;
        state.velocity = state.relativeVelocity = {0, 0, 8};
        for (unsigned side = 0; side < 2; ++side)
        {
            auto& probe = state.footProbes[side];
            probe.valid = true;
            probe.surface.anchor.id = side + 1;
            probe.surface.kind = Ge::SurfaceKind::ProceduralTerrain;
            probe.surface.point = {side == 0 ? .12f : -.12f, 0, 0};
            pose.footClearance[side] = .08f;
            pose.feetWorld[side] = probe.surface.point + glm::vec3(0, .08f, 0);
        }
    }
};

void reject(const Fixture& f, const char* message)
{
    FootstepContact result;
    require(!footstepContact(f.event, f.state, f.pose, result), message);
}

void geometry()
{
    Fixture f; FootstepContact result;
    for (unsigned side = 0; side < 2; ++side)
    {
        f.event.foot = side;
        require(footstepContact(f.event, f.state, f.pose, result), "Low terrain foot was rejected");
        require(glm::length(result.point - (f.state.footProbes[side].surface.point + glm::vec3(0, .012f, 0))) < .00001f &&
            glm::length(result.normal - glm::vec3(0, 1, 0)) < .00001f,
            "Left/right event did not use its own sole and terrain plane");
    }
    // Projection must happen along the measured normal, not worldY. The ankle
    // clearance is vertical and remains separate from the small surface bias.
    f.event.foot = 0;
    const glm::vec3 normal = glm::normalize(glm::vec3(.3f, 1, -.2f));
    const glm::vec3 tangent = glm::normalize(glm::cross(normal, glm::vec3(0, 0, 1)));
    auto& hit = f.state.footProbes[0].surface;
    hit.point = {4, 2, 8}; hit.normal = normal * 1.1f;
    f.pose.feetWorld[0] = hit.point + tangent * .25f + normal * .06f + glm::vec3(0, .08f, 0);
    require(footstepContact(f.event, f.state, f.pose, result), "Nearby sloped terrain contact was rejected");
    require(glm::length(result.point - (hit.point + tangent * .25f + normal * .012f)) < .00001f &&
        glm::length(result.normal - normal) < .00001f,
        "Slope contact was not projected and biased along a normalized surface normal");

    Fixture raised; raised.pose.feetWorld[0].y += .161f;
    reject(raised, "Raised swing foot emitted a ground effect");
    Fixture sunk; sunk.pose.feetWorld[0].y -= .141f;
    reject(sunk, "Deeply penetrating foot emitted a surface effect");
    Fixture remote; remote.pose.feetWorld[0].x += .801f;
    reject(remote, "Old foot probe was extrapolated across more than one stride");
    Fixture steep; steep.state.footProbes[0].surface.normal = glm::normalize(glm::vec3(1, .3f, 0));
    reject(steep, "Wall-like surface emitted a terrain footstep");
    Fixture normalMissing; normalMissing.state.footProbes[0].surface.normal = glm::vec3(0);
    reject(normalMissing, "Zero surface normal entered contact projection");
}

void eligibility()
{
    Fixture idle; idle.state.relativeVelocity = glm::vec3(0);
    idle.state.velocity = {12, 0, 0}; // Idle while carried by a moving support.
    reject(idle, "World velocity emitted footsteps while idle relative to the support");
    Fixture slow; slow.state.relativeVelocity = {0, 0, .34f};
    reject(slow, "Subthreshold idle drift emitted a footstep");
    Fixture air; air.state.grounded = false; air.state.mode = LocomotionMode::Airborne;
    reject(air, "Airborne animation contact emitted a terrain effect");
    Fixture hanging; hanging.state.mode = LocomotionMode::Hanging;
    reject(hanging, "Hand-constrained hanging emitted a footstep");
    Fixture waiting; waiting.state.waitingForCollision = true;
    reject(waiting, "Streaming pause emitted a stale footstep");
    Fixture spawn; spawn.state.spawnPending = true;
    reject(spawn, "Unplaced character emitted a terrain footstep");
    Fixture generic; generic.state.footProbes[0].surface.kind = Ge::SurfaceKind::Generic;
    reject(generic, "Generic prop or creature inherited the ground biome's dust");
    Fixture missing; missing.state.footProbes[0].valid = false;
    reject(missing, "Missing surface probe emitted a footstep");
    Fixture removed; removed.state.footProbes[0].surface.anchor.id = 0;
    reject(removed, "Surface without a live identity emitted a footstep");
    Fixture stale; stale.event.ageSeconds = .101f;
    reject(stale, "A stale authored contact was replayed against current geometry");
    Fixture future; future.event.ageSeconds = -.001f;
    reject(future, "Negative event age was accepted");
    Fixture badIndex; badIndex.event.foot = 2;
    reject(badIndex, "Out-of-range foot index was accepted");
    Fixture badClearance; badClearance.pose.footClearance[0] = -.01f;
    reject(badClearance, "Negative ankle-to-sole clearance was accepted");
    badClearance.pose.footClearance[0] = .31f;
    reject(badClearance, "Unnormalized ankle-to-sole clearance was accepted");
}

void finiteGuards()
{
    for (float value : {std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()})
    {
        Fixture age; age.event.ageSeconds = value;
        reject(age, "Non-finite event age was accepted");
        Fixture clearance; clearance.pose.footClearance[0] = value;
        reject(clearance, "Non-finite ankle clearance was accepted");
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            Fixture velocity; velocity.state.relativeVelocity[axis] = value;
            reject(velocity, "Non-finite relative velocity was accepted");
            Fixture ankle; ankle.pose.feetWorld[0][axis] = value;
            reject(ankle, "Non-finite corrected ankle was accepted");
            Fixture point; point.state.footProbes[0].surface.point[axis] = value;
            reject(point, "Non-finite surface point was accepted");
            Fixture normal; normal.state.footProbes[0].surface.normal[axis] = value;
            reject(normal, "Non-finite surface normal was accepted");
        }
    }
}
}

int main()
{
    try
    {
        geometry(); eligibility(); finiteGuards();
        std::cout << "Footstep contacts passed: both feet, flat/slope projection, terrain provenance, low-foot validation, state/age exclusions and finite guards\n";
    }
    catch (const std::exception& error)
    { std::cerr << "Footstep contacts failed: " << error.what() << '\n'; return 1; }
}
