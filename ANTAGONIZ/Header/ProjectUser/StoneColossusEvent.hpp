#pragma once

#include <memory>
#include <string>

struct ptrClass;
namespace EnduranceColossus
{
// Only configuration exists before the director reserves this event. The
// actor owns loading, walking, retirement, and cleanup once started.
struct EventSettings
{
    bool impactEffects=true, colossusAudio=true;
    float minimumEventLifetime=180.0f, retirementDistance=4000.0f, appearanceTimeout=120.0f;
    std::string colossusFile="../ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb";
    float colossusHeight=1000.0f;
    float appearanceDelay=8.0f, minimumAppearanceDistance=2500.0f;
    float movementSpeed=4.0f, stride=60.0f, stepSeconds=6.0f, footLift=35.0f;
    float footEmbed=20.0f, maximumBodyTiltDegrees=12.0f, bodyCrouch=20.0f, footSpread=.90f;
    float audioVolume=.85f, presenceGain=.32f, impactGain=.90f;
    float presenceRange=6000.0f, impactRange=8000.0f;
    float planningInterval=.5f, residencyInterval=.2f;
};
void sanitize(EventSettings& settings);

class StoneColossusEvent final
{
public:
    StoneColossusEvent();
    ~StoneColossusEvent();
    bool start(const ptrClass* engine,const EventSettings& settings,bool forced);
    void update(float elapsed);
    void stop();
    bool finished() const;
    bool failed() const;
    const std::string& error() const;
    void onGUI();
    EventSettings options;
private:
    void begin(bool forced);
    void clearActor();
    void failEvent(const std::string& error);
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
