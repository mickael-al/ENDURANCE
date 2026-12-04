#pragma once
#include "MeteorShowerAudio.hpp"
#include <array>
#include <cstdint>
#include <string>
struct ptrClass;
namespace EnduranceMeteor
{
struct EventSettings {
    std::array<std::string,3> files;
    float duration=90,minSize=20,maxSize=500,speed=300,spawnInterval=4.5f;
    std::uint32_t seed=1;
    bool effects=true, audio=true;
    MeteorAudioSettings audioSettings;
};
// Only the meteor event boundary is substituted in the director test. Its
// production loading/flight/render/effects integration has a separate runner.
class LunarMeteorShowerEvent {
public:
    inline static unsigned live=0,starts=0,updates=0,stops=0;
    EventSettings settings;
    bool complete=false,rejected=false;
    float age=0;
    std::string message;
    LunarMeteorShowerEvent() { ++live; }
    ~LunarMeteorShowerEvent() { stop();--live; }
    void start(const ptrClass*,const EventSettings& value) { settings=value; ++starts; }
    void setAudioSettings(bool enabled,const MeteorAudioSettings& value) {
        settings.audio=enabled;settings.audioSettings=value;
    }
    void update(float dt) { ++updates;age+=dt;complete=age>=settings.duration; }
    void stop() { ++stops; }
    bool finished() const { return complete || rejected; }
    bool failed() const { return rejected; }
    const std::string& error() const { return message; }
    void onGUI() {}
};
}
