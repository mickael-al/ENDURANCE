// Production engine integration: real fixed-step Bullet queries and character
// component updates, with a bounded course rather than the full terrain scene.
#include "engine_fixture.hpp"
#include "physics_tasks_fixture.hpp"
#include "PhysicsWraper.hpp"
#include "RigidWraper.hpp"
#include "CollisionShape.hpp"
#include "Camera.hpp"
#include "ProceduralTerrain.hpp"
#include "GraphiquePipeline.hpp"
#include "ShaderPair.hpp"
#include <chrono>
#include <iomanip>
#include <sstream>

namespace {
using namespace EnduranceCharacter;

Json vectorJson(const glm::vec3& value) { return {value.x, value.y, value.z}; }
bool finiteVector(const glm::vec3& value)
{ return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }

struct CourseBox
{
    Ge::RigidWraper* body = nullptr;
    Ge::Model* model = nullptr;
    Ge::Materials* material = nullptr;
    bool moving = false;
};

struct MovementScene final : SmokeScene
{
    enum class Phase { Waiting, Accelerate, Brake, Jump, Wall, Camera, Slope, Grapple,
        Platform, TwoHands, OneHand, TerrainWalk, Restart, Done };
    std::vector<CourseBox> boxes;
    Ge::ShapeBuffer* cube = nullptr;
    ProceduralTerrainComponent terrain;
    std::shared_ptr<std::atomic<bool>> fixturesReady;
    std::shared_ptr<std::atomic<bool>> cameraPauseReady;
    Ge::CharacterTaskToken grappleRayDiagnostic;
    Phase phase = Phase::Waiting;
    double phaseSeconds = 0, totalSeconds = 0, previousSeconds = 0;
    double lastVideoTime = -100;
    std::uint64_t previousSequence = 0, previousFootfall = 0;
    LocomotionPoseDiagnostics previousPose;
    glm::vec3 phaseStart{}, grappleStart{};
    unsigned videoFrame = 0, restartFrames = 0;
    unsigned cameraPausedFrames = 0;
    bool cameraResumed = false;
    std::size_t movingAnchor = 0, movingPlatform = 0, movingLedge = 0;
    float maximumSpeed = 0, maximumLengthError = 0, maximumPlantDrift = 0;
    float jumpApex = 0, landingImpact = 0, slopeHeight = 0, slopeNormal = 1;
    float releaseSpeed = 0, maximumWallX = -1000;
    float idleFov = 0, minimumAimFov = 180;
    double brakeStartedAt = -1;
    bool jumpSent = false, boostSent = false, releaseSent = false;
    bool sawAir = false, sawLanding = false, sawGrapple = false;
    bool sawTwoHands = false, sawOneHand = false, wasGrounded = false;
    bool attachedAtRelease = false;
    bool phaseEntry = true, terrainMode = option("ENDURANCE_SMOKE_TERRAIN");
    std::ofstream samples;
    std::chrono::steady_clock::time_point started;

    explicit MovementScene(fs::path folder) : SmokeScene(std::move(folder)) {}
    ~MovementScene() override
    {
        if (!finished)
        {
            report["completed"] = false;
            report["last_phase"] = name(phase);
            std::ofstream checkpoint(output / "report.partial.json");
            checkpoint << report.dump(2) << '\n';
        }
    }
    bool controlsBeforeCharacter() const override { return true; }

    CourseBox& box(const glm::vec3& center, const glm::vec3& half,
                  const glm::vec3& color, const glm::vec3& euler = {}, bool moving = false)
    {
        const auto& pc = Ge::Engine::getPtrClass();
        CourseBox item;
        item.body = pc.physicsEngine->AllocateRigidbody(std::make_shared<Ge::BoxShape>(half, moving ? 1.f : 0.f));
        require(item.body && item.body->IsInitialized(), "Course Bullet box allocation failed");
        item.body->setPosition(center);
        item.body->setEulerAngles(euler);
        if (moving)
        {
            item.body->SetSleepingThreshold(0, 0);
            item.body->forceActivationState(DISABLE_DEACTIVATION);
        }
        pc.physicsEngine->AddRigidbody(item.body);
        // Bullet installs world gravity when a dynamic body is added.
        if (moving) item.body->setGravity(glm::vec3(0));
        item.material = pc.materialManager->createMaterial();
        item.material->setColor(glm::vec4(color, 1));
        item.material->setMetallic(0);
        item.material->setRoughness(.85f);
        item.material->setNormal(0);
        item.material->setCastShadow(false);
        item.model = pc.modelManager->createModel(cube, "Movement course");
        item.model->setMaterial(item.material);
        item.model->setPosition(center);
        item.model->setEulerAngles(euler);
        item.model->setScale(half * 2.f);
        item.moving = moving;
        boxes.push_back(item);
        return boxes.back();
    }

    void load() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        checkCharacterPhysicsTasks(*pc.physicsEngine);
        character.movementEnabled = true;
        character.spawnPosition = {{0, 0, 0}};
        if (terrainMode)
        {
            terrain.viewDistance = 128; terrain.maxLod = 1; terrain.collisionRadius = 64;
            terrain.maxResidentChunks = terrain.maxSelectedChunks = 128;
            terrain.vertexBudgetMiB = 32; terrain.maxChunksPerFrame = terrain.maxInFlight = 2;
            terrain.columnCacheEntries = 32; terrain.densityCacheEntries = 16;
            terrain.objectPlacementEnabled = terrain.treeRenderingEnabled = false;
            terrain.heightAmplitude = terrain.detailScale = terrain.microDetailStrength = 0;
            terrain.baseHeight = terrain.bandOffset = terrain.bandOffsetVariation = 0;
            terrain.seaLevel = -50;
            pc.behaviourManager->addBehaviour(&terrain);
        }
        SmokeScene::load();
        // Full-resolution shadows already have a separate production smoke.
        // Keep this locomotion recording fast enough to observe foot contacts
        // on a software renderer, without changing any character shader.
        for (auto* light : lights) light->setshadow(false);
        character.cameraYaw = 0; character.cameraDistance = 3.4f;
        report["physics_task_lifecycle"] = true;
        report["scenario_start"] = std::getenv("ENDURANCE_SMOKE_START_PHASE") ?
            std::getenv("ENDURANCE_SMOKE_START_PHASE") : "all";
        report["scope"] = terrainMode ? "actual engine, bounded generated terrain and character" :
            "actual engine, real Bullet course, production procedural locomotion and pose";
        if (!terrainMode)
        {
            cube = pc.modelManager->allocateBuffer("../Asset/Model/cube.obj");
            require(cube != nullptr, "Course render cube is unavailable");
            box({450, -.25f, 60}, {750, .25f, 160}, {.36f, .42f, .46f});
            box({15, 3, 30}, {.04f, 3, 5}, {.55f, .31f, .23f});
            box({0, 1, 50}, {3, .20f, 6}, {.32f, .44f, .48f}, {-15, 0, 0});
            movingAnchor = boxes.size();
            box({8, 12, 75}, {.75f, .75f, .75f}, {.55f, .39f, .18f}, {}, true);
            movingPlatform = boxes.size();
            box({0, 1, 120}, {2, .20f, 2}, {.20f, .42f, .56f}, {}, true);
            box({0, 1, 145.5f}, {2, 1, .5f}, {.40f, .43f, .32f});
            movingLedge = boxes.size();
            box({-.5f, 1, 160.5f}, {.5f, 1, .5f}, {.35f, .38f, .53f}, {}, true);
        }
        fixturesReady = pc.physicsEngine->enqueueBarrier();
        samples.open(output / "motion.jsonl");
        require(samples.good(), "Cannot open movement trace");
        started = std::chrono::steady_clock::now();
    }

    void unload() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        pc.physicsEngine->setPaused(false);
        if (grappleRayDiagnostic) pc.physicsEngine->removeCharacterTask(grappleRayDiagnostic);
        character.stop();
        if (terrainMode)
        {
            pc.behaviourManager->removeBehaviour(&terrain, true);
            terrain.stop();
        }
        for (auto& item : boxes)
        {
            pc.physicsEngine->ReleaseRigidbody(item.body);
            pc.modelManager->destroyModel(item.model);
            pc.materialManager->destroyMaterial(item.material);
        }
        boxes.clear();
        if (cube) pc.modelManager->destroyBuffer(cube);
        cube = nullptr;
        SmokeScene::unload();
    }

    static const char* name(Phase value)
    {
        switch (value)
        {
            case Phase::Waiting: return "idle"; case Phase::Accelerate: return "accelerate";
            case Phase::Brake: return "brake"; case Phase::Jump: return "jump_land";
            case Phase::Wall: return "wall_glance"; case Phase::Slope: return "slope";
            case Phase::Camera: return "camera_obstruction";
            case Phase::Grapple: return "grapple_boost_release"; case Phase::Platform: return "moving_platform";
            case Phase::TwoHands: return "two_hands"; case Phase::OneHand: return "one_hand_mover";
            case Phase::TerrainWalk: return "terrain_walk"; case Phase::Restart: return "restart";
            case Phase::Done: return "done";
        }
        return "unknown";
    }

    void enter(Phase value)
    {
        std::cerr << "Movement phase " << name(phase) << " completed at " << totalSeconds << "s\n";
        phase = value; phaseSeconds = 0; phaseEntry = true;
        previousPose = {}; previousFootfall = 0;
        lastVideoTime = -100;
    }

    void reset(const glm::vec3& feet)
    {
        character.setRootPosition(feet, true);
        phaseStart = feet;
    }

    void sample(const LocomotionState& state, const LocomotionPoseDiagnostics& pose)
    {
        const float speed = glm::length(state.velocity);
        maximumSpeed = std::max(maximumSpeed, speed);
        maximumLengthError = std::max(maximumLengthError, pose.maximumLimbLengthError);
        require(finiteVector(state.position) && finiteVector(state.velocity) && finiteVector(state.acceleration),
                "Non-finite production locomotion state");
        require(speed < 120, "Character exceeded the bounded boosted-speed envelope");
        require(std::isfinite(pose.maximumLimbLengthError) && pose.maximumLimbLengthError < .01f,
                "Procedural pose stretched an arm or leg by more than one centimetre");
        for (const auto& p : pose.feetWorld) require(finiteVector(p), "Non-finite procedural foot");
        for (const auto& p : pose.handsWorld) require(finiteVector(p), "Non-finite procedural hand");
        if (!phaseEntry && state.grounded && glm::length(state.support.surfaceVelocity) < .01f &&
            pose.footfallSequence == previousFootfall)
            for (unsigned foot = 0; foot < 2; ++foot)
                if (pose.planted[foot] && previousPose.planted[foot])
                    maximumPlantDrift = std::max(maximumPlantDrift,
                        glm::distance(pose.feetWorld[foot], previousPose.feetWorld[foot]));
        previousPose = pose; previousFootfall = pose.footfallSequence;
        Json value = {{"time", totalSeconds}, {"phase", name(phase)}, {"phase_time", phaseSeconds},
            {"tick", state.sequence}, {"position", vectorJson(state.position)}, {"velocity", vectorJson(state.velocity)},
            {"grounded", state.grounded}, {"waiting_collision", state.waitingForCollision},
            {"ground_surface", state.support.anchor.id},
            {"foot_probe_surfaces", {state.footProbes[0].surface.anchor.id, state.footProbes[1].surface.anchor.id}},
            {"foot_probes_valid", {state.footProbes[0].valid, state.footProbes[1].valid}},
            {"cloth_outputs", character.readyClothCount()},
            {"feet", {vectorJson(pose.feetWorld[0]), vectorJson(pose.feetWorld[1])}},
            {"planted", pose.planted}, {"footfall", pose.footfallSequence}, {"gait_phase", pose.phase},
            {"cadence", pose.cadence}, {"limb_length_error", pose.maximumLimbLengthError},
            {"grapple", state.grapple.attached}, {"grapple_length", state.grapple.length},
            {"hands", {state.hands[0].valid, state.hands[1].valid}}, {"hand_errors", pose.handTargetError}};
        // Observe the actual selected render path, not just solver readiness.
        // This keeps cadence-related fallback distinguishable from one garment
        // being permanently rejected by its presentation guard.
        for (auto* model : Ge::Engine::getPtrClass().modelManager->getModels())
        {
            const auto& meshName = *model->getName();
            if (meshName.find("[dress]") == std::string::npos &&
                meshName.find("[belt]") == std::string::npos) continue;
            const bool simulated = model->getMaterial()->getPipeline()->getShaderPair()->Vert.find(
                "opaque_cloth.vs.glsl") != std::string::npos;
            value["cloth_rendering"][meshName] = simulated;
        }
        if (terrainMode)
        {
            const auto coverage = terrain.queryCollisionCoverage(state.position, state.position, 2.72f, 1.7f);
            value["terrain_coverage"] = {{"ready", coverage.ready},
                {"required", coverage.requiredChunks}, {"resident", coverage.residentChunks}};
        }
        samples << value.dump() << '\n';
        if (phase == Phase::Grapple)
            std::cerr << "Grapple fixture " << Json{{"phase_time", phaseSeconds},
                {"anchor", vectorJson(boxes[movingAnchor].body->getPosition())},
                {"feet", vectorJson(state.position)}}.dump() << '\n';
        if (frame % 20 == 0) { checkPose(); samples.flush(); }
        const bool record = phase == Phase::Accelerate ?
            ((phaseSeconds > 1 && phaseSeconds < 2) || (phaseSeconds > 4 && phaseSeconds < 5) ||
             (phaseSeconds > 14 && phaseSeconds < 15.5)) :
            (phase != Phase::Waiting && phase != Phase::Restart && phase != Phase::Done);
        if (record && phaseSeconds - lastVideoTime >= .10 && videoFrame < 240)
        {
            std::ostringstream file;
            file << "motion_" << std::setw(4) << std::setfill('0') << videoFrame++;
            capture(file.str().c_str(), false, false);
            value["file"] = file.str() + ".png";
            report["video_frames"].push_back(value);
            lastVideoTime = phaseSeconds;
        }
    }

    void update() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        require(character.ready(), "Movement character did not initialize: " + character.error());
        require(!terrainMode || ProceduralTerrainComponent::active() == &terrain,
                "Production terrain initialization failed; see the engine log");
        require(character.error().empty(), "Movement character error: " + character.error());
        require(character.meshCount() == 15, "Movement scene lost character meshes");
        require(std::chrono::steady_clock::now() - started < std::chrono::seconds(140),
                "Bounded movement scenario timed out");
        ++frame;
        for (auto& item : boxes) if (item.moving)
        {
            glm::vec3 p, v, w; glm::quat q;
            if (item.body->GetPhysicsSnapshot(p, q, v, w))
            {
                require(finiteVector(p) && finiteVector(v) && finiteVector(w) &&
                    glm::length(v) < 10.f && std::abs(p.y) < 30.f,
                    "A moving Bullet fixture escaped its finite constant-velocity bounds");
                item.model->setPosition(p); item.model->setRotation(q);
            }
        }
        const auto state = character.locomotionState();
        const auto pose = character.locomotionPoseDiagnostics();
        if (state.sequence != previousSequence)
        {
            const double delta = state.seconds >= previousSeconds ? state.seconds - previousSeconds : state.seconds;
            const double elapsed = std::clamp(delta, 0.0, .5);
            totalSeconds += elapsed; phaseSeconds += elapsed;
            previousSeconds = state.seconds; previousSequence = state.sequence;
        }
        LocomotionInput input;
        input.collisionReady = fixturesReady->load(std::memory_order_acquire);
        input.aimOrigin = state.position + glm::vec3(0, 1.05f, 0);
        sample(state, pose);
        switch (phase)
        {
            case Phase::Waiting:
                // At a software-rendered frame rate the short production
                // collision lease can expire before the next sampled image.
                // Enter once real published terrain is ready; movement still
                // goes through the component's unchanged per-tick gate.
                if (state.grounded && phaseSeconds > .6 &&
                    (terrainMode ? terrain.queryCollisionCoverage(state.position,
                        state.position, 2.72f, 1.7f).ready : !state.waitingForCollision))
                {
                    capture("idle", false);
                    idleFov = pc.cameraManager->getCurrentCamera()->getFieldOfView();
                    phaseStart = state.position;
                    Phase next = terrainMode ? Phase::TerrainWalk : Phase::Accelerate;
                    const std::string selected = std::getenv("ENDURANCE_SMOKE_START_PHASE") ?
                        std::getenv("ENDURANCE_SMOKE_START_PHASE") : "all";
                    if (!terrainMode && selected == "grapple") next = Phase::Grapple;
                    if (!terrainMode && selected == "hands") next = Phase::TwoHands;
                    enter(next);
                }
                break;
            case Phase::Accelerate:
                phaseEntry = false; input.wishMove = {1, 0, 0};
                if (phaseSeconds >= 15.5)
                {
                    require(state.velocity.x > 38.0f && state.velocity.x <= 40.1f,
                            "Held forward input did not reach the 40 m/s run cap after fifteen seconds");
                    require(state.position.x - phaseStart.x > 280,
                            "Grounded acceleration did not translate the actual actor");
                    report["run_speed"] = state.velocity.x;
                    report["run_distance"] = state.position.x - phaseStart.x;
                    const float sprintFov = pc.cameraManager->getCurrentCamera()->getFieldOfView();
                    require(sprintFov > idleFov + 5, "Running speed did not widen the actual camera field of view");
                    report["idle_fov"] = idleFov; report["sprint_fov"] = sprintFov;
                    capture("sprint", false);
                    enter(Phase::Brake);
                }
                break;
            case Phase::Brake:
                phaseEntry = false; input.wishMove = {-1, 0, 0};
                if (brakeStartedAt < 0 && state.acceleration.x < -5) brakeStartedAt = state.seconds;
                require(brakeStartedAt >= 0 || phaseSeconds < 2, "Brake input never reached the physics task");
                if (brakeStartedAt >= 0 && state.seconds - brakeStartedAt >= 3.5)
                {
                    require(std::abs(state.velocity.x) < 4, "Opposite input failed to brake running momentum");
                    report["brake_speed"] = glm::length(state.velocity);
                    enter(Phase::Jump);
                }
                break;
            case Phase::Jump:
                if (phaseEntry) { reset({0, 0, 15}); phaseEntry = false; }
                input.wishMove = {0, 0, .2f};
                if (phaseSeconds > .35 && !jumpSent) { input.jumpPressed = true; jumpSent = true; }
                if (jumpSent)
                {
                    jumpApex = std::max(jumpApex, state.position.y);
                    sawAir |= !state.grounded && state.velocity.y > 1;
                    sawLanding |= sawAir && state.grounded;
                    landingImpact = std::max(landingImpact, state.lastLandingImpact);
                }
                if (phaseSeconds > 2.2)
                {
                    require(sawAir && sawLanding && jumpApex > 1, "Jump/airborne/landing sequence was not completed");
                    require(state.landingSequence > 0 && landingImpact > 1,
                            "Persistent landing feedback was lost between rendered frames");
                    report["jump_apex"] = jumpApex; report["landing_impact"] = landingImpact;
                    report["landing_sequence"] = state.landingSequence;
                    capture("landing", false);
                    enter(Phase::Wall);
                }
                break;
            case Phase::Wall:
                if (phaseEntry) { reset({10, 0, 27}); phaseEntry = false; }
                input.wishMove = glm::normalize(glm::vec3(1, 0, .3f));
                if (phaseSeconds > .2) maximumWallX = std::max(maximumWallX, state.position.x);
                if (phaseSeconds > 3.5)
                {
                    require(maximumWallX < 14.80f, "Capsule crossed the real thin Bullet wall");
                    require(state.position.z > 28, "Oblique wall contact erased tangential movement");
                    report["wall_max_x"] = maximumWallX;
                    capture("wall_glance", false);
                    enter(Phase::Camera);
                }
                break;
            case Phase::Camera:
                if (phaseEntry)
                {
                    pc.physicsEngine->setPaused(true);
                    cameraPauseReady = pc.physicsEngine->enqueueBarrier();
                    character.cameraYaw = 90;
                    phaseEntry = false;
                }
                if (cameraPauseReady->load(std::memory_order_acquire))
                {
                    const auto camera = pc.cameraManager->getCurrentCamera();
                    require(camera && camera->getPosition().x < 14.95f,
                            "Camera used an unchecked inward orbit through the thin wall");
                    if (!cameraResumed && ++cameraPausedFrames >= 4)
                    { pc.physicsEngine->setPaused(false); cameraResumed = true; }
                    if (cameraResumed && phaseSeconds > .5)
                    {
                        report["camera_delayed_query_safe"] = true;
                        capture("camera_obstruction", false);
                        character.cameraYaw = 0;
                        enter(Phase::Slope);
                    }
                }
                break;
            case Phase::Slope:
                if (phaseEntry) { reset({0, 0, 43}); phaseEntry = false; }
                input.wishMove = {0, 0, 1};
                slopeHeight = std::max(slopeHeight, state.position.y);
                if (state.grounded) slopeNormal = std::min(slopeNormal, state.groundNormal.y);
                if (phaseSeconds > 4)
                {
                    require(slopeHeight > 1 && slopeNormal < .99f, "Character never followed the inclined Bullet surface");
                    report["slope_height"] = slopeHeight; report["slope_normal_y"] = slopeNormal;
                    capture("slope", false);
                    enter(Phase::Grapple);
                }
                break;
            case Phase::Grapple:
                if (phaseEntry)
                {
                    reset({0, 0, 75}); phaseEntry = false;
                    boxes[movingAnchor].body->ResetDynamics({8, 12, 75}, glm::quat(1, 0, 0, 0));
                    boxes[movingAnchor].body->forceActivationState(DISABLE_DEACTIVATION);
                    boxes[movingAnchor].body->SetLinearVelocity({0, 0, .6f});
                }
                input.aiming = true;
                minimumAimFov = std::min(minimumAimFov,
                    pc.cameraManager->getCurrentCamera()->getFieldOfView());
                input.aimDirection = glm::normalize(boxes[movingAnchor].body->getPosition() - input.aimOrigin);
                input.grappleHeld = phaseSeconds > .3 && phaseSeconds < 1.1;
                if (input.grappleHeld && !grappleRayDiagnostic)
                {
                    const auto ray = input;
                    const auto belt = state.position + glm::vec3(0, 1.02f, 0);
                    grappleRayDiagnostic = pc.physicsEngine->addCharacterTask(
                        [ray, belt, done = false](float, Ge::CharacterSurfaceQuery& query) mutable {
                            if (done) return;
                            done = true;
                            Ge::SurfaceHit hit, obstacle;
                            const bool found = query.raycast(ray.aimOrigin,
                                ray.aimOrigin + ray.aimDirection * 120.f, hit);
                            const bool blocked = found && query.raycast(belt, hit.point, obstacle);
                            std::cerr << "Grapple ray " << Json{{"origin", vectorJson(ray.aimOrigin)},
                                {"direction", vectorJson(ray.aimDirection)}, {"found", found},
                                {"hit", vectorJson(hit.point)}, {"anchor", hit.anchor.id},
                                {"blocked", blocked}, {"obstacle", vectorJson(obstacle.point)},
                                {"obstacle_anchor", obstacle.anchor.id}, {"fraction", obstacle.fraction}}.dump() << '\n';
                        });
                }
                input.wishMove = {0, 0, .5f};
                if (state.grapple.attached)
                {
                    if (!sawGrapple) grappleStart = state.grapple.point;
                    sawGrapple = true;
                    if (phaseSeconds > .7 && !boostSent) { input.boostPressed = true; boostSent = true; }
                }
                if (phaseSeconds > 1.1 && !releaseSent)
                { input.releasePressed = true; releaseSent = true; attachedAtRelease = state.grapple.attached; }
                if (releaseSent && !state.grapple.attached) releaseSpeed = std::max(releaseSpeed, glm::length(state.velocity));
                if (phaseSeconds > 2.7)
                {
                    require(sawGrapple, "Grapple ray never acquired the moving Bullet anchor");
                    require(boostSent && attachedAtRelease,
                            "Grapple detached before the boost/manual-release sequence");
                    require(releaseSpeed > 8, "Grapple manual release lost flight momentum");
                    require(minimumAimFov < idleFov - .5f, "Aiming did not narrow the actual camera field of view");
                    require(boxes[movingAnchor].body->getPosition().z > 76,
                            "The grapple fixture anchor was not actually moving");
                    report["grapple_release_speed"] = releaseSpeed;
                    report["aim_fov"] = minimumAimFov;
                    capture("grapple_release", false);
                    enter(Phase::Platform);
                }
                break;
            case Phase::Platform:
                if (phaseEntry)
                {
                    boxes[movingPlatform].body->ResetDynamics({0, 1, 120}, glm::quat(1, 0, 0, 0));
                    boxes[movingPlatform].body->forceActivationState(DISABLE_DEACTIVATION);
                    boxes[movingPlatform].body->SetLinearVelocity({.75f, 0, 0});
                    reset({0, 1.2f, 120}); phaseEntry = false;
                }
                if (phaseSeconds > 2)
                {
                    require(state.grounded && state.position.x > .9f && state.position.y > 1.15f,
                            "Ground support did not carry the actor with the moving Bullet platform");
                    require(boxes[movingPlatform].body->getPosition().x > 1.0f,
                            "The supporting platform was not actually moving");
                    report["platform_carried_x"] = state.position.x;
                    capture("moving_platform", false);
                    enter(Phase::TwoHands);
                }
                break;
            case Phase::TwoHands:
                input.grabHeld = true;
                if (phaseEntry) { character.cameraYaw = 90; reset({0, .50f, 144.76f}); phaseEntry = false; }
                sawTwoHands |= state.hands[0].valid && state.hands[1].valid;
                if (phaseSeconds > 1.2)
                {
                    require(sawTwoHands, "The two-hand ledge never acquired both independent contacts");
                    report["two_hand_contact"] = true;
                    capture("two_hands", false);
                    enter(Phase::OneHand);
                }
                break;
            case Phase::OneHand:
                input.grabHeld = true;
                if (phaseEntry)
                {
                    boxes[movingLedge].body->ResetDynamics({-.5f, 1, 160.5f}, glm::quat(1, 0, 0, 0));
                    boxes[movingLedge].body->forceActivationState(DISABLE_DEACTIVATION);
                    boxes[movingLedge].body->SetLinearVelocity({-.30f, 0, 0});
                    reset({0, .50f, 159.76f}); phaseEntry = false;
                }
                sawOneHand |= state.hands[0].valid != state.hands[1].valid;
                if (phaseSeconds > 1.2)
                {
                    require(sawOneHand, "The narrow moving ledge never produced a one-hand contact");
                    require(boxes[movingLedge].body->getPosition().x < -.7f,
                            "The one-hand ledge was not actually moving");
                    report["one_hand_contact"] = true;
                    capture("one_hand_mover", false);
                    enter(Phase::Restart);
                }
                break;
            case Phase::TerrainWalk:
                phaseEntry = false; input.wishMove = {1, 0, 0};
                require(phaseSeconds < 30, "Actor failed to travel on published generated terrain");
                if (state.position.x - phaseStart.x > 6)
                {
                    const auto coverage = terrain.queryCollisionCoverage(state.position, state.position, .22f, 1.7f);
                    require(state.grounded && coverage.ready && coverage.residentChunks > 0,
                            "Generated terrain did not publish real ready collision under the moving actor");
                    require(state.position.x - phaseStart.x > 5, "Actor failed to move on generated terrain");
                    require(pose.footfallSequence > 0,
                            "Terrain movement advanced the actor without its procedural gait");
                    report["terrain_collision_ready"] = coverage.ready;
                    report["terrain_collision_chunks"] = coverage.residentChunks;
                    report["terrain_distance"] = state.position.x - phaseStart.x;
                    report["terrain_footfalls"] = pose.footfallSequence;
                    capture("terrain_walk", false);
                    enter(Phase::Restart);
                }
                break;
            case Phase::Restart:
                require(phaseSeconds < 8,
                        "Restart did not restore grounded pose and both cloth outputs within eight seconds");
                if (phaseEntry)
                {
                    character.stop();
                    require(pc.modelManager->getModels().size() == baselineModels + boxes.size(),
                            "Movement stop leaked character models");
                    character.spawnPosition = {{0, 0, 0}};
                    character.start();
                    require(character.ready(), "Movement restart failed: " + character.error());
                    phaseEntry = false;
                }
                if (++restartFrames > 12 && state.grounded &&
                    (terrainMode || character.readyClothCount() == 2))
                {
                    checkPose();
                    require(maximumPlantDrift < .01f,
                            "A planted foot drifted more than one centimetre on a stationary support without a new footfall");
                    report.update({{"completed", true}, {"restart_passed", true}, {"meshes", character.meshCount()},
                        {"hair_bones", character.hairBoneCount()}, {"cloth_particles", character.clothParticleCount()},
                        {"ready_cloth_outputs", character.readyClothCount()},
                        {"maximum_speed", maximumSpeed}, {"maximum_limb_length_error", maximumLengthError},
                        {"maximum_observed_plant_drift", maximumPlantDrift}, {"physics_seconds", totalSeconds},
                        {"render_frames", frame}, {"renderer", reinterpret_cast<const char*>(glGetString(GL_RENDERER))}});
                    std::ofstream file(output / "report.json"); file << report.dump(2) << '\n';
                    require(file.good(), "Cannot save movement smoke report");
                    samples.close(); finished = true; phase = Phase::Done;
                    glfwSetWindowShouldClose(pc.gdm->str_window, GLFW_TRUE);
                }
                break;
            case Phase::Done: break;
        }
        character.setMovementInputOverride(input);
    }
};
}

int main(int argc, char** argv)
{
    return runEngineSmoke<MovementScene>(argc, argv);
}
