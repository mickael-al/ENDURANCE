#pragma once
#include "Services.hpp"
namespace EnduranceColossus {
struct ColossusAudioSettings {
    float volume=.85f,presenceGain=.32f,impactGain=.90f,presenceRange=6000,impactRange=8000;
};
struct ColossusAudioDiagnostics {
    unsigned readyClips=5,activeImpacts=0;
    std::string warning;
};
// Only the audio service edge is replaced: the real director routes every
// real gait contact, regardless of dust toggle, seabed or rendered LOD.
class ColossusAudio {
public:
    inline static unsigned live=0;
    ColossusAudio(Ge::SoundManager*,const std::string&) { ++live; }
    ~ColossusAudio() { --live; }
    ColossusAudioSettings settings;
    unsigned updates=0,plants=0;
    bool moving=false;
    glm::dvec3 body{0};
    FootImpactEffect last;
    void update(float,const glm::dvec3& b,const glm::dvec3&,const glm::vec3&,bool motion) {
        ++updates;body=b;moving=motion;
    }
    void clear() { moving=false; }
    bool plant(const FootImpactEffect& impact) { ++plants;last=impact;return true; }
    const ColossusAudioDiagnostics& diagnostics() const { static ColossusAudioDiagnostics d;return d; }
};
}
