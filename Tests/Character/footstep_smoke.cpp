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
Json vectorJson(const glm::vec3& value) { return {value.x,value.y,value.z}; }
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
    enum class Phase { Idle, RedDust, SnowDust, FastRun, Brake, BrakeIdle,
        Generic, GenericFastRun, GenericBrake, Air, Settle, Done };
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
    unsigned slidingSamples = 0, slidingBirthSamples = 0, brakeIdleSamples = 0;
    std::uint64_t previousBirths = 0, brakeIdleBirths = 0;
    bool brakeCaptured = false, brakeTrailCaptured = false, genericBraked = false;
    bool entry = true, jumped = false, landed = false, redCaptured = false, snowCaptured = false, contactCaptured = false;
    std::ofstream trace;
    explicit FootstepScene(fs::path path) : SmokeScene(std::move(path)) {}
    bool controlsBeforeCharacter() const override { return true; }
    static const char* label(Phase p)
    {
        switch(p) {
            case Phase::Idle:return "initial_idle"; case Phase::RedDust:return "red_dust";
            case Phase::SnowDust:return "snow_dust"; case Phase::Generic:return "generic_surface";
            case Phase::FastRun:return "fast_run"; case Phase::Brake:return "sliding_brake";
            case Phase::BrakeIdle:return "brake_idle"; case Phase::GenericFastRun:return "generic_fast_run";
            case Phase::GenericBrake:return "generic_brake";
            case Phase::Air:return "airborne"; case Phase::Settle:return "settled_idle"; default:return "done";
        }
    }
    void enter(Phase p) { phase=p; seconds=0; firstBirthSeconds=-1; contactCaptured=false; entry=true; phaseBirths=character.footstepDiagnostics().emitted; }
    void load() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        character.movementEnabled=true; character.footstepParticles=true;
        character.accelerationSeconds=1.5f; // Reach a fast authored skid in this bounded fixture.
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
        const auto pose=character.locomotionPoseDiagnostics();
        const bool sliding=animation.mode==CharacterAnimationMode::SlideEntry ||
            animation.mode==CharacterAnimationMode::SlideHold || animation.mode==CharacterAnimationMode::SlideRecovery;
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
            {"braking",state.braking},{"sliding",sliding},{"animation_mode",unsigned(animation.mode)},
            {"feet",{vectorJson(pose.feetWorld[0]),vectorJson(pose.feetWorld[1])}},
            {"foot_clearance",pose.footClearance},{"probe_valid",{state.footProbes[0].valid,state.footProbes[1].valid}},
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
            if(entry)
            {
                character.footstepBiomeOverride=red?21:0;
                character.cameraDistance=3.1f; character.cameraTargetHeight=.5f; character.cameraPitch=-15;
                input.movePressed=true; entry=false;
            }
            // Walk close enough to the newborn clouds for visual inspection;
            // the separate fast-run phase still exercises forty-metre sprinting.
            input.wishMove={.05f,0,0};
            if(dust.emitted>phaseBirths && firstBirthSeconds<0) firstBirthSeconds=seconds;
            if(dust.liveBursts>0 && firstBirthSeconds>=0 && !contactCaptured)
            {
                capture(red?"red_dust_contact":"snow_dust_contact",false,false);
                contactCaptured=true;
            }
            if(dust.liveBursts>0 && firstBirthSeconds>=0 && seconds-firstBirthSeconds>=.5 && !(red?redCaptured:snowCaptured))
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
                    character.setRootPosition({-40,0,0},true);
                    require(character.footstepDiagnostics().liveBursts==0,"Teleport retained old footstep clouds");
                    report["teleport_cleared"]=true; enter(Phase::FastRun);
                }
            }
            break;
        }
        case Phase::FastRun:
        case Phase::GenericFastRun:
            if(entry)
            {
                character.footstepBiomeOverride=21;
                character.cameraDistance=5; character.cameraTargetHeight=.65f; character.cameraPitch=-15;
                input.movePressed=true; entry=false;
            }
            input.wishMove={1,0,0};
            if(phase==Phase::GenericFastRun)
                require(dust.emitted==phaseBirths,"Running on a generic surface produced terrain dust");
            require(seconds<5,"Fast-run fixture failed to reach sliding speed");
            if(seconds>1.8 && glm::length(state.relativeVelocity)>35)
            {
                report[phase==Phase::FastRun?"brake_entry_speed":"generic_brake_entry_speed"]=glm::length(state.relativeVelocity);
                enter(phase==Phase::FastRun?Phase::Brake:Phase::GenericBrake);
            }
            break;
        case Phase::Brake:
        case Phase::GenericBrake:
        {
            const bool generic=phase==Phase::GenericBrake;
            if(entry) { input.movePressed=true; entry=false; }
            input.wishMove={-1,0,0};
            if(generic)
            {
                require(dust.emitted==phaseBirths,"A generic floor emitted sliding biome dust");
                genericBraked|=state.braking && sliding;
            }
            else if(state.braking && state.grounded && sliding)
            {
                ++slidingSamples;
                if(dust.emitted>previousBirths) ++slidingBirthSamples;
                if(seconds>.3 && dust.emitted>=phaseBirths+4 && !brakeCaptured)
                {
                    capture("sliding_brake_cone",false,false); brakeCaptured=true;
                }
                if(seconds>.85 && dust.emitted>=phaseBirths+8 && !brakeTrailCaptured)
                {
                    capture("sliding_brake_trail",false,false); brakeTrailCaptured=true;
                }
            }
            require(seconds<4,"Braking fixture failed to stop");
            if(seconds>1.6 && glm::length(state.relativeVelocity)<.2f)
            {
                if(generic)
                {
                    require(genericBraked,"Generic-floor exclusion did not exercise an authored sliding brake");
                    report["generic_brake_no_emission"]=true;
                    input.wishMove=glm::vec3(0); input.movePressed=false;
                    character.setRootPosition({0,0,0},true); enter(Phase::Air);
                }
                else
                {
                    require(slidingSamples>=3 && slidingBirthSamples>=3 && dust.emitted>=phaseBirths+8,
                        "Grounded authored braking did not emit a sustained dust trail");
                    require(brakeCaptured && brakeTrailCaptured,"Sliding dust plume and advected trail were not captured");
                    report["braking_bursts"]=dust.emitted-phaseBirths;
                    report["sliding_samples_with_emission"]=slidingBirthSamples;
                    enter(Phase::BrakeIdle);
                }
            }
            break;
        }
        case Phase::BrakeIdle:
            input.wishMove={-1,0,0}; // Holding the brake after stopping must not emit a stationary plume.
            if(seconds>.2)
            {
                if(!brakeIdleSamples) brakeIdleBirths=dust.emitted;
                else require(dust.emitted==brakeIdleBirths,"Held brake kept emitting after the character stopped");
                ++brakeIdleSamples;
            }
            if(seconds>1 && brakeIdleSamples>=3)
            {
                report["brake_idle_samples_without_emission"]=brakeIdleSamples;
                capture("brake_stopped_clouds",false,false);
                input.wishMove=glm::vec3(0); input.movePressed=false;
                character.setRootPosition({0,0,100},true); enter(Phase::Generic);
            }
            break;
        case Phase::Generic:
            if(entry) { input.movePressed=true; entry=false; }
            input.wishMove={.35f,0,0};
            require(dust.emitted==phaseBirths,"A generic prop/floor incorrectly produced biome dust");
            if(seconds>2.6)
            {
                require(state.grounded && glm::length(state.relativeVelocity)>1,"Generic surface did not exercise real walking contacts");
                report["generic_surface_no_emission"]=true;
                capture("generic_no_dust",false,false);
                character.setRootPosition({-40,0,100},true); enter(Phase::GenericFastRun);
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
        previousBirths=dust.emitted;
        character.setMovementInputOverride(input);
    }
};
}
int main(int argc,char** argv) { return runEngineSmoke<FootstepScene>(argc,argv); }
