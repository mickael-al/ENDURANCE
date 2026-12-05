#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string>

namespace Ge { class SoundManager; }
namespace EnduranceMeteor
{
struct Instance;
struct Impact;

struct MeteorAudioSettings
{
    float volume = .85f;
    float flightGain = .35f, impactGain = 1.125f, debrisGain = .42f, rubbleGain = .28f;
    // Metres from the source centre. These are true silence boundaries, not
    // OpenAL's attenuation clamp. Small fragments use one third of the range
    // (one quarter for rubble); 1000 m fragments use the full range.
    float flightRange = 12000.0f, impactRange = 24000.0f, rubbleRange = 4000.0f;
    // Artistic velocity only: actual movement/position is never modified.
    // Keep the 600 m/s meteors below OpenAL's sonic singularity.
    float dopplerVelocityScale = .15f;
};

struct MeteorAudioDiagnostics
{
    unsigned readyClips = 0, activeFlights = 0, activeImpacts = 0;
    std::uint64_t impacts = 0, skipped = 0;
    bool loading = false;
    std::string warning;
};

// Event-owned fixed voice pools sharing seven asynchronously decoded mono
// buffers. No file access, terrain query, decode or allocation in playback.
// Positions are subtracted in double precision before listener-space panning.
class MeteorShowerAudio final
{
public:
    static constexpr unsigned FlightVoices = 8, BoomVoices = 8, DebrisVoices = 8, RubbleVoices = 4;
    MeteorShowerAudio(Ge::SoundManager* manager, const std::string& eventRoot);
    ~MeteorShowerAudio();
    MeteorShowerAudio(const MeteorShowerAudio&) = delete;
    MeteorShowerAudio& operator=(const MeteorShowerAudio&) = delete;
    MeteorAudioSettings settings;
    void update(float dt, const Instance* instances, std::size_t count,
        const glm::dvec3& listenerWorld, const glm::vec3& listenerForward);
    // Call once at validated first contact, after update(). Missing/not-ready
    // sounds are consumed, never replayed later when loading finishes.
    bool impact(const Impact& impact);
    void clear();
    bool active() const;
    const MeteorAudioDiagnostics& diagnostics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
