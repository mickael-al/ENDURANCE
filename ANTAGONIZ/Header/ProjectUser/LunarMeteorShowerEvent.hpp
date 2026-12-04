#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include "MeteorShowerAudio.hpp"

struct ptrClass;

namespace EnduranceMeteor
{
struct EventSettings
{
    std::array<std::string, 3> files{{
        "../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_1.glb",
        "../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_2.glb",
        "../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_3.glb"}};
    float duration = 90.0f;
    float minSize = 20.0f, maxSize = 1000.0f;
    float speed = 600.0f, spawnInterval = 3.0f;
    std::uint32_t seed = 1;
    bool effects = true;
    bool audio = true;
    MeteorAudioSettings audioSettings;
};

// Created by the director only when this event is selected. Loading, drawing,
// terrain queries and effect lifetimes belong to the event, never to its timer.
class LunarMeteorShowerEvent final
{
public:
    LunarMeteorShowerEvent();
    ~LunarMeteorShowerEvent();
    LunarMeteorShowerEvent(const LunarMeteorShowerEvent&) = delete;
    LunarMeteorShowerEvent& operator=(const LunarMeteorShowerEvent&) = delete;
    void start(const ptrClass* engine, const EventSettings& settings);
    void update(float elapsed);
    void setAudioSettings(bool enabled, const MeteorAudioSettings& settings);
    void stop();
    bool finished() const;
    bool failed() const;
    const std::string& error() const;
    void onGUI();
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
