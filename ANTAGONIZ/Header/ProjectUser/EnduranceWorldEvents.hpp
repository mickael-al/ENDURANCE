#pragma once

#include "Behaviour.hpp"
#include <memory>
#include <cstdint>
#include <string>

// Scene-owned appearance events. The first event is the wandering stone
// colossus; its actor, contacts and effects have separate, reusable owners.
// No event may create terrain loading interest on behalf of the player.
class EnduranceWorldEventsComponent final : public Behaviour
{
public:
    EnduranceWorldEventsComponent();
    ~EnduranceWorldEventsComponent() override;
    void start() override;
    void stop() override;
    void update() override;
    void fixedUpdate() override {}
    void onGUI() override;
    std::string serialize() override;
    void load(std::string data) override;
    bool forceColossus(); // Debug: bypass cadence, replace the current event.
    void cancelEvent();
    double secondsUntilNextEvent() const;

    bool enabled=true, colossusEnabled=true, impactEffects=true, colossusAudio=true;
    bool automaticEvents=true;
    std::uint32_t eventSeed=1163281742u;
    float minimumEventInterval=240.0f, maximumEventInterval=360.0f;
    float minimumEventLifetime=180.0f, retirementDistance=4000.0f, appearanceTimeout=120.0f;
    std::string colossusFile="../ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb";
    float colossusHeight=1000.0f;
    float appearanceDelay=8.0f, minimumAppearanceDistance=2500.0f;
    float movementSpeed=4.0f, stride=60.0f, stepSeconds=6.0f, footLift=35.0f;
    float footEmbed=20.0f, maximumBodyTiltDegrees=12.0f, bodyCrouch=20.0f, footSpread=.90f;
    float audioVolume=.85f, presenceGain=.32f, impactGain=.90f;
    float presenceRange=6000.0f, impactRange=8000.0f;
    float planningInterval=.5f, residencyInterval=.2f;

private:
    void sanitize();
    void beginColossus(bool forced);
    void clearActor();
    void failEvent(const std::string& error);
    struct Impl;
    std::unique_ptr<Impl> m;
};
