#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "EnduranceWorldEvents.hpp"
#define CLEAR_REGISTRY
#include "LunarMeteorShowerEvent.hpp"
#include "WorldEventScheduler.hpp"
#include "Engine.hpp"
#include "PointeurClass.hpp"
#include "CameraManager.hpp"
#include "Time.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <cstring>

REGISTER(Behaviour,EnduranceWorldEventsComponent,enabled,colossusEnabled,impactEffects,
    colossusFile,colossusHeight,appearanceDelay,minimumAppearanceDistance,movementSpeed,
    stride,stepSeconds,footLift,footEmbed,maximumBodyTiltDegrees,bodyCrouch,footSpread,planningInterval,residencyInterval,
    colossusAudio,audioVolume,presenceGain,impactGain,presenceRange,impactRange,
    automaticEvents,eventSeed,minimumEventInterval,maximumEventInterval,minimumEventLifetime,retirementDistance,appearanceTimeout,
    meteorShowerEnabled,meteorEffects,meteorDuration,meteorMinimumSize,meteorMaximumSize,meteorSpeed,meteorSpawnInterval,
    meteorFile1,meteorFile2,meteorFile3,
    meteorAudio,meteorAudioVolume,meteorFlightGain,meteorImpactGain,meteorRubbleGain,
    meteorFlightRange,meteorImpactRange,meteorRubbleRange,meteorDopplerScale);

namespace
{
EnduranceWorldEventsComponent* activeEvents=nullptr;
float eventBounded(float value,float fallback,float minimum,float maximum)
{
    std::uint32_t bits=0;std::memcpy(&bits,&value,sizeof bits);
    return (bits&0x7f800000u)==0x7f800000u ? fallback : std::clamp(value,minimum,maximum);
}
EnduranceMeteor::MeteorAudioSettings meteorAudioOptions(const EnduranceWorldEventsComponent& event)
{
    EnduranceMeteor::MeteorAudioSettings settings;
    settings.volume=eventBounded(event.meteorAudioVolume,settings.volume,0,1);
    settings.flightGain=eventBounded(event.meteorFlightGain,settings.flightGain,0,2);
    settings.impactGain=eventBounded(event.meteorImpactGain,settings.impactGain,0,2);
    settings.rubbleGain=eventBounded(event.meteorRubbleGain,settings.rubbleGain,0,2);
    settings.flightRange=eventBounded(event.meteorFlightRange,settings.flightRange,100,100000);
    settings.impactRange=eventBounded(event.meteorImpactRange,settings.impactRange,100,100000);
    settings.rubbleRange=eventBounded(event.meteorRubbleRange,settings.rubbleRange,100,100000);
    settings.dopplerVelocityScale=eventBounded(event.meteorDopplerScale,settings.dopplerVelocityScale,0,1);
    return settings;
}
EnduranceEvents::Weights availableEvents(bool colossus,bool meteor)
{
    EnduranceEvents::Weights weights{};
    weights[std::size_t(EnduranceEvents::Kind::StoneColossus)]=colossus?1.0f:0.0f;
    weights[std::size_t(EnduranceEvents::Kind::LunarMeteorShower)]=meteor?1.0f:0.0f;
    return weights;
}
}

struct EnduranceWorldEventsComponent::Impl
{
    const ptrClass* pc=nullptr;
    EnduranceEvents::Scheduler schedule;
    std::unique_ptr<EnduranceColossus::StoneColossusEvent> colossus;
    std::unique_ptr<EnduranceMeteor::LunarMeteorShowerEvent> meteor;
    std::uint32_t sequence=0;
    bool started=false;
    std::string error;
};
EnduranceWorldEventsComponent::EnduranceWorldEventsComponent():m(std::make_unique<Impl>()) {}
EnduranceWorldEventsComponent::~EnduranceWorldEventsComponent() { stop(); }

void EnduranceWorldEventsComponent::start()
{
    stop();
    if(!enabled) return;
    if(activeEvents && activeEvents!=this)
    { m->error="Only one appearance-event director may own this scene.";return; }
    sanitize();
    m->pc=Ge::Engine::getPtrClassAddr();
    if(!m->pc || !m->pc->cameraManager || !m->pc->renderingEngine)
    { m->error="Appearance events require an initialized renderer and camera.";return; }
    activeEvents=this;m->started=true;
    m->schedule.reset({minimumEventInterval,maximumEventInterval,eventSeed});
}
void EnduranceWorldEventsComponent::clearActive()
{
    // Destruction stops worker jobs and releases render/effect callbacks. No
    // dormant event receives updates or keeps presentation systems running.
    m->colossus.reset();m->meteor.reset();
}
void EnduranceWorldEventsComponent::stop()
{
    if(!m) return;
    clearActive();
    if(activeEvents==this) activeEvents=nullptr;
    m=std::make_unique<Impl>();
}

bool EnduranceWorldEventsComponent::beginEvent(bool colossus,bool forced)
{
    clearActive();sanitize();m->error.clear();
    ++m->sequence;
    if(colossus)
    {
        m->colossus=std::make_unique<EnduranceColossus::StoneColossusEvent>();
        if(m->colossus->start(m->pc,*this,forced)) return true;
        m->error=m->colossus->error();
    }
    else
    {
        EnduranceMeteor::EventSettings settings;
        settings.files={{meteorFile1,meteorFile2,meteorFile3}};
        settings.duration=meteorDuration;settings.minSize=meteorMinimumSize;settings.maxSize=meteorMaximumSize;
        settings.speed=meteorSpeed;settings.spawnInterval=meteorSpawnInterval;settings.effects=meteorEffects;
        settings.seed=eventSeed^(m->sequence*0x9e3779b9u);
        settings.audio=meteorAudio;settings.audioSettings=meteorAudioOptions(*this);
        m->meteor=std::make_unique<EnduranceMeteor::LunarMeteorShowerEvent>();
        m->meteor->start(m->pc,settings);
        if(!m->meteor->failed()) return true;
        m->error=m->meteor->error();
    }
    clearActive();m->schedule.finish(true);return false;
}
bool EnduranceWorldEventsComponent::forceEvent(bool colossus)
{
    if(!enabled || (colossus?!colossusEnabled:!meteorShowerEnabled)) return false;
    if(!m->started) start();
    if(!m->started || activeEvents!=this) return false;
    const auto kind=colossus?EnduranceEvents::Kind::StoneColossus:EnduranceEvents::Kind::LunarMeteorShower;
    if(!m->schedule.force(kind,availableEvents(colossusEnabled,meteorShowerEnabled))) return false;
    return beginEvent(colossus,true);
}
bool EnduranceWorldEventsComponent::forceColossus() { return forceEvent(true); }
bool EnduranceWorldEventsComponent::forceMeteorShower() { return forceEvent(false); }
void EnduranceWorldEventsComponent::cancelEvent()
{
    if(!m->started || activeEvents!=this) return;
    clearActive();m->schedule.finish(true);
}
double EnduranceWorldEventsComponent::secondsUntilNextEvent() const { return m->schedule.remaining(); }

void EnduranceWorldEventsComponent::update()
{
    if(!enabled)
    { if(m->started) stop();return; }
    if(!m->started) { if(m->error.empty()) start();return; }
    const float elapsed=eventBounded(m->pc->time?m->pc->time->getDeltaTime():0.0f,0,0,3600);
    if(automaticEvents) m->schedule.update(elapsed);
    if((m->colossus && !colossusEnabled) || (m->meteor && !meteorShowerEnabled))
    { cancelEvent();return; }
    if(!m->colossus && !m->meteor)
    {
        if(!automaticEvents) return;
        const auto due=m->schedule.takeDue(availableEvents(colossusEnabled,meteorShowerEnabled));
        if(due==EnduranceEvents::Kind::None) return;
        beginEvent(due==EnduranceEvents::Kind::StoneColossus,false);
        return; // This elapsed interval belonged to the wait, not the new actor.
    }
    bool finished=false,failed=false;
    if(m->colossus)
    {
        // Existing colossus inspector gains and retirement limits stay live;
        // placement and gait settings are captured by its start method.
        auto& live=m->colossus->options;
        live.impactEffects=impactEffects;live.colossusAudio=colossusAudio;
        live.audioVolume=audioVolume;live.presenceGain=presenceGain;live.impactGain=impactGain;
        live.presenceRange=presenceRange;live.impactRange=impactRange;
        live.minimumEventLifetime=minimumEventLifetime;live.retirementDistance=retirementDistance;
        live.appearanceTimeout=appearanceTimeout;
        m->colossus->update(elapsed);
        finished=m->colossus->finished();failed=m->colossus->failed();
        if(finished) m->error=m->colossus->error();
    }
    else if(m->meteor)
    {
        m->meteor->setAudioSettings(meteorAudio,meteorAudioOptions(*this));
        m->meteor->update(elapsed);
        finished=m->meteor->finished();failed=m->meteor->failed();
        if(finished) m->error=m->meteor->error();
    }
    if(finished) { clearActive();m->schedule.finish(failed); }
}

void EnduranceWorldEventsComponent::onGUI()
{
    ImGui::TextUnformatted("World appearance events");
    ImGui::Checkbox("Enable events",&enabled);
    ImGui::Checkbox("Automatic events",&automaticEvents);
    ImGui::Text("Next event: %.1f s%s",secondsUntilNextEvent(),
        m->schedule.active()!=EnduranceEvents::Kind::None?" (waiting for active event to finish)":"");
    ImGui::Checkbox("Stone colossus",&colossusEnabled);
    ImGui::Checkbox("Lunar meteor shower",&meteorShowerEnabled);
    if(ImGui::Button("Force colossus now (debug)")) forceColossus();
    if(ImGui::Button("Force meteor shower now (debug)")) forceMeteorShower();
    if(ImGui::Button("Cancel current event (debug)")) cancelEvent();
    if(!m->error.empty()) ImGui::TextWrapped("%s",m->error.c_str());
    if(m->colossus) m->colossus->onGUI();
    else if(m->meteor) m->meteor->onGUI();
    else ImGui::TextUnformatted("No event active; actors, particles and probes are stopped.");
    ImGui::DragFloat("Minimum event interval (s)",&minimumEventInterval,5,1,3600);
    ImGui::DragFloat("Maximum event interval (s)",&maximumEventInterval,5,1,3600);
    ImGui::TextUnformatted("Interval/seed changes apply on Restart event scheduler.");
    ImGui::TextUnformatted("Meteor settings apply at the next shower:");
    ImGui::Checkbox("Meteor fire, smoke and impacts",&meteorEffects);
    ImGui::DragFloat("Meteor shower duration (s)",&meteorDuration,1,10,600);
    ImGui::DragFloat("Meteor minimum size (m)",&meteorMinimumSize,1,20,1000);
    ImGui::DragFloat("Meteor maximum size (m)",&meteorMaximumSize,1,20,1000);
    ImGui::DragFloat("Meteor speed (m/s)",&meteorSpeed,5,50,1500);
    ImGui::DragFloat("Meteor spawn interval (s)",&meteorSpawnInterval,.1f,1,30);
    ImGui::TextUnformatted("Meteor audio settings apply live:");
    ImGui::Checkbox("Meteor spatial audio",&meteorAudio);
    ImGui::DragFloat("Meteor audio gain",&meteorAudioVolume,.01f,0,1);
    ImGui::DragFloat("Meteor flight gain",&meteorFlightGain,.01f,0,2);
    ImGui::DragFloat("Meteor impact gain",&meteorImpactGain,.01f,0,2);
    ImGui::DragFloat("Meteor rubble gain",&meteorRubbleGain,.01f,0,2);
    ImGui::DragFloat("Maximum flight sound range (m)",&meteorFlightRange,100,100,100000);
    ImGui::DragFloat("Maximum impact sound range (m)",&meteorImpactRange,100,100,100000);
    ImGui::DragFloat("Maximum rubble sound range (m)",&meteorRubbleRange,100,100,100000);
    ImGui::DragFloat("Meteor Doppler velocity scale",&meteorDopplerScale,.01f,0,1);
    ImGui::TextUnformatted("Ranges scale with fragment size and fade to silence; Doppler 0 disables the pitch shift.");
    ImGui::TextUnformatted("Colossus settings apply at the next appearance:");
    ImGui::Checkbox("Foot impacts and camera shake",&impactEffects);
    ImGui::Checkbox("Colossus spatial audio",&colossusAudio);
    ImGui::DragFloat("Minimum colossus lifetime (s)",&minimumEventLifetime,5,10,3600);
    ImGui::DragFloat("Retirement distance (m)",&retirementDistance,100,1000,100000);
    ImGui::DragFloat("Appearance search timeout (s)",&appearanceTimeout,5,10,600);
    ImGui::DragFloat("Height (m)",&colossusHeight,10,100,3000);
    ImGui::DragFloat("Speed (m/s)",&movementSpeed,.1f,0,10);
    ImGui::DragFloat("Stride (m)",&stride,1,1,300);
    ImGui::DragFloat("Step duration (s)",&stepSeconds,.1f,1,30);
    ImGui::DragFloat("Foot lift (m)",&footLift,1,1,150);
    ImGui::DragFloat("Foot embed (m)",&footEmbed,1,0,100);
    ImGui::DragFloat("Knee bend reserve (m)",&bodyCrouch,1,0,200);
    ImGui::DragFloat("Foot spread ratio",&footSpread,.01f,.75f,1.10f);
    ImGui::DragFloat("Maximum body tilt (degrees)",&maximumBodyTiltDegrees,.5f,0,20);
    ImGui::DragFloat("Appearance delay (s)",&appearanceDelay,1,0,300);
    ImGui::DragFloat("Minimum appearance distance (m)",&minimumAppearanceDistance,100,0,30000);
    ImGui::TextUnformatted("Colossus audio settings apply live:");
    ImGui::DragFloat("Colossus audio gain",&audioVolume,.01f,0,1);
    ImGui::DragFloat("Rock presence gain",&presenceGain,.01f,0,2);
    ImGui::DragFloat("Foot impact gain",&impactGain,.01f,0,2);
    ImGui::DragFloat("Presence range (m)",&presenceRange,100,100,30000);
    ImGui::DragFloat("Impact sound range (m)",&impactRange,100,100,30000);
    if(ImGui::Button("Restart event scheduler")) start();
}
void EnduranceWorldEventsComponent::sanitize()
{
    EnduranceColossus::sanitize(*this);
    minimumEventInterval=eventBounded(minimumEventInterval,240,1,3600);
    maximumEventInterval=eventBounded(maximumEventInterval,360,1,3600);
    if(minimumEventInterval>maximumEventInterval) std::swap(minimumEventInterval,maximumEventInterval);
    meteorDuration=eventBounded(meteorDuration,90,10,600);
    meteorMinimumSize=eventBounded(meteorMinimumSize,20,20,1000);
    meteorMaximumSize=eventBounded(meteorMaximumSize,1000,20,1000);
    if(meteorMinimumSize>meteorMaximumSize) std::swap(meteorMinimumSize,meteorMaximumSize);
    meteorSpeed=eventBounded(meteorSpeed,600,50,1500);
    meteorSpawnInterval=eventBounded(meteorSpawnInterval,3.0f,1,30);
    const auto audio=meteorAudioOptions(*this);
    meteorAudioVolume=audio.volume;meteorFlightGain=audio.flightGain;meteorImpactGain=audio.impactGain;
    meteorRubbleGain=audio.rubbleGain;meteorFlightRange=audio.flightRange;
    meteorImpactRange=audio.impactRange;meteorRubbleRange=audio.rubbleRange;
    meteorDopplerScale=audio.dopplerVelocityScale;
}
std::string EnduranceWorldEventsComponent::serialize() { sanitize();return JS::serializeStruct(*this); }
void EnduranceWorldEventsComponent::load(std::string data)
{
    JS::ParseContext context(data);
    if(context.parseTo(*this)!=JS::Error::NoError) Ge::Debug::Warn("Invalid world appearance event settings.");
    sanitize();
}
