#include "EnduranceCharacterRecovery.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace EnduranceCharacter;
namespace
{
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }
bool near(double a, double b) { return std::abs(a - b) < 1.e-6; }
struct Fixture
{
    CharacterRecovery recovery;
    RecoveryObservation observation;
    Fixture()
    {
        observation.position = {1000000000.125, 12.5, -1000000000.375};
        observation.forward = {2, .5f, 0};
        observation.checkpointAllowed = observation.terrainReady = true;
    }
    void tick(float dt = .1f, bool advanceSimulation = true)
    {
        if (advanceSimulation) observation.simulationSeconds += dt;
        recovery.update(dt, observation);
    }
    void black()
    {
        for (int i = 0; i < 10 && recovery.phase() != RecoveryPhase::WaitingForTerrain; ++i) tick();
        require(recovery.phase() == RecoveryPhase::WaitingForTerrain && recovery.fade() == 1,
            "Failure did not reach fully black waiting state");
    }
};

void checkpoints()
{
    Fixture f;
    require(!f.recovery.hasCheckpoint() && !f.recovery.requestFailure(FailureReason::Meteor),
        "Failure invented an unvalidated initial respawn point");
    f.observation.checkpointAllowed = false;
    f.tick();
    require(!f.recovery.hasCheckpoint(), "Unsafe initial observation became a checkpoint");
    f.observation.checkpointAllowed = true;
    f.tick();
    require(f.recovery.hasCheckpoint() && f.recovery.checkpoint().position == f.observation.position,
        "First validated placement was not immediately recoverable in double precision");
    require(glm::length(f.recovery.checkpoint().forward - glm::vec3(1, 0, 0)) < 1.e-6f,
        "Checkpoint heading was not normalized horizontally");
    const auto initial = f.recovery.checkpoint().position;
    f.observation.position.x += 40;
    for (int i = 0; i < 8; ++i) f.tick();
    require(f.recovery.checkpoint().position == initial,
        "Checkpoint saved a position before it had been continuously safe");
    f.observation.position.x += 40;
    for (int i = 0; i < 8; ++i) f.tick();
    require(near(f.recovery.checkpoint().position.x, initial.x + 40),
        "Safe history did not retain the older candidate instead of the current impact frame");
    const auto saved = f.recovery.checkpoint().position;
    f.observation.checkpointAllowed = false;
    f.observation.position.x += 100;
    for (int i = 0; i < 20; ++i) f.tick();
    require(f.recovery.checkpoint().position == saved, "Hazard/collision gap replaced the valid checkpoint");
    f.observation.checkpointAllowed = true;
    for (int i = 0; i < 20; ++i) f.tick(.1f, false);
    require(f.recovery.checkpoint().position == saved, "Frozen physics clock promoted a checkpoint");

    // History stays bounded, but initial validated terrain survives even after
    // long travel. The owner can discard all recent points covered by an event.
    for (int step = 0; step < 40; ++step)
    {
        f.observation.position.x += 10;
        for (int i = 0; i < 8; ++i) f.tick();
    }
    unsigned rewinds = 0;
    while (f.recovery.rewindCheckpoint())
    { require(++rewinds <= 33, "Checkpoint history grew beyond its fixed budget"); }
    require(rewinds == 33 && f.recovery.checkpoint().position == initial,
        "Rejecting recent unsafe points lost the initial validated fallback");

    // The pinned initial point can itself lie inside a new hazard. A failed
    // rewind must not repeatedly erase validation of newly reached dry ground.
    Fixture unsafeInitial; unsafeInitial.tick();
    unsafeInitial.observation.position.x += 40;
    for (int i = 0; i < 16; ++i)
    {
        require(!unsafeInitial.recovery.rewindCheckpoint(), "Unexpected older point before candidate promotion");
        unsafeInitial.tick();
    }
    require(unsafeInitial.recovery.checkpoint().position == unsafeInitial.observation.position,
        "Repeatedly rejecting the oldest fallback prevented a new safe checkpoint");
}

void failureAndRespawn()
{
    Fixture f; f.tick();
    const auto checkpoint = f.recovery.checkpoint();
    require(f.recovery.requestFailure(FailureReason::Colossus), "Valid checkpoint could not begin failure");
    require(f.recovery.inputLocked() && f.recovery.invulnerable() && f.recovery.fade() == 0,
        "Failure did not immediately lock input and reject overlapping hazards");
    require(!f.recovery.requestFailure(FailureReason::Meteor), "Second impact restarted failure");
    require(!f.recovery.rewindCheckpoint(), "Respawn target changed after failure began");
    RecoveryCheckpoint destination;
    require(!f.recovery.consumeRespawn(destination), "Character teleported before the screen was black");
    f.tick(.1f);
    const float partial = f.recovery.fade();
    require(partial > 0 && partial < 1, "Fade-out jumped directly to black");
    f.observation.paused = true;
    for (int i = 0; i < 10; ++i) f.tick();
    require(f.recovery.fade() == partial, "Paused failure continued fading");
    f.observation.paused = false;
    f.black();
    f.tick();
    require(f.recovery.phase() == RecoveryPhase::WaitingForTerrain,
        "Old ready observation skipped the required teleport");
    require(f.recovery.consumeRespawn(destination) && destination.position == checkpoint.position &&
        destination.forward == checkpoint.forward, "One-shot teleport lost checkpoint transform");
    require(!f.recovery.consumeRespawn(destination), "Respawn teleport was repeated");
    f.tick(); // Discard the first potentially stale post-teleport observation.
    require(f.recovery.phase() == RecoveryPhase::WaitingForTerrain, "Stale physics snapshot began fade-in");
    f.observation.position.x += 100;
    for (int i = 0; i < 10; ++i) f.tick();
    require(f.recovery.fade() == 1, "Ready terrain at the old impact position confirmed respawn");
    f.observation.position = destination.position;
    f.observation.terrainReady = false;
    for (int i = 0; i < 100; ++i) f.tick(1);
    require(f.recovery.phase() == RecoveryPhase::WaitingForTerrain && f.recovery.inputLocked(),
        "Streaming timeout exposed absent collision or released controls");
    f.observation.terrainReady = true;
    f.tick();
    require(f.recovery.phase() == RecoveryPhase::FadeIn && f.recovery.fade() == 1,
        "Confirmed loaded terrain did not begin fade-in");
    f.tick(.25f);
    require(near(f.recovery.fade(), .5) && f.recovery.inputLocked(), "Fade-in was not continuous and locked");
    f.observation.terrainReady = false;
    f.tick();
    require(f.recovery.phase() == RecoveryPhase::WaitingForTerrain && f.recovery.fade() == 1 &&
        !f.recovery.consumeRespawn(destination), "Terrain loss during fade-in teleported again or exposed void");
    f.observation.terrainReady = true;
    f.tick(); f.tick(.25f); f.tick(.25f);
    require(f.recovery.phase() == RecoveryPhase::Playing && f.recovery.fade() == 0 &&
        !f.recovery.inputLocked() && f.recovery.invulnerable(), "Recovery did not return control with temporary protection");
    require(!f.recovery.requestFailure(FailureReason::Meteor), "Freshly respawned actor immediately failed again");
    f.observation.position.x += 20;
    f.tick(1);
    require(f.recovery.checkpoint().position == checkpoint.position,
        "Respawn protection promoted an unsafe new checkpoint");
    f.tick(.30f);
    require(!f.recovery.invulnerable() && f.recovery.requestFailure(FailureReason::Meteor),
        "Respawn protection never expired");
    f.recovery.reset();
    require(!f.recovery.hasCheckpoint() && !f.recovery.inputLocked() && !f.recovery.invulnerable() &&
        !f.recovery.consumeRespawn(destination), "Reset retained a failure or teleport request");
}

void waterAndInvalidData()
{
    Fixture f; f.tick();
    const auto saved = f.recovery.checkpoint().position;
    f.observation.position.y = -10;
    f.observation.drowned = true;
    f.tick();
    require(f.recovery.reason() == FailureReason::Water && f.recovery.inputLocked() &&
        f.recovery.checkpoint().position == saved, "Water failed to preserve the last dry checkpoint");
    const auto phase = f.recovery.phase();
    const float alpha = f.recovery.fade();
    for (float dt : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity()}) f.tick(dt, false);
    require(f.recovery.phase() == phase && f.recovery.fade() == alpha, "Invalid elapsed time advanced recovery");

    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
        for (unsigned field = 0; field < 3; ++field)
        {
            Fixture invalid;
            if (field == 0) invalid.observation.position.x = bad;
            if (field == 1) invalid.observation.simulationSeconds = bad;
            if (field == 2) invalid.observation.forward.z = static_cast<float>(bad);
            invalid.tick(.1f, false);
            require(!invalid.recovery.hasCheckpoint(), "Non-finite snapshot created a checkpoint");
        }
    Fixture settings; settings.tick();
    settings.recovery.settings.fadeOutSeconds = std::numeric_limits<float>::quiet_NaN();
    require(settings.recovery.requestFailure(FailureReason::Debug), "Debug failure unavailable");
    settings.black();
}
}

int main()
{
    try
    {
        checkpoints(); failureAndRespawn(); waterAndInvalidData();
        std::cout << "Character recovery: bounded delayed safe history, double-precision checkpoints, one-shot black-screen teleport, collision readiness, pause, water and grace passed\n";
    }
    catch (const std::exception& error)
    { std::cerr << "Character recovery: " << error.what() << '\n'; return 1; }
}
