#include "EnduranceCharacterRecovery.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace EnduranceCharacter
{
namespace
{
bool finite(float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return (bits & UINT64_C(0x7ff0000000000000)) != UINT64_C(0x7ff0000000000000);
}
bool finite(const glm::dvec3& value) { return finite(value.x) && finite(value.y) && finite(value.z); }
bool finite(const glm::vec3& value) { return finite(value.x) && finite(value.y) && finite(value.z); }
float bounded(float value, float fallback, float low, float high)
{ return finite(value) ? std::clamp(value, low, high) : fallback; }
float smooth(float value)
{
    const float t = std::clamp(value, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
RecoveryCheckpoint snapshot(const RecoveryObservation& observation)
{
    glm::vec3 forward(observation.forward.x, 0, observation.forward.z);
    const float lengthSquared = glm::dot(forward, forward);
    forward = finite(lengthSquared) && lengthSquared > 1.e-8f
        ? forward / std::sqrt(lengthSquared) : glm::vec3(0, 0, 1);
    return {observation.position, forward};
}
}

void CharacterRecovery::reset()
{
    m_checkpoint = m_candidate = m_initialCheckpoint = {};
    m_history = {};
    m_historyHead = m_historyCount = 0;
    m_phase = RecoveryPhase::Playing;
    m_reason = FailureReason::None;
    m_previousSimulationSeconds = 0;
    m_candidateSeconds = m_phaseSeconds = m_fade = m_grace = 0;
    m_hasCheckpoint = m_hasCandidate = m_hasClock = false;
    m_respawnPending = m_skipPostTeleportObservation = false;
}

bool CharacterRecovery::requestFailure(FailureReason reason)
{
    if (!m_hasCheckpoint || reason == FailureReason::None || invulnerable()) return false;
    m_phase = RecoveryPhase::FadeOut;
    m_reason = reason;
    m_phaseSeconds = m_fade = 0;
    m_hasCandidate = false;
    m_candidateSeconds = 0;
    m_respawnPending = m_skipPostTeleportObservation = false;
    return true;
}

bool CharacterRecovery::consumeRespawn(RecoveryCheckpoint& destination)
{
    if (m_phase != RecoveryPhase::WaitingForTerrain || !m_respawnPending) return false;
    destination = m_checkpoint;
    m_respawnPending = false;
    // The calling frame may still contain the pre-teleport physics snapshot.
    m_skipPostTeleportObservation = true;
    m_hasClock = false;
    return true;
}

void CharacterRecovery::rememberCheckpoint(const RecoveryCheckpoint& checkpoint)
{
    if (m_hasCheckpoint)
    {
        m_history[m_historyHead] = m_checkpoint;
        m_historyHead = (m_historyHead + 1) % m_history.size();
        m_historyCount = (std::min)(m_historyCount + 1, m_history.size());
    }
    else m_initialCheckpoint = checkpoint;
    m_checkpoint = checkpoint;
    m_hasCheckpoint = true;
}

bool CharacterRecovery::rewindCheckpoint()
{
    if (!m_hasCheckpoint || m_phase != RecoveryPhase::Playing) return false;
    if (m_historyCount)
    {
        m_hasCandidate = false;
        m_candidateSeconds = 0;
        m_historyHead = (m_historyHead + m_history.size() - 1) % m_history.size();
        m_checkpoint = m_history[m_historyHead];
        --m_historyCount;
        return true;
    }
    const glm::dvec3 delta = m_initialCheckpoint.position - m_checkpoint.position;
    if (glm::dot(delta, delta) <= 1.e-10) return false;
    m_hasCandidate = false;
    m_candidateSeconds = 0;
    m_checkpoint = m_initialCheckpoint;
    return true;
}

void CharacterRecovery::observeCheckpoint(const RecoveryObservation& observation)
{
    const bool valid = observation.checkpointAllowed && !observation.drowned &&
        finite(observation.position) && finite(observation.forward) && finite(observation.simulationSeconds);
    const double elapsed = m_hasClock ? observation.simulationSeconds - m_previousSimulationSeconds : 0;
    m_previousSimulationSeconds = observation.simulationSeconds;
    m_hasClock = finite(observation.simulationSeconds);
    if (!valid || !finite(elapsed) || elapsed < 0 || elapsed > 1)
    {
        m_hasCandidate = false;
        m_candidateSeconds = 0;
        return;
    }
    if (!m_hasCheckpoint)
    {
        // A validated initial placement is immediately recoverable. Subsequent
        // checkpoints are deliberately older than the current impact frame.
        rememberCheckpoint(snapshot(observation));
    }
    if (!m_hasCandidate)
    {
        m_candidate = snapshot(observation);
        m_hasCandidate = true;
        m_candidateSeconds = 0;
        return;
    }
    m_candidateSeconds += static_cast<float>(elapsed);
    const float hold = bounded(settings.checkpointHoldSeconds, .75f, .20f, 5.0f);
    if (m_candidateSeconds < hold) return;
    // At most five promotions per simulation second, and only useful movement
    // changes the saved point. A frozen render/physics snapshot cannot promote.
    const glm::dvec3 delta = m_candidate.position - m_checkpoint.position;
    if (glm::dot(delta, delta) >= .25 * .25 ||
        glm::dot(m_candidate.forward, m_checkpoint.forward) < .985f)
        rememberCheckpoint(m_candidate);
    m_candidate = snapshot(observation);
    m_candidateSeconds = 0;
}

void CharacterRecovery::update(float deltaSeconds, const RecoveryObservation& observation)
{
    if (observation.paused)
    {
        // Discard any simulated interval edited while paused, not its progress.
        m_previousSimulationSeconds = observation.simulationSeconds;
        m_hasClock = finite(observation.simulationSeconds);
        return;
    }
    const float dt = bounded(deltaSeconds, 0, 0, 1);
    if (dt <= 0) return;
    switch (m_phase)
    {
    case RecoveryPhase::Playing:
        m_grace = (std::max)(0.0f, m_grace - dt);
        if (observation.drowned && requestFailure(FailureReason::Water)) return;
        // Never replace the safe checkpoint during respawn protection.
        if (m_grace <= 0) observeCheckpoint(observation);
        else { m_hasCandidate = false; m_hasClock = false; }
        return;
    case RecoveryPhase::FadeOut:
        m_phaseSeconds += dt;
        m_fade = smooth(m_phaseSeconds / bounded(settings.fadeOutSeconds, .35f, .05f, 5));
        if (m_fade >= 1)
        {
            m_phase = RecoveryPhase::WaitingForTerrain;
            m_phaseSeconds = 0;
            m_respawnPending = true;
        }
        return;
    case RecoveryPhase::WaitingForTerrain:
        m_fade = 1;
        if (m_respawnPending) return;
        if (m_skipPostTeleportObservation)
        { m_skipPostTeleportObservation = false; return; }
        // Stay black indefinitely while terrain is streaming; there is no
        // timeout that releases controls over absent collision geometry.
        if (observation.terrainReady && !observation.drowned && finite(observation.position))
        {
            const glm::dvec3 delta = observation.position - m_checkpoint.position;
            const double distanceSquared = glm::dot(delta, delta);
            if (finite(distanceSquared) && distanceSquared <= 4.0 * 4.0)
            {
                m_phase = RecoveryPhase::FadeIn;
                m_phaseSeconds = 0;
            }
        }
        return;
    case RecoveryPhase::FadeIn:
        if (!observation.terrainReady || observation.drowned)
        {
            m_phase = RecoveryPhase::WaitingForTerrain;
            m_phaseSeconds = 0;
            m_fade = 1;
            return;
        }
        m_phaseSeconds += dt;
        m_fade = 1 - smooth(m_phaseSeconds / bounded(settings.fadeInSeconds, .50f, .05f, 5));
        if (m_fade <= 0)
        {
            m_phase = RecoveryPhase::Playing;
            m_reason = FailureReason::None;
            m_phaseSeconds = 0;
            m_grace = bounded(settings.graceSeconds, 1.25f, 0, 10);
            m_hasCandidate = m_hasClock = false;
        }
        return;
    }
}
}
