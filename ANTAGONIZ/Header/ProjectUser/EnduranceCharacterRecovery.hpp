#pragma once

#include <array>
#include <cstddef>
#include <glm/glm.hpp>

namespace EnduranceCharacter
{
enum class FailureReason { None, Meteor, Colossus, Water, Debug };
enum class RecoveryPhase { Playing, FadeOut, WaitingForTerrain, FadeIn };

struct RecoveryCheckpoint
{
    glm::dvec3 position{0};
    glm::vec3 forward{0, 0, 1};
};

struct RecoveryObservation
{
    glm::dvec3 position{0};
    glm::vec3 forward{0, 0, 1};
    double simulationSeconds = 0;
    // Supplied by the existing physics/terrain snapshot, not another query.
    // Eligible means grounded on live, dry, walkable terrain outside hazards.
    bool checkpointAllowed = false;
    bool drowned = false;
    // Only true once the teleported actor has valid loaded ground/collision.
    bool terrainReady = false;
    bool paused = false;
};

struct RecoverySettings
{
    float checkpointHoldSeconds = .75f;
    float fadeOutSeconds = .35f, fadeInSeconds = .50f;
    float graceSeconds = 1.25f;
};

// Main-thread state only. No allocations, physics queries, file IO, render work
// or per-frame animation processing. Checkpoint history is runtime-only.
// The owner performs the one-shot teleport
// while the fade is fully black and reports the resulting terrain readiness.
class CharacterRecovery
{
public:
    RecoverySettings settings;
    void reset();
    void update(float deltaSeconds, const RecoveryObservation& observation);
    bool requestFailure(FailureReason reason);
    bool consumeRespawn(RecoveryCheckpoint& destination);
    // Before failure, the owner can reject positions inside an active hazard
    // using the same hazard predicate as checkpointAllowed. Keeps the oldest
    // validated fallback if no older point exists; never invents safe terrain.
    bool rewindCheckpoint();
    bool hasCheckpoint() const { return m_hasCheckpoint; }
    const RecoveryCheckpoint& checkpoint() const { return m_checkpoint; }
    RecoveryPhase phase() const { return m_phase; }
    FailureReason reason() const { return m_reason; }
    float fade() const { return m_fade; }
    bool inputLocked() const { return m_phase != RecoveryPhase::Playing; }
    bool invulnerable() const { return inputLocked() || m_grace > 0; }

private:
    void observeCheckpoint(const RecoveryObservation& observation);
    void rememberCheckpoint(const RecoveryCheckpoint& checkpoint);
    RecoveryCheckpoint m_checkpoint, m_candidate, m_initialCheckpoint;
    std::array<RecoveryCheckpoint, 32> m_history{};
    std::size_t m_historyHead = 0, m_historyCount = 0;
    RecoveryPhase m_phase = RecoveryPhase::Playing;
    FailureReason m_reason = FailureReason::None;
    double m_previousSimulationSeconds = 0;
    float m_candidateSeconds = 0, m_phaseSeconds = 0, m_fade = 0, m_grace = 0;
    bool m_hasCheckpoint = false, m_hasCandidate = false, m_hasClock = false;
    bool m_respawnPending = false, m_skipPostTeleportObservation = false;
};
}
