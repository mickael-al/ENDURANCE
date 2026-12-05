#pragma once

#include "Behaviour.hpp"
#include "StoneColossusEvent.hpp"
#include <memory>
#include <cstdint>
#include <string>

// A scene owns one scheduler and at most one triggered event. Actors own
// their own completion rules and do not exist before they are selected.
class EnduranceWorldEventsComponent final : public Behaviour, public EnduranceColossus::EventSettings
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
    bool forceColossus();
    bool forceMeteorShower();
    void cancelEvent();
    double secondsUntilNextEvent() const;

    bool enabled=true, colossusEnabled=true, meteorShowerEnabled=true;
    bool automaticEvents=true;
    std::uint32_t eventSeed=1163281742u;
    float minimumEventInterval=240.0f, maximumEventInterval=360.0f;
    bool meteorEffects=true, meteorAudio=true;
    float meteorAudioVolume=.85f, meteorFlightGain=.35f, meteorImpactGain=1.125f, meteorRubbleGain=.28f;
    float meteorFlightRange=12000.0f, meteorImpactRange=24000.0f, meteorRubbleRange=4000.0f;
    float meteorDopplerScale=.15f;
    float meteorDuration=90.0f, meteorMinimumSize=20.0f, meteorMaximumSize=1000.0f;
    float meteorSpeed=600.0f, meteorSpawnInterval=3.0f;
    std::string meteorFile1="../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_1.glb";
    std::string meteorFile2="../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_2.glb";
    std::string meteorFile3="../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_3.glb";
private:
    void sanitize();
    bool beginEvent(bool colossus,bool forced);
    bool forceEvent(bool colossus);
    void clearActive();
    struct Impl;
    std::unique_ptr<Impl> m;
};
