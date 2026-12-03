#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "EnduranceWorldEvents.hpp"
#define CLEAR_REGISTRY
#include "ColossusAppearance.hpp"
#include "ColossusBakedAsset.hpp"
#include "ColossusRenderer.hpp"
#include "ColossusFootEffects.hpp"
#include "ColossusAudio.hpp"
#include "WorldEventScheduler.hpp"
#include "StoneColossusMotion.hpp"
#include "ProceduralTerrain.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include "EnduranceBiomeEffects.hpp"
#include "Engine.hpp"
#include "PointeurClass.hpp"
#include "CameraManager.hpp"
#include "Camera.hpp"
#include "Time.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>

REGISTER(Behaviour,EnduranceWorldEventsComponent,enabled,colossusEnabled,impactEffects,
    colossusFile,colossusHeight,appearanceDelay,minimumAppearanceDistance,movementSpeed,
    stride,stepSeconds,footLift,footEmbed,maximumBodyTiltDegrees,bodyCrouch,footSpread,planningInterval,residencyInterval,
    colossusAudio,audioVolume,presenceGain,impactGain,presenceRange,impactRange,
    automaticEvents,eventSeed,minimumEventInterval,maximumEventInterval,minimumEventLifetime,retirementDistance,appearanceTimeout);

namespace
{
using namespace EnduranceColossus;
using Query=ProceduralTerrain::ResidentSurfaceQuery;
EnduranceWorldEventsComponent* activeEvents=nullptr;
enum class AppearanceState { Dormant,Scheduled,Loading,Searching,Walking,Waiting,Failed };
enum class QueryPurpose { None,Appearance,Step };
const char* stateName(AppearanceState state)
{
    switch(state)
    {
    case AppearanceState::Dormant:return "Inactive";
    case AppearanceState::Scheduled:return "Waiting for the next event";
    case AppearanceState::Loading:return "Loading baked asset";
    case AppearanceState::Searching:return "Waiting for six distant loaded supports";
    case AppearanceState::Walking:return "Walking";
    case AppearanceState::Waiting:return "Stopped: waiting for loaded/reachable support";
    case AppearanceState::Failed:return "Error";
    }
    return "";
}
float bounded(float value,float fallback,float minimum,float maximum)
{
    std::uint32_t bits=0;std::memcpy(&bits,&value,sizeof bits);
    return (bits&0x7f800000u)==0x7f800000u ? fallback : std::clamp(value,minimum,maximum);
}
std::string resourcePath(std::string path)
{
    std::replace(path.begin(),path.end(),'\\','/');
    if(std::filesystem::exists(path)) return path;
    if(path.rfind("../",0)==0 && std::filesystem::exists(path.substr(3))) return path.substr(3);
    return path;
}
struct LoadedColossus
{
    Colossus rig; // Mesh storage is released after converting to native vertices.
    EngineAsset engine;
    std::array<float,LegCount> footRadius{}; // Authoring metres, derived once from LOD2.
    std::string error;
    bool ready=false;
};
GroundContact contact(const ProceduralTerrain::ResidentSurfaceHit& hit)
{ return {hit.position,hit.normal,hit.available}; }
EnduranceEvents::Weights availableEvents(bool colossus)
{
    EnduranceEvents::Weights weights{};
    weights[std::size_t(EnduranceEvents::Kind::StoneColossus)]=colossus?1.0f:0.0f;
    // LunarMeteorShower has no runtime yet, so it cannot consume a random slot.
    return weights;
}
Query nearSupport(const glm::dvec3& surface,double range)
{ return {{surface.x,surface.z},surface.y-range,surface.y+range}; }
}

struct EnduranceWorldEventsComponent::Impl
{
    const ptrClass* pc=nullptr;
    ProceduralTerrainComponent* terrain=nullptr; // Compare identity; never dereference after replacement.
    std::shared_ptr<std::atomic_bool> cancel;
    std::future<LoadedColossus> loading;
    Colossus asset;
    ColossusRenderer renderer;
    ColossusFootEffects effects;
    std::unique_ptr<ColossusAudio> audio;
    Motion motion;
    MotionSettings settings;
    EnduranceEvents::Scheduler schedule;
    AppearanceState state=AppearanceState::Dormant;
    QueryPurpose queryPurpose=QueryPurpose::None;
    std::vector<AppearanceCandidate> candidates;
    std::vector<Query> queries;
    AppearanceCandidate candidate;
    StepPlan step;
    std::array<std::uint64_t,LegCount> impactSequences{};
    std::uint64_t token=0,submitted=0;
    std::size_t nextCandidate=0;
    double seconds=0,nextPlan=0,nextResidency=0,nextSearch=0,queryStarted=0;
    double footprintRadius=1,modelRadius=1;
    float scale=1,worldHeight=1000;
    std::array<float,LegCount> footRadius{};
    bool resident=false,effectsReady=false,assetReady=false,forced=false;
    double eventStarted=0,visibleSince=0;
    std::string loadedFile;
    float loadedHeight=0;
    glm::dvec3 searchObserver{0};
    std::string error,effectError,lastPlacementError,probeStatus;
};

EnduranceWorldEventsComponent::EnduranceWorldEventsComponent():m(std::make_unique<Impl>()) {}
EnduranceWorldEventsComponent::~EnduranceWorldEventsComponent() { stop(); }

void EnduranceWorldEventsComponent::start()
{
    stop();
    if(!enabled) return;
    if(activeEvents && activeEvents!=this)
    { m->error="Only one appearance-event director may own this scene.";m->state=AppearanceState::Failed;return; }
    sanitize();
    m->pc=Ge::Engine::getPtrClassAddr();
    if(!m->pc || !m->pc->cameraManager || !m->pc->renderingEngine)
    { m->error="Appearance events require an initialized renderer and camera.";m->state=AppearanceState::Failed;return; }
    activeEvents=this;
    m->schedule.reset({minimumEventInterval,maximumEventInterval,eventSeed});
    m->state=AppearanceState::Scheduled;
}

void EnduranceWorldEventsComponent::clearActor()
{
    if(m->cancel) m->cancel->store(true);
    if(m->loading.valid()) { m->loading.wait(); m->loading={}; }
    if(m->terrain && m->terrain==ProceduralTerrainComponent::active() && m->queryPurpose!=QueryPurpose::None)
        m->terrain->cancelResidentSurfaceQueries();
    m->queryPurpose=QueryPurpose::None;m->submitted=0;
    // Keep uploaded geometry and the small sound bank across appearances.
    m->renderer.setVisible(false);m->effects.clear();
    if(m->audio) m->audio->clear();
    m->motion=Motion{};m->impactSequences={};m->resident=false;
    m->candidates.clear();m->queries.clear();m->nextCandidate=0;
    m->nextPlan=m->nextResidency=m->nextSearch=0;
    m->lastPlacementError.clear();m->probeStatus.clear();
    m->state=AppearanceState::Scheduled;
}
void EnduranceWorldEventsComponent::failEvent(const std::string& error)
{
    m->error=error;clearActor();m->schedule.finish(true);
}
bool EnduranceWorldEventsComponent::forceColossus()
{
    if(!enabled || !colossusEnabled) return false;
    if(m->state==AppearanceState::Dormant) start();
    if(!m->pc || activeEvents!=this) return false;
    if(!m->schedule.force(EnduranceEvents::Kind::StoneColossus,availableEvents(colossusEnabled))) return false;
    beginColossus(true);
    return m->state==AppearanceState::Loading || m->state==AppearanceState::Searching;
}
void EnduranceWorldEventsComponent::cancelEvent()
{
    if(!m->pc || activeEvents!=this) return;
    clearActor();m->schedule.finish(true);
}
double EnduranceWorldEventsComponent::secondsUntilNextEvent() const { return m->schedule.remaining(); }

void EnduranceWorldEventsComponent::beginColossus(bool forced)
{
    clearActor();sanitize();m->error.clear();
    m->forced=forced;m->eventStarted=m->seconds;m->visibleSince=0;
    m->worldHeight=colossusHeight;
    m->settings.speed=movementSpeed;m->settings.stride=stride;
    m->settings.stepSeconds=stepSeconds;m->settings.lift=footLift;
    m->settings.footEmbed=footEmbed;m->settings.maximumTiltDegrees=maximumBodyTiltDegrees;
    m->settings.bodyCrouch=bodyCrouch;m->settings.footSpread=footSpread;
    m->queries.reserve(LegCount);
    if(m->assetReady && m->loadedFile==colossusFile && m->loadedHeight==colossusHeight)
    {
        std::array<glm::dvec3,LegCount> bind;
        if(!bindFootLocations(m->asset,{},0,m->scale,bind,m->settings.footSpread))
        { failEvent("Cannot read cached colossus foot recipe.");return; }
        m->footprintRadius=0;
        for(const auto& foot:bind)
            m->footprintRadius=(std::max)(m->footprintRadius,std::hypot(foot.x,foot.z));
        m->state=AppearanceState::Searching;return;
    }
    m->renderer.release();m->assetReady=false;m->loadedFile=colossusFile;
    m->cancel=std::make_shared<std::atomic_bool>(false);
    m->state=AppearanceState::Loading;
    try
    {
        const auto path=resourcePath(colossusFile);
        const auto cancel=m->cancel;
        m->loading=std::async(std::launch::async,[path,cancel]
        {
            LoadedColossus result;
            try
            {
                if(!loadBakedColossus(path,result.rig,result.error,cancel.get()) || cancel->load()) return result;
                Pose rest;restPose(result.rig,rest);
                std::array<glm::vec3,LegCount> soles;
                for(std::size_t leg=0;leg<LegCount;++leg)
                    soles[leg]=glm::vec3(rest.global[result.rig.legs[leg].joints[2]]*glm::vec4(result.rig.legs[leg].footOffset,1));
                const float band=(result.rig.boundsMax.y-result.rig.boundsMin.y)*.08f;
                for(const auto& vertex:result.rig.lods.back().vertices)
                    for(unsigned influence=0;influence<4;++influence) if(vertex.weights[influence]>.6f)
                        for(std::size_t leg=0;leg<LegCount;++leg)
                            if(vertex.joints[influence]==result.rig.legs[leg].joints[2] && vertex.position.y<=soles[leg].y+band)
                            {
                                const auto d=vertex.position-soles[leg];
                                result.footRadius[leg]=(std::max)(result.footRadius[leg],std::hypot(d.x,d.z));
                            }
                if(!makeEngineAsset(result.rig,result.engine,result.error) || cancel->load()) return result;
                for(auto& lod:result.rig.lods) { Mesh empty;std::swap(lod,empty); }
                result.ready=true;
            }
            catch(const std::exception& e) { result.error=e.what(); }
            return result;
        });
    }
    catch(const std::exception& e) { failEvent(e.what()); }
}

void EnduranceWorldEventsComponent::stop()
{
    if(!m) return;
    if(m->cancel) m->cancel->store(true);
    if(m->loading.valid()) m->loading.wait(); // Worker never calls GL or scene services.
    if(activeEvents==this)
    {
        if(m->terrain && m->terrain==ProceduralTerrainComponent::active() && m->queryPurpose!=QueryPurpose::None)
            m->terrain->cancelResidentSurfaceQueries();
        activeEvents=nullptr;
    }
    m->audio.reset();
    m->effects.release();
    m->renderer.release();
    m=std::make_unique<Impl>();
}

void EnduranceWorldEventsComponent::update()
{
    if(!enabled)
    { if(m->state!=AppearanceState::Dormant) stop();return; }
    if(m->state==AppearanceState::Dormant) { start();return; }
    if(m->state==AppearanceState::Failed || !m->pc) return;
    const float elapsed=bounded(m->pc->time?m->pc->time->getDeltaTime():0.0f,0.0f,0.0f,3600.0f);
    const float dt=(std::min)(elapsed,.1f); // Motion cannot catch up a long stalled frame.
    m->seconds+=elapsed;
    if(automaticEvents) m->schedule.update(elapsed);
    if(!colossusEnabled && m->schedule.active()==EnduranceEvents::Kind::StoneColossus) cancelEvent();
    if(m->state==AppearanceState::Scheduled)
    {
        if(automaticEvents && m->schedule.takeDue(availableEvents(colossusEnabled))==EnduranceEvents::Kind::StoneColossus)
            beginColossus(false);
        if(m->state==AppearanceState::Scheduled) return;
    }
    auto* camera=m->pc->cameraManager->getCurrentCamera();
    if(!camera) return;
    const glm::dvec3 observer(camera->getPosition());
    // An abandoned placement releases its slot only at a bounded timeout.
    // Do not wait on a still-running CPU loader from an ordinary frame.
    if(m->state==AppearanceState::Searching && m->seconds-m->eventStarted>=appearanceTimeout)
    { failEvent("No six loaded/reachable supports before appearance timeout; waiting for the next event.");return; }
    if(automaticEvents && m->motion.ready() && m->seconds-m->visibleSince>=minimumEventLifetime)
    {
        const auto local=(m->asset.boundsMin+m->asset.boundsMax)*(.5f*m->scale);
        const auto centre=m->motion.position()+glm::dvec3(m->motion.rotation()*local);
        const auto delta=centre-observer;
        const auto direction=glm::dvec3(camera->getDirection());
        const auto length=glm::length(direction);
        // Match the renderer's conservative envelope for articulated legs.
        const double retirementRadius=m->modelRadius*1.5;
        const double quietRange=(std::max)(double(retirementDistance),
            colossusAudio?double((std::max)(presenceRange,impactRange)):0.0)+retirementRadius;
        // Conservative: the entire actor is behind the camera and outside
        // both sound ranges. Never pop a visible/nearby creature to meet a timer.
        if(length>.001 && glm::length(delta)>quietRange && glm::dot(delta,direction/length)<-retirementRadius)
        { clearActor();m->schedule.finish();return; }
    }
    glm::vec3 wind(3,0,1);
    if(auto* environment=EnduranceBiomeEffectsComponent::active()) wind=environment->airVelocity();
    // Begin the small asynchronous sound bank while the model is loading.
    // Playback begins only once six supports have accepted the appearance.
    if(colossusAudio && m->pc->soundManager)
    {
        if(!m->audio) m->audio=std::make_unique<ColossusAudio>(m->pc->soundManager,
            resourcePath("../ENDURANCE/Ressources/Sound/Event"));
        m->audio->settings={audioVolume,presenceGain,impactGain,presenceRange,impactRange};
    }
    else m->audio.reset();
    const auto updateAudio=[&](bool moving)
    {
        if(!m->audio || !m->motion.ready()) return;
        // Emit the rocky presence from the body, not the model's floor origin.
        const auto local=glm::vec3(m->motion.pose().global[1][3])*m->scale;
        const auto body=m->motion.position()+glm::dvec3(m->motion.rotation()*local);
        m->audio->update(dt,body,observer,camera->getDirection(),moving);
    };
    if(m->effectsReady) m->effects.update(dt,wind);
    if(!impactEffects && m->effectsReady) m->effects.clear();

    if(m->state==AppearanceState::Loading)
    {
        if(!m->loading.valid() || m->loading.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        auto loaded=m->loading.get();
        if(!loaded.ready)
        { failEvent(loaded.error.empty()?"Colossus loading was cancelled.":loaded.error);return; }
        m->asset=std::move(loaded.rig);
        const float modelHeight=m->asset.boundsMax.y-m->asset.boundsMin.y;
        if(modelHeight<=1e-5f)
        { failEvent("Baked colossus has invalid height.");return; }
        m->scale=m->worldHeight/modelHeight;
        const auto half=(m->asset.boundsMax-m->asset.boundsMin)*.5f;
        m->modelRadius=double(glm::length(half))*m->scale;
        std::array<glm::dvec3,LegCount> bind;
        if(!bindFootLocations(m->asset,{},0,m->scale,bind,m->settings.footSpread))
        { failEvent("Cannot read colossus foot recipe.");return; }
        m->footprintRadius=0;
        for(const auto& foot:bind)
            m->footprintRadius=(std::max)(m->footprintRadius,std::hypot(foot.x,foot.z));
        // Emit beyond the real stone rim, not inside a thin humanoid-sized
        // footprint. The coarse LOD is sufficient for this one-time bound.
        for(std::size_t leg=0;leg<LegCount;++leg)
            m->footRadius[leg]=bounded(loaded.footRadius[leg]>0?loaded.footRadius[leg]*m->scale*1.1f:m->worldHeight*.12f,
                                      130.0f,1.0f,600.0f);
        if(!m->renderer.initialize(m->pc,std::move(loaded.engine),m->asset.boundsMin,m->asset.boundsMax,
                                  glm::mix(m->asset.params.rockLow,m->asset.params.rockHigh,.58f),m->error))
        { failEvent(m->error);return; }
        m->assetReady=true;m->loadedHeight=m->worldHeight;
        m->state=AppearanceState::Searching;
    }
    auto* terrain=ProceduralTerrainComponent::active();
    if(terrain!=m->terrain)
    {
        if(m->queryPurpose==QueryPurpose::Step) m->motion.acceptStepPlan(m->step.id,{});
        m->queryPurpose=QueryPurpose::None;m->submitted=0;
        m->terrain=terrain;m->resident=false;m->nextResidency=0;m->nextSearch=0;
        m->candidates.clear();m->nextCandidate=0;
    }
    if(!terrain)
    { if(m->motion.ready()) { m->motion.update(dt,false);m->state=AppearanceState::Waiting;updateAudio(false); }return; }

    // Delivery is polled, never waited for. Every purpose owns a unique token;
    // cancelled or previous-scene results cannot plant a foot in this event.
    ProceduralTerrain::ResidentSurfaceBatch result;
    if(terrain->pollResidentSurfaceQueries(result) && m->queryPurpose!=QueryPurpose::None && result.token==m->submitted)
    {
        const auto purpose=m->queryPurpose;m->queryPurpose=QueryPurpose::None;
        m->probeStatus=result.budgetLimited?"Probe budget reached; trying another location.":"";
        const double currentDistance=std::hypot(observer.x-m->candidate.centre.x,observer.z-m->candidate.centre.z);
        const double minimumDistance=(std::max)(double(minimumAppearanceDistance),m->footprintRadius*2.0);
        if(purpose==QueryPurpose::Appearance && result.hits.size()==LegCount && currentDistance>=minimumDistance)
        {
            std::array<GroundContact,LegCount> contacts;
            for(std::size_t i=0;i<LegCount;++i) contacts[i]=contact(result.hits[i]);
            if(m->motion.initialize(m->asset,m->candidate.centre,m->candidate.yaw,m->scale,contacts,m->settings,m->lastPlacementError))
            {
                m->resident=true;m->nextResidency=0;m->state=AppearanceState::Walking;m->visibleSince=m->seconds;
                m->renderer.setTransform(m->motion.position(),m->motion.rotation(),m->scale);
                m->renderer.setPose(m->motion.pose().global);
                m->renderer.setVisible(true);
                m->candidates.clear();
            }
        }
        else if(purpose==QueryPurpose::Step)
            m->motion.acceptStepPlan(m->step.id,result.hits.size()==1?contact(result.hits.front()):GroundContact{});
        m->nextPlan=m->seconds+bounded(planningInterval,.5f,.2f,5.0f);
    }
    if(m->queryPurpose!=QueryPurpose::None && m->seconds-m->queryStarted>5.0)
    {
        terrain->cancelResidentSurfaceQueries();
        if(m->queryPurpose==QueryPurpose::Step) m->motion.acceptStepPlan(m->step.id,{});
        m->queryPurpose=QueryPurpose::None;m->nextPlan=m->seconds+1.0;
    }

    if(!m->motion.ready())
    {
        if((!m->forced && m->seconds-m->eventStarted<appearanceDelay) || m->queryPurpose!=QueryPurpose::None || m->seconds<m->nextSearch) return;
        const double observerTravel=std::hypot(observer.x-m->searchObserver.x,observer.z-m->searchObserver.z);
        if(m->nextCandidate>=m->candidates.size() || observerTravel>m->worldHeight*.25)
        {
            const auto& meshes=terrain->residentSurfaceMeshes();
            // Reserve room for the whole footprint at the streaming boundary.
            const double maximum=(std::max)(0.0,double(terrain->viewDistance)-m->footprintRadius);
            const double minimum=(std::max)(double(minimumAppearanceDistance),m->footprintRadius*2.0);
            m->candidates=appearanceCandidates(meshes,observer,m->footprintRadius,minimum,maximum);
            m->searchObserver=observer;
            m->nextCandidate=0;
            if(m->candidates.empty()) { m->nextSearch=m->seconds+3.0;return; }
        }
        // One candidate batch per quarter second, not one search per frame.
        m->candidate=m->candidates[m->nextCandidate++];
        m->nextSearch=m->seconds+.25;
        if(std::hypot(observer.x-m->candidate.centre.x,observer.z-m->candidate.centre.z)<
            (std::max)(double(minimumAppearanceDistance),m->footprintRadius*2.0)) return;
        std::array<glm::dvec3,LegCount> probes;
        bindFootLocations(m->asset,m->candidate.centre,m->candidate.yaw,m->scale,probes,m->settings.footSpread);
        m->queries.clear();
        for(const auto& p:probes)
        {
            Query query;query.xz={p.x,p.z};
            if(!terrain->residentSurfaceAvailable(query)) return;
            m->queries.push_back(query);
        }
        m->submitted=++m->token;
        if(terrain->submitResidentSurfaceQueries(m->queries,m->submitted))
        { m->queryPurpose=QueryPurpose::Appearance;m->queryStarted=m->seconds; }
        else m->probeStatus=terrain->residentSurfaceError();
        return;
    }

    // Prewarm once outside the contact edge, including an inspector toggle.
    if(impactEffects && !m->effectsReady && m->effectError.empty())
    {
        m->effectsReady=m->effects.initialize(m->pc);
        if(!m->effectsReady) m->effectError=m->effects.error().empty()?"Cannot initialize colossus effects.":m->effects.error();
    }

    if(m->seconds>=m->nextResidency)
    {
        m->resident=true;
        const double range=(std::max)(32.0,double(m->settings.footEmbed));
        for(const auto& foot:m->motion.feet())
            if(!terrain->residentSurfaceAvailable(nearSupport(foot.surface.position,range)))
            { m->resident=false;break; }
        glm::dvec3 landing;
        if(m->resident && m->motion.nextSupport(landing))
            m->resident=terrain->residentSurfaceAvailable(nearSupport(landing,m->worldHeight*.25));
        m->nextResidency=m->seconds+bounded(residencyInterval,.2f,.1f,2.0f);
    }
    if(m->resident && m->queryPurpose==QueryPurpose::None && m->seconds>=m->nextPlan)
    {
        m->nextPlan=m->seconds+bounded(planningInterval,.5f,.2f,5.0f);
        if(m->motion.makeStepPlan(m->step))
        {
            m->queries.assign(1,nearSupport(m->step.probe,m->worldHeight*.25));
            m->submitted=++m->token;
            if(terrain->submitResidentSurfaceQueries(m->queries,m->submitted))
            { m->queryPurpose=QueryPurpose::Step;m->queryStarted=m->seconds; }
            else { m->motion.acceptStepPlan(m->step.id,{});m->probeStatus=terrain->residentSurfaceError(); }
        }
    }
    const auto previousPosition=m->motion.position();
    m->motion.update(dt,m->resident);
    m->state=m->motion.blocked() || m->motion.waitingForGround()?AppearanceState::Waiting:AppearanceState::Walking;
    m->renderer.setTransform(m->motion.position(),m->motion.rotation(),m->scale);
    m->renderer.setPose(m->motion.pose().global);
    const double surfaceDistance=(std::max)(0.0,glm::length(observer-m->motion.position())-m->modelRadius);
    const unsigned lod=appearanceLod(m->renderer.lod(),surfaceDistance,m->worldHeight);
    m->renderer.setLod(lod);
    updateAudio(glm::length(m->motion.position()-previousPosition)>1.e-6 ||
        (m->resident && !m->motion.blocked() && m->motion.movingFoot()));
    FootImpact impact;
    while(m->motion.takeImpact(impact))
    {
        const auto sequence=++m->impactSequences[impact.leg];
        FootImpactEffect effect;
        effect.position=impact.position;effect.normal=impact.normal;effect.wind=wind;
        effect.footRadius=m->footRadius[impact.leg];effect.lod=lod;
        effect.leg=static_cast<unsigned>(impact.leg);effect.sequence=sequence;
        effect.seed=m->asset.params.seed+effect.leg*97u;
        // Audio has its own kilometre range and is not culled by visual LOD,
        // the dust toggle or a submerged foot contacting the seabed.
        if(m->audio) m->audio->plant(effect);
        // No ground dust rising through the sea. Water splashes are separate.
        if(impactEffects && m->effectsReady && impact.position.y>=double(terrain->seaLevel))
            m->effects.plant(effect,observer);
    }
}

void EnduranceWorldEventsComponent::onGUI()
{
    ImGui::TextUnformatted("World appearance events / Stone colossus");
    ImGui::Checkbox("Enable events",&enabled);
    ImGui::Checkbox("Automatic events",&automaticEvents);
    ImGui::Text("Next event: %.1f s%s",secondsUntilNextEvent(),
        m->schedule.active()!=EnduranceEvents::Kind::None?" (waiting for active event to finish)":"");
    ImGui::Checkbox("Stone colossus",&colossusEnabled);
    ImGui::TextUnformatted("Lunar meteor shower: asset preparation only; runtime not enabled.");
    if(ImGui::Button("Force colossus now (debug)")) forceColossus();
    if(ImGui::Button("Cancel current event (debug)")) cancelEvent();
    ImGui::Checkbox("Foot impacts and camera shake",&impactEffects);
    ImGui::Checkbox("Colossus spatial audio",&colossusAudio);
    ImGui::Text("State: %s",stateName(m->state));
    if(!m->error.empty()) ImGui::TextWrapped("%s",m->error.c_str());
    if(!m->effectError.empty()) ImGui::TextWrapped("Effects: %s",m->effectError.c_str());
    if(m->audio)
    {
        const auto& audio=m->audio->diagnostics();
        ImGui::Text("Audio: %u / 5 clips | %u impact voices",audio.readyClips,audio.activeImpacts);
        if(!audio.warning.empty()) ImGui::TextWrapped("Audio: %s",audio.warning.c_str());
    }
    if(!m->probeStatus.empty()) ImGui::TextWrapped("Terrain probes: %s",m->probeStatus.c_str());
    if(m->state==AppearanceState::Searching && !m->lastPlacementError.empty())
        ImGui::TextWrapped("Last candidate: %s",m->lastPlacementError.c_str());
    if(m->motion.ready())
    {
        const auto p=m->motion.position();
        ImGui::Text("Position %.1f / %.1f / %.1f m | LOD %u",p.x,p.y,p.z,m->renderer.lod());
        ImGui::Text("Loaded supports: %s",m->resident?"yes":"no (frozen)");
    }
    ImGui::TextWrapped("Settings below apply at the next appearance. Contacts only use already published terrain; no terrain loading is requested.");
    ImGui::DragFloat("Minimum event interval (s)",&minimumEventInterval,5,1,3600);
    ImGui::DragFloat("Maximum event interval (s)",&maximumEventInterval,5,1,3600);
    ImGui::DragFloat("Minimum event lifetime (s)",&minimumEventLifetime,5,10,3600);
    ImGui::DragFloat("Retirement distance (m)",&retirementDistance,100,1000,100000);
    ImGui::DragFloat("Appearance search timeout (s)",&appearanceTimeout,5,10,600);
    ImGui::TextUnformatted("Interval/seed changes apply on Restart event scheduler.");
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
    ImGui::TextUnformatted("Audio settings apply live:");
    ImGui::DragFloat("Colossus audio gain",&audioVolume,.01f,0,1);
    ImGui::DragFloat("Rock presence gain",&presenceGain,.01f,0,2);
    ImGui::DragFloat("Foot impact gain",&impactGain,.01f,0,2);
    ImGui::DragFloat("Presence range (m)",&presenceRange,100,100,30000);
    ImGui::DragFloat("Impact sound range (m)",&impactRange,100,100,30000);
    if(ImGui::Button("Restart event scheduler")) start();
}

void EnduranceWorldEventsComponent::sanitize()
{
    minimumEventInterval=bounded(minimumEventInterval,240,1,3600);
    maximumEventInterval=bounded(maximumEventInterval,360,1,3600);
    if(minimumEventInterval>maximumEventInterval) std::swap(minimumEventInterval,maximumEventInterval);
    minimumEventLifetime=bounded(minimumEventLifetime,180,10,3600);
    retirementDistance=bounded(retirementDistance,4000,1000,100000);
    appearanceTimeout=bounded(appearanceTimeout,120,10,600);
    colossusHeight=bounded(colossusHeight,1000,100,3000);
    appearanceDelay=bounded(appearanceDelay,8,0,300);
    minimumAppearanceDistance=bounded(minimumAppearanceDistance,2500,0,100000);
    movementSpeed=bounded(movementSpeed,4,0,10);stride=bounded(stride,60,1,300);
    stepSeconds=bounded(stepSeconds,6,1,30);footLift=bounded(footLift,35,0,150);
    footEmbed=bounded(footEmbed,20,0,100);maximumBodyTiltDegrees=bounded(maximumBodyTiltDegrees,12,0,20);
    bodyCrouch=bounded(bodyCrouch,20,0,200);
    footSpread=bounded(footSpread,.90f,.75f,1.10f);
    audioVolume=bounded(audioVolume,.85f,0,1);
    presenceGain=bounded(presenceGain,.32f,0,2);impactGain=bounded(impactGain,.90f,0,2);
    presenceRange=bounded(presenceRange,6000,100,30000);impactRange=bounded(impactRange,8000,100,30000);
    planningInterval=bounded(planningInterval,.5f,.2f,5);
    residencyInterval=bounded(residencyInterval,.2f,.1f,2);
}
std::string EnduranceWorldEventsComponent::serialize() { sanitize();return JS::serializeStruct(*this); }
void EnduranceWorldEventsComponent::load(std::string data)
{
    JS::ParseContext context(data);
    if(context.parseTo(*this)!=JS::Error::NoError) Ge::Debug::Warn("Invalid world appearance event settings.");
    sanitize();
}
