#include "EnduranceCharacterHazards.hpp"
#include "EnduranceCharacterRecovery.hpp"
#include "EnduranceLocomotion.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace Endurance;
using namespace EnduranceCharacter;
namespace
{
void require(bool value, const char* message)
{ if (!value) throw std::runtime_error(message); }

// Analytic terrain replaces only the engine query boundary. The movement,
// impact classification and failure state machine below are production code.
class Terrain final : public Ge::CharacterSurfaceQuery
{
public:
    float level = 10;
    bool available = true;
    unsigned queries = 0;
    bool intersect(const glm::vec3& from, const glm::vec3& to, Ge::SurfaceHit& hit)
    {
        ++queries;
        if (!available || std::abs(to.y - from.y) < 1.e-8f) return false;
        const float fraction = (level - from.y) / (to.y - from.y);
        if (fraction < 0 || fraction > 1) return false;
        hit = {};
        hit.fraction = fraction;
        hit.point = glm::mix(from, to, fraction);
        hit.normal = {0, 1, 0};
        hit.anchor = {1, hit.point, hit.normal};
        hit.kind = Ge::SurfaceKind::ProceduralTerrain;
        return true;
    }
    bool raycast(const glm::vec3& from, const glm::vec3& to, Ge::SurfaceHit& hit) override
    { return intersect(from, to, hit); }
    bool sweepCapsule(const glm::vec3& from, const glm::vec3& to, float, float,
        Ge::SurfaceHit& hit) override
    {
        if (to.y >= from.y) { ++queries; return false; }
        return intersect(from, to, hit);
    }
    bool recoverCapsule(const glm::vec3& feet, float, float, glm::vec3& correction) override
    {
        ++queries;
        correction = {0, available ? (std::max)(0.0f, level - feet.y) : 0.0f, 0};
        return correction.y > 0;
    }
    bool resolveAnchor(const Ge::SurfaceAnchor& anchor, glm::vec3& point,
        glm::vec3& normal, glm::vec3& velocity) override
    {
        ++queries;
        if (!available || anchor.id != 1) return false;
        point = anchor.localPoint; point.y = level;
        normal = {0, 1, 0}; velocity = glm::vec3(0);
        return true;
    }
};

RecoveryObservation observe(const Locomotion& motion, const CharacterHazards& hazards, float seaLevel = 0)
{
    const auto& state = motion.state();
    RecoveryObservation observation;
    observation.position = glm::dvec3(state.position);
    observation.forward = state.forward;
    observation.simulationSeconds = state.seconds;
    const bool terrain = !state.spawnPending && !state.waitingForCollision && state.grounded &&
        state.support.anchor.id && state.support.kind == Ge::SurfaceKind::ProceduralTerrain;
    observation.drowned = !state.spawnPending && state.position.y + motion.settings.height * .45f < seaLevel;
    observation.terrainReady = terrain && state.position.y > seaLevel + .05f;
    observation.checkpointAllowed = observation.terrainReady && !state.externallyLaunched &&
        !hazards.isUnsafe(observation.position, motion.settings.radius, motion.settings.height);
    return observation;
}

void flightFailureAndRespawn(float dt)
{
    Terrain terrain;
    Locomotion motion;
    CharacterRecovery recovery;
    CharacterHazards hazards;
    hazards.setEnabled(true);
    motion.reset({-100, 10.006f, 0}, {30, 0, 0}, false, {1, 0, 0});
    LocomotionInput run; run.wishMove = {1, 0, 0};
    for (unsigned frame = 0; frame < unsigned(std::lround(3 / dt)); ++frame)
    {
        motion.step(dt, run, terrain);
        recovery.update(dt, observe(motion, hazards));
    }
    require(recovery.hasCheckpoint() && recovery.phase() == RecoveryPhase::Playing &&
        recovery.fade() == 0 && !recovery.inputLocked(), "Dry terrain did not establish a playable checkpoint");
    const auto savedBeforeFlight = recovery.checkpoint();
    require(savedBeforeFlight.position.x < motion.state().position.x - 10,
        "Checkpoint promotion retained the current frame instead of a stable preceding position");

    const auto incoming = meteorHazard(glm::dvec3(motion.state().position) - glm::dvec3(30, .006, 0),
        {0, 1, 0}, {100, -200, 0}, 20, 1);
    require(hazards.emit(incoming), "Active event failed to publish a meteor contact");
    CharacterHazard impact;
    require(hazards.take(impact) && !hazards.take(impact), "An impact must be consumed exactly once");
    const auto response = evaluateHazard(incoming, glm::dvec3(motion.state().position), .22f, 1.7f);
    require(response.response == CharacterHazardResponseKind::Launch && response.velocity.x > 0 && response.velocity.y > 0,
        "Near meteor impact did not produce outward and upward knockback");
    const auto previousVelocity = motion.state().velocity;
    require(motion.launch(response.velocity) &&
        glm::length(motion.state().velocity - previousVelocity - response.velocity) < .0001f,
        "Impact response did not reach the physical capsule as an added impulse");
    bool predictedLanding = false;
    for (unsigned frame = 0; frame < unsigned(std::lround(10 / dt)); ++frame)
    {
        motion.step(dt, {}, terrain);
        hazards.advance(dt);
        recovery.update(dt, observe(motion, hazards));
        const auto& state = motion.state();
        predictedLanding |= !state.grounded && state.velocity.y < 0 && state.landingPredicted &&
            state.predictedLandingSeconds > 0 && state.predictedLandingSeconds <= .65f;
        require(recovery.checkpoint().position == savedBeforeFlight.position,
            "Airborne knockback replaced the previous valid terrain checkpoint");
        if (state.grounded) break;
    }
    require(predictedLanding && motion.state().grounded && !motion.state().externallyLaunched &&
        motion.state().externalLaunchSequence == 1 && motion.state().landingSequence == 1,
        "The real motion pipeline did not predict recovery and land exactly once after a shockwave");

    // A direct colossus footprint is fatal rather than another launch. Its
    // exclusion region must survive clearing queued hits during respawn.
    const auto crush = colossusHazard(glm::dvec3(motion.state().position) - glm::dvec3(0, .006, 0),
        {0, 1, 0}, 10, 2);
    require(hazards.emit(crush) && hazards.take(impact), "Colossus step was not delivered");
    require(evaluateHazard(impact, glm::dvec3(motion.state().position), .22f, 1.7f).response ==
        CharacterHazardResponseKind::Fatal, "Direct colossus contact was not fatal");
    require(!hazards.isUnsafe(recovery.checkpoint().position, .22f, 1.7f),
        "Failure fixture lacks a previously validated point outside the impact footprint");
    require(recovery.requestFailure(FailureReason::Colossus) && recovery.inputLocked(),
        "Fatal impact did not lock controls and begin recovery");
    const auto crushedPosition = motion.state().position;
    RecoveryCheckpoint destination;
    float previousFade = 0;
    while (recovery.phase() == RecoveryPhase::FadeOut)
    {
        // The game freezes physical motion during the outgoing fade.
        recovery.update(dt, observe(motion, hazards));
        require(recovery.fade() >= previousFade && motion.state().position == crushedPosition,
            "Outgoing fade reversed or allowed the failed character to continue moving");
        if (recovery.phase() == RecoveryPhase::FadeOut)
            require(!recovery.consumeRespawn(destination), "Teleport escaped before the screen became black");
        previousFade = recovery.fade();
    }
    require(recovery.fade() == 1 && recovery.consumeRespawn(destination) &&
        !recovery.consumeRespawn(destination), "Fully black respawn did not issue exactly one teleport");
    require(destination.position == savedBeforeFlight.position,
        "Respawn selected a different point from the last valid terrain checkpoint");
    hazards.clearPending();
    require(hazards.isUnsafe(glm::dvec3(crushedPosition), .22f, 1.7f),
        "Respawn erased active impact footprints together with queued impacts");
    motion.reset(glm::vec3(destination.position), {}, false, destination.forward);
    terrain.available = false;
    LocomotionInput waiting; waiting.collisionReady = false;
    const unsigned queriesBeforeWait = terrain.queries;
    for (unsigned frame = 0; frame < unsigned(std::lround(2 / dt)); ++frame)
    {
        motion.step(dt, waiting, terrain);
        recovery.update(dt, observe(motion, hazards));
        require(recovery.phase() == RecoveryPhase::WaitingForTerrain && recovery.fade() == 1 &&
            recovery.inputLocked() && motion.state().position == glm::vec3(destination.position),
            "Respawn became visible or moved through absent collision geometry");
    }
    require(terrain.queries == queriesBeforeWait, "Waiting for geometry performed unnecessary terrain queries");

    terrain.available = true;
    for (unsigned frame = 0; frame < 5; ++frame)
    {
        motion.step(dt, {}, terrain);
        recovery.update(dt, observe(motion, hazards, 20));
        require(recovery.phase() == RecoveryPhase::WaitingForTerrain && recovery.fade() == 1,
            "Loaded but submerged terrain incorrectly released the black screen");
    }
    for (unsigned frame = 0; frame < unsigned(std::lround(2 / dt)) && recovery.inputLocked(); ++frame)
    {
        motion.step(dt, {}, terrain);
        recovery.update(dt, observe(motion, hazards));
    }
    require(recovery.phase() == RecoveryPhase::Playing && recovery.fade() == 0 &&
        recovery.invulnerable() && motion.state().grounded &&
        glm::length(motion.state().forward - destination.forward) < .0001f,
        "Valid terrain did not finish fading in with checkpoint heading and temporary immunity");
    require(!recovery.requestFailure(FailureReason::Meteor), "Respawn immunity allowed an immediate second failure");
    const auto respawnedPosition = motion.state().position;
    for (unsigned frame = 0; frame < unsigned(std::lround(2 / dt)); ++frame)
    {
        motion.step(dt, run, terrain);
        recovery.update(dt, observe(motion, hazards));
    }
    require(motion.state().position.x > respawnedPosition.x + 5 && !recovery.invulnerable(),
        "The restored character failed to resume ordinary controlled motion");

    // The same checkpoint path also handles falling into water, without an
    // event or another terrain-height query from the failure state machine.
    const auto dryCheckpoint = recovery.checkpoint();
    terrain.level = -20;
    motion.reset(motion.state().position, {}, false, motion.state().forward);
    for (unsigned frame = 0; frame < unsigned(std::lround(3 / dt)) && !recovery.inputLocked(); ++frame)
    {
        motion.step(dt, {}, terrain);
        recovery.update(dt, observe(motion, hazards));
    }
    require(recovery.phase() == RecoveryPhase::FadeOut && recovery.reason() == FailureReason::Water &&
        recovery.checkpoint().position == dryCheckpoint.position,
        "Water immersion did not recover toward the previously validated dry checkpoint");
}

void dormantService()
{
    CharacterHazards hazards;
    const auto impact = meteorHazard({0, 0, 0}, {0, 1, 0}, {0, -100, 0}, 100, 1);
    require(!hazards.emit(impact) && hazards.pending() == 0 && hazards.unsafeRegions() == 0,
        "Disabled gameplay retained an event impact");
    hazards.setEnabled(true);
    require(hazards.emit(impact), "Active gameplay rejected a valid impact");
    hazards.setEnabled(false);
    hazards.advance(1);
    CharacterHazard discarded;
    require(!hazards.take(discarded) && !hazards.isUnsafe({0, 0, 0}) && hazards.unsafeRegions() == 0,
        "Disabling gameplay left historical damage or checkpoint exclusion active");
    hazards.setEnabled(true);
    require(!hazards.take(discarded), "Re-enabling gameplay replayed a previous scene's impact");
}
}

int main()
{
    try
    {
        for (float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120}) flightFailureAndRespawn(dt);
        dormantService();
        std::cout << "Character failure flow passed: real hazard -> capsule flight/landing -> fatal impact -> black teleport -> terrain/dryness wait -> restored heading/control; water and dormant service, 30/60/120Hz\n";
    }
    catch (const std::exception& error)
    { std::cerr << "Character failure flow failed: " << error.what() << '\n'; return 1; }
}
