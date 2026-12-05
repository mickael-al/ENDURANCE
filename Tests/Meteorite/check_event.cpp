// Actual event wrapper, motion and three authored GLB assets. Renderer,
// transparency effects and GPU ray queries are the only presentation edges.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "Services.hpp"
#include "MeteorShowerRenderer.hpp"
#include "MeteorShowerEffects.hpp"
#include "MeteorTerrainSampler.hpp"
#include "MeteorShowerMotion.hpp"
#include "MeteoriteBakedAsset.hpp"
#include "EnduranceCharacterHazards.hpp"
#include "imgui.h"
#define private public
#include "LunarMeteorShowerEvent.hpp"
#undef private
void ImGui::Text(const char*,...){}
void ImGui::TextWrapped(const char*,...){}

namespace Test
{
unsigned rendererStarts=0,effectStarts=0,samplerStarts=0,liveRenderers=0,liveEffects=0,liveSamplers=0;
unsigned snapshots=0,raySubmits=0,rayPolls=0;
unsigned audioStarts=0,liveAudio=0,audioUpdates=0,audioImpacts=0;
std::vector<std::uint64_t> heardImpacts;
bool missing=false,stale=false,coverage=true,hold=false,rendererFailure=false,effectFailure=false,samplerFailure=false;
std::vector<EnduranceMeteor::ImpactEffect> impacts;
std::set<std::uint64_t> seen;
void require(bool condition,const std::string& message){if(!condition)throw std::runtime_error(message);}
void reset()
{
    require(liveRenderers+liveEffects+liveSamplers+liveAudio==0,"Previous event leaked resource ownership");
    rendererStarts=effectStarts=samplerStarts=snapshots=raySubmits=rayPolls=0;
    missing=stale=hold=rendererFailure=effectFailure=samplerFailure=false;coverage=true;
    impacts.clear();seen.clear();
    audioStarts=audioUpdates=audioImpacts=0;heardImpacts.clear();
    Endurance::sceneCharacterHazards().clear();
    Endurance::sceneCharacterHazards().setEnabled(true);
}
}
namespace EnduranceMeteor
{
struct MeteorShowerAudio::Impl { float tail=0;unsigned flights=0;MeteorAudioDiagnostics stats; };
MeteorShowerAudio::MeteorShowerAudio(Ge::SoundManager*,const std::string&):m(std::make_unique<Impl>())
{ ++Test::audioStarts;++Test::liveAudio; }
MeteorShowerAudio::~MeteorShowerAudio(){--Test::liveAudio;}
void MeteorShowerAudio::update(float dt,const Instance* rocks,std::size_t count,const glm::dvec3&,const glm::vec3&)
{
    ++Test::audioUpdates;m->tail=(std::max)(0.0f,m->tail-dt);m->flights=0;
    for(std::size_t i=0;i<count;++i)if(rocks[i].id&&rocks[i].airborne)++m->flights;
}
bool MeteorShowerAudio::impact(const Impact& hit)
{
    Test::require(Test::audioUpdates>0,"Impact delivered before listener update");
    Test::require(std::find(Test::heardImpacts.begin(),Test::heardImpacts.end(),hit.id)==Test::heardImpacts.end(),"Audio impact duplicated");
    Test::heardImpacts.push_back(hit.id);++Test::audioImpacts;m->tail=25;return true;
}
void MeteorShowerAudio::clear(){m->tail=0;m->flights=0;}
bool MeteorShowerAudio::active()const{return m->tail>0||m->flights>0;}
const MeteorAudioDiagnostics& MeteorShowerAudio::diagnostics()const{return m->stats;}

struct MeteorShowerRenderer::Impl
{
    bool ready=false;
    std::array<glm::vec3,3> extents{};
    RenderDiagnostics diagnostics;
    Ge::CameraRelativeModelFrame frame;
};
MeteorShowerRenderer::MeteorShowerRenderer():m(std::make_unique<Impl>()){}
MeteorShowerRenderer::~MeteorShowerRenderer(){release();}
bool MeteorShowerRenderer::initialize(const ptrClass*,std::array<EnduranceMeteorite::Meteorite,3>&& assets,std::string& error)
{
    ++Test::rendererStarts;
    if(Test::rendererFailure){error="test renderer failure";return false;}
    for(unsigned i=0;i<3;++i)
    {
        for(const auto& lod:assets[i].lods)Test::require(!lod.vertices.empty()&&!lod.indices.empty(),"Actual GLB lost an LOD");
        const auto extent=assets[i].boundsMax-assets[i].boundsMin;
        const float diameter=(std::max)({extent.x,extent.y,extent.z});
        Test::require(diameter>0,"Actual GLB has zero bounds");m->extents[i]=extent/(diameter*2);
    }
    m->ready=true;++Test::liveRenderers;return true;
}
void MeteorShowerRenderer::setInstances(const Instance* instances,std::size_t count)
{
    Test::require(m->ready,"Instance update before renderer initialization");++Test::snapshots;
    m->diagnostics.visibleInstances=0;
    for(std::size_t i=0;i<count;++i)if(instances[i].id&&instances[i].visibility>0)++m->diagnostics.visibleInstances;
}
void MeteorShowerRenderer::clear(){m->diagnostics={};}
void MeteorShowerRenderer::release(){if(m->ready){m->ready=false;--Test::liveRenderers;}clear();}
bool MeteorShowerRenderer::ready()const{return m->ready;}
const std::array<glm::vec3,3>& MeteorShowerRenderer::normalizedHalfExtents()const{return m->extents;}
const Ge::CameraRelativeModelFrame* MeteorShowerRenderer::relativeFrame()const{return &m->frame;}
const RenderDiagnostics& MeteorShowerRenderer::diagnostics()const{return m->diagnostics;}

struct MeteorShowerEffects::Impl {bool ready=false;double tail=0;Stats stats;std::string error;};
MeteorShowerEffects::MeteorShowerEffects():m(std::make_unique<Impl>()){}
MeteorShowerEffects::~MeteorShowerEffects(){release();}
bool MeteorShowerEffects::initialize(const ptrClass*,const Ge::CameraRelativeModelFrame*)
{
    ++Test::effectStarts;if(Test::effectFailure){m->error="test effects failure";return false;}
    m->ready=true;++Test::liveEffects;m->stats.registered=true;return true;
}
void MeteorShowerEffects::update(float seconds,const FlightEmitter* flights,std::size_t count,const glm::vec3&,const glm::dvec3&)
{
    Test::require(m->ready,"Effect update before trigger");
    Test::require(count<=MaxFlights,"Unbounded presentation flight count");
    for(std::size_t i=0;i<count;++i)Test::require(flights[i].id&&glm::length(flights[i].velocity)>0,"Invalid flight emitter");
    m->tail=count?3.0:(std::max)(0.0,m->tail-seconds);m->stats.flights=count;
}
bool MeteorShowerEffects::impact(const ImpactEffect& hit,const glm::dvec3&)
{
    Test::require(m->ready,"Impact before effect initialization");
    Test::require(Test::seen.insert(hit.id).second,"Impact event emitted twice");
    Test::impacts.push_back(hit);m->tail=3;++m->stats.emittedImpacts;return true;
}
bool MeteorShowerEffects::active()const{return m->ready&&m->tail>0;}
void MeteorShowerEffects::clear(){m->tail=0;m->stats={};}
void MeteorShowerEffects::release(){if(m->ready){m->ready=false;--Test::liveEffects;}clear();}
MeteorShowerEffects::Stats MeteorShowerEffects::stats()const{return m->stats;}
const std::string& MeteorShowerEffects::error()const{return m->error;}

struct MeteorTerrainSampler::Impl
{
    bool initialized=false,pending=false,abandoned=false;
    std::vector<TerrainRay> rays;std::uint64_t token=0;std::string error;
};
MeteorTerrainSampler::MeteorTerrainSampler():m(std::make_unique<Impl>()){}
MeteorTerrainSampler::~MeteorTerrainSampler(){shutdown();}
bool MeteorTerrainSampler::initialize(const std::string&,std::string& error)
{
    ++Test::samplerStarts;if(Test::samplerFailure){error=m->error="test sampler failure";return false;}
    m->initialized=true;++Test::liveSamplers;return true;
}
bool MeteorTerrainSampler::initialized()const noexcept{return m->initialized;}
bool MeteorTerrainSampler::submit(unsigned,const std::vector<ProceduralTerrain::MeshHandle>&,const std::vector<TerrainRay>& rays,std::uint64_t token)
{
    if(m->pending||!m->initialized)return false;
    ++Test::raySubmits;m->rays=rays;m->token=token;m->pending=true;m->abandoned=false;return true;
}
bool MeteorTerrainSampler::poll(const std::vector<ProceduralTerrain::MeshHandle>&,TerrainRayBatch& out)
{
    ++Test::rayPolls;
    if(!m->pending||Test::hold)return false;
    m->pending=false;if(m->abandoned){m->abandoned=false;return false;}
    out={};out.token=m->token;
    for(const auto& ray:m->rays)
    {
        TerrainRayHit hit;const auto direction=glm::normalize(ray.direction);
        hit.distance=-ray.origin.y/direction.y;hit.position=ray.origin+direction*hit.distance;
        hit.normal={0,1,0};hit.available=!Test::missing&&hit.distance>0&&hit.distance<ray.distance;hit.stale=Test::stale;
        out.hits.push_back(hit);
    }
    return true;
}
void MeteorTerrainSampler::cancel()noexcept{m->abandoned=true;}
void MeteorTerrainSampler::shutdown()noexcept
{if(m->initialized){m->initialized=false;--Test::liveSamplers;}m->pending=m->abandoned=false;m->rays.clear();}
bool MeteorTerrainSampler::busy()const noexcept{return m->pending;}
const std::string& MeteorTerrainSampler::lastError()const noexcept{return m->error;}
bool meteorSurfaceAvailable(const std::vector<ProceduralTerrain::MeshHandle>& meshes,const glm::dvec3&,double)noexcept
{return Test::coverage&&!meshes.empty();}
}

#include "../../ANTAGONIZ/Source/ProjectUser/LunarMeteorShowerEvent.cpp"
using namespace EnduranceMeteor;
namespace
{
struct Fixture
{
    Ge::Camera camera;Ge::CameraManager cameras;Ge::RenderingEngine renderer;Ge::SoundManager sound;ptrClass engine;
    ProceduralTerrainComponent terrain;
    Fixture()
    {
        cameras.current=&camera;engine={&cameras,&renderer,&sound};ProceduralTerrainComponent::current=&terrain;
        ProceduralTerrain::MeshHandle mesh;mesh.slot=1;mesh.vertexCount=3;mesh.extent=512;mesh.baseChunkCoordinate={0,-1,0};
        terrain.meshes.push_back(mesh);
    }
    ~Fixture(){ProceduralTerrainComponent::current=nullptr;}
};
void load(LunarMeteorShowerEvent& event)
{
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(event.m->state==State::Loading)
    {
        event.update(0);Test::require(std::chrono::steady_clock::now()<deadline,"Loader timeout");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
void drain(LunarMeteorShowerEvent& event)
{
    for(unsigned i=0;i<2000&&!event.finished();++i)event.update(.1f);
    Test::require(event.finished()&&!event.failed(),"Finite meteor event failed to drain: "+event.error());
    Test::require(Test::liveRenderers+Test::liveEffects+Test::liveSamplers+Test::liveAudio==0,"Completed event retained presentation resources");
}
void run(const std::filesystem::path& repository)
{
    Fixture scene;EventSettings settings;settings.duration=20;settings.spawnInterval=1;settings.seed=1234;
    for(unsigned i=0;i<3;++i)settings.files[i]=(repository/("ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_"+std::to_string(i+1)+".glb")).string();
    Test::reset();
    LunarMeteorShowerEvent event;
    for(unsigned i=0;i<10;++i)event.update(1);
    event.setAudioSettings(true,{});
    Test::require(event.m->state==State::Dormant&&!event.m->loading.valid()&&Test::rendererStarts+Test::effectStarts+Test::samplerStarts+Test::raySubmits+Test::audioStarts==0,
        "Dormant event loaded resources or performed work");
    event.start(&scene.engine,settings);
    Test::require(Test::audioStarts==1&&Test::audioUpdates==0,"Audio did not prewarm only after trigger");
    Test::require(event.m->state==State::Loading&&event.m->loading.valid()&&Test::rendererStarts==0,"start did not defer GPU upload until CPU load completed");
    load(event);Test::require(!event.failed(),event.error());
    Test::require(event.m->motion.settings().maximumDiameter==1000 &&
        event.m->motion.settings().minimumSpeed==540 && event.m->motion.settings().maximumSpeed==660 &&
        event.m->motion.settings().waveInterval==settings.spawnInterval,
        "Event settings were not passed to motion at the revised size/speed");
    Test::require(Test::rendererStarts==1&&Test::effectStarts==1&&Test::samplerStarts==1,"Active event setup did not initialize exactly once");
    std::set<unsigned> variants;unsigned peak=0;bool sawSettled=false,sawSpin=false;
    std::array<glm::quat,MaxMeteors> oldRotation{};std::array<std::uint64_t,MaxMeteors> oldId{};
    for(unsigned tick=0;tick<800&&!event.finished();++tick)
    {
        event.update(.1f);unsigned alive=0;const auto& slots=event.m->motion.instances();
        for(std::size_t i=0;i<slots.size();++i)
        {
            const auto& instance=slots[i];if(!instance.id)continue;
            ++alive;variants.insert(instance.variant);
            Test::require(instance.diameter>=20&&instance.diameter<=settings.maxSize,"Model diameter escaped user bounds");
            if(instance.airborne)
            {
                Test::require(glm::dot(glm::normalize(instance.velocity),event.m->motion.direction())>.9999f,"Meteors do not share radiant direction");
                if(oldId[i]==instance.id&&glm::abs(glm::dot(oldRotation[i],instance.rotation))<.99999f)sawSpin=true;
            }
            else if(std::abs(instance.position.y)<.001&&instance.visibility>.99f)sawSettled=true;
            oldRotation[i]=instance.rotation;oldId[i]=instance.id;
        }
        peak=(std::max)(peak,alive);
    }
    Test::require(event.finished()&&!event.failed(),"Valid shower never finished");
    Test::require(variants.size()==3&&peak>=3&&sawSpin,"Three rotating simultaneous model variants not exercised");
    Test::require(sawSettled&&!Test::impacts.empty()&&event.m->impacts==Test::impacts.size(),"Impacts/half-buried settled models missing");
    Test::require(Test::audioImpacts==event.m->impacts&&Test::liveAudio==0,"Audio contacts missing or completed event retained sources");
    Test::require(Endurance::sceneCharacterHazards().pending()==event.m->impacts,
        "Gameplay did not receive exactly one authoritative contact per meteor");
    for(const auto& impact:Test::impacts)Test::require(std::abs(impact.position.y)<.001,"Impact used embedded centre instead of ground surface");
    Test::require(Test::liveRenderers+Test::liveEffects+Test::liveSamplers==0,"Duration completion leaked callbacks");
    const auto oldSnapshots=Test::snapshots,oldSubmits=Test::raySubmits;
    for(unsigned i=0;i<10;++i)event.update(1);
    Test::require(Test::snapshots==oldSnapshots&&Test::raySubmits==oldSubmits,"Finished event keeps executing");

    event.stop();Test::reset();settings.duration=10;settings.effects=false;
    event.start(&scene.engine,settings);load(event);Test::require(!event.failed(),event.error());
    drain(event);Test::require(event.m->accepted>0&&event.m->impacts>0&&Test::snapshots>0&&Test::effectStarts==0,"Disabling effects disabled geometry or still created particles");
    Test::require(Test::audioImpacts>0,"Visual effect toggle disabled audio");
    Test::require(Endurance::sceneCharacterHazards().pending()==event.m->impacts,
        "Visual effect toggle disabled physical meteor hazards");

    event.stop();Test::reset();settings.audio=false;
    event.start(&scene.engine,settings);load(event);
    Test::require(Test::audioStarts==0,"Muted event loaded audio resources");
    event.setAudioSettings(true,{});event.update(.1f);
    Test::require(Test::audioStarts==1&&Test::audioUpdates>0,"Live audio enable failed");
    event.setAudioSettings(false,{});
    Test::require(Test::liveAudio==0,"Live mute retained audio resources");
    drain(event);settings.audio=true;

    for(unsigned mode=0;mode<4;++mode)
    {
        event.stop();Test::reset();settings.effects=true;Test::missing=mode==0;Test::stale=mode==1;Test::coverage=mode!=2;Test::hold=mode==3;
        event.start(&scene.engine,settings);load(event);drain(event);
        Test::require(Test::impacts.empty()&&event.m->impacts==0&&event.m->refused>0,"Missing/stale/unloaded contact produced a phantom impact");
        Test::require(Test::audioImpacts==0,"Missing terrain produced a phantom sound");
        Test::require(Endurance::sceneCharacterHazards().pending()==0,
            "Missing terrain produced a phantom physical meteor hazard");
    }
    event.stop();Test::reset();event.start(&scene.engine,settings);load(event);event.update(.1f);
    Test::require(event.m->accepted>0,"Long-frame impact setup did not launch flights");
    event.update(60);
    Test::require(!Test::impacts.empty()&&!event.finished()&&event.m->effects.active(),
        "A long frame aged away its newly generated impact before presentation");
    drain(event);

    event.stop();Test::reset();scene.cameras.current=nullptr;
    event.start(&scene.engine,settings);load(event);drain(event);
    Test::require(Test::raySubmits==0&&Test::impacts.empty(),"Camera-less event spawned new waves or impacts");
    scene.cameras.current=&scene.camera;
    event.stop();Test::reset();event.start(&scene.engine,settings);load(event);event.update(.1f);
    const auto submissionsBeforeCameraLoss=Test::raySubmits;
    scene.cameras.current=nullptr;drain(event);
    Test::require(Test::raySubmits==submissionsBeforeCameraLoss&&Test::impacts.empty(),
        "Losing the camera created additional waves or delivered invisible impacts");
    scene.cameras.current=&scene.camera;

    event.stop();Test::reset();settings.files[1]=(repository/"missing-lunar-fragment.glb").string();
    event.start(&scene.engine,settings);load(event);
    Test::require(event.failed()&&event.finished()&&!event.error().empty()&&Test::rendererStarts+Test::effectStarts+Test::samplerStarts==0,
        "Missing model was partially initialized or failed without a diagnostic");
    settings.files[1]=(repository/"ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_2.glb").string();
    event.stop();Test::reset();event.start(&scene.engine,settings);event.stop();
    Test::require(!event.m->loading.valid()&&event.m->state==State::Dormant&&Test::liveRenderers+Test::liveEffects+Test::liveSamplers==0,"Cancellation leaked loading or active callbacks");
    event.start(&scene.engine,settings);load(event);Test::require(!event.failed(),event.error());event.stop();
    Test::require(Test::liveRenderers+Test::liveEffects+Test::liveSamplers==0,"Restart after cancellation leaked resources");
    for(unsigned mode=0;mode<3;++mode)
    {
        Test::reset();Test::rendererFailure=mode==0;Test::samplerFailure=mode==1;Test::effectFailure=mode==2;
        event.start(&scene.engine,settings);load(event);
        Test::require(event.failed()&&Test::liveRenderers+Test::liveEffects+Test::liveSamplers==0,"Partial GPU setup failure retained resources");event.stop();
    }
    Test::reset();event.start(nullptr,settings);Test::require(event.failed()&&!event.error().empty(),"Missing services not diagnosed");event.stop();
}
}
int main(int argc,char** argv)
{
    try
    {
        if(argc!=2)throw std::runtime_error("Expected repository root");
        run(argv[1]);
        std::cout<<"Meteor event integration: inactive lifecycle, real three-GLB load, simultaneous spin/impact, duration drain, missing terrain, setup failures and cancellation OK\n";return 0;
    }
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
