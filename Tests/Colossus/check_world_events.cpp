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
#include "EnduranceCharacterHazards.hpp"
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
#include "../../ANTAGONIZ/Source/ProjectUser/StoneColossusEvent.cpp"
#include "../../ANTAGONIZ/Source/ProjectUser/EnduranceWorldEvents.cpp"
using namespace EnduranceColossus;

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
        Endurance::sceneCharacterHazards().setEnabled(true);
        cameras.current=&camera;services={&cameras,&renderer,&time,&sound};Ge::Engine::services=&services;
        ProceduralTerrainComponent::current=&terrain;
        for(int x:{12,20}) {
            ProceduralTerrain::MeshHandle mesh;mesh.slot=unsigned(x);mesh.vertexCount=3;
            mesh.extent=256;mesh.baseChunkCoordinate={{x,-1,0}};terrain.meshes.push_back(mesh);
        }
    }
    ~Fixture() { Ge::Engine::services=nullptr;ProceduralTerrainComponent::current=nullptr;
        Endurance::sceneCharacterHazards().setEnabled(false); }
};
void ticks(EnduranceWorldEventsComponent& event,unsigned count) { while(count--) event.update(); }
auto& actor(EnduranceWorldEventsComponent& event) { return *event.m->colossus->m; }
void loaded(EnduranceWorldEventsComponent& event) {
    for(unsigned i=0;i<2000 && event.m->colossus && actor(event).state==AppearanceState::Loading;++i) {
        event.update();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    requireEvent(event.m->colossus && actor(event).state!=AppearanceState::Loading,
        "Asynchronous loader never completed: "+event.m->error);
}
void run(const std::filesystem::path& directory)
{
    Fixture scene;
    std::string error;const auto path=directory/"event.glb";
    requireEvent(EnduranceColossus::saveModel(fixtureRig(),path.string(),error),"Fixture export failed: "+error);
    std::unique_ptr<Behaviour> registered(Factory<Behaviour>::getInstance().create("EnduranceWorldEventsComponent"));
    requireEvent(bool(registered),"Event component was not registered with engine Factory");
    auto& event=*dynamic_cast<EnduranceWorldEventsComponent*>(registered.get());
    requireEvent(event.meteorMinimumSize==20 && event.meteorMaximumSize==1000 &&
        event.meteorSpeed==600 && event.meteorSpawnInterval==3,
        "Revised shower defaults are missing from the director");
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
    roundTrip.load("{\"meteorShowerEnabled\":true,\"meteorDuration\":75,\"meteorMinimumSize\":500,\"meteorMaximumSize\":20,\"meteorSpawnInterval\":1}");
    settingsCopy.load(roundTrip.serialize());
    requireEvent(settingsCopy.meteorShowerEnabled && settingsCopy.meteorDuration==75 &&
        settingsCopy.meteorMinimumSize==20 && settingsCopy.meteorMaximumSize==500 && settingsCopy.meteorSpawnInterval==1,
        "Meteor settings were not clamped and serialized");
    roundTrip.load("{\"meteorMinimumSize\":900,\"meteorMaximumSize\":2000}");
    settingsCopy.load(roundTrip.serialize());
    requireEvent(settingsCopy.meteorMinimumSize==900 && settingsCopy.meteorMaximumSize==1000,
        "Kilometre-scale shower bounds did not survive serialization");
    requireEvent(event.meteorAudio && event.meteorAudioVolume==.85f && event.meteorFlightRange==12000 &&
        event.meteorImpactRange==24000 && event.meteorRubbleRange==4000 && event.meteorDopplerScale==.15f,
        "Meteor audio defaults missing for existing scenes");
    roundTrip.load("{\"meteorAudio\":false,\"meteorAudioVolume\":0.6,\"meteorFlightGain\":0.4,\"meteorImpactGain\":0.8,\"meteorRubbleGain\":0.3,\"meteorFlightRange\":9000,\"meteorImpactRange\":18000,\"meteorRubbleRange\":2000,\"meteorDopplerScale\":0.2}");
    settingsCopy.load(roundTrip.serialize());
    requireEvent(!settingsCopy.meteorAudio && settingsCopy.meteorAudioVolume==.6f && settingsCopy.meteorFlightGain==.4f &&
        settingsCopy.meteorImpactGain==.8f && settingsCopy.meteorRubbleGain==.3f && settingsCopy.meteorFlightRange==9000 &&
        settingsCopy.meteorImpactRange==18000 && settingsCopy.meteorRubbleRange==2000 && settingsCopy.meteorDopplerScale==.2f,
        "Meteor audio settings did not round-trip");
    roundTrip.load("{\"meteorAudioVolume\":10,\"meteorFlightGain\":-2,\"meteorImpactGain\":10,\"meteorRubbleGain\":-1,\"meteorFlightRange\":-2,\"meteorImpactRange\":200000,\"meteorDopplerScale\":-2}");
    requireEvent(roundTrip.meteorAudioVolume==1 && roundTrip.meteorFlightGain==0 && roundTrip.meteorImpactGain==2 &&
        roundTrip.meteorRubbleGain==0 && roundTrip.meteorFlightRange==100 && roundTrip.meteorImpactRange==100000 &&
        roundTrip.meteorDopplerScale==0,"Invalid meteor audio values escaped sanitization");
    event.colossusFile=path.string();event.start();
    requireEvent(event.m->started && !event.m->colossus && !event.m->meteor &&
        event.secondsUntilNextEvent()>=240 && event.secondsUntilNextEvent()<=360,
        "Start must schedule a random future event without creating actors");
    const auto countdown=event.secondsUntilNextEvent();ticks(event,10);
    requireEvent(!event.m->colossus && !event.m->meteor && scene.terrain.submits==0 &&
        scene.terrain.polls==0 && EnduranceColossus::ColossusAudio::live==0 &&
        EnduranceMeteor::LunarMeteorShowerEvent::live==0 && event.secondsUntilNextEvent()<countdown,
        "Idle scheduling created actors, sound, render or terrain work");
    event.automaticEvents=false;
    const auto pausedCountdown=event.secondsUntilNextEvent();ticks(event,10);
    requireEvent(event.secondsUntilNextEvent()==pausedCountdown,"Disabled automatic cadence advanced");
    requireEvent(event.forceColossus(),"Debug force did not bypass the paused schedule");
    requireEvent(actor(event).state==AppearanceState::Loading && actor(event).loading.valid(),"Forced event did not schedule CPU load");
    loaded(event);
    requireEvent(actor(event).renderer.initialized && !actor(event).renderer.visible,"Loading displayed creature before supports");
    requireEvent(scene.terrain.submits==1 && scene.terrain.pending.size()==6 &&
        actor(event).queryPurpose==QueryPurpose::Appearance,"Appearance did not request exactly six asynchronous supports");
    requireEvent(actor(event).candidate.centre.x==5248,"Appearance did not test the farthest published candidate first");
    requireEvent(actor(event).audio && actor(event).audio->updates==0,
        "Audio must prewarm without playing before appearance");
    requireEvent(actor(event).settings.footSpread==.9f,"Director lost narrowed stance setting");
    std::array<glm::dvec3,EnduranceColossus::LegCount> probes;
    requireEvent(EnduranceColossus::bindFootLocations(actor(event).asset,actor(event).candidate.centre,
        actor(event).candidate.yaw,actor(event).scale,probes,actor(event).settings.footSpread),"Bind probe failure");
    for(unsigned i=0;i<6;++i) requireEvent(glm::length(scene.terrain.pending[i].xz-
        glm::dvec2(probes[i].x,probes[i].z))<.001,"Appearance probe does not match IK stance");
    const auto submitted=scene.terrain.submits;
    ticks(event,10);
    requireEvent(scene.terrain.submits==submitted && !actor(event).motion.ready(),"Pending query was resubmitted or used before delivery");
    // A previous/cancelled batch cannot accidentally validate this candidate.
    scene.terrain.deliver(true,0,scene.terrain.token+99);event.update();
    requireEvent(!actor(event).motion.ready() && actor(event).queryPurpose==QueryPurpose::Appearance,
        "Stale terrain result initialized the actor");
    scene.terrain.deliver(false);event.update();
    requireEvent(!actor(event).motion.ready() && !actor(event).renderer.visible,"Five supports spawned an unsupported colossus");
    for(unsigned i=0;i<10 && scene.terrain.submits==submitted;++i) event.update();
    requireEvent(scene.terrain.submits==submitted+1 && actor(event).candidate.centre.x==3200,
        "Rejected farthest candidate did not advance to the next published candidate");
    scene.terrain.deliver(true,-80);event.update();
    requireEvent(actor(event).motion.ready() && actor(event).renderer.visible,"Six loaded seabed supports did not spawn actor");
    for(const auto& foot:actor(event).motion.feet())
        requireEvent(std::abs(foot.anchor.y+100)<.001,"Foot embedding was not20 world metres below seabed");
    requireEvent(actor(event).audio->updates>0 && actor(event).audio->body.y>actor(event).motion.position().y+100,
        "Presence emitter must follow the raised body");
    // Actual footplants still reach audio when dust is disabled, at LOD2 and
    // below sea level. Poll real gait queries through the deterministic edge.
    scene.camera.position.x=-3000;
    for(unsigned i=0;i<1500 && actor(event).audio->plants==0;++i) {
        if(actor(event).queryPurpose==QueryPurpose::Step) scene.terrain.deliver(true,-80);
        event.update();
    }
    requireEvent(actor(event).audio->plants>0 && actor(event).audio->last.position.y==-80 &&
        actor(event).audio->last.lod==2 && actor(event).effects.planted==0,
        "Distant/submerged foot audio was incorrectly tied to particle admission");
    Endurance::CharacterHazard physicalImpact;
    requireEvent(Endurance::sceneCharacterHazards().take(physicalImpact) &&
        physicalImpact.kind==Endurance::CharacterHazardKind::Colossus && physicalImpact.position.y==-80 &&
        physicalImpact.fatalRadius>0 && physicalImpact.shockRadius>physicalImpact.fatalRadius,
        "Distant/submerged physical foot impact was incorrectly tied to particle admission");
    scene.camera.position.x=0;
    // Residency loss must freeze an already visible actor without a new probe.
    scene.terrain.available=false;actor(event).nextResidency=0;event.update();
    requireEvent(!actor(event).audio->moving,"Frozen actor kept moving presence strength");
    const auto paused=actor(event).motion.position();const auto pausedFeet=actor(event).motion.feet();
    const auto beforeUnavailable=scene.terrain.submits;ticks(event,30);
    requireEvent(actor(event).motion.position()==paused && scene.terrain.submits==beforeUnavailable,
        "Missing current support moved actor or scheduled terrain work");
    for(unsigned i=0;i<6;++i) requireEvent(actor(event).motion.feet()[i].sole==pausedFeet[i].sole,"Frozen foot drifted");
    scene.terrain.available=true;actor(event).nextResidency=0;
    for(unsigned i=0;i<4000 && actor(event).queryPurpose!=QueryPurpose::Step;++i) event.update();
    requireEvent(actor(event).queryPurpose==QueryPurpose::Step && scene.terrain.pending.size()==1,
        "Walking did not submit one sparse next-foot query");
    scene.terrain.deliver(false);event.update();
    const auto blocked=actor(event).motion.position();ticks(event,2);
    requireEvent(actor(event).motion.position()==blocked && actor(event).motion.blocked(),
        "Missing next landing did not stop movement");
    event.colossusAudio=false;event.update();
    requireEvent(!actor(event).audio && EnduranceColossus::ColossusAudio::live==0,"Audio toggle retained sources");
    event.colossusAudio=true;event.update();
    requireEvent(actor(event).audio && EnduranceColossus::ColossusAudio::live==1,"Audio toggle failed to restart bank");
    // A deadline cannot replace a visible actor. The colossus, not the
    // scheduler, decides when it is far enough to relinquish its slot.
    event.automaticEvents=true;scene.terrain.available=false;
    scene.time.dt=400;event.update();scene.time.dt=.1f;
    requireEvent(event.m->colossus && actor(event).motion.ready() && actor(event).renderer.visible && event.secondsUntilNextEvent()==0,
        "Due timer replaced an existing near/visible actor");
    event.automaticEvents=false;
    scene.camera.position={-12000,0,12000};scene.camera.direction={-1,0,1};
    event.update();
    requireEvent(!event.m->colossus && !event.m->meteor && EnduranceColossus::ColossusAudio::live==0 &&
        event.m->schedule.active()==EnduranceEvents::Kind::None,
        "Far unseen actor did not finish/release independently of automatic scheduling");
    const auto submitsAfterEnd=scene.terrain.submits, pollsAfterEnd=scene.terrain.polls;
    ticks(event,20);
    requireEvent(!event.m->colossus && !event.m->meteor && scene.terrain.submits==submitsAfterEnd &&
        scene.terrain.polls==pollsAfterEnd,"Finished actor continued running without a trigger");
    requireEvent(event.forceColossus(),"Second colossus launch failed");loaded(event);
    scene.time.dt=121;event.update();scene.time.dt=.1f;
    requireEvent(!event.m->colossus && !event.m->error.empty() && event.secondsUntilNextEvent()>=240 &&
        event.m->schedule.active()==EnduranceEvents::Kind::None,
        "Missing terrain left the scheduler permanently reserved");
    scene.terrain.available=true;scene.camera.position={0,0,0};scene.camera.direction={0,0,-1};
    requireEvent(event.forceColossus(),"Debug replay failed");loaded(event);
    scene.terrain.deliver(true,-80);event.update();
    requireEvent(actor(event).motion.ready(),"Forced appearance failed");
    for(unsigned i=0;i<4000 && actor(event).queryPurpose==QueryPurpose::None;++i) event.update();
    requireEvent(actor(event).queryPurpose==QueryPurpose::Step,"Failed landing was not retryable");
    const auto cancellations=scene.terrain.cancels;
    // Force-replacement stops all colossus work before starting the meteor.
    event.meteorDuration=10;requireEvent(event.forceMeteorShower(),"Meteor debug force failed");
    requireEvent(scene.terrain.cancels==cancellations+1 && !event.m->colossus && event.m->meteor &&
        EnduranceColossus::ColossusAudio::live==0 && EnduranceMeteor::LunarMeteorShowerEvent::live==1,
        "Replacement left the previous event alive");
    requireEvent(event.m->meteor->settings.minSize==20 && event.m->meteor->settings.maxSize==1000 &&
        event.m->meteor->settings.speed==600 && event.m->meteor->settings.spawnInterval==3 &&
        event.m->meteor->settings.duration==10 && event.m->meteor->settings.files[2]==event.meteorFile3,
        "Meteor configuration was not forwarded");
    requireEvent(event.m->meteor->settings.audio && event.m->meteor->settings.audioSettings.flightRange==12000 &&
        event.m->meteor->settings.audioSettings.impactRange==24000 && event.m->meteor->settings.audioSettings.dopplerVelocityScale==.15f,
        "Meteor audio configuration was not forwarded at launch");
    event.meteorAudioVolume=.4f;event.meteorFlightRange=8000;event.meteorDopplerScale=.1f;
    event.meteorAudio=false;event.update();
    requireEvent(!event.m->meteor->settings.audio && event.m->meteor->settings.audioSettings.volume==.4f &&
        event.m->meteor->settings.audioSettings.flightRange==8000 && event.m->meteor->settings.audioSettings.dopplerVelocityScale==.1f,
        "Meteor audio toggle/gain/range/Doppler did not propagate live");
    event.meteorAudio=true;event.update();
    requireEvent(event.m->meteor->settings.audio,"Meteor audio failed to re-enable live");
    const auto firstSeed=event.m->meteor->settings.seed;
    ticks(event,101);
    requireEvent(!event.m->meteor && !event.m->colossus && EnduranceMeteor::LunarMeteorShowerEvent::live==0,
        "Meteor did not finish by its own duration");
    const auto idleMeteorUpdates=EnduranceMeteor::LunarMeteorShowerEvent::updates;ticks(event,10);
    requireEvent(EnduranceMeteor::LunarMeteorShowerEvent::updates==idleMeteorUpdates,
        "Inactive meteor event continued receiving updates");
    requireEvent(event.forceMeteorShower() && event.m->meteor->settings.seed!=firstSeed,"Repeated shower seed did not change");
    event.cancelEvent();requireEvent(!event.m->meteor && event.secondsUntilNextEvent()>=240,"Cancel failed to release meteor");
    event.meteorShowerEnabled=false;requireEvent(!event.forceMeteorShower(),"Force bypassed disabled meteor kind");
    event.meteorShowerEnabled=true;event.colossusEnabled=false;event.automaticEvents=true;
    scene.time.dt=400;event.update();scene.time.dt=.1f;
    requireEvent(!event.m->colossus && event.m->meteor,"Automatic weighted selection ignored eligible meteor");
    event.m->meteor->rejected=true;event.m->meteor->message="fixture meteor failure";event.update();
    requireEvent(!event.m->meteor && event.m->error=="fixture meteor failure" && event.secondsUntilNextEvent()>=240,
        "Failed meteor did not release its slot with cooldown/error");
    event.stop();
    requireEvent(activeEvents==nullptr && !event.m->started && !event.m->colossus && !event.m->meteor,
        "Stop left a director or actor active");
    // Loading is polled without waiting; stop cancels before joining its CPU worker.
    event.colossusEnabled=true;event.start();event.forceColossus();loaded(event);
    actor(event).state=AppearanceState::Loading;
    actor(event).cancel=std::make_shared<std::atomic_bool>(false);
    std::promise<LoadedColossus> promised;actor(event).loading=promised.get_future();
    const auto begin=std::chrono::steady_clock::now();event.update();
    requireEvent(std::chrono::steady_clock::now()-begin<std::chrono::milliseconds(50),"Pending CPU loading blocked the render update");
    auto cancellation=actor(event).cancel;
    std::thread worker([&] { while(!cancellation->load()) std::this_thread::yield();promised.set_value({}); });
    event.stop();worker.join();
    requireEvent(cancellation->load() && activeEvents==nullptr,"Stop failed CPU loader cancellation/join");
    event.colossusFile=(directory/"missing.glb").string();event.start();event.forceColossus();
    for(unsigned i=0;i<2000 && event.m->colossus;++i) {
        event.update();std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    requireEvent(!event.m->colossus && !event.m->error.empty() && event.secondsUntilNextEvent()>=240,
        "Missing GLB did not release its slot with a visible error");
    ticks(event,10);requireEvent(!event.m->colossus && !event.m->meteor,"Failed loading was silently retried each frame");
    event.stop();
    std::cout<<"PASS event director/colossus: lazy lifecycle, Factory/JSON, asynchronous GLB, real gait/probes, owned retirement, meteor selection/duration boundary, cancellation and no inactive work\n";
}
}
int main(int argc,char** argv)
{
    try { requireEvent(argc==2,"Expected temporary directory");run(argv[1]);return 0; }
    catch(const std::exception& error) { std::cerr<<"FAIL world events: "<<error.what()<<'\n';return 1; }
}
