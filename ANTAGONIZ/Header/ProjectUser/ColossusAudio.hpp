#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>

namespace Ge { class SoundManager; }
namespace EnduranceColossus
{
struct FootImpactEffect;

struct ColossusAudioSettings
{
    float volume = .85f;
    float presenceGain = .32f, impactGain = .90f;
    float presenceRange = 6000.0f, impactRange = 8000.0f;
};

struct ColossusAudioDiagnostics
{
    unsigned readyClips = 0, activeImpacts = 0;
    std::uint64_t impacts = 0, skipped = 0;
    bool loading = false, presencePlaying = false;
    std::string warning;
};

// One asynchronous five-buffer bank, six overlapping impact voices and one
// presence loop. Mono PCM is shared between voices; all playback is on the
// event thread. No terrain queries, file access or DSP in update()/plant().
class ColossusAudio
{
public:
    static constexpr unsigned ImpactVoices = 6;
    ColossusAudio(Ge::SoundManager* manager, const std::string& eventRoot);
    ~ColossusAudio();
    ColossusAudioSettings settings;
    void update(float dt, const glm::dvec3& bodyWorld,
        const glm::dvec3& listenerWorld, const glm::vec3& listenerForward, bool moving);
    // Contact sequences are consumed even when inaudible/not ready/paused.
    // Sound range is independent of the visual particle LOD.
    bool plant(const FootImpactEffect& impact);
    void clear();
    const ColossusAudioDiagnostics& diagnostics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
