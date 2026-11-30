// Real character, Bullet locomotion, final animated head and transparency pass.
#include "engine_fixture.hpp"
#include "PhysicsWraper.hpp"
#include "StaticMeshCollider.hpp"
#include <chrono>

namespace {
using namespace EnduranceCharacter;
struct TrailGround
{
    btTriangleMesh mesh;
    btBvhTriangleMeshShape shape;
    TrailGround() : shape(makeMesh(), true) {}
    btTriangleMesh* makeMesh()
    {
        mesh.addTriangle({-500,0,-500},{500,0,500},{500,0,-500});
        mesh.addTriangle({-500,0,-500},{-500,0,500},{500,0,500});
        return &mesh;
    }
};
struct TrailScene final : SmokeScene
{
    enum Phase { Idle, BelowThreshold, Sprint, Turn, Brake, Again, Disabled, Teleport, Restart, Done };
    Phase phase = Idle;
    std::shared_ptr<TrailGround> geometry;
    Ge::StaticMeshCollider* collider = nullptr;
    Ge::ShapeBuffer* floorBuffer = nullptr;
    Ge::Model* floor = nullptr;
    Ge::Materials* floorMaterial = nullptr;
    std::shared_ptr<std::atomic<bool>> ready;
    double seconds = 0, previousSeconds = 0;
    std::uint64_t previousSequence = 0, dormantDraws = 0, dormantUploads = 0;
    unsigned quietFrames = 0, activeFrames = 0;
    std::size_t maximumPoints = 0;
    bool sawFade = false, entry = true;
    std::ofstream trace;
    explicit TrailScene(fs::path path) : SmokeScene(std::move(path)) {}
    bool controlsBeforeCharacter() const override { return true; }
    void enter(Phase next) { phase=next; seconds=0; quietFrames=0; entry=true; }
    void load() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        character.movementEnabled=true; character.footstepParticles=false;
        character.accelerationSeconds=1.5f;
        EnduranceCharacterComponent restored;
        restored.load(character.serialize());
        require(restored.error().empty() && restored.speedTrail && restored.speedTrailLifetime==.60f &&
            restored.speedTrailLength==8 && restored.speedTrailIntensity==.5f &&
            restored.speedTrailWidth==.014f,"Trail settings failed to round-trip");
        EnduranceCharacterComponent legacy;
        legacy.load("{\"enabled\":true,\"movementEnabled\":true}");
        require(legacy.error().empty() && legacy.speedTrail,"Existing scenes failed to enable default trail");
        report["settings_round_trip_and_legacy_defaults"]=true;
        SmokeScene::load();
        // The trail is nocturnal; retain an actual sun, below the horizon.
        lights.front()->setEulerAngles({38.0f,-40.0f,0.0f});
        for(auto* light:lights) light->setshadow(false);
        character.cameraYaw=0; character.cameraPitch=-12;
        character.cameraDistance=8; character.cameraTargetHeight=1.30f;
        geometry=std::make_shared<TrailGround>();
        collider=pc.physicsEngine->AllocateStaticMeshCollider(&geometry->shape,glm::vec3(0),
            glm::quat(1,0,0,0),glm::vec3(1),geometry,Ge::SurfaceKind::Generic);
        require(collider!=nullptr,"Trail ground collider unavailable");
        floorBuffer=pc.modelManager->allocateBuffer("../Asset/Model/cube.obj");
        require(floorBuffer!=nullptr,"Trail ground mesh unavailable");
        floorMaterial=pc.materialManager->createMaterial();
        floorMaterial->setColor({.05f,.07f,.09f,1}); floorMaterial->setRoughness(1);
        floorMaterial->setCastShadow(false);
        floor=pc.modelManager->createModel(floorBuffer,"Trail test ground");
        floor->setMaterial(floorMaterial); floor->setPosition({0,-.1f,0}); floor->setScale({1000,.2f,1000});
        ready=pc.physicsEngine->enqueueBarrier();
        trace.open(output/"speed-trail.jsonl");
        report["scope"]="real character, authored animation, Bullet movement, final head attachment and production transparency pass";
    }
    void unload() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        character.stop();
        if(collider) pc.physicsEngine->ReleaseStaticMeshCollider(collider);
        if(floor) pc.modelManager->destroyModel(floor);
        if(floorMaterial) pc.materialManager->destroyMaterial(floorMaterial);
        if(floorBuffer) pc.modelManager->destroyBuffer(floorBuffer);
        geometry.reset(); SmokeScene::unload();
    }
    void update() override
    {
        const auto& pc=Ge::Engine::getPtrClass();
        require(character.ready() && character.error().empty(),"Trail character unavailable");
        ++frame;
        const auto motion=character.locomotionState();
        const auto trail=character.speedTrailDiagnostics();
        const float speed=glm::length(motion.relativeVelocity);
        if(motion.sequence!=previousSequence)
        {
            seconds+=std::clamp(motion.seconds>=previousSeconds?motion.seconds-previousSeconds:motion.seconds,0.,.5);
            previousSequence=motion.sequence; previousSeconds=motion.seconds;
        }
        require(trail.pointCount<=128,"Trail history exceeded its fixed budget");
        maximumPoints=std::max(maximumPoints,trail.pointCount);
        activeFrames+=trail.registered;
        trace<<Json{{"phase",unsigned(phase)},{"seconds",seconds},{"speed",speed},
            {"points",trail.pointCount},{"registered",trail.registered},{"draws",trail.drawCalls},
            {"uploads",trail.uploads},{"grounded",motion.grounded}}.dump()<<'\n';
        LocomotionInput input; input.collisionReady=ready->load(std::memory_order_acquire);
        switch(phase)
        {
        case Idle:
            require(!trail.registered && trail.drawCalls==0 && trail.uploads==0,"Idle trail performs GPU work");
            if(seconds>.4 && motion.grounded) { report["idle_no_gpu_work"]=true; enter(BelowThreshold); }
            break;
        case BelowThreshold:
            input.wishMove={.9f,0,0}; input.movePressed=entry; entry=false;
            require(!trail.registered && trail.drawCalls==0 && trail.uploads==0,"Trail activated below38m/s");
            if(seconds>1.7 && speed>34) { report["below_threshold_speed"]=speed; enter(Sprint); }
            break;
        case Sprint:
            input.wishMove={1,0,0}; input.movePressed=entry; entry=false;
            if(seconds>1.1 && trail.registered && speed>39.5f)
            { checkPose(); capture("sprint_green_trail",false,false); report["sprint_speed"]=speed; enter(Turn); }
            break;
        case Turn:
            input.wishMove=glm::vec3(std::cos(seconds*.55),0,std::sin(seconds*.55));
            if(seconds>1.2 && trail.registered)
            { capture("curved_green_trail",false,false); report["turn_trail"]=true; enter(Brake); }
            break;
        case Brake:
            input.wishMove=-motion.forward;
            if(speed<37 && trail.registered) sawFade=true;
            if(!trail.registered && trail.pointCount==0)
            {
                if(!quietFrames) { dormantDraws=trail.drawCalls; dormantUploads=trail.uploads; }
                require(trail.drawCalls==dormantDraws && trail.uploads==dormantUploads,"Expired tail kept drawing/uploading");
                ++quietFrames;
            }
            if(seconds>1.5 && quietFrames>=4)
            { require(sawFade,"Braking popped the trail instead of fading"); report["brake_faded_then_dormant"]=true; enter(Again); }
            break;
        case Again:
            input.wishMove={1,0,0}; input.movePressed=entry; entry=false;
            if(seconds>1.7 && trail.registered) { character.speedTrail=false; enter(Disabled); }
            break;
        case Disabled:
            input.wishMove={1,0,0};
            require(!trail.registered && !trail.pointCount,"Disabling trail retained drawable geometry");
            if(++quietFrames>=3) { report["toggle_cleared"]=true; character.speedTrail=true; enter(Teleport); }
            break;
        case Teleport:
            input.wishMove={1,0,0};
            if(seconds>.3 && trail.registered)
            {
                character.setRootPosition({0,0,0},true);
                require(!character.speedTrailDiagnostics().registered && !character.speedTrailDiagnostics().pointCount,"Teleport retained old ribbon");
                report["teleport_cleared"]=true;
                character.stop(); require(!character.speedTrailDiagnostics().registered,"Stop retained callback");
                character.start(); require(character.ready(),"Trail character restart failed");
                enter(Restart); input={};
            }
            break;
        case Restart:
            require(!trail.registered && trail.drawCalls==0 && trail.uploads==0,"Restart retained previous trail activity");
            if(seconds>.5 && motion.grounded)
            {
                report.update({{"completed",true},{"restart_passed",true},{"maximum_points",maximumPoints},
                    {"active_frames",activeFrames},{"frames",frame},{"gpu",reinterpret_cast<const char*>(glGetString(GL_RENDERER))}});
                std::ofstream file(output/"report.json"); file<<report.dump(2)<<'\n'; trace.flush();
                finished=true; phase=Done; glfwSetWindowShouldClose(pc.gdm->str_window,GLFW_TRUE);
            }
            break;
        case Done: break;
        }
        require(seconds<8,"Trail phase timed out before its expected movement/render state");
        character.setMovementInputOverride(input);
    }
};
}
int main(int argc,char** argv) { return runEngineSmoke<TrailScene>(argc,argv); }
