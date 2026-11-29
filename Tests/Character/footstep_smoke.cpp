// Actual character contacts and rendering on a small, explicitly classified
// Bullet triangle surface. Biome sampling/recipes have separate GL/CPU tests.
#include "engine_fixture.hpp"
#include "EnduranceFootstepParticles.hpp"
#include "PhysicsWraper.hpp"
#include "StaticMeshCollider.hpp"
#include "Camera.hpp"
#include <chrono>

namespace {
using namespace EnduranceCharacter;
struct GroundResource
{
    btTriangleMesh mesh;
    btBvhTriangleMeshShape shape;
    GroundResource() : shape(makeMesh(), true) {}
    btTriangleMesh* makeMesh()
    {
        mesh.addTriangle({-100,0,-12},{100,0,12},{100,0,-12});
        mesh.addTriangle({-100,0,-12},{-100,0,12},{100,0,12});
        return &mesh;
    }
};
struct FootstepScene final : SmokeScene
{
    enum class Phase { Idle, RedDust, SnowDust, Generic, Air, Settle, Done };
    Phase phase = Phase::Idle;
    std::shared_ptr<GroundResource> geometry;
    std::array<Ge::StaticMeshCollider*,2> colliders{};
    Ge::ShapeBuffer* cube = nullptr;
    std::array<Ge::Model*,2> floors{};
    std::array<Ge::Materials*,2> floorMaterials{};
    std::shared_ptr<std::atomic<bool>> ready;
    std::uint64_t previousTick = 0, phaseBirths = 0, airBirths = 0, idleBirths = 0;
    double previousSeconds = 0, seconds = 0, firstBirthSeconds = -1;
    unsigned maximumBursts = 0, maximumParticles = 0, airSamples = 0, idleSamples = 0;
    bool entry = true, jumped = false, landed = false, redCaptured = false, snowCaptured = false, contactCaptured = false;
    std::ofstream trace;
    explicit FootstepScene(fs::path path) : SmokeScene(std::move(path)) {}
    bool controlsBeforeCharacter() const override { return true; }
    static const char* label(Phase p)
    {
        switch(p) {
            case Phase::Idle:return "initial_idle"; case Phase::RedDust:return "red_dust";
            case Phase::SnowDust:return "snow_dust"; case Phase::Generic:return "generic_surface";
            case Phase::Air:return "airborne"; case Phase::Settle:return "settled_idle"; default:return "done";
        }
    }
    void enter(Phase p) { phase=p; seconds=0; firstBirthSeconds=-1; contactCaptured=false; entry=true; phaseBirths=character.footstepDiagnostics().emitted; }
    void load() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        character.movementEnabled=true; character.footstepParticles=true;
        character.footstepBiomeOverride=21; // Explicit recipe preview; real terrain contact still required.
        SmokeScene::load();
        for(auto* light:lights) light->setshadow(false);
        character.cameraYaw=0; character.cameraPitch=-12;
        character.cameraDistance=2.1f; character.cameraTargetHeight=.45f;
        geometry=std::make_shared<GroundResource>();
        cube=pc.modelManager->allocateBuffer("../Asset/Model/cube.obj");
        require(cube!=nullptr,"Footstep floor mesh unavailable");
        for(unsigned i=0;i<2;++i)
        {
            const glm::vec3 position(0,0,i*100.f);
            colliders[i]=pc.physicsEngine->AllocateStaticMeshCollider(&geometry->shape,position,
                glm::quat(1,0,0,0),glm::vec3(1),geometry,
                i==0?Ge::SurfaceKind::ProceduralTerrain:Ge::SurfaceKind::Generic);
            require(colliders[i]!=nullptr,"Footstep Bullet surface allocation failed");
            floorMaterials[i]=pc.materialManager->createMaterial();
            floorMaterials[i]->setColor({.19f,.24f,.29f,1});
            floorMaterials[i]->setRoughness(1); floorMaterials[i]->setMetallic(0);
            floorMaterials[i]->setCastShadow(false);
            floors[i]=pc.modelManager->createModel(cube,"Footstep test ground");
            floors[i]->setMaterial(floorMaterials[i]); floors[i]->setPosition(position-glm::vec3(0,.10f,0));
            floors[i]->setScale({200,.2f,24});
        }
        ready=pc.physicsEngine->enqueueBarrier();
        trace.open(output/"footsteps.jsonl");
        report["scope"]="actual character, authored foot contacts, tagged Bullet terrain triangles and production particle renderer";
    }
    void unload() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        character.stop();
        for(unsigned i=0;i<2;++i)
        {
            if(colliders[i]) pc.physicsEngine->ReleaseStaticMeshCollider(colliders[i]);
            if(floors[i]) pc.modelManager->destroyModel(floors[i]);
            if(floorMaterials[i]) pc.materialManager->destroyMaterial(floorMaterials[i]);
        }
        if(cube) pc.modelManager->destroyBuffer(cube);
        geometry.reset();
        SmokeScene::unload();
    }
    void update() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        require(character.ready() && character.error().empty(),"Footstep character not ready");
        ++frame;
        const auto state=character.locomotionState();
        const auto dust=character.footstepDiagnostics();
        const auto animation=character.animationDiagnostics();
        if(state.sequence!=previousTick)
        {
            seconds+=std::clamp(state.seconds>=previousSeconds?state.seconds-previousSeconds:state.seconds,0.,.5);
            previousTick=state.sequence; previousSeconds=state.seconds;
        }
        maximumBursts=std::max(maximumBursts,dust.liveBursts);
        maximumParticles=std::max(maximumParticles,dust.liveParticles);
        require(dust.liveBursts<=EnduranceFootstepParticles::MaxBursts &&
            dust.liveParticles<=EnduranceFootstepParticles::MaxParticles,"Footstep live pool exceeded its hard budget");
        trace << Json{{"phase",label(phase)},{"seconds",seconds},{"grounded",state.grounded},
            {"waiting",state.waitingForCollision},{"speed",glm::length(state.relativeVelocity)},
            {"events",animation.footstepCount},{"emitted",dust.emitted},{"live_bursts",dust.liveBursts},
            {"live_particles",dust.liveParticles},{"terrain_probes",{
                state.footProbes[0].surface.kind==Ge::SurfaceKind::ProceduralTerrain,
                state.footProbes[1].surface.kind==Ge::SurfaceKind::ProceduralTerrain}}}.dump()<<'\n';
        LocomotionInput input; input.collisionReady=ready->load(std::memory_order_acquire);
        switch(phase)
        {
        case Phase::Idle:
            if(seconds>.8 && state.grounded)
            {
                require(dust.emitted==0,"Initial idle emitted footsteps");
                capture("idle_no_dust",false,false); enter(Phase::RedDust);
            }
            break;
        case Phase::RedDust:
        case Phase::SnowDust:
        {
            const bool red=phase==Phase::RedDust;
            if(entry) { character.footstepBiomeOverride=red?21:0; input.movePressed=true; entry=false; }
            input.wishMove={.35f,0,0};
            if(dust.emitted>phaseBirths && firstBirthSeconds<0) firstBirthSeconds=seconds;
            if(dust.liveBursts>0 && firstBirthSeconds>=0 && !contactCaptured)
            {
                capture(red?"red_dust_contact":"snow_dust_contact",false,false);
                contactCaptured=true;
            }
            if(dust.liveBursts>0 && firstBirthSeconds>=0 && seconds-firstBirthSeconds>=.2 && !(red?redCaptured:snowCaptured))
            {
                capture(red?"red_dust_expanded":"snow_dust_expanded",false,false);
                report[red?"red_expansion_observed_after_seconds":"snow_expansion_observed_after_seconds"]=seconds-firstBirthSeconds;
                (red?redCaptured:snowCaptured)=true;
            }
            require(seconds<9,"No usable foot-contact dust appeared on tagged terrain");
            if(seconds>3 && dust.emitted>=phaseBirths+3 && dust.liveBursts>0)
            {
                report[red?"red_bursts":"snow_bursts"]=dust.emitted-phaseBirths;
                if(red) enter(Phase::SnowDust);
                else
                {
                    character.setRootPosition({0,0,100},true);
                    require(character.footstepDiagnostics().liveBursts==0,"Teleport retained old footstep clouds");
                    report["teleport_cleared"]=true; enter(Phase::Generic);
                }
            }
            break;
        }
        case Phase::Generic:
            if(entry) { input.movePressed=true; entry=false; }
            input.wishMove={.35f,0,0};
            require(dust.emitted==phaseBirths,"A generic prop/floor incorrectly produced biome dust");
            if(seconds>2.6)
            {
                require(state.grounded && glm::length(state.relativeVelocity)>1,"Generic surface did not exercise real walking contacts");
                report["generic_surface_no_emission"]=true;
                capture("generic_no_dust",false,false);
                character.setRootPosition({0,0,0},true); enter(Phase::Air);
            }
            break;
        case Phase::Air:
            if(seconds>.4 && !jumped) { input.jumpPressed=true; jumped=true; }
            if(!state.grounded && state.airborneSeconds>.2)
            {
                if(!airSamples) airBirths=dust.emitted;
                else require(dust.emitted==airBirths,"Airborne character emitted a footstep cloud");
                ++airSamples;
            }
            landed|=airSamples>0 && state.grounded;
            if(seconds>3.8 && landed)
            {
                require(airSamples>=5,"Too few airborne samples checked dust suppression");
                report["air_samples_without_emission"]=airSamples;
                enter(Phase::Settle);
            }
            break;
        case Phase::Settle:
            if(seconds>.4 && glm::length(state.relativeVelocity)<.2f)
            {
                if(!idleSamples) idleBirths=dust.emitted;
                else require(dust.emitted==idleBirths,"Settled idle kept spawning footstep clouds");
                ++idleSamples;
            }
            if(seconds>3.0 && idleSamples>=5)
            {
                require(redCaptured && snowCaptured && dust.liveBursts==0,"Footstep clouds failed to dissipate completely");
                capture("dissipated",false,false);
                report.update({{"completed",true},{"idle_samples_without_emission",idleSamples},
                    {"maximum_live_bursts",maximumBursts},{"maximum_live_particles",maximumParticles},
                    {"total_emitted",dust.emitted},{"dropped",dust.dropped},{"frames",frame}});
                std::ofstream file(output/"report.json"); file<<report.dump(2)<<'\n';
                trace.flush(); finished=true; phase=Phase::Done;
                glfwSetWindowShouldClose(pc.gdm->str_window,GLFW_TRUE);
            }
            break;
        case Phase::Done:break;
        }
        character.setMovementInputOverride(input);
    }
};
}
int main(int argc,char** argv) { return runEngineSmoke<FootstepScene>(argc,argv); }
