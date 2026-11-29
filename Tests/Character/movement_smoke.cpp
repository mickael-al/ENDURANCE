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
#include <set>

namespace {
using namespace EnduranceCharacter;

Json vectorJson(const glm::vec3& value) { return {value.x, value.y, value.z}; }
float horizontalAngle(const glm::vec3& a, const glm::vec3& b)
{
    const glm::vec2 first(a.x, a.z), second(b.x, b.z);
    if (glm::length(first) < .001f || glm::length(second) < .001f) return 0.0f;
    return glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(first), glm::normalize(second)), -1.0f, 1.0f)));
}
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
    enum class Phase { Waiting, Accelerate, TurnLeft, TurnRight, AirSteer, OrbitContinue, Brake, TurnRelease, Turnaround, Jump, LongFall, Wall, Camera, Slope,
        Platform, TwoHands, OneHand, GripRelease, TerrainWalk, Restart, Done };
    std::vector<CourseBox> boxes;
    Ge::ShapeBuffer* cube = nullptr;
    ProceduralTerrainComponent terrain;
    std::shared_ptr<std::atomic<bool>> fixturesReady;
    std::shared_ptr<std::atomic<bool>> cameraPauseReady;
    Phase phase = Phase::Waiting;
    double phaseSeconds = 0, totalSeconds = 0, previousSeconds = 0;
    double lastVideoTime = -100;
    std::uint64_t previousSequence = 0, previousFootfall = 0;
    LocomotionPoseDiagnostics previousPose;
    glm::vec3 phaseStart{}, turnaroundFacing{1, 0, 0};
    unsigned videoFrame = 0, restartFrames = 0;
    unsigned cameraPausedFrames = 0;
    bool cameraResumed = false;
    std::size_t movingPlatform = 0, movingLedge = 0;
    float maximumSpeed = 0, maximumLengthError = 0, maximumPlantDrift = 0;
    float maximumPlantVerticalSettling = 0;
    float jumpApex = 0, jumpStartHeight = 0, landingImpact = 0, slopeHeight = 0, slopeNormal = 1;
    double jumpFlightStartedAt = -1, jumpFlightSeconds = 0;
    double movingLandingAt = -1;
    unsigned movingLandingFrame = 0;
    bool movingLandingGait = false, movingLandingBlendFinished = false;
    float maximumWallX = -1000;
    float idleFov = 0;
    double brakeStartedAt = -1;
    bool jumpSent = false;
    bool sawAir = false, sawLanding = false, sawBrake = false;
    bool sawJumpClip = false, sawDiveTransition = false, sawDiveLoop = false;
    bool sawFallForecast = false, sawLandingPrepare = false, sawLandingClip = false, sawFallLanding = false;
    bool sawTwoHands = false, sawOneHand = false, wasGrounded = false;
    bool sawWalk = false, sawRun = false, sawSprint = false;
    bool sawSlideEntry = false, sawSlideHold = false, sawSlideRecovery = false;
    std::uint64_t terrainLastSequence = 0;
    unsigned terrainReadySamples = 0, terrainGroundedSamples = 0;
    float terrainMinimumHeight = 0, terrainMaximumHeight = 0, terrainMaximumAirSeconds = 0;
    std::set<std::string> sampledClips;
    bool steeringMode = std::getenv("ENDURANCE_SMOKE_START_PHASE") &&
        std::string(std::getenv("ENDURANCE_SMOKE_START_PHASE")) == "steering";
    struct PresentationObserver final : Behaviour
    {
        MovementScene* scene;
        explicit PresentationObserver(MovementScene* owner) : scene(owner) {}
        void start() override {}
        void stop() override {}
        void fixedUpdate() override {}
        void onGUI() override {}
        void update() override { scene->observePresentation(); }
    } presentation{this};
    glm::vec3 previousRenderedRoot{}, previousObservedVelocity{}, airStartVelocity{}, airNeutralVelocity{};
    glm::vec3 renderedForward{}, renderedRoot{}, renderedTravel{};
    float facingVelocityAngle = 0, facingTravelAngle = 0;
    double previousPresentationSeconds = 0, presentationInterval = 0, maximumPresentationInterval = 0;
    float maximumPresentationSweep = 0;
    bool haveRenderedRoot = false, airNeutralCaptured = false;
    float maximumFacingTravelAngle = 0, maximumFacingVelocityAngle = 0;
    float airStartSpeed = 0, airMinimumSpeed = 1000, airMaximumSpeed = 0;
    float airCorrectionDegrees = 0, airNeutralDriftDegrees = 0;
    unsigned turnLeftSamples = 0, turnRightSamples = 0;
    unsigned landingLeanSamples = 0;
    float maximumLandingLean = 0;
    bool gripReleaseRequested = false, gripReleaseObserved = false;
    unsigned freeGripFrames = 0;
    float gripOffsetBeforeRelease = 0, gripOffsetAfterRelease = 0, gripFinalOffset = 0;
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
            // Real generated triangles with small rolling changes in height,
            // rather than the previous perfectly flat collision fixture.
            terrain.heightAmplitude = .6f; terrain.heightFrequency = .08f;
            terrain.detailScale = terrain.microDetailStrength = 0;
            terrain.baseHeight = terrain.bandOffset = terrain.bandOffsetVariation = 0;
            terrain.seaLevel = -50;
            pc.behaviourManager->addBehaviour(&terrain);
        }
        SmokeScene::load();
        pc.behaviourManager->addBehaviour(&presentation);
        // Full-resolution shadows already have a separate production smoke.
        // Keep this locomotion recording fast enough to observe foot contacts
        // on a software renderer, without changing any character shader.
        for (auto* light : lights) light->setshadow(false);
        character.cameraYaw = 0; character.cameraDistance = 3.4f;
        report["physics_task_lifecycle"] = true;
        report["scenario_start"] = std::getenv("ENDURANCE_SMOKE_START_PHASE") ?
            std::getenv("ENDURANCE_SMOKE_START_PHASE") : "all";
        report["scope"] = terrainMode ? "actual engine, bounded generated terrain and character" :
            "actual engine, real Bullet course, production hybrid locomotion and authored clips";
        if (!terrainMode)
        {
            cube = pc.modelManager->allocateBuffer("../Asset/Model/cube.obj");
            require(cube != nullptr, "Course render cube is unavailable");
            box({450, -.25f, 60}, {750, .25f, 160}, {.36f, .42f, .46f});
            box({15, 3, 30}, {.04f, 3, 5}, {.55f, .31f, .23f});
            box({0, 1, 50}, {3, .20f, 6}, {.32f, .44f, .48f}, {-15, 0, 0});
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
        pc.behaviourManager->removeBehaviour(&presentation, true);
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
            case Phase::TurnLeft: return "turn_left_40";
            case Phase::TurnRight: return "turn_right_40";
            case Phase::AirSteer: return "air_steer_40";
            case Phase::OrbitContinue: return "camera_reverse_key"; case Phase::TurnRelease: return "turn_release";
            case Phase::Brake: return "brake"; case Phase::Turnaround: return "turnaround"; case Phase::Jump: return "jump_land";
            case Phase::LongFall: return "long_fall";
            case Phase::Wall: return "wall_glance"; case Phase::Slope: return "slope";
            case Phase::Camera: return "camera_obstruction";
            case Phase::Platform: return "moving_platform";
            case Phase::TwoHands: return "two_hands"; case Phase::OneHand: return "one_hand_mover";
            case Phase::GripRelease: return "grip_release";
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
        phaseStart = feet; haveRenderedRoot = false;
    }

    void observePresentation()
    {
        if (!character.ready()) return;
        const auto state = character.locomotionState();
        // Inspect the transform actually consumed by the rendered character,
        // independently from the controller's logical forward or desired input.
        auto* facing = characterSkeleton().getParent();
        require(facing && facing->getParent(), "Missing rendered character facing/root hierarchy");
        renderedForward = facing->getRotation() * glm::vec3(0, 0, 1);
        renderedRoot = facing->getParent()->getPosition();
        renderedTravel = haveRenderedRoot ? renderedRoot - previousRenderedRoot : glm::vec3(0);
        facingVelocityAngle = horizontalAngle(renderedForward, state.relativeVelocity);
        facingTravelAngle = horizontalAngle(renderedForward, renderedTravel);
        presentationInterval = haveRenderedRoot ? state.seconds - previousPresentationSeconds : 0;
        if ((phase == Phase::TurnLeft || phase == Phase::TurnRight) && haveRenderedRoot &&
            glm::length(glm::vec2(renderedTravel.x, renderedTravel.z)) > .02f)
        {
            require(facingVelocityAngle < 3.0f,
                "The rendered body lagged its actual velocity during a 40 m/s corner: " +
                std::to_string(facingVelocityAngle) + " degrees");
            maximumPresentationInterval = std::max(maximumPresentationInterval, presentationInterval);
            maximumPresentationSweep = std::max(maximumPresentationSweep,
                horizontalAngle(previousObservedVelocity, state.relativeVelocity));
            maximumFacingTravelAngle = std::max(maximumFacingTravelAngle, facingTravelAngle);
            maximumFacingVelocityAngle = std::max(maximumFacingVelocityAngle, facingVelocityAngle);
            if (phase == Phase::TurnLeft) ++turnLeftSamples; else ++turnRightSamples;
            require(presentationInterval > .2 || facingTravelAngle < 12.0f,
                "Visible character faced away from its actual rendered travel during a 40 m/s turn: " +
                std::to_string(facingTravelAngle) + " degrees");
        }
        if (phase == Phase::AirSteer)
        {
            const auto pose = character.locomotionPoseDiagnostics();
            const auto mode = character.animationDiagnostics().mode;
            require(pose.sprintLeanDegrees + pose.landingLeanDegrees <= 8.01f,
                "Sprint and landing torso corrections accumulated beyond eight degrees");
            if (!state.grounded && mode == CharacterAnimationMode::LandingPrepare)
            {
                require(state.velocity.y <= .1f,
                    "Landing anticipation tilted the torso during jump ascent");
                require(pose.landingLeanDegrees >= 0 && pose.landingLeanDegrees <= 8.01f,
                    "Landing anticipation exceeded its eight-degree backward torso limit");
                maximumLandingLean = std::max(maximumLandingLean, pose.landingLeanDegrees);
                ++landingLeanSamples;
            }
            else if (!state.grounded && state.velocity.y > .1f)
                require(pose.landingLeanDegrees < .001f,
                    "Landing anticipation altered the authored jump ascent");
        }
        if (phase == Phase::GripRelease && gripReleaseRequested && state.mode != LocomotionMode::Hanging)
        {
            gripFinalOffset = horizontalAngle(renderedForward, state.forward);
            // Wait for two post-Character samples, so a physics publication
            // just after rendering cannot masquerade as the first free pose.
            if (++freeGripFrames == 2)
            {
                gripOffsetAfterRelease = gripFinalOffset;
                require(gripOffsetAfterRelease > 5.f,
                    "Releasing a fresh angled grip snapped the body straight to its target heading");
                gripReleaseObserved = true;
            }
        }
        previousRenderedRoot = renderedRoot; previousObservedVelocity = state.relativeVelocity;
        previousPresentationSeconds = state.seconds; haveRenderedRoot = true;
    }

    void sample(const LocomotionState& state, const LocomotionPoseDiagnostics& pose)
    {
        const float speed = glm::length(state.velocity);
        const auto animation = character.animationDiagnostics();
        if (!animation.activeClip.empty()) sampledClips.insert(animation.activeClip);
        require(animation.activeClip.find("T-Pose") == std::string::npos &&
            animation.activeClip.find("Arise") == std::string::npos &&
            animation.activeClip.find("Backward") == std::string::npos,
            "Locomotion selected a reserved, backward or T-pose clip");
        sawWalk |= animation.mode == CharacterAnimationMode::Walk;
        sawRun |= animation.mode == CharacterAnimationMode::Run;
        sawSprint |= animation.mode == CharacterAnimationMode::Sprint;
        sawSlideEntry |= animation.mode == CharacterAnimationMode::SlideEntry;
        sawSlideHold |= animation.mode == CharacterAnimationMode::SlideHold;
        sawSlideRecovery |= animation.mode == CharacterAnimationMode::SlideRecovery;
        if (animation.mode == CharacterAnimationMode::SlideHold)
            require(std::abs(animation.frame - 45.0f) < .05f,
                "Slide hold advanced beyond the configured recovery boundary");
        maximumSpeed = std::max(maximumSpeed, speed);
        maximumLengthError = std::max(maximumLengthError, pose.maximumLimbLengthError);
        require(finiteVector(state.position) && finiteVector(state.velocity) && finiteVector(state.acceleration),
                "Non-finite production locomotion state");
        require(speed < 120, "Character exceeded the bounded movement-speed envelope");
        require(std::isfinite(pose.maximumLimbLengthError) && pose.maximumLimbLengthError < .01f,
                "Hybrid pose stretched an arm or leg by more than one centimetre");
        for (const auto& p : pose.feetWorld) require(finiteVector(p), "Non-finite hybrid foot");
        for (const auto& p : pose.handsWorld) require(finiteVector(p), "Non-finite hybrid hand");
        for (unsigned foot = 0; foot < 2; ++foot)
            if (pose.planted[foot])
                require(std::isfinite(pose.footTargetError[foot]) && pose.footTargetError[foot] <= .025f,
                        "An unreachable foot target was still reported as planted");
        if (!phaseEntry && state.grounded && glm::length(state.support.surfaceVelocity) < .01f &&
            pose.footfallSequence == previousFootfall)
            for (unsigned foot = 0; foot < 2; ++foot)
                if (pose.planted[foot] && previousPose.planted[foot])
                {
                    // Ground adaptation eases the ankle vertically into place
                    // after startup/restart. Sliding is displacement along the
                    // ground, not that intentional height correction.
                    const auto delta = pose.feetWorld[foot] - previousPose.feetWorld[foot];
                    maximumPlantDrift = std::max(maximumPlantDrift, glm::length(glm::vec2(delta.x, delta.z)));
                    maximumPlantVerticalSettling = std::max(maximumPlantVerticalSettling, std::abs(delta.y));
                }
        previousPose = pose; previousFootfall = pose.footfallSequence;
        Json value = {{"rendered_forward", vectorJson(renderedForward)},
            {"rendered_root", vectorJson(renderedRoot)}, {"rendered_travel", vectorJson(renderedTravel)},
            {"presentation_interval_seconds", presentationInterval},
            {"facing_travel_angle_degrees", facingTravelAngle}, {"facing_velocity_angle_degrees", facingVelocityAngle},
            {"camera_position", vectorJson(Ge::Engine::getPtrClass().cameraManager->getCurrentCamera()->getPosition())},
            {"time", totalSeconds}, {"phase", name(phase)}, {"phase_time", phaseSeconds},
            {"tick", state.sequence}, {"position", vectorJson(state.position)}, {"velocity", vectorJson(state.velocity)},
            {"grounded", state.grounded}, {"waiting_collision", state.waitingForCollision},
            {"ground_surface", state.support.anchor.id},
            {"ground_normal", vectorJson(state.groundNormal)}, {"support_point", vectorJson(state.support.point)},
            {"foot_probe_surfaces", {state.footProbes[0].surface.anchor.id, state.footProbes[1].surface.anchor.id}},
            {"foot_probes_valid", {state.footProbes[0].valid, state.footProbes[1].valid}},
            {"foot_probe_normals", {vectorJson(state.footProbes[0].surface.normal), vectorJson(state.footProbes[1].surface.normal)}},
            {"foot_probe_points", {vectorJson(state.footProbes[0].surface.point), vectorJson(state.footProbes[1].surface.point)}},
            {"cloth_outputs", character.readyClothCount()},
            {"feet", {vectorJson(pose.feetWorld[0]), vectorJson(pose.feetWorld[1])}},
            {"planted", pose.planted}, {"footfall", pose.footfallSequence}, {"gait_phase", animation.normalizedPhase},
            {"limb_length_error", pose.maximumLimbLengthError}, {"sprint_lean_degrees", pose.sprintLeanDegrees},
            {"landing_lean_degrees", pose.landingLeanDegrees},
            {"braking", state.braking}, {"forward", vectorJson(state.forward)},
            {"air", {{"seconds", state.airborneSeconds}, {"fall_distance", state.fallDistance},
                {"ground_distance", state.groundDistance}, {"predicted_landing_seconds", state.predictedLandingSeconds},
                {"landing_predicted", state.landingPredicted}, {"jump_sequence", state.jumpSequence}}},
            {"animation", {{"clip", animation.activeClip}, {"frame", animation.frame},
                {"authoring_frame", animation.authoringFrame},
                {"phase", animation.normalizedPhase}, {"rate", animation.playbackRate},
                {"blend_weight", animation.blendWeight},
                {"sprint_reference_frame", animation.sprintReferenceFrame},
                {"contacts", animation.contactWeights}, {"mode", static_cast<unsigned>(animation.mode)}}},
            {"hands", {state.hands[0].valid, state.hands[1].valid}}};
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
            if (meshName.find("[dress]") != std::string::npos)
                require(!simulated, "The dress still uses the cloth simulation render path");
        }
        if (terrainMode)
        {
            const auto coverage = terrain.queryCollisionCoverage(state.position, state.position, 2.72f, 1.7f);
            value["terrain_coverage"] = {{"ready", coverage.ready},
                {"required", coverage.requiredChunks}, {"resident", coverage.residentChunks}};
        }
        samples << value.dump() << '\n';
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
        require(std::chrono::steady_clock::now() - started < std::chrono::seconds(180),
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
                    if (!terrainMode && selected == "hands") next = Phase::TwoHands;
                    if (!terrainMode && selected == "air") next = Phase::Jump;
                    if (!terrainMode && selected == "turnaround") next = Phase::Turnaround;
                    enter(next);
                }
                break;
            case Phase::Accelerate:
                input.movePressed = phaseEntry; phaseEntry = false; input.wishMove = {1, 0, 0};
                if (phaseSeconds >= 15.5)
                {
                    require(state.velocity.x > 38.0f && state.velocity.x <= 40.1f,
                            "Held forward input did not reach the 40 m/s run cap after fifteen seconds");
                    require(state.position.x - phaseStart.x > 280,
                            "Grounded acceleration did not translate the actual actor");
                    require(sawWalk && sawRun && sawSprint,
                            "Acceleration did not pass through walk, run and sprint authored states");
                    require(std::abs(pose.sprintLeanDegrees - 8.0f) < .2f,
                            "The final sprint did not progressively reach its eight-degree torso lean");
                    report["sprint_lean_degrees"] = pose.sprintLeanDegrees;
                    report["run_speed"] = state.velocity.x;
                    report["run_distance"] = state.position.x - phaseStart.x;
                    const float sprintFov = pc.cameraManager->getCurrentCamera()->getFieldOfView();
                    require(sprintFov > idleFov + 5, "Running speed did not widen the actual camera field of view");
                    report["idle_fov"] = idleFov; report["sprint_fov"] = sprintFov;
                    capture("sprint", false);
                    enter(steeringMode ? Phase::TurnLeft : Phase::OrbitContinue);
                }
                break;
            case Phase::TurnLeft:
            case Phase::TurnRight:
            {
                const bool left = phase == Phase::TurnLeft;
                if (phaseEntry)
                {
                    phaseStart = state.position;
                    character.cameraYaw = left ? 55.f : -55.f;
                    input.movePressed = true; phaseEntry = false;
                }
                input.wishMove = left ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0);
                require(state.grounded && !state.braking,
                    "A perpendicular high-speed steering input lost the ground or started braking");
                require(glm::length(state.relativeVelocity) > 38.f && glm::length(state.relativeVelocity) < 40.2f,
                    "A high-speed corner lost or injected forward momentum");
                if (phaseSeconds > 2.0)
                {
                    require(horizontalAngle(state.relativeVelocity, input.wishMove) < 5.f,
                        "The 40 m/s corner did not complete its requested ninety-degree turn");
                    require((left ? turnLeftSamples : turnRightSamples) >= 5,
                        "Too few actual rendered samples covered the fast corner");
                    capture(left ? "turn_left_40" : "turn_right_40", false);
                    report[left ? "left_turn_final_angle" : "right_turn_final_angle"] =
                        horizontalAngle(state.relativeVelocity, input.wishMove);
                    enter(left ? Phase::TurnRight : Phase::AirSteer);
                }
                break;
            }
            case Phase::AirSteer:
            {
                if (phaseEntry)
                {
                    require(state.grounded, "Air correction fixture did not start grounded");
                    airStartVelocity = state.relativeVelocity;
                    airStartSpeed = glm::length(glm::vec2(airStartVelocity.x, airStartVelocity.z));
                    jumpStartHeight = state.position.y;
                    input.jumpPressed = true; phaseEntry = false;
                    character.cameraYaw = -90.f;
                }
                // First preserve takeoff, then request a one-second lateral
                // correction. Neutral input must retain the adjusted momentum.
                if (phaseSeconds < .35) input.wishMove = {1, 0, 0};
                else if (phaseSeconds < 1.35) input.wishMove = {0, 0, 1};
                if (!state.grounded)
                {
                    sawAir = true;
                    if (jumpFlightStartedAt < 0) jumpFlightStartedAt = state.seconds - state.airborneSeconds;
                    jumpApex = std::max(jumpApex, state.position.y - jumpStartHeight);
                    const float planarSpeed = glm::length(glm::vec2(state.velocity.x, state.velocity.z));
                    airMinimumSpeed = std::min(airMinimumSpeed, planarSpeed);
                    airMaximumSpeed = std::max(airMaximumSpeed, planarSpeed);
                    require(std::abs(planarSpeed - airStartSpeed) < .2f,
                            "Lateral air control changed the 40 m/s horizontal momentum magnitude");
                    if (phaseSeconds >= 1.55 && !airNeutralCaptured)
                    {
                        airCorrectionDegrees = horizontalAngle(airStartVelocity, state.velocity);
                        require(airCorrectionDegrees > 15.f && airCorrectionDegrees < 35.f,
                                "Air input did not produce a bounded, visible correction of fast momentum");
                        airNeutralVelocity = state.velocity; airNeutralCaptured = true;
                        capture("air_correction", false);
                    }
                    else if (airNeutralCaptured)
                        airNeutralDriftDegrees = std::max(airNeutralDriftDegrees,
                            horizontalAngle(airNeutralVelocity, state.velocity));
                }
                if (sawAir && state.grounded)
                {
                    if (!sawLanding)
                    {
                        sawLanding = true;
                        jumpFlightSeconds = state.seconds - jumpFlightStartedAt;
                        movingLandingFrame = frame;
                    }
                    input.wishMove = glm::normalize(glm::vec3(state.relativeVelocity.x, 0, state.relativeVelocity.z));
                    if (frame > movingLandingFrame)
                    {
                        const auto mode = character.animationDiagnostics().mode;
                        require(mode == CharacterAnimationMode::Walk || mode == CharacterAnimationMode::Run ||
                            mode == CharacterAnimationMode::Sprint, "Air steering failed to return directly to locomotion on landing");
                        movingLandingGait = true;
                    }
                }
                if (phaseSeconds > 3.6)
                {
                    require(sawAir && sawLanding && movingLandingGait && airNeutralCaptured,
                            "Fast jump/correction/neutral/landing sequence was incomplete");
                    require(std::abs(jumpApex - 20.f) < .3f && jumpFlightSeconds > 2.7 && jumpFlightSeconds < 3.3,
                            "Horizontal air control changed the twenty-metre ballistic jump");
                    require(airNeutralDriftDegrees < 1.f, "Neutral airborne input did not preserve the corrected heading");
                    require(landingLeanSamples >= 2 && maximumLandingLean > 6.5f,
                        "The fast jump never eased toward its eight-degree backward landing torso lean");
                    report["steering"] = {{"maximum_visible_travel_angle_degrees", maximumFacingTravelAngle},
                        {"maximum_visible_velocity_angle_degrees", maximumFacingVelocityAngle},
                        {"left_samples", turnLeftSamples}, {"right_samples", turnRightSamples},
                        {"maximum_presentation_interval_seconds", maximumPresentationInterval},
                        {"maximum_presentation_angular_sweep_degrees", maximumPresentationSweep},
                        {"air_start_speed", airStartSpeed}, {"air_minimum_speed", airMinimumSpeed},
                        {"air_maximum_speed", airMaximumSpeed}, {"air_correction_degrees", airCorrectionDegrees},
                        {"air_neutral_drift_degrees", airNeutralDriftDegrees}, {"jump_apex", jumpApex},
                        {"jump_flight_seconds", jumpFlightSeconds}, {"moving_landing_immediate_gait", movingLandingGait},
                        {"landing_lean_samples", landingLeanSamples}, {"maximum_landing_lean_degrees", maximumLandingLean}};
                    capture("air_steering_landing", false);
                    enter(Phase::Restart);
                }
                break;
            }
            case Phase::OrbitContinue:
                // A camera turned toward the runner makes S point in the
                // current travel direction. The controller receives that
                // world-space wish, never a hard-coded "S means brake" flag.
                if (phaseEntry)
                {
                    character.cameraYaw += 180;
                    input.movePressed = true;
                    phaseEntry = false;
                }
                input.wishMove = {1, 0, 0};
                require(!state.braking && state.velocity.x > 38,
                        "Camera-relative aligned input incorrectly braked or reversed the runner");
                if (phaseSeconds > .7)
                {
                    report["camera_relative_continue"] = true;
                    character.cameraYaw = 0;
                    enter(Phase::Brake);
                }
                break;
            case Phase::Brake:
                input.movePressed = phaseEntry; phaseEntry = false; input.wishMove = {-1, 0, 0};
                sawBrake |= state.braking;
                if (brakeStartedAt < 0 && state.acceleration.x < -5) brakeStartedAt = state.seconds;
                require(brakeStartedAt >= 0 || phaseSeconds < 2, "Brake input never reached the physics task");
                if (brakeStartedAt >= 0 && state.seconds - brakeStartedAt >= 3.5)
                {
                    require(glm::length(state.relativeVelocity) < .15f,
                            "Holding the brake after stopping automatically began reverse movement");
                    require(sawBrake, "Opposite input never published the braking state");
                    require(sawSlideEntry && sawSlideHold && sawSlideRecovery,
                            "Fast braking did not enter, hold and recover the authored slide");
                    report["brake_speed"] = glm::length(state.velocity);
                    report["held_brake_stays_idle"] = true;
                    enter(Phase::TurnRelease);
                }
                break;
            case Phase::TurnRelease:
                phaseEntry = false;
                if (phaseSeconds > .3)
                {
                    require(glm::length(state.relativeVelocity) < .15f,
                            "Releasing the brake failed to retain the stopped state");
                    enter(Phase::Turnaround);
                }
                break;
            case Phase::Turnaround:
                if (phaseEntry)
                {
                    phaseStart = state.position; turnaroundFacing = state.forward;
                    input.movePressed = true; phaseEntry = false;
                }
                input.wishMove = -turnaroundFacing;
                if (phaseSeconds > 1.5)
                {
                    require(glm::dot(state.position - phaseStart, turnaroundFacing) < -.5f,
                            "A fresh opposite press at idle did not move in the requested direction");
                    require(glm::dot(state.forward, turnaroundFacing) < -.85f,
                            "A fresh opposite press did not turn the character toward its movement");
                    const auto mode = character.animationDiagnostics().mode;
                    require(mode == CharacterAnimationMode::Walk || mode == CharacterAnimationMode::Run ||
                        mode == CharacterAnimationMode::Sprint,
                        "The turnaround did not select normal forward locomotion");
                    report["turnaround_speed"] = glm::length(state.relativeVelocity);
                    report["turnaround_facing_dot"] = glm::dot(state.forward, turnaroundFacing);
                    report["turnaround_normal_locomotion"] = true;
                    capture("turnaround", false);
                    enter(std::getenv("ENDURANCE_SMOKE_START_PHASE") &&
                        std::string(std::getenv("ENDURANCE_SMOKE_START_PHASE")) == "turnaround" ? Phase::Restart : Phase::Jump);
                }
                break;
            case Phase::Jump:
                if (phaseEntry) { reset({0, 0, 15}); phaseEntry = false; }
                input.wishMove = {0, 0, .2f};
                if (phaseSeconds > .35 && !jumpSent)
                {
                    input.jumpPressed = true; jumpSent = true;
                    jumpStartHeight = state.position.y;
                }
                if (jumpSent)
                {
                    jumpApex = std::max(jumpApex, state.position.y - jumpStartHeight);
                    sawAir |= !state.grounded && state.velocity.y > 1;
                    if (sawAir && jumpFlightStartedAt < 0)
                        jumpFlightStartedAt = state.seconds - state.airborneSeconds;
                    if (sawAir && state.grounded && !sawLanding)
                    {
                        jumpFlightSeconds = state.seconds - jumpFlightStartedAt;
                        movingLandingAt = state.seconds; movingLandingFrame = frame;
                        const float landingSpeed = glm::length(glm::vec2(state.relativeVelocity.x, state.relativeVelocity.z));
                        require(landingSpeed > 1.0f, "The moving-landing fixture lost its forward velocity before contact");
                        report["moving_landing_speed"] = landingSpeed;
                    }
                    sawLanding |= sawAir && state.grounded;
                    landingImpact = std::max(landingImpact, state.lastLandingImpact);
                    const auto animation = character.animationDiagnostics();
                    sawJumpClip |= animation.activeClip.find("Leap_of_Faith") != std::string::npos;
                    if (movingLandingFrame && frame > movingLandingFrame)
                    {
                        // This fixture injects input before Character updates.
                        // Its diagnostics now contain the first rendered pose
                        // evaluated after the observed physics contact.
                        if (!movingLandingGait)
                        {
                            require(animation.mode == CharacterAnimationMode::Walk ||
                                animation.mode == CharacterAnimationMode::Run || animation.mode == CharacterAnimationMode::Sprint,
                                "A moving landing retained its aerial/recovery mode for an extra animation update");
                            movingLandingGait = true;
                            report["moving_landing_immediate_gait"] = true;
                        }
                        if (!movingLandingBlendFinished && state.seconds - movingLandingAt >= .12)
                        {
                            require(animation.blendWeight > .999f,
                                    "The moving-landing pose blend remained active after its short recovery window");
                            movingLandingBlendFinished = true;
                            report["moving_landing_blend_complete_seconds"] = state.seconds - movingLandingAt;
                        }
                    }
                }
                if (phaseSeconds > 4.3)
                {
                    require(sawAir && sawLanding, "Jump/airborne/landing sequence was not completed");
                    require(std::abs(jumpApex - 20.0f) < .3f,
                            "The actual character jump did not reach its configured 20 m apex");
                    require(jumpFlightSeconds > 2.7 && jumpFlightSeconds < 3.3,
                            "The 20 m jump did not complete its approximately three-second ballistic flight");
                    require(state.landingSequence > 0 && landingImpact > 1,
                            "Persistent landing feedback was lost between rendered frames");
                    require(sawJumpClip, "The 20 m jump never selected the authored Leap_of_Faith action");
                    require(movingLandingGait && movingLandingBlendFinished,
                            "The moving landing was not checked through its immediate gait recovery");
                    report["jump_apex"] = jumpApex; report["landing_impact"] = landingImpact;
                    report["jump_flight_seconds"] = jumpFlightSeconds;
                    report["landing_sequence"] = state.landingSequence;
                    capture("landing", false);
                    enter(Phase::LongFall);
                }
                break;
            case Phase::LongFall:
            {
                if (phaseEntry) { reset({0, 180, 70}); phaseEntry = false; }
                const auto animation = character.animationDiagnostics();
                sawDiveTransition |= animation.mode == CharacterAnimationMode::DiveTransition;
                sawDiveLoop |= animation.mode == CharacterAnimationMode::Dive;
                sawFallForecast |= !state.grounded && state.landingPredicted &&
                    state.predictedLandingSeconds > 0 && state.predictedLandingSeconds < 1.05f;
                sawLandingPrepare |= animation.mode == CharacterAnimationMode::LandingPrepare;
                if (animation.mode == CharacterAnimationMode::LandingPrepare)
                    require(pose.landingLeanDegrees < .001f,
                        "A vertical-only fall gained forward torso lean from its downward speed");
                sawLandingClip |= animation.mode == CharacterAnimationMode::Landing;
                sawFallLanding |= phaseSeconds > 1 && state.grounded;
                if (state.grounded && animation.mode == CharacterAnimationMode::Landing)
                    for (const auto& foot : pose.feetWorld)
                        require(foot.y > state.position.y - .15f,
                                "An authored landing drove the feet through the ground");
                if (phaseSeconds > 5.8)
                {
                    require(sawDiveTransition && sawDiveLoop,
                            "A long fall did not transition into the head-first authored loop");
                    require(sawFallForecast && sawLandingPrepare && sawLandingClip && sawFallLanding,
                            "Long-fall anticipation, authored recovery or real ground contact was missing");
                    report["long_fall_dive_loop"] = true;
                    report["landing_anticipated"] = true;
                    report["authored_landing"] = true;
                    capture("long_fall_landing", false);
                    enter(Phase::Wall);
                }
                break;
            }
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
                    enter(Phase::GripRelease);
                }
                break;
            case Phase::GripRelease:
                input.grabHeld = !gripReleaseRequested;
                if (phaseEntry)
                {
                    character.facingResponse = 1.f;
                    auto* ledge = boxes[movingLedge].body;
                    ledge->ResetDynamics(ledge->getPosition(), glm::angleAxis(glm::radians(45.f), glm::vec3(0, 1, 0)));
                    ledge->forceActivationState(DISABLE_DEACTIVATION);
                    ledge->SetLinearVelocity({-.30f, 0, 0});
                    phaseEntry = false;
                }
                if (!gripReleaseRequested && phaseSeconds > .15 &&
                    state.mode == LocomotionMode::Hanging && horizontalAngle(renderedForward, state.forward) > 20.f)
                {
                    gripOffsetBeforeRelease = horizontalAngle(renderedForward, state.forward);
                    input.releasePressed = true; input.grabHeld = false;
                    gripReleaseRequested = true;
                }
                if (phaseSeconds > 2.0)
                {
                    require(gripReleaseRequested && gripReleaseObserved && freeGripFrames >= 3,
                            "The angled-grip release did not exercise a residual visual transition");
                    require(!state.hands[0].valid && !state.hands[1].valid,
                            "The release button retained a hand constraint");
                    require(gripFinalOffset < gripOffsetAfterRelease * .8f,
                            "The released-grip visual heading offset did not decay");
                    report["grip_release"] = {{"before_offset_degrees", gripOffsetBeforeRelease},
                        {"after_offset_degrees", gripOffsetAfterRelease}, {"final_offset_degrees", gripFinalOffset},
                        {"free_rendered_frames", freeGripFrames}, {"no_snap", true}};
                    capture("grip_release", false);
                    character.facingResponse = 12.f;
                    enter(Phase::Restart);
                }
                break;
            case Phase::TerrainWalk:
            {
                if (phaseEntry)
                {
                    terrainMinimumHeight = terrainMaximumHeight = state.position.y;
                    input.movePressed = true; phaseEntry = false;
                }
                input.wishMove = {1, 0, 0};
                // Software rendering can outlast the short per-tick movement
                // lease. Count the geometry actually published here, rather
                // than filtering every snapshot whose lease expired later.
                const auto coverage = terrain.queryCollisionCoverage(state.position, state.position, .22f, 1.7f);
                if (state.sequence != terrainLastSequence && coverage.ready)
                {
                    ++terrainReadySamples;
                    terrainGroundedSamples += state.grounded ? 1u : 0u;
                    terrainMinimumHeight = std::min(terrainMinimumHeight, state.position.y);
                    terrainMaximumHeight = std::max(terrainMaximumHeight, state.position.y);
                    terrainMaximumAirSeconds = std::max(terrainMaximumAirSeconds, state.airborneSeconds);
                    terrainLastSequence = state.sequence;
                }
                require(phaseSeconds < 30, "Actor failed to travel on published generated terrain");
                if (state.position.x - phaseStart.x > 16)
                {
                    require(state.grounded && coverage.ready && coverage.residentChunks > 0,
                            "Generated terrain did not publish real ready collision under the moving actor");
                    require(terrainMaximumHeight - terrainMinimumHeight > .02f,
                            "The generated terrain fixture did not exercise actual changes in support height");
                    require(terrainReadySamples >= 10 &&
                        float(terrainGroundedSamples) / terrainReadySamples >= .95f && terrainMaximumAirSeconds < .2f,
                        "Small generated terrain irregularities repeatedly lost the character's ground support");
                    require(pose.footfallSequence > 0 && sawWalk && sawRun,
                            "Terrain movement advanced the actor without its authored gait");
                    report["terrain_collision_ready"] = coverage.ready;
                    report["terrain_collision_chunks"] = coverage.residentChunks;
                    report["terrain_distance"] = state.position.x - phaseStart.x;
                    report["terrain_footfalls"] = pose.footfallSequence;
                    report["terrain_height_variation"] = terrainMaximumHeight - terrainMinimumHeight;
                    report["terrain_grounded_fraction"] = float(terrainGroundedSamples) / terrainReadySamples;
                    report["terrain_ready_samples"] = terrainReadySamples;
                    report["terrain_maximum_airborne_seconds"] = terrainMaximumAirSeconds;
                    report["terrain_height_amplitude"] = terrain.heightAmplitude;
                    report["terrain_height_frequency"] = terrain.heightFrequency;
                    capture("terrain_walk", false);
                    enter(Phase::Restart);
                }
                break;
            }
            case Phase::Restart:
                require(phaseSeconds < 8,
                        "Restart did not restore grounded pose and the belt output within eight seconds");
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
                    (terrainMode || character.readyClothCount() == 1))
                {
                    checkPose();
                    require(maximumPlantDrift < .01f,
                            "A planted foot slid horizontally more than one centimetre on a stationary support without a new footfall");
                    report["sampled_clips"] = sampledClips;
                    report.update({{"completed", true}, {"restart_passed", true}, {"meshes", character.meshCount()},
                        {"hair_bones", character.hairBoneCount()}, {"cloth_particles", character.clothParticleCount()},
                        {"ready_cloth_outputs", character.readyClothCount()},
                        {"maximum_speed", maximumSpeed}, {"maximum_limb_length_error", maximumLengthError},
                        {"maximum_horizontal_plant_drift", maximumPlantDrift},
                        {"maximum_plant_vertical_settling", maximumPlantVerticalSettling}, {"physics_seconds", totalSeconds},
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
