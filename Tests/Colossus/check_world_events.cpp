// Exercise the production event director against deterministic service edges.
// This includes the real asynchronous GLB loader, native conversion, gait,
// appearance selection, registration and JSON serialization.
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
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "Behaviour.hpp"
#include "Services.hpp"
#include "ProceduralColossusExport.hpp"
#include "StoneColossusMotion.hpp"
#include <glm/gtc/matrix_transform.hpp>
#define private public
#include "EnduranceWorldEvents.hpp"
#undef private
// ImGui is a UI boundary here; registration/serialization still use Factory/JS.
void ImGui::TextUnformatted(const char*,const char*) {}
bool ImGui::Checkbox(const char*,bool*) { return false; }
void ImGui::Text(const char*,...) {}
void ImGui::TextWrapped(const char*,...) {}
bool ImGui::DragFloat(const char*,float*,float,float,float,const char*,ImGuiSliderFlags) { return false; }
bool ImGui::Button(const char*,const ImVec2&) { return false; }
#include "../../ANTAGONIZ/Source/ProjectUser/EnduranceWorldEvents.cpp"

namespace
{
void requireEvent(bool ok,const std::string& why) { if(!ok) throw std::runtime_error(why); }
EnduranceColossus::Colossus fixtureRig()
{
    using namespace EnduranceColossus;
    Colossus source;const auto layout=makeLayout(source.params);
    std::array<glm::vec3,20> points{};points[1]={0,.65f,0};
    for(std::size_t leg=0;leg<LegCount;++leg) {
        points[2+leg*3]=layout.legs[leg].hip;points[3+leg*3]=layout.legs[leg].knee;points[4+leg*3]=layout.legs[leg].ankle;
    }
    for(unsigned i=0;i<20;++i) {
        EnduranceColossus::Bone bone;bone.name="joint"+std::to_string(i);
        bone.parent=i==0?-1:i==1?0:(i-2)%3==0?1:int(i-1);
        bone.restLocal=glm::translate(glm::mat4(1),points[i]-(bone.parent<0?glm::vec3(0):points[bone.parent]));
        bone.inverseBind=glm::translate(glm::mat4(1),-points[i]);source.bones.push_back(bone);
    }
    for(std::size_t leg=0;leg<LegCount;++leg) {
        source.legs[leg].joints={{std::uint16_t(2+leg*3),std::uint16_t(3+leg*3),std::uint16_t(4+leg*3)}};
        source.legs[leg].pole=layout.legs[leg].pole;source.legs[leg].footOffset=layout.legs[leg].sole-layout.legs[leg].ankle;
    }
    for(std::size_t lod=0;lod<LodCount;++lod) {
        for(unsigned i=0;i<4;++i) {
            EnduranceColossus::Vertex vertex;vertex.position={i==1?1.0f:0.0f,i==2?1.0f:0.0f,i==3?1.0f:0.0f};
            vertex.normal={0,1,0};vertex.weights={1,0,0,0};source.lods[lod].vertices.push_back(vertex);
        }
        source.lods[lod].indices={0,2,1,0,1,3,1,2,3,2,0,3};source.statistics.resolutions[lod]=512>>lod;
    }
    return source;
}
struct Fixture
{
    Ge::Camera camera;
    Ge::CameraManager cameras;
    Ge::RenderingEngine renderer;
    Ge::Time time;
    Ge::SoundManager sound;
    ptrClass services;
    ProceduralTerrainComponent terrain;
    Fixture() {
        cameras.current=&camera;services={&cameras,&renderer,&time,&sound};Ge::Engine::services=&services;
        ProceduralTerrainComponent::current=&terrain;
        for(int x:{12,20}) {
            ProceduralTerrain::MeshHandle mesh;mesh.slot=unsigned(x);mesh.vertexCount=3;
            mesh.extent=256;mesh.baseChunkCoordinate={{x,-1,0}};terrain.meshes.push_back(mesh);
        }
    }
    ~Fixture() { Ge::Engine::services=nullptr;ProceduralTerrainComponent::current=nullptr; }
};
void ticks(EnduranceWorldEventsComponent& event,unsigned count) { while(count--) event.update(); }
void loaded(EnduranceWorldEventsComponent& event) {
    for(unsigned i=0;i<2000 && event.m->state==AppearanceState::Loading;++i) {
        event.update();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    requireEvent(event.m->state!=AppearanceState::Loading,"Asynchronous loader never completed");
    requireEvent(event.m->state!=AppearanceState::Failed,event.m->error);
}
void run(const std::filesystem::path& directory)
{
    Fixture scene;
    std::string error;const auto path=directory/"event.glb";
    requireEvent(EnduranceColossus::saveModel(fixtureRig(),path.string(),error),"Fixture export failed: "+error);
    std::unique_ptr<Behaviour> registered(Factory<Behaviour>::getInstance().create("EnduranceWorldEventsComponent"));
    requireEvent(bool(registered),"Event component was not registered with engine Factory");
    auto& event=*dynamic_cast<EnduranceWorldEventsComponent*>(registered.get());
    event.load("{\"colossusHeight\":1000,\"footEmbed\":20,\"planningInterval\":0.5,\"appearanceDelay\":0,\"impactEffects\":false}");
    EnduranceWorldEventsComponent roundTrip;roundTrip.load(event.serialize());
    requireEvent(roundTrip.colossusHeight==1000 && roundTrip.footEmbed==20 &&
        roundTrip.planningInterval==.5f && !roundTrip.impactEffects,"Event settings did not round-trip");
    roundTrip.load("{\"colossusHeight\":-1,\"planningInterval\":0,\"footEmbed\":-100}");
    requireEvent(roundTrip.colossusHeight==100 && roundTrip.planningInterval==.2f && roundTrip.footEmbed==0,
        "Invalid event settings escaped sanitization");
    requireEvent(event.movementSpeed==4 && event.bodyCrouch==20 && event.footSpread==.9f &&
        event.colossusAudio && event.presenceRange==6000 && event.impactRange==8000,
        "New event defaults missing");
    roundTrip.load("{\"footSpread\":0.87,\"colossusAudio\":false,\"impactRange\":9000}");
    EnduranceWorldEventsComponent settingsCopy;settingsCopy.load(roundTrip.serialize());
    requireEvent(settingsCopy.footSpread==.87f && !settingsCopy.colossusAudio && settingsCopy.impactRange==9000,
        "Stance/audio settings not serialized");
    event.colossusFile=path.string();event.start();
    requireEvent(event.m->state==AppearanceState::Scheduled && !event.m->loading.valid() &&
        event.secondsUntilNextEvent()>=240 && event.secondsUntilNextEvent()<=360,
        "Start must schedule a random future event without loading assets");
    const auto countdown=event.secondsUntilNextEvent();ticks(event,10);
    requireEvent(!event.m->loading.valid() && scene.terrain.submits==0 &&
        event.secondsUntilNextEvent()<countdown,"Idle scheduling generated terrain/model work");
    event.automaticEvents=false;
    const auto pausedCountdown=event.secondsUntilNextEvent();ticks(event,10);
    requireEvent(event.secondsUntilNextEvent()==pausedCountdown,"Disabled automatic cadence advanced");
    requireEvent(event.forceColossus(),"Debug force did not bypass the paused schedule");
    requireEvent(event.m->state==AppearanceState::Loading && event.m->loading.valid(),"Forced event did not schedule CPU load");
    loaded(event);
    requireEvent(event.m->renderer.initialized && !event.m->renderer.visible,"Loading displayed creature before supports");
    requireEvent(scene.terrain.submits==1 && scene.terrain.pending.size()==6 &&
        event.m->queryPurpose==QueryPurpose::Appearance,"Appearance did not request exactly six asynchronous supports");
    requireEvent(event.m->candidate.centre.x==5248,"Appearance did not test the farthest published candidate first");
    requireEvent(event.m->audio && event.m->audio->updates==0,
        "Audio must prewarm without playing before appearance");
    requireEvent(event.m->settings.footSpread==.9f,"Director lost narrowed stance setting");
    std::array<glm::dvec3,EnduranceColossus::LegCount> probes;
    requireEvent(EnduranceColossus::bindFootLocations(event.m->asset,event.m->candidate.centre,
        event.m->candidate.yaw,event.m->scale,probes,event.m->settings.footSpread),"Bind probe failure");
    for(unsigned i=0;i<6;++i) requireEvent(glm::length(scene.terrain.pending[i].xz-
        glm::dvec2(probes[i].x,probes[i].z))<.001,"Appearance probe does not match IK stance");
    const auto submitted=scene.terrain.submits;
    ticks(event,10);
    requireEvent(scene.terrain.submits==submitted && !event.m->motion.ready(),"Pending query was resubmitted or used before delivery");
    // A previous/cancelled batch cannot accidentally validate this candidate.
    scene.terrain.deliver(true,0,scene.terrain.token+99);event.update();
    requireEvent(!event.m->motion.ready() && event.m->queryPurpose==QueryPurpose::Appearance,
        "Stale terrain result initialized the actor");
    scene.terrain.deliver(false);event.update();
    requireEvent(!event.m->motion.ready() && !event.m->renderer.visible,"Five supports spawned an unsupported colossus");
    for(unsigned i=0;i<10 && scene.terrain.submits==submitted;++i) event.update();
    requireEvent(scene.terrain.submits==submitted+1 && event.m->candidate.centre.x==3200,
        "Rejected farthest candidate did not advance to the next published candidate");
    scene.terrain.deliver(true,-80);event.update();
    requireEvent(event.m->motion.ready() && event.m->renderer.visible,"Six loaded seabed supports did not spawn actor");
    for(const auto& foot:event.m->motion.feet())
        requireEvent(std::abs(foot.anchor.y+100)<.001,"Foot embedding was not20 world metres below seabed");
    requireEvent(event.m->audio->updates>0 && event.m->audio->body.y>event.m->motion.position().y+100,
        "Presence emitter must follow the raised body");
    // Actual footplants still reach audio when dust is disabled, at LOD2 and
    // below sea level. Poll real gait queries through the deterministic edge.
    scene.camera.position.x=-3000;
    for(unsigned i=0;i<1500 && event.m->audio->plants==0;++i) {
        if(event.m->queryPurpose==QueryPurpose::Step) scene.terrain.deliver(true,-80);
        event.update();
    }
    requireEvent(event.m->audio->plants>0 && event.m->audio->last.position.y==-80 &&
        event.m->audio->last.lod==2 && event.m->effects.planted==0,
        "Distant/submerged foot audio was incorrectly tied to particle admission");
    scene.camera.position.x=0;
    // Residency loss must freeze an already visible actor without a new probe.
    scene.terrain.available=false;event.m->nextResidency=0;event.update();
    requireEvent(!event.m->audio->moving,"Frozen actor kept moving presence strength");
    const auto paused=event.m->motion.position();const auto pausedFeet=event.m->motion.feet();
    const auto beforeUnavailable=scene.terrain.submits;ticks(event,30);
    requireEvent(event.m->motion.position()==paused && scene.terrain.submits==beforeUnavailable,
        "Missing current support moved actor or scheduled terrain work");
    for(unsigned i=0;i<6;++i) requireEvent(event.m->motion.feet()[i].sole==pausedFeet[i].sole,"Frozen foot drifted");
    scene.terrain.available=true;event.m->nextResidency=0;
    for(unsigned i=0;i<4000 && event.m->queryPurpose!=QueryPurpose::Step;++i) event.update();
    requireEvent(event.m->queryPurpose==QueryPurpose::Step && scene.terrain.pending.size()==1,
        "Walking did not submit one sparse next-foot query");
    scene.terrain.deliver(false);event.update();
    const auto blocked=event.m->motion.position();ticks(event,2);
    requireEvent(event.m->motion.position()==blocked && event.m->motion.blocked(),
        "Missing next landing did not stop movement");
    event.colossusAudio=false;event.update();
    requireEvent(!event.m->audio && EnduranceColossus::ColossusAudio::live==0,"Audio toggle retained sources");
    event.colossusAudio=true;event.update();
    requireEvent(event.m->audio && EnduranceColossus::ColossusAudio::live==1,"Audio toggle failed to restart bank");
    // A due automatic event cannot replace a visible actor. Retirement waits
    // for a quiet rear-hemisphere location, then reuses uploaded geometry/bank.
    event.automaticEvents=true;scene.terrain.available=false;
    scene.time.dt=400;event.update();scene.time.dt=.1f;
    requireEvent(event.m->motion.ready() && event.m->renderer.visible && event.secondsUntilNextEvent()==0,
        "Due timer replaced an existing near/visible actor");
    const auto gpuBuilds=event.m->renderer.initializations;
    auto* cachedAudio=event.m->audio.get();
    scene.camera.position={-12000,0,12000};scene.camera.direction={-1,0,1};
    event.update();
    requireEvent(event.m->state==AppearanceState::Scheduled && !event.m->renderer.visible &&
        !event.m->motion.ready() && event.m->assetReady && event.m->audio.get()==cachedAudio,
        "Far unseen actor did not retire into retained resources");
    event.update();
    requireEvent(event.m->state==AppearanceState::Searching && !event.m->loading.valid() &&
        event.m->renderer.initializations==gpuBuilds && event.m->audio.get()==cachedAudio,
        "Next due appearance redundantly loaded/uploaded cached assets");
    // Missing placement eventually relinquishes the reservation with cooldown.
    scene.time.dt=121;event.update();scene.time.dt=.1f;
    requireEvent(event.m->state==AppearanceState::Scheduled && !event.m->error.empty() &&
        event.secondsUntilNextEvent()>=240 && event.m->schedule.active()==EnduranceEvents::Kind::None,
        "Missing terrain left the scheduler permanently reserved");
    event.automaticEvents=false;scene.terrain.available=true;scene.camera.position={0,0,0};
    scene.camera.direction={0,0,-1};
    requireEvent(event.forceColossus(),"Cached debug replay failed");event.update();
    scene.terrain.deliver(true,-80);event.update();
    requireEvent(event.m->motion.ready(),"Forced cached appearance failed");
    // Stop while another query is pending must discard the result ownership.
    for(unsigned i=0;i<4000 && event.m->queryPurpose==QueryPurpose::None;++i) event.update();
    requireEvent(event.m->queryPurpose==QueryPurpose::Step,"Failed landing was not retryable");
    const auto cancellations=scene.terrain.cancels;
    event.stop();
    requireEvent(scene.terrain.cancels==cancellations+1 && activeEvents==nullptr &&
        event.m->state==AppearanceState::Dormant && EnduranceColossus::ColossusAudio::live==0,"Stop failed to cancel pending scene query");
    // Deterministically pending CPU work is polled without waiting; stop sets
    // its cancellation flag before joining. No GPU/service callback is needed.
    event.start();event.forceColossus();loaded(event);event.stop();
    event.m->pc=&scene.services;event.m->state=AppearanceState::Loading;activeEvents=&event;
    event.m->cancel=std::make_shared<std::atomic_bool>(false);
    std::promise<LoadedColossus> promised;event.m->loading=promised.get_future();
    const auto begin=std::chrono::steady_clock::now();event.update();
    requireEvent(std::chrono::steady_clock::now()-begin<std::chrono::milliseconds(50),"Pending CPU loading blocked the render update");
    auto cancellation=event.m->cancel;
    std::thread worker([&] { while(!cancellation->load()) std::this_thread::yield();promised.set_value({}); });
    event.stop();worker.join();
    requireEvent(cancellation->load() && activeEvents==nullptr,"Stop failed CPU loader cancellation/join");
    // Failure is reported once, not automatically relaunched every frame.
    event.colossusFile=(directory/"missing.glb").string();event.start();event.forceColossus();
    for(unsigned i=0;i<2000 && event.m->state==AppearanceState::Loading;++i) {
        event.update();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    requireEvent(event.m->state==AppearanceState::Scheduled && !event.m->error.empty() && event.secondsUntilNextEvent()>=240,"Missing GLB did not release its slot with a visible error");
    ticks(event,10);requireEvent(event.m->state==AppearanceState::Scheduled && !event.m->loading.valid(),"Failed loading was silently retried each frame");
    event.stop();
    std::cout<<"PASS real event director: Factory/JSON, asynchronous GLB load, farthest six-support appearance, stale/missing queries, seabed/embed, freeze/retry and cancellation\n";
}
}
int main(int argc,char** argv)
{
    try { requireEvent(argc==2,"Expected temporary directory");run(argv[1]);return 0; }
    catch(const std::exception& error) { std::cerr<<"FAIL world events: "<<error.what()<<'\n';return 1; }
}
