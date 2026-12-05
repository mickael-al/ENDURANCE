#include "EnduranceCharacter.hpp"
#define CLEAR_REGISTRY
#include "EnduranceCharacterAsset.hpp"
#include "EnduranceCharacterColliders.hpp"
#include "EnduranceCharacterPose.hpp"
#include "EnduranceSpeedTrailHistory.hpp"
#include "EnduranceLocomotionPose.hpp"
#include "ProceduralTerrain.hpp"
#include "EnduranceBiomeEffects.hpp"
#include "EnduranceAtmosphere.hpp"
#include "EnduranceFootstepProfiles.hpp"
#include "EnduranceFootstepContact.hpp"
#include "EnduranceParticleWind.hpp"
#include "EnduranceCameraEffects.hpp"
#include "EnduranceCharacterHazards.hpp"
#include "EnduranceCharacterRecovery.hpp"
#include "EnduranceCharacterRagdoll.hpp"
#include "PostProcess.hpp"
#include "Engine.hpp"
#include "PointeurClass.hpp"
#include "GraphicsDataMisc.hpp"
#include "Empty.hpp"
#include "Camera.hpp"
#include "Model.hpp"
#include "ShapeBufferBase.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "SkinnedTransform.hpp"
#include "SkinnedCloth.hpp"
#include "Materials.hpp"
#include "GraphiquePipeline.hpp"
#include "ThreadPool.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>

REGISTER(Behaviour, EnduranceCharacterComponent, enabled, hairPhysics, clothPhysics,
    preciseRendering,
    failureEnabled, checkpointDelay, failureFadeOut, failureFadeIn, ragdollRecoveryLead,
    characterAudio, soundEffectRoot, characterVolume, footstepVolume, characterVoiceVolume,
    movementEnabled, footstepParticles, footstepDensity, footstepBiomeOverride, maximumRunSpeed, accelerationSeconds, jumpHeight, airTurnRateDegrees, airTurnAcceleration,
    speedTrail, speedTrailLifetime, speedTrailLength, speedTrailWidth, speedTrailIntensity,
    groundSupportMargin, groundSnap,
    speedFovIncrease, cameraOrbitResponse, facingResponse,
    sprintContactFrames, sprintReferenceFps, sprintReferenceFirstFrame,
    sprintContactMultiplier, sprintContactStartSpeed, sprintForwardLeanDegrees, idleBlendMultiplier, offGroundBlendSeconds, measuredSprintContacts,
    aerialReferenceFps, aerialReferenceFirstFrame, landingLeadSeconds, landingRecoverySeconds, landingMoveBlendSeconds, landingForwardLeanDegrees,
    useEnvironmentWind, modelFile, height, spawnPosition, cameraDistance, cameraYaw,
    cameraPitch, cameraTargetHeight, cameraFov, wind, windStrength, hairMovementWindInfluence, waistHeight,
    beltParticles);

namespace
{
using namespace EnduranceCharacter;
EnduranceCharacterComponent* activeCharacter = nullptr;
GLFWscrollfun previousScroll = nullptr;
double scrollDelta = 0.0;

void characterScroll(GLFWwindow* window, double x, double y)
{
    if (previousScroll) previousScroll(window, x, y);
    if (activeCharacter && (!ImGui::GetCurrentContext() || !ImGui::GetIO().WantCaptureMouse))
        scrollDelta += y;
}

bool finite(float x)
{
    std::uint32_t bits;
    std::memcpy(&bits, &x, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
float safe(float x, float fallback, float lo, float hi)
{ return finite(x) ? std::clamp(x, lo, hi) : fallback; }
bool finite(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }

std::string resourcePath(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');
    if (std::filesystem::exists(path)) return path;
    if (path.rfind("../", 0) == 0 && std::filesystem::exists(path.substr(3))) return path.substr(3);
    return path;
}

int boneIndex(const Skeleton& skeleton, const char* name)
{
    for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
        if (skeleton.bones[i].name == name) return static_cast<int>(i);
    return -1;
}
}

struct EnduranceCharacterComponent::Impl
{
    struct ClothPart
    {
        std::size_t shape = 0, particles = 0;
        Part part = Part::Unknown;
        std::unique_ptr<Ge::SkinnedCloth> simulation;
        bool drawingCloth = false;
    };
    struct HairResult
    {
        bool valid = false;
        std::uint64_t epoch = 0;
        std::vector<glm::mat4> pose;
        glm::mat4 baseHead{1.0f};
        double milliseconds = 0.0;
        float lengthError = 0.0f;
    };
    struct Motion
    {
        std::mutex mutex;
        EnduranceCharacter::Locomotion controller;
        EnduranceCharacter::LocomotionInput input;
        EnduranceCharacter::LocomotionState previous, published;
        EnduranceCharacter::LocomotionSettings settings;
        glm::vec3 resetPosition{0.0f}, cameraOffset{0.0f, 0.0f, 3.0f};
        glm::vec3 resetForward{0, 0, 1};
        glm::quat cameraRotation{1.0f, 0.0f, 0.0f, 0.0f}, checkedCameraRotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::quat previousCameraRotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 previousCameraOrigin{0.0f};
        float cameraHeight = 1.30f, cameraClearance = 3.0f, stepSeconds = 1.0f / 60.0f;
        float checkedCameraHeight = 1.30f, previousCameraHeight = 1.30f;
        float coverageSeconds = 0.0f;
        bool terrainGate = false;
        bool cameraChecked = false;
        std::uint64_t resetRevision = 0;
        bool enabled = false, reset = false, findGround = true;
        bool frozen = false, launchPending = false;
        glm::vec3 launchVelocity{0}, publishedLaunchVelocity{0};
        std::chrono::steady_clock::time_point publishedAt = std::chrono::steady_clock::now();
    };
    const ptrClass* pc = nullptr;
    Ge::ShapeBufferSkeleton* buffer = nullptr;
    Ge::SkinnedTransform* skeleton = nullptr;
    std::unique_ptr<Ge::Empty> root, visual, pivot;
    std::unique_ptr<Ge::CameraRelativeModelFrame> relativeFrame;
    std::shared_ptr<Motion> motion;
    Ge::CharacterTaskToken motionTask;
    EnduranceCharacter::CharacterAnimation animation;
    EnduranceCharacter::LocomotionPose locomotionPose;
    EnduranceCharacter::CharacterRecovery recovery;
    EnduranceCharacter::RagdollPose ragdoll;
    glm::vec3 ragdollImpulse{0};
    glm::vec3 sampledLaunchImpulse{0};
    std::uint64_t seenLaunch = 0;
    bool ragdollLaunchPending = false;
    float ragdollBlend = 0, shockGrace = 0;
    float ragdollRecoveryDuration = .45f;
    bool ragdollRecovering = false;
    std::unique_ptr<EnduranceFootstepParticles> footsteps;
    std::unique_ptr<EnduranceCharacterAudio::Player> audio;
    std::unique_ptr<EnduranceSpeedTrail> speedTrail;
    FootstepScrapeEmitter footstepScrapes;
    bool footstepSampleRequested = false;
    int lastFootstepBiome = -1;
    EnduranceCharacter::LocomotionState displayedMotion;
    EnduranceCharacter::LocomotionInput overrideInput;
    bool hasInputOverride = false;
    bool hasTerrainInterest = false;
    bool hasPoseProbes = false;
    bool wasSpawnPending = true;
    double poseSeconds = -1.0;
    glm::vec3 poseProbeReferencePosition{0.0f};
    float displayedCameraDistance = 3.0f, displayedFov = 55.0f;
    float displayedCameraYaw = 180.0f, displayedCameraPitch = -8.0f;
    float visualYaw = 0.0f, gripYawOffset = 0.0f;
    Ge::Camera* camera = nullptr;
    std::vector<Ge::Model*> models;
    std::vector<Ge::Materials*> materials;
    std::map<std::string, Ge::Textures*> textures;
    std::vector<Ge::GraphiquePipeline*> pipelines;
    Ge::GraphiquePipeline *jade = nullptr, *face = nullptr, *eyes = nullptr;
    Ge::GraphiquePipeline *fabric = nullptr, *cloth = nullptr, *skinShadow = nullptr, *clothShadow = nullptr;
    std::unique_ptr<ThreadPool> workers;
    std::shared_ptr<EnduranceCharacter::Pose> hair;
    std::future<HairResult> hairJob;
    HairResult lastHair;
    std::vector<std::size_t> hairIndices;
    std::vector<glm::mat4> basePose, composedPose;
    EnduranceCharacter::BodyColliders bodyColliders;
    bool hasBasePoseOverride = false;
    std::vector<ClothPart> clothes;
    EnduranceCharacter::Normalization normalization;
    EnduranceCharacter::AttachmentLayout attachments;
    std::vector<EnduranceCharacter::Part> parts;
    std::string error, warning;
    int head = -1;
    glm::vec3 speedTrailHeadOffset{0.0f};
    EnduranceCharacter::SpeedTrailEmitter speedTrailEmitter;
    std::uint64_t epoch = 1;
    double seconds = 0.0, hairSeconds = 0.0;
    std::size_t hairBones = 0;
    bool registered = false, hairReset = true, wasHairEnabled = true, wasClothEnabled = true;
    float elapsedHair = 0.0f;
};

EnduranceCharacterComponent::EnduranceCharacterComponent() : m(std::make_unique<Impl>()) {}
EnduranceCharacterComponent::~EnduranceCharacterComponent() { stop(); }
bool EnduranceCharacterComponent::ready() const { return m->registered; }
const std::string& EnduranceCharacterComponent::error() const { return m->error; }
std::size_t EnduranceCharacterComponent::meshCount() const { return m->models.size(); }
std::size_t EnduranceCharacterComponent::hairBoneCount() const { return m->hairBones; }
float EnduranceCharacterComponent::importedBodyHeight() const { return m->normalization.bodyHeight; }
Ge::CameraRelativeModelFrame::Stats EnduranceCharacterComponent::precisionDiagnostics() const
{ return m->relativeFrame ? m->relativeFrame->stats() : Ge::CameraRelativeModelFrame::Stats{}; }
std::size_t EnduranceCharacterComponent::clothParticleCount() const
{
    std::size_t n = 0;
    for (const auto& c : m->clothes) n += c.particles;
    return n;
}
std::size_t EnduranceCharacterComponent::readyClothCount() const
{
    std::size_t n = 0;
    for (const auto& c : m->clothes) if (c.simulation->outputReady()) ++n;
    return n;
}

void EnduranceCharacterComponent::start()
{
    stop();
    if (!enabled) return;
    if (activeCharacter) { m->error = "Only one ENDURANCE character camera may own this scene."; return; }
    Endurance::sceneCameraEffects().clear();
    m->pc = Ge::Engine::getPtrClassAddr();
    if (!m->pc || !m->pc->gdm || !m->pc->modelManager || !m->pc->skinnedTransformManager)
    { m->error = "Character requires an initialized renderer."; return; }
    auto fail = [&](const std::string& message)
    {
        stop(); m->error = message;
        Ge::Debug::Warn("ENDURANCE character: %s", message.c_str());
    };
    try
    {
        const std::string path = resourcePath(modelFile);
        if (!std::filesystem::exists(path)) { fail("Character FBX does not exist: " + path); return; }
        m->buffer = m->pc->modelManager->allocateFBXBufferBones(path.c_str());
        if (!m->buffer || m->buffer->getSkeleton().bones.empty() || m->buffer->getShapes().empty())
        { fail("Character FBX has no usable skinned meshes."); return; }
        const auto& shapes = m->buffer->getShapes();
        const auto& metadata = m->buffer->getMeshMetadata();
        if (metadata.size() != shapes.size()) { fail("Character FBX material metadata is incomplete."); return; }
        std::vector<AssetMeshView> meshViews;
        for (std::size_t i = 0; i < shapes.size(); ++i)
        {
            m->parts.push_back(classify(metadata[i].meshName, metadata[i].materialName));
            meshViews.push_back({m->parts.back(), &shapes[i]->getVertices()});
        }
        height = safe(height, 1.7f, .3f, 5.0f);
        m->normalization = normalizeCharacter(meshViews, m->buffer->getSkeleton().bindTransform, height);
        if (!m->normalization.valid) { fail(m->normalization.error); return; }
        AttachmentSettings maskSettings;
        maskSettings.waistHeightMetres = waistHeight;
        m->attachments = attachmentLayout(meshViews, m->normalization, maskSettings);

        m->root = std::make_unique<Ge::Empty>();
        m->root->setName("ENDURANCE Character Root");
        m->root->setPosition({spawnPosition[0], spawnPosition[1], spawnPosition[2]});
        m->visual = std::make_unique<Ge::Empty>();
        m->visual->setName("ENDURANCE Character Facing");
        m->visual->setParent(m->root.get());
        // setParent preserves world position; the facing pivot belongs at the
        // root even when spawning/restarting far from the world origin.
        m->visual->setLocalPosition(glm::vec3(0.0f));
        m->skeleton = m->pc->skinnedTransformManager->createSkinnedTransform(m->buffer, m->models, "ENDURANCE Character");
        if (!m->skeleton || m->models.size() != shapes.size()) { fail("Failed to create shared character skeleton."); return; }
        m->skeleton->setParent(m->visual.get());
        const Transform normalized = m->skeleton->decomposeMatrix(m->normalization.meshToCharacter);
        m->skeleton->setLocalPosition(normalized.position);
        m->skeleton->setLocalRotation(normalized.rotation);
        m->skeleton->setLocalScale(normalized.scale);
        m->hair = std::make_shared<EnduranceCharacter::Pose>();
        if (!m->hair->bind(m->buffer->getSkeleton())) { fail("Cannot initialize the character's hair skeleton."); return; }
        m->basePose = m->hair->relaxedPose();
        m->composedPose.reserve(m->basePose.size());
        m->bodyColliders.bind(m->buffer->getSkeleton(), m->normalization.heightMetres);
        if (!m->buffer->loadAnimation(path.c_str()) ||
            !m->animation.bind(m->buffer->getSkeleton(), m->buffer->getAnimations()))
        { fail("Character FBX has no usable authored animation clips."); return; }
        for (const auto& clip : m->animation.missingClips())
            m->warning += "Missing animation: " + clip + "\n";
        LocomotionState idle;
        idle.grounded = true; idle.waitingForCollision = idle.spawnPending = false;
        idle.mode = LocomotionMode::Grounded;
        m->animation.update(idle, 0.0f, true);
        if (!m->animation.pose().empty()) m->basePose = m->animation.pose();
        if (!m->locomotionPose.bind(m->buffer->getSkeleton()))
        { fail("Cannot initialize additive foot IK."); return; }
        if (!m->ragdoll.bind(m->buffer->getSkeleton()))
        { fail("Cannot initialize airborne articulated pose."); return; }
        m->hairBones = m->hair->simulatedBoneCount();
        m->head = boneIndex(m->buffer->getSkeleton(), "J_Bip_C_Head");
        const int hips = boneIndex(m->buffer->getSkeleton(), "J_Bip_C_Hips");
        if (m->head >= 0 && hips >= 0)
        {
            // The VRM head joint sits below the cranium. Cache its interior
            // center in bone-local space, matching the existing hair envelope.
            const auto& bones = m->buffer->getSkeleton().bones;
            const glm::mat4& headBind = bones[m->head].bindPose;
            const glm::vec3 center = glm::vec3(headBind[3]) +
                .20f * (glm::vec3(headBind[3]) - glm::vec3(bones[hips].bindPose[3]));
            m->speedTrailHeadOffset = glm::vec3(glm::inverse(headBind) * glm::vec4(center, 1));
        }
        for (std::size_t i = 0; i < m->buffer->getSkeleton().bones.size(); ++i)
            if (m->buffer->getSkeleton().bones[i].name.find("J_Sec_Hair") != std::string::npos)
                m->hairIndices.push_back(i);
        m->pc->skinnedTransformManager->applyProceduralGlobalPose(m->skeleton, m->basePose);

        if (preciseRendering)
        {
            m->relativeFrame = std::make_unique<Ge::CameraRelativeModelFrame>();
            if (!m->relativeFrame->initialize(m->pc, m->skeleton, m->root.get()))
            { fail("Cannot initialize camera-relative character rendering."); return; }
        }

        auto pipeline = [&](const char* fs, const char* vs, bool forward, const std::string& defines = "")
        {
            const std::string relative = m->relativeFrame
                ? (forward ? "#define GE_CAMERA_RELATIVE\n#define GE_RELATIVE_BINDING 9\n"
                           : "#define GE_CAMERA_RELATIVE\n") : "";
            auto* p = m->pc->graphiquePipelineManager->createPipeline(resourcePath(fs), resourcePath(vs), false, true, forward, 2, relative + defines);
            if (p) m->pipelines.push_back(p);
            if (!p || !p->isValid()) throw std::runtime_error(p ? p->getLastError() : "Cannot create character shader.");
            return p;
        };
        const char* jadeFs = "../Asset/Shader/Character/jade.fs.glsl";
        const char* skinnedForward = "../Asset/Shader/forward_transparency_skinned.vs.glsl";
        m->jade = pipeline(jadeFs, skinnedForward, true);
        // Skin uses the same authored crystal controls as hair; only eye/detail
        // surfaces disable facets and scattering to keep their features legible.
        m->face = pipeline(jadeFs, skinnedForward, true);
        m->eyes = pipeline(jadeFs, skinnedForward, true, "#define GE_CHARACTER_FACETS 0.0\n#define GE_CHARACTER_SCATTER 0.0\n");
        m->fabric = pipeline("../Asset/Shader/Character/fabric.fs.glsl", "../Asset/Shader/opaque_skinned.vs.glsl", false);
        m->cloth = pipeline("../Asset/Shader/Character/fabric.fs.glsl", "../Asset/Shader/opaque_cloth.vs.glsl", false);
        m->skinShadow = pipeline("../Asset/Shader/shadow.fs.glsl", "../Asset/Shader/opaque_skinned_shadow.vs.glsl", false);
        m->clothShadow = pipeline("../Asset/Shader/shadow.fs.glsl", "../Asset/Shader/opaque_cloth_shadow.vs.glsl", false);
        const auto directory = std::filesystem::path(path).parent_path();
        auto texture = [&](const std::string& filename) -> Ge::Textures*
        {
            if (filename.empty() || filename == "Shader_NoneNormal.png") return nullptr;
            const std::string full = (directory / filename).string();
            const auto found = m->textures.find(full);
            if (found != m->textures.end()) return found->second;
            if (!std::filesystem::exists(full))
            { m->warning += "Missing texture: " + filename + "\n"; return nullptr; }
            auto* t = m->pc->textureManager->createTexture(full.c_str(), true, true);
            if (t) m->textures.emplace(full, t);
            return t;
        };
        for (std::size_t i = 0; i < shapes.size(); ++i)
        {
            const Part part = m->parts[i];
            auto* mat = m->pc->materialManager->createMaterial();
            m->materials.push_back(mat);
            const MaterialFiles files = materialFiles(part, metadata[i].diffuseTexture, metadata[i].normalTexture);
            if (auto* t = texture(files.albedo)) mat->setAlbedoTexture(t);
            if (auto* t = texture(files.normal)) mat->setNormalTexture(t);
            mat->setColor(glm::vec4(1.0f));
            mat->setMetallic(part == Part::Hair ? 1.0f : 0.0f);
            mat->setEmission(0.0f);
            mat->setNormal(isClothing(part) ? .55f : .35f);
            mat->setRoughness(isClothing(part) ? .85f : part == Part::Hair ? .34f : part == Part::Iris ? .18f : .36f);
            const bool detail = part == Part::Iris || part == Part::EyeWhite || part == Part::EyeHighlight || part == Part::FaceDetail || part == Part::Mouth;
            if (detail) mat->setNormal(0.0f);
            if (part == Part::FaceDetail) mat->setRoughness(.55f);
            mat->setPipeline(isClothing(part) ? m->fabric : detail ? m->eyes : part == Part::Skin ? m->face : m->jade);
            mat->setDepthWrite(true);
            m->pc->skinnedTransformManager->setupMaterials(m->skeleton, mat);
            if (m->relativeFrame) m->relativeFrame->attach(*mat);
            mat->setShadowPipeline(m->skinShadow);
            // Tiny floating eye decals must not shadow the face or neighbouring eye layers.
            mat->setCastShadow(!detail);
            m->models[i]->setName(metadata[i].meshName + " [" + partName(part) + "]");
            m->models[i]->setImmutableShadowContent(false);
            m->models[i]->setMaterial(mat);
        }

        m->workers = std::make_unique<ThreadPool>(2);
        for (std::size_t i = 0; i < shapes.size(); ++i)
        {
            const Part part = m->parts[i];
            // The dress follows its authored skinning. Only the belt ends
            // allocate a cloth solver; its waist remains pinned to the bones.
            if (part != Part::Belt) continue;
            ClothBuildSettings build;
            build.maxParticles = std::clamp(beltParticles, 64u, 2400u);
            const auto pins = attachmentMask(part, shapes[i]->getVertices(), m->normalization.meshToCharacter, m->attachments);
            auto mesh = Ge::SkinnedClothMesh::build(m->buffer, pins, build, {i});
            if (!mesh) { fail("Cannot build cloth attachments for " + metadata[i].meshName); return; }
            Impl::ClothPart c;
            c.shape = i; c.part = part; c.particles = mesh->topology()->particleCount();
            c.simulation = std::make_unique<Ge::SkinnedCloth>();
            ClothSettings settings;
            settings.density = .65f;
            settings.bendCompliance = .0005f;
            settings.collisionThickness = .008f / (std::max)(normalized.scale.x, .0001f);
            // Solver speed, like thickness, is in topology units before scale.
            settings.maxSpeed = 1000.0f / (std::max)(normalized.scale.x, .0001f);
            settings.selfCollision = false;
            if (!c.simulation->bind(mesh, m->skeleton, settings)) { fail("Cannot bind character cloth."); return; }
            c.simulation->setActorLocalSimulation(true);
            c.simulation->setActorLocalColliders(bool(m->relativeFrame));
            c.simulation->setAutomaticTeleportReset(false);
            if (!c.simulation->startAsync(m->workers.get())) { fail("Cannot schedule character cloth on CPU workers."); return; }
            m->clothes.push_back(std::move(c));
        }
        m->pivot = std::make_unique<Ge::Empty>();
        m->pivot->setName("ENDURANCE Camera Pivot");
        m->pivot->setParent(m->root.get());
        m->pivot->setLocalScale(glm::vec3(1.0f));
        m->camera = m->pc->cameraManager->createCamera("ENDURANCE Third Person", -100);
        m->camera->setParent(m->pivot.get());
        m->camera->setLocalRotation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        m->camera->setLocalScale(glm::vec3(1.0f));
        m->camera->setNear(.04f);
        m->camera->setFar(100000.0f);
        m->camera->setFirstShadowCascadeDistance(16.0f);
        m->displayedCameraDistance = cameraDistance;
        m->displayedFov = cameraFov;
        m->displayedCameraYaw = cameraYaw;
        m->displayedCameraPitch = cameraPitch;
        if (m->pc->physicsEngine)
        {
            m->motion = std::make_shared<Impl::Motion>();
            auto motion = m->motion;
            motion->settings.height = height;
            motion->settings.radius = .22f * height / 1.70f;
            motion->settings.maximumRunSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
            motion->settings.accelerationSeconds = safe(accelerationSeconds, 15.0f, .1f, 60.0f);
            motion->settings.facingResponse = safe(facingResponse, 12.0f, 1.0f, 40.0f);
            motion->settings.jumpHeight = safe(jumpHeight, 20.0f, 0.0f, 100.0f);
            motion->settings.airTurnRateDegrees = safe(airTurnRateDegrees, 45.0f, 0.0f, 90.0f);
            motion->settings.airTurnAcceleration = safe(airTurnAcceleration, 18.0f, 0.0f, 60.0f);
            motion->settings.groundSupportMargin = safe(groundSupportMargin, .08f, 0.0f, .12f);
            motion->settings.groundSnap = safe(groundSnap, .28f, .02f, .50f);
            motion->controller.settings = motion->settings;
            motion->controller.reset({spawnPosition[0], spawnPosition[1], spawnPosition[2]});
            motion->previous = motion->published = motion->controller.state();
            motion->input.collisionReady = !ProceduralTerrainComponent::active();
            motion->enabled = movementEnabled;
            // Capture only owned CPU state. Removal invalidates the token at
            // once; queued/in-flight callbacks never retain this component.
            m->motionTask = m->pc->physicsEngine->addCharacterTask(
                [motion](float dt, Ge::CharacterSurfaceQuery& query)
                {
                    LocomotionInput input;
                    LocomotionSettings settings;
                    glm::vec3 cameraOffset, resetPosition, resetForward, launchVelocity(0);
                    glm::vec3 previousCameraOrigin;
                    glm::quat cameraRotation, previousCameraRotation;
                    float cameraHeight;
                    std::uint64_t resetRevision;
                    bool enabled, reset, findGround, cameraChecked, frozen, launch;
                    {
                        std::lock_guard<std::mutex> guard(motion->mutex);
                        input = motion->input;
                        if (motion->terrainGate)
                        {
                            input.collisionReady &= motion->coverageSeconds >= dt;
                            motion->coverageSeconds = (std::max)(0.0f, motion->coverageSeconds - dt);
                        }
                        motion->input.movePressed = motion->input.jumpPressed = motion->input.releasePressed = false;
                        settings = motion->settings;
                        enabled = motion->enabled; reset = motion->reset;
                        frozen = motion->frozen;
                        launch = motion->launchPending && enabled && !frozen && !reset && input.collisionReady;
                        if (launch) { launchVelocity = motion->launchVelocity; motion->launchPending = false; }
                        resetPosition = motion->resetPosition; findGround = motion->findGround;
                        resetForward = motion->resetForward;
                        resetRevision = motion->resetRevision;
                        motion->reset = false;
                        cameraOffset = motion->cameraOffset; cameraHeight = motion->cameraHeight;
                        cameraRotation = motion->cameraRotation;
                        previousCameraRotation = motion->checkedCameraRotation;
                        previousCameraOrigin = motion->previousCameraOrigin;
                        cameraChecked = motion->cameraChecked;
                    }
                    motion->controller.settings = settings;
                    const bool wasSpawnPending = motion->controller.state().spawnPending;
                    if (reset) motion->controller.reset(resetPosition, glm::vec3(0.0f), findGround, resetForward);
                    const bool launched = launch && motion->controller.launch(launchVelocity);
                    if (motion->controller.state().externallyLaunched)
                    {
                        input.wishMove = glm::vec3(0);
                        input.movePressed = input.jumpPressed = input.grabHeld = input.releasePressed = input.aiming = false;
                        input.usePoseFootProbes = false;
                    }
                    if (enabled && !frozen) motion->controller.step(dt, input, query);
                    const auto state = motion->controller.state();
                    const bool relocated = reset || (wasSpawnPending && !state.spawnPending);
                    float clearance = glm::length(cameraOffset);
                    const glm::vec3 origin = state.position + glm::vec3(0.0f, cameraHeight, 0.0f);
                    Ge::SurfaceHit obstruction;
                    const glm::vec3 sphereFeet(0.0f, -.14f, 0.0f);
                    if (enabled && query.sweepCapsule(origin + sphereFeet, origin + cameraOffset + sphereFeet,
                        .14f, .28f, obstruction))
                        clearance = (std::max)(.12f, clearance * obstruction.fraction - .04f);
                    if (enabled && cameraChecked && !relocated)
                    {
                        // Cover the whole swept camera arm, including shorter
                        // radii used while zooming back out. Inflated radial
                        // samples enclose every intermediate orbit, not just
                        // the outer arc where an inner pillar could be missed.
                        const float angle = 2.0f * std::acos(std::clamp(
                            std::abs(glm::dot(previousCameraRotation, cameraRotation)), 0.0f, 1.0f));
                        for (unsigned attempt = 0; attempt < 6; ++attempt)
                        {
                            // Refine fast travel/turns before inflating probes:
                            // an oversized pivot sphere would falsely retract
                            // the camera while the capsule slides beside a wall.
                            const unsigned intervals = std::clamp(static_cast<unsigned>(std::ceil(
                                (glm::length(origin - previousCameraOrigin) + clearance * angle) / .07f)), 4u, 24u);
                            const float radius = .14f + 2.0f * clearance * std::sin(angle / (4.0f * intervals)) +
                                glm::length(origin - previousCameraOrigin) / (2.0f * intervals);
                            const glm::vec3 feet(0, -radius, 0);
                            bool blocked = false;
                            for (unsigned sample = 0; sample <= intervals; ++sample)
                            {
                                const float t = float(sample) / intervals;
                                const glm::vec3 from = glm::mix(previousCameraOrigin, origin, t);
                                const glm::quat rotation = glm::normalize(glm::slerp(previousCameraRotation, cameraRotation, t));
                                const glm::vec3 to = from + rotation * glm::vec3(0, 0, clearance);
                                if (query.sweepCapsule(from + feet, to + feet, radius, 2 * radius, obstruction))
                                { blocked = true; break; }
                            }
                            if (!blocked) break;
                            clearance = attempt == 5 ? .12f : (std::max)(.12f, clearance * .60f);
                        }
                    }
                    {
                        std::lock_guard<std::mutex> guard(motion->mutex);
                        if (resetRevision != motion->resetRevision) return;
                        if (launched) motion->publishedLaunchVelocity = launchVelocity;
                        motion->previous = relocated || launched ? state : motion->published;
                        motion->published = state;
                        motion->cameraClearance = clearance;
                        motion->previousCameraRotation = relocated || !cameraChecked ? cameraRotation : previousCameraRotation;
                        motion->previousCameraHeight = relocated || !cameraChecked ? cameraHeight : motion->checkedCameraHeight;
                        motion->checkedCameraRotation = cameraRotation;
                        motion->checkedCameraHeight = cameraHeight;
                        motion->previousCameraOrigin = origin;
                        motion->cameraChecked = enabled;
                        motion->stepSeconds = dt;
                        motion->publishedAt = std::chrono::steady_clock::now();
                    }
                });
        }
        if (!m->pc->skinnedTransformManager->registerPostPoseCallback(m->skeleton, this,
            [this](float dt) { afterPose(dt); })) { fail("Cannot register character pose composition."); return; }
        m->registered = true;
        activeCharacter = this;
        Endurance::sceneCharacterHazards().setEnabled(movementEnabled && failureEnabled);
        scrollDelta = 0.0;
        previousScroll = glfwSetScrollCallback(m->pc->gdm->str_window, characterScroll);
        update();
        Ge::Debug::Info("ENDURANCE character: %u meshes, %u bones, %.3fm authored -> %.3fm, %u cloth particles",
            static_cast<unsigned>(meshCount()), static_cast<unsigned>(m->buffer->getSkeleton().bones.size()),
            importedBodyHeight(), height, static_cast<unsigned>(clothParticleCount()));
    }
    catch (const std::exception& e) { fail(e.what()); }
}

void EnduranceCharacterComponent::stop()
{
    if (!m) return;
    if (m->motionTask && m->pc && m->pc->physicsEngine)
        m->pc->physicsEngine->removeCharacterTask(m->motionTask);
    m->motionTask.reset();
    m->audio.reset();
    m->footsteps.reset();
    m->speedTrail.reset();
    m->relativeFrame.reset();
    if (m->footstepSampleRequested) EnduranceAtmosphereComponent::clearFootstepBiomeSample();
    if (m->motion && ProceduralTerrainComponent::active())
        ProceduralTerrainComponent::active()->clearCollisionInterest();
    if (activeCharacter == this)
    {
        Endurance::sceneCameraEffects().clear();
        Endurance::sceneCharacterHazards().setEnabled(false);
        if (m->pc && m->pc->postProcess) m->pc->postProcess->setScreenFade(0);
        if (m->pc && m->pc->gdm && m->pc->gdm->str_window)
            glfwSetScrollCallback(m->pc->gdm->str_window, previousScroll);
        activeCharacter = nullptr; previousScroll = nullptr; scrollDelta = 0.0;
    }
    if (m->pc && m->skeleton)
        m->pc->skinnedTransformManager->unregisterPostPoseCallback(m->skeleton, this);
    // No worker may retain a solver, asset or scene object after destruction.
    m->clothes.clear();
    if (m->hairJob.valid()) m->hairJob.wait();
    m->workers.reset();
    if (m->pc)
    {
        if (m->camera) { m->camera->setParent(nullptr); m->pc->cameraManager->releaseCamera(m->camera); }
        for (auto* model : m->models)
        { model->setParent(nullptr); m->pc->modelManager->destroyModel(model); }
        if (m->skeleton)
        { m->skeleton->setParent(nullptr); m->pc->skinnedTransformManager->destroySkinnedTransform(m->skeleton); }
        for (auto* material : m->materials) m->pc->materialManager->destroyMaterial(material);
        if (m->buffer) m->pc->modelManager->destroyBuffer(m->buffer);
        for (const auto& texture : m->textures) m->pc->textureManager->destroyTexture(texture.second);
        for (auto* pipeline : m->pipelines) m->pc->graphiquePipelineManager->destroyPipeline(pipeline);
    }
    if (m->pivot) m->pivot->setParent(nullptr);
    if (m->visual) m->visual->setParent(nullptr);
    m = std::make_unique<Impl>();
}

void EnduranceCharacterComponent::setRootPosition(const glm::vec3& position, bool teleport)
{
    setRootPositionD(glm::dvec3(position), teleport);
}

void EnduranceCharacterComponent::setRootPositionD(const glm::dvec3& precisePosition, bool teleport)
{
    const glm::vec3 position(precisePosition);
    if (!finite(position)) return;
    if (teleport && activeCharacter == this) Endurance::sceneCameraEffects().clear();
    m->gripYawOffset = 0.0f;
    if (m->audio) m->audio->reset();
    if (m->footsteps) m->footsteps->clear();
    if (m->speedTrail) m->speedTrail->clear();
    m->speedTrailEmitter.reset();
    m->footstepScrapes.reset();
    if (m->footstepSampleRequested) EnduranceAtmosphereComponent::clearFootstepBiomeSample();
    m->footstepSampleRequested = false;
    m->lastFootstepBiome = -1;
    spawnPosition = {{position.x, position.y, position.z}};
    if (m->root) m->root->setPosition(position);
    if (m->relativeFrame) m->relativeFrame->setAnchorPosition(precisePosition);
    if (m->motion)
    {
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        m->motion->resetPosition = position;
        m->motion->resetForward = m->displayedMotion.forward;
        m->motion->findGround = false;
        m->motion->reset = true;
        m->motion->launchPending = false;
        m->motion->publishedLaunchVelocity = glm::vec3(0);
        ++m->motion->resetRevision;
        m->motion->cameraChecked = false;
        const bool terrain = movementEnabled && ProceduralTerrainComponent::active();
        m->motion->terrainGate = terrain;
        m->motion->coverageSeconds = 0.0f;
        m->motion->input.collisionReady = !terrain;
        m->motion->input.movePressed = m->motion->input.jumpPressed = m->motion->input.releasePressed = false;
        m->motion->input.usePoseFootProbes = false;
        m->motion->published = {};
        m->motion->published.position = position;
        m->motion->published.forward = m->motion->resetForward;
        m->motion->published.spawnPending = false;
        m->motion->published.waitingForCollision = terrain;
        m->motion->published.mode = terrain ? LocomotionMode::WaitingForCollision : LocomotionMode::Airborne;
        m->motion->previous = m->motion->published;
    }
    if (teleport)
    {
        m->ragdoll.reset();
        m->ragdollLaunchPending = m->ragdollRecovering = false;
        m->ragdollBlend = 0;
        m->seenLaunch = 0;
        if (activeCharacter == this) Endurance::sceneCharacterHazards().clearPending();
        m->animation.reset();
        m->locomotionPose.reset();
        m->hasPoseProbes = false;
        m->poseSeconds = -1.0;
        resetSecondaryMotion();
    }
}

void EnduranceCharacterComponent::setMovementInputOverride(const LocomotionInput& input)
{
    m->overrideInput = input;
    m->hasInputOverride = true;
}

void EnduranceCharacterComponent::clearMovementInputOverride() { m->hasInputOverride = false; }

LocomotionState EnduranceCharacterComponent::locomotionState() const
{
    if (!m->motion) return {};
    std::lock_guard<std::mutex> guard(m->motion->mutex);
    return m->motion->published;
}

LocomotionPoseDiagnostics EnduranceCharacterComponent::locomotionPoseDiagnostics() const
{ return m->locomotionPose.diagnostics(); }

CharacterAnimationDiagnostics EnduranceCharacterComponent::animationDiagnostics() const
{ return m->animation.diagnostics(); }

FootstepParticleDiagnostics EnduranceCharacterComponent::footstepDiagnostics() const
{ return m->footsteps ? m->footsteps->diagnostics() : FootstepParticleDiagnostics{}; }
EnduranceCharacterAudio::Diagnostics EnduranceCharacterComponent::audioDiagnostics() const
{ return m->audio ? m->audio->diagnostics() : EnduranceCharacterAudio::Diagnostics{}; }

EnduranceSpeedTrail::Stats EnduranceCharacterComponent::speedTrailDiagnostics() const
{ return m->speedTrail ? m->speedTrail->stats() : EnduranceSpeedTrail::Stats{}; }

bool EnduranceCharacterComponent::setBasePose(const std::vector<glm::mat4>& pose)
{
    if (!m->skeleton || pose.size() != m->basePose.size()) return false;
    for (const auto& matrix : pose)
    {
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
            if (!finite(matrix[c][r])) return false;
        const float determinant = glm::determinant(matrix);
        if (!finite(determinant) || std::abs(determinant) < 1.0e-10f) return false;
    }
    m->basePose = pose;
    m->hasBasePoseOverride = true;
    return true;
}

void EnduranceCharacterComponent::clearBasePoseOverride()
{
    m->hasBasePoseOverride = false;
}

void EnduranceCharacterComponent::resetSecondaryMotion()
{
    ++m->epoch;
    m->hairReset = true;
    m->lastHair.valid = false;
    for (auto& c : m->clothes) c.simulation->reset();
}

void EnduranceCharacterComponent::updateRecovery(float dt, LocomotionState& state)
{
    auto& hazards = Endurance::sceneCharacterHazards();
    const bool active = movementEnabled && failureEnabled && bool(m->motion);
    hazards.setEnabled(active);
    if (!active)
    {
        m->recovery.reset();
        m->ragdoll.reset();
        m->ragdollLaunchPending = m->ragdollRecovering = false;
        if (m->pc->postProcess) m->pc->postProcess->setScreenFade(0);
        return;
    }
    hazards.advance(dt);
    m->shockGrace = (std::max)(0.0f, m->shockGrace - dt);
    const float radius = .22f * height / 1.70f;
    const auto rewindUnsafe = [&]()
    {
        // A newly landed meteor can invalidate yesterday's safe footprint.
        // Only previously validated points are candidates; never invent ground.
        while (m->recovery.hasCheckpoint() &&
            hazards.isUnsafe(m->recovery.checkpoint().position, radius, height) &&
            m->recovery.rewindCheckpoint()) {}
    };
    rewindUnsafe();
    auto* terrain = ProceduralTerrainComponent::active();
    const bool placed = !state.spawnPending && finite(state.position);
    const bool dry = !terrain || state.position.y > terrain->seaLevel + .05f;
    const bool supported = placed && state.grounded && !state.waitingForCollision &&
        state.support.anchor.id && state.support.kind == Ge::SurfaceKind::ProceduralTerrain &&
        state.support.normal.y >= std::cos(glm::radians(58.0f));
    RecoveryObservation observation;
    observation.position = glm::dvec3(state.position);
    observation.forward = state.forward;
    observation.simulationSeconds = state.seconds;
    observation.checkpointAllowed = supported && dry && !state.externallyLaunched &&
        !hazards.isUnsafe(observation.position, radius, height);
    // Waist immersion avoids failing on a toe grazing the sea surface.
    observation.drowned = placed && terrain && state.position.y + height * .45f < terrain->seaLevel;
    observation.terrainReady = supported && dry;
    observation.paused = dt <= 0;
    m->recovery.settings.checkpointHoldSeconds = checkpointDelay;
    m->recovery.settings.fadeOutSeconds = failureFadeOut;
    m->recovery.settings.fadeInSeconds = failureFadeIn;
    m->recovery.update(dt, observation);

    Endurance::CharacterHazard hit;
    glm::vec3 impulse(0);
    while (hazards.take(hit))
    {
        if (m->recovery.invulnerable() || !placed) continue;
        const auto response = Endurance::evaluateHazard(hit, observation.position, radius, height);
        if (response.response == Endurance::CharacterHazardResponseKind::Fatal)
        {
            rewindUnsafe();
            m->recovery.requestFailure(hit.kind == Endurance::CharacterHazardKind::Meteor
                ? FailureReason::Meteor : FailureReason::Colossus);
        }
        else if (response.response == Endurance::CharacterHazardResponseKind::Launch &&
            glm::dot(response.velocity, response.velocity) > glm::dot(impulse, impulse))
            impulse = response.velocity;
    }
    if (!m->recovery.invulnerable() && m->shockGrace <= 0 && glm::dot(impulse, impulse) > 0)
    {
        // One strongest kick per impact batch, not a sum of all six feet.
        // A fast downward fall must still visibly rebound upward.
        impulse.y -= (std::min)(0.0f, state.velocity.y);
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        m->motion->launchVelocity = impulse;
        m->motion->launchPending = true;
        m->shockGrace = .35f;
    }
    if (state.externalLaunchSequence != m->seenLaunch)
    {
        m->seenLaunch = state.externalLaunchSequence;
        if (state.externallyLaunched)
        {
            m->ragdollImpulse = m->sampledLaunchImpulse;
            m->ragdollLaunchPending = true;
            m->ragdollRecovering = false;
            m->ragdollBlend = 0;
            m->locomotionPose.reset();
            m->hasPoseProbes = false;
        }
    }
    RecoveryCheckpoint destination;
    if (m->recovery.consumeRespawn(destination))
    {
        m->displayedMotion.forward = destination.forward;
        setRootPositionD(destination.position, true);
        state = locomotionState();
        m->displayedMotion = state;
        m->visualYaw = std::atan2(destination.forward.x, destination.forward.z);
        m->displayedCameraDistance = .12f;
        m->displayedFov = safe(cameraFov, 55, 25, 90);
    }
    if (m->pc->postProcess) m->pc->postProcess->setScreenFade(m->recovery.fade());
}

void EnduranceCharacterComponent::update()
{
    if (!m->registered)
    {
        if (enabled && m->error.empty()) start();
        return;
    }
    if (!enabled) { stop(); return; }
    const float dt = safe(m->pc->time ? m->pc->time->getDeltaTime() : 0.0f, 0.0f, 0.0f, .1f);
    const bool capture = ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse;
    const bool keyboardCapture = ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureKeyboard;
    if (!capture && m->pc->inputManager->getMouse(GLFW_MOUSE_BUTTON_RIGHT))
    {
        cameraYaw -= static_cast<float>(m->pc->inputManager->axisMouseX()) * .18f;
        cameraPitch -= static_cast<float>(m->pc->inputManager->axisMouseY()) * .18f;
    }
    cameraDistance *= std::exp(static_cast<float>(-scrollDelta) * .12f);
    scrollDelta = 0.0;
    cameraDistance = safe(cameraDistance, 3.0f, .55f, 8.0f);
    cameraPitch = safe(cameraPitch, -8.0f, -75.0f, 65.0f);
    cameraYaw = finite(cameraYaw) ? std::remainder(cameraYaw, 360.0f) : 180.0f;
    const float orbitAlpha = 1.0f - std::exp(-safe(cameraOrbitResponse, 10.0f, 1.0f, 40.0f) * dt);
    m->displayedCameraYaw = std::remainder(m->displayedCameraYaw +
        std::remainder(cameraYaw - m->displayedCameraYaw, 360.0f) * orbitAlpha, 360.0f);
    m->displayedCameraPitch = glm::mix(m->displayedCameraPitch, cameraPitch, orbitAlpha);
    LocomotionInput input;
    glm::vec3 keyboardWish(0.0f);
    auto* controls = m->pc->inputManager;
    const glm::quat orbit(glm::radians(glm::vec3(m->displayedCameraPitch, m->displayedCameraYaw, 0.0f)));
    if (!keyboardCapture)
    {
        const float forward = (controls->getKey(GLFW_KEY_W) || controls->getKey(GLFW_KEY_Z) ? 1.0f : 0.0f)
            - (controls->getKey(GLFW_KEY_S) ? 1.0f : 0.0f);
        const float right = (controls->getKey(GLFW_KEY_D) ? 1.0f : 0.0f)
            - (controls->getKey(GLFW_KEY_A) || controls->getKey(GLFW_KEY_Q) ? 1.0f : 0.0f);
        keyboardWish = glm::vec3(right, 0.0f, -forward);
        input.movePressed = controls->getKeyDown(GLFW_KEY_W) || controls->getKeyDown(GLFW_KEY_Z) ||
            controls->getKeyDown(GLFW_KEY_S) || controls->getKeyDown(GLFW_KEY_D) ||
            controls->getKeyDown(GLFW_KEY_A) || controls->getKeyDown(GLFW_KEY_Q);
        if (glm::length(keyboardWish) > 1.0f) keyboardWish = glm::normalize(keyboardWish);
        input.jumpPressed = m->pc->inputManager->getKeyDown(GLFW_KEY_SPACE);
        input.grabHeld = controls->getKey(GLFW_KEY_E);
        input.releasePressed = m->pc->inputManager->getKeyDown(GLFW_KEY_LEFT_CONTROL);
    }
    input.aiming = !capture && controls->getMouse(GLFW_MOUSE_BUTTON_RIGHT);
    input.aimDirection = orbit * glm::vec3(0.0f, 0.0f, -1.0f);
    if (m->hasInputOverride)
    {
        input = m->overrideInput;
        m->overrideInput.movePressed = m->overrideInput.jumpPressed = m->overrideInput.releasePressed = false;
    }
    float clearance = cameraDistance;
    float checkedCameraHeight = safe(cameraTargetHeight, 1.30f, .2f, 3.0f);
    glm::quat checkedCameraRotation = orbit;
    bool cameraChecked = false;
    LocomotionState state;
    if (m->motion)
    {
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        state = m->motion->published;
        m->sampledLaunchImpulse = m->motion->publishedLaunchVelocity;
        m->displayedMotion = state;
        const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - m->motion->publishedAt).count();
        const float alpha = std::clamp(age / (std::max)(m->motion->stepSeconds, .001f), 0.0f, 1.0f);
        m->displayedMotion.position = glm::mix(m->motion->previous.position, state.position, alpha);
        m->displayedMotion.velocity = glm::mix(m->motion->previous.velocity, state.velocity, alpha);
        m->displayedMotion.relativeVelocity = glm::mix(m->motion->previous.relativeVelocity, state.relativeVelocity, alpha);
        if (!m->motion->previous.grounded && !state.grounded &&
            m->motion->previous.jumpSequence == state.jumpSequence)
        {
            m->displayedMotion.airborneSeconds = glm::mix(m->motion->previous.airborneSeconds, state.airborneSeconds, alpha);
            m->displayedMotion.fallDistance = glm::mix(m->motion->previous.fallDistance, state.fallDistance, alpha);
        }
        const glm::vec3 facing = glm::mix(m->motion->previous.forward, state.forward, alpha);
        if (glm::dot(facing, facing) > 1e-6f) m->displayedMotion.forward = glm::normalize(facing);
        m->displayedMotion.seconds = m->motion->previous.seconds +
            (state.seconds - m->motion->previous.seconds) * alpha;
        clearance = m->motion->cameraClearance;
        checkedCameraRotation = glm::normalize(glm::slerp(m->motion->previousCameraRotation,
            m->motion->checkedCameraRotation, alpha));
        checkedCameraHeight = glm::mix(m->motion->previousCameraHeight, m->motion->checkedCameraHeight, alpha);
        cameraChecked = m->motion->cameraChecked;
    }
    updateRecovery(dt, state);
    // Compile and allocate once while entering gameplay, never on an individual
    // foot impact. A failed initialization remains visible in the inspector.
    if (speedTrail && movementEnabled)
    {
        // Prepare the small fixed buffer and cached pipeline before the first
        // sprint. Initialization alone does not register a render callback.
        if (!m->speedTrail)
        {
            m->speedTrail = std::make_unique<EnduranceSpeedTrail>();
            m->speedTrail->initialize(m->pc, m->relativeFrame.get());
        }
    }
    else
    {
        if (m->speedTrail) m->speedTrail->clear();
        m->speedTrailEmitter.reset();
    }
    if (characterAudio && movementEnabled)
    {
        if (!m->audio) m->audio = std::make_unique<EnduranceCharacterAudio::Player>(resourcePath(soundEffectRoot));
        m->audio->settings = {characterVolume, footstepVolume, characterVoiceVolume};
    }
    else m->audio.reset();
    if ((footstepParticles || characterAudio) && movementEnabled)
    {
        if (footstepParticles && !m->footsteps)
        {
            m->footsteps = std::make_unique<EnduranceFootstepParticles>();
            m->footsteps->initialize(m->pc);
        }
        if (!footstepParticles && m->footsteps) m->footsteps->clear();
        if (footstepBiomeOverride < 0 && !state.spawnPending)
        {
            EnduranceAtmosphereComponent::requestFootstepBiomeSample({state.position.x, state.position.z});
            m->footstepSampleRequested = true;
        }
    }
    else
    {
        if (m->footsteps) m->footsteps->clear();
        m->footstepScrapes.reset();
    }
    if (((!footstepParticles && !characterAudio) || !movementEnabled || footstepBiomeOverride >= 0) && m->footstepSampleRequested)
    {
        EnduranceAtmosphereComponent::clearFootstepBiomeSample();
        m->footstepSampleRequested = false;
    }
    bool terrainGate = false;
    if (!movementEnabled && m->hasTerrainInterest)
    {
        if (auto* terrain = ProceduralTerrainComponent::active()) terrain->clearCollisionInterest();
        m->hasTerrainInterest = false;
    }
    if (movementEnabled && m->motion)
    {
        if (m->wasSpawnPending && !state.spawnPending)
        {
            // Discovering terrain far above/below the authored origin is a
            // placement, not a high-speed move through the intervening space.
            m->displayedMotion.position = state.position;
            m->displayedMotion.seconds = state.seconds;
            m->animation.reset();
            if (m->audio) m->audio->reset();
            m->locomotionPose.reset();
            m->poseSeconds = -1.0;
            m->hasPoseProbes = false;
            if (m->footsteps) m->footsteps->clear();
            if (m->speedTrail) m->speedTrail->clear();
            m->speedTrailEmitter.reset();
            m->footstepScrapes.reset();
            EnduranceAtmosphereComponent::clearFootstepBiomeSample();
            m->footstepSampleRequested = false;
            resetSecondaryMotion();
            std::lock_guard<std::mutex> guard(m->motion->mutex);
            m->motion->previous = m->motion->published;
        }
        m->wasSpawnPending = state.spawnPending;
        m->root->setPosition(m->displayedMotion.position);
        // Heading is already damped by locomotion and interpolated alongside
        // the displayed position. Filtering it again adds visible cornering lag.
        const float targetYaw = std::atan2(m->displayedMotion.forward.x, m->displayedMotion.forward.z);
        if (m->displayedMotion.mode == LocomotionMode::Hanging)
        {
            // Grips directly face the wall in physics; retain their visual
            // transition without delaying the already damped running heading.
            const float turn = std::remainder(targetYaw - m->visualYaw, glm::two_pi<float>());
            m->visualYaw += turn * (1.0f - std::exp(-safe(facingResponse, 12.0f, 1.0f, 40.0f) * dt));
            m->gripYawOffset = std::remainder(m->visualYaw - targetYaw, glm::two_pi<float>());
        }
        else
        {
            // Releasing a freshly acquired grip must not discard its remaining
            // visual transition. Decay that residual alone; regular turns still
            // follow the interpolated physical heading without another filter.
            m->gripYawOffset *= std::exp(-safe(facingResponse, 12.0f, 1.0f, 40.0f) * dt);
            m->visualYaw = targetYaw + m->gripYawOffset;
        }
        m->visual->setLocalRotation(glm::angleAxis(m->visualYaw, glm::vec3(0, 1, 0)));
        input.poseFootProbePositions = m->locomotionPose.footProbePositions();
        input.poseFootProbeLocked = m->locomotionPose.diagnostics().planted;
        input.poseFootProbeAnchors = m->locomotionPose.footProbeAnchors();
        input.poseProbeReferencePosition = m->poseProbeReferencePosition;
        input.usePoseFootProbes = m->hasPoseProbes && !state.spawnPending;
    }
    const float speed = movementEnabled ? glm::length(state.velocity) : 0.0f;
    const float speedBlend = glm::smoothstep(2.0f, 40.0f, speed);
    const float targetHeight = safe(cameraTargetHeight, 1.30f, .2f, 3.0f);
    const glm::vec3 pivotPosition(0.0f, movementEnabled && cameraChecked ? checkedCameraHeight : targetHeight, 0.0f);
    const glm::quat requestedRotation = orbit;
    // A clearance belongs to its tested orbit. Display that orbit until the
    // next asynchronous query arrives, rather than using its distance on an
    // untested direction during a fast camera turn.
    const glm::quat pivotRotation = movementEnabled && cameraChecked ? checkedCameraRotation : requestedRotation;
    const float desiredDistance = movementEnabled ? (cameraChecked ? (std::min)(cameraDistance, clearance) : .12f) : cameraDistance;
    // Move inward immediately for safety; ease outward after the wall clears.
    m->displayedCameraDistance = desiredDistance < m->displayedCameraDistance ? desiredDistance
        : glm::mix(m->displayedCameraDistance, desiredDistance, 1.0f - std::exp(-7.0f * dt));
    const glm::vec3 cameraPosition(0.0f, 0.0f, m->displayedCameraDistance);
    if (m->pivot->getLocalPosition() != pivotPosition) m->pivot->setLocalPosition(pivotPosition);
    if (m->pivot->getLocalRotation() != pivotRotation) m->pivot->setLocalRotation(pivotRotation);
    // Cosmetic impulses are sampled from an unshaken pose, then replace the
    // previous local offset. Orbit controls and collision sweeps remain clean.
    auto& cameraEffects = Endurance::sceneCameraEffects();
    cameraEffects.advance(safe(m->pc->time ? m->pc->time->getDeltaTime() : 0.0f, 0.0f, 0.0f, 10.0f));
    const glm::dvec3 cameraOrigin = (m->relativeFrame ? m->relativeFrame->anchorPosition()
        : glm::dvec3(m->root->getPosition())) + glm::dvec3(pivotPosition + pivotRotation * cameraPosition);
    const auto cameraEffect = cameraEffects.sample(cameraOrigin, pivotRotation);
    if (m->camera->getLocalRotation() != cameraEffect.rotation)
        m->camera->setLocalRotation(cameraEffect.rotation);
    // Rotation is the main effect. Translation stays below the camera sweep's
    // safety sphere and is suppressed when an obstacle brings it to the pivot.
    const float translationRoom = glm::smoothstep(.15f, .6f, m->displayedCameraDistance);
    const glm::vec3 shakenPosition = cameraPosition + cameraEffect.translation * translationRoom;
    if (m->camera->getLocalPosition() != shakenPosition) m->camera->setLocalPosition(shakenPosition);
    // Until now all gameplay audio was non-spatial. The listener must follow
    // the displayed camera, including free-camera inspection and orbit/zoom.
    // Leave velocities at zero: no artificial Doppler pitch during 40 m/s runs.
    if (m->pc->soundManager)
        if (auto* camera = m->pc->cameraManager->getCurrentCamera())
        {
            m->pc->soundManager->setListenerPosition(camera->getPosition());
            m->pc->soundManager->setListenerDirection(camera->getDirection());
        }
    if (!m->hasInputOverride)
    {
        input.aimDirection = pivotRotation * glm::vec3(0.0f, 0.0f, -1.0f);
        // Controls follow the camera that is actually displayed, including
        // while an asynchronous obstruction query holds back a requested orbit.
        glm::vec3 viewForward(input.aimDirection.x, 0.0f, input.aimDirection.z);
        const float viewLength = glm::length(viewForward);
        viewForward = viewLength > 1.e-6f ? viewForward / viewLength : glm::vec3(0, 0, -1);
        const glm::vec3 viewRight = glm::cross(viewForward, glm::vec3(0, 1, 0));
        input.wishMove = viewRight * keyboardWish.x - viewForward * keyboardWish.z;
    }
    const bool controlsLocked = m->recovery.inputLocked() || m->ragdoll.active() ||
        m->ragdollLaunchPending || state.externallyLaunched;
    if (controlsLocked)
    {
        input.wishMove = glm::vec3(0);
        input.movePressed = input.jumpPressed = input.grabHeld = input.releasePressed = input.aiming = false;
        input.usePoseFootProbes = false;
    }
    if (movementEnabled && m->motion)
        if (auto* terrain = ProceduralTerrainComponent::active())
        {
            terrainGate = true;
            ProceduralTerrain::CollisionInterest interest;
            interest.feet = state.position; interest.velocity = state.velocity;
            interest.capsuleRadius = .22f * height / 1.70f; interest.capsuleHeight = height;
            interest.lookaheadSeconds = 1.2f; interest.maxLookaheadDistance = 144.0f;
            interest.findGround = state.spawnPending;
            terrain->setCollisionInterest(interest);
            m->hasTerrainInterest = true;
            // Cover at least the next four fixed steps, including a possible
            // steering/braking change before the next render publication.
            const glm::vec3 future = state.position + state.velocity * .075f + input.wishMove * .12f;
            const auto coverage = terrain->queryCollisionCoverage(state.position, future,
                interest.capsuleRadius + 2.5f, interest.capsuleHeight);
            input.collisionReady = coverage.enabled && coverage.ready;
        }
    if (m->motion)
    {
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        input.movePressed |= m->motion->input.movePressed;
        input.jumpPressed |= m->motion->input.jumpPressed;
        input.releasePressed |= m->motion->input.releasePressed;
        if (controlsLocked)
            input.movePressed = input.jumpPressed = input.releasePressed = false;
        m->motion->input = input;
        m->motion->terrainGate = terrainGate;
        m->motion->coverageSeconds = .0667f;
        m->motion->enabled = movementEnabled;
        m->motion->frozen = m->recovery.phase() == RecoveryPhase::FadeOut;
        if (m->recovery.inputLocked()) m->motion->launchPending = false;
        m->motion->settings.maximumRunSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
        m->motion->settings.accelerationSeconds = safe(accelerationSeconds, 15.0f, .1f, 60.0f);
        m->motion->settings.facingResponse = safe(facingResponse, 12.0f, 1.0f, 40.0f);
        m->motion->settings.jumpHeight = safe(jumpHeight, 20.0f, 0.0f, 100.0f);
        m->motion->settings.airTurnRateDegrees = safe(airTurnRateDegrees, 45.0f, 0.0f, 90.0f);
        m->motion->settings.airTurnAcceleration = safe(airTurnAcceleration, 18.0f, 0.0f, 60.0f);
        m->motion->settings.groundSupportMargin = safe(groundSupportMargin, .08f, 0.0f, .12f);
        m->motion->settings.groundSnap = safe(groundSnap, .28f, .02f, .50f);
        m->motion->cameraOffset = requestedRotation * glm::vec3(0.0f, 0.0f, cameraDistance);
        m->motion->cameraRotation = requestedRotation;
        m->motion->cameraHeight = targetHeight;
    }
    const float desiredFov = safe(cameraFov, 55.0f, 25.0f, 90.0f)
        + safe(speedFovIncrease, 8.0f, 0.0f, 30.0f) * speedBlend;
    m->displayedFov = glm::mix(m->displayedFov, desiredFov, 1.0f - std::exp(-5.0f * dt));
    const float fov = std::clamp(m->displayedFov, 25.0f, 105.0f);
    if (m->camera->getFieldOfView() != fov) m->camera->setFieldOfView(fov);
    if (m->wasHairEnabled != hairPhysics || m->wasClothEnabled != clothPhysics)
    {
        resetSecondaryMotion();
        m->wasHairEnabled = hairPhysics;
        m->wasClothEnabled = clothPhysics;
    }
}

void EnduranceCharacterComponent::afterPose(float deltaSeconds)
{
    if (!m->registered) return;
    const float dt = safe(deltaSeconds, 0.0f, 0.0f, .10f);
    m->seconds += dt;
    m->elapsedHair = (std::min)(m->elapsedHair + dt, .10f);
    glm::vec3 air(wind[0], wind[1], wind[2]);
    if (useEnvironmentWind && EnduranceBiomeEffectsComponent::active())
        air = EnduranceBiomeEffectsComponent::active()->airVelocity();
    else
    {
        const glm::vec2 gust = EnduranceEnvironment::particleWind({air.x, air.z}, m->seconds, .4f, 18.0f);
        air.x = gust.x; air.z = gust.y;
    }
    if (!finite(air)) air = glm::vec3(0.0f);
    air *= safe(windStrength, 1.0f, 0.0f, 4.0f);
    const glm::vec3 footstepWind = air;
    // Secondary solvers follow the actor's reference frame. Travel generates
    // relative wind instead of translating world-space particles every frame.
    // Hair keeps the direction of relative flow, with a gentler travel
    // contribution so ambient gusts remain readable during fast running.
    glm::vec3 hairAir = air;
    if (movementEnabled)
    {
        hairAir -= m->displayedMotion.velocity * safe(hairMovementWindInfluence, .25f, 0.0f, 1.0f);
        air -= m->displayedMotion.velocity;
    }
    hairAir /= std::sqrt(1.0f + glm::dot(hairAir, hairAir) / (45.0f * 45.0f));
    air /= std::sqrt(1.0f + glm::dot(air, air) / (45.0f * 45.0f));
    // Keep references through animation and IK; only composition needs a copy.
    const std::vector<glm::mat4>* base = &m->basePose;
    auto poseState = m->displayedMotion;
    poseState.forward = glm::angleAxis(m->visualYaw, glm::vec3(0, 1, 0)) * glm::vec3(0, 0, 1);
    // A streaming lease may expire after useful physics steps but before a
    // slow render samples them. Evaluate those steps once; when simulation is
    // truly held, its clock is unchanged and the gait stays at the same phase.
    const float poseDt = !movementEnabled ? dt : m->poseSeconds < 0.0 ? 0.0f :
        safe(static_cast<float>(poseState.seconds - m->poseSeconds), 0.0f, 0.0f, .10f);
    // Consume the last completed physics interval even when streaming has
    // since paused. A paused simulation has zero elapsed time; retain its
    // grounded state and existing foot anchors instead of inventing a fall.
    if (!poseState.spawnPending) poseState.waitingForCollision = false;
    if (!movementEnabled)
    {
        poseState.velocity = poseState.relativeVelocity = glm::vec3(0);
        poseState.grounded = true; poseState.spawnPending = poseState.waitingForCollision = false;
        poseState.mode = LocomotionMode::Grounded;
    }
    m->animation.settings.maximumRunSpeed = maximumRunSpeed;
    m->animation.settings.sprintContactFrames = {{{sprintContactFrames[0], sprintContactFrames[1]},
        {sprintContactFrames[2], sprintContactFrames[3]}}};
    m->animation.settings.sprintReferenceFps = sprintReferenceFps;
    m->animation.settings.sprintReferenceFirstFrame = sprintReferenceFirstFrame;
    m->animation.settings.fastContactMultiplier = sprintContactMultiplier;
    m->animation.settings.fastContactStartSpeed = sprintContactStartSpeed;
    m->animation.settings.idleBlendMultiplier = idleBlendMultiplier;
    m->animation.settings.offGroundBlendSeconds = offGroundBlendSeconds;
    m->animation.settings.aerialReferenceFps = aerialReferenceFps;
    m->animation.settings.aerialReferenceFirstFrame = aerialReferenceFirstFrame;
    m->animation.settings.landingLeadSeconds = landingLeadSeconds;
    m->animation.settings.landingRecoverySeconds = landingRecoverySeconds;
    m->animation.settings.landingMoveBlendSeconds = landingMoveBlendSeconds;
    m->animation.settings.allowMeasuredSprintContacts = measuredSprintContacts;
    const bool automaticAnimation = !m->hasBasePoseOverride && !m->skeleton->isAnimationPlaying();
    if (automaticAnimation)
    {
        if (m->animation.update(poseState, poseDt)) base = &m->animation.pose();
    }
    else if (!m->hasBasePoseOverride)
        base = &m->skeleton->getGlobalPose();
    m->poseSeconds = poseState.seconds;
    const auto& animation = m->animation.diagnostics();
    m->locomotionPose.settings.maximumRunSpeed = maximumRunSpeed;
    m->locomotionPose.settings.sprintLeanStartSpeed = sprintContactStartSpeed;
    m->locomotionPose.settings.sprintLeanDegrees = sprintForwardLeanDegrees;
    m->locomotionPose.settings.landingLeanDegrees = landingForwardLeanDegrees;
    m->locomotionPose.setSprintLeanEnabled(automaticAnimation && animation.mode == CharacterAnimationMode::Sprint);
    m->locomotionPose.setLandingLeanEnabled(automaticAnimation && animation.mode == CharacterAnimationMode::LandingPrepare);
    if (automaticAnimation && (animation.mode == CharacterAnimationMode::Flip ||
        animation.mode == CharacterAnimationMode::DiveTransition || animation.mode == CharacterAnimationMode::Dive ||
        animation.mode == CharacterAnimationMode::LandingPrepare))
        poseState.aiming = false; // Ease the additive look away during authored inversions.
    m->locomotionPose.setFootContactWeights(animation.contactWeights,
        automaticAnimation && animation.hasContactWeights);
    if (m->ragdollLaunchPending)
    {
        const auto& launchPose = m->composedPose.size() == base->size() ? m->composedPose : *base;
        if (!m->ragdoll.launch(launchPose, m->skeleton->getModelMatrix(), m->ragdollImpulse))
            m->warning = "Invalid airborne pose; using authored fall animation for this impact.";
        m->ragdollLaunchPending = false;
    }
    bool correctedFeet = false;
    if (movementEnabled && !poseState.spawnPending && !m->ragdoll.active() && !m->recovery.inputLocked() &&
        m->locomotionPose.update(*base, poseState, m->skeleton->getModelMatrix(), poseDt))
    {
        correctedFeet = true;
        base = &m->locomotionPose.pose();
        m->poseProbeReferencePosition = m->displayedMotion.position;
        m->hasPoseProbes = true;
    }
    if (m->ragdoll.active())
    {
        const bool approaching = poseState.velocity.y <= 0 && poseState.landingPredicted &&
            poseState.predictedLandingSeconds >= 0 &&
            poseState.predictedLandingSeconds <= safe(ragdollRecoveryLead, .65f, .15f, 1.0f);
        if (!m->ragdollRecovering && (approaching || poseState.grounded))
        {
            m->ragdollRecovering = true;
            m->ragdollRecoveryDuration = poseState.grounded ? .08f
                : std::clamp(poseState.predictedLandingSeconds * .75f, .08f, .45f);
        }
        if (m->ragdollRecovering)
            m->ragdollBlend = (std::min)(1.0f, m->ragdollBlend + poseDt /
                (poseState.grounded ? .08f : m->ragdollRecoveryDuration));
        if (m->ragdoll.update(*base, m->skeleton->getModelMatrix(), poseState.velocity,
            poseDt, glm::smoothstep(0.0f, 1.0f, m->ragdollBlend))) base = &m->ragdoll.pose();
        m->hasPoseProbes = false;
    }
    // Audio and dust share the same asynchronous ground-biome sample. Neither
    // feature depends on the other being enabled, and neither adds a raycast.
    int contactBiome = footstepBiomeOverride;
    if (contactBiome < 0)
    {
        const auto sample = EnduranceAtmosphereComponent::currentFootstepBiomeSample();
        const glm::vec2 distance = sample.worldXZ - glm::vec2(poseState.position.x, poseState.position.z);
        if (sample.valid && sample.biome < ProceduralTerrain::BiomeCount &&
            finite(distance.x) && finite(distance.y) && glm::dot(distance, distance) <= 12.0f * 12.0f)
            contactBiome = static_cast<int>(sample.biome);
    }
    m->lastFootstepBiome = contactBiome;
    if (m->audio)
    {
        const glm::vec3 head = m->head >= 0
            ? glm::vec3(m->skeleton->getModelMatrix() * (*base)[m->head] * glm::vec4(0, 0, 0, 1))
            : poseState.position + glm::vec3(0, height * .9f, 0);
        m->audio->update(dt, poseState, animation, m->locomotionPose.diagnostics(), contactBiome, head,
            automaticAnimation && correctedFeet && movementEnabled);
    }
    if (m->footsteps)
    {
        // Existing clouds keep dissipating while the actor is idle or airborne.
        // Their clock is shared by CPU lifetime admission and analytic GPU age.
        m->footsteps->update(safe(deltaSeconds, 0.0f, 0.0f, 10.0f), footstepWind);
        if (footstepParticles && movementEnabled && automaticAnimation && correctedFeet && poseDt > 0.0f)
        {
            const int biome = contactBiome;
            if (biome >= 0 && biome < static_cast<int>(ProceduralTerrain::BiomeCount))
            {
                m->lastFootstepBiome = biome;
                const auto profile = profileForBiome(biome);
                const float density = profile.density * safe(footstepDensity, 1.0f, 0.0f, 1.0f);
                const float speed = glm::length(poseState.relativeVelocity);
                const auto emit = [&](const FootstepEvent& event, const FootstepContact& contact, bool sliding, float strength)
                {
                    FootstepBurst burst;
                    burst.point = contact.point; burst.normal = contact.normal;
                    burst.wind = footstepWind;
                    burst.travelVelocity = poseState.relativeVelocity;
                    burst.sliding = sliding;
                    burst.surfaceVelocity = poseState.footProbes[event.foot].surface.surfaceVelocity;
                    burst.seed = static_cast<std::uint32_t>(event.sequence * 747796405ull + event.foot * 2891336453u) ^
                        (sliding ? 0x9e3779b9u : 0u);
                    burst.color = profile.color; burst.opacity = profile.opacity;
                    burst.lifeSeconds = profile.lifeSeconds;
                    burst.initialRadius = profile.initialRadius; burst.finalRadius = profile.finalRadius;
                    burst.lift = profile.lift; burst.spread = profile.spread;
                    burst.grains = profile.grains; burst.density = density;
                    // Fast running strengthens the local kick modestly. Do not
                    // inherit 40 m/s travel velocity and launch dust like projectiles.
                    burst.speedStrength = .70f + .50f * std::clamp(speed / 20.0f, 0.0f, 1.0f);
                    if (sliding)
                    {
                        burst.speedStrength = 1.2f + .8f * strength;
                        burst.density = (std::min)(1.0f, density * (1.0f + .35f * strength));
                        burst.opacity *= 1.1f + .3f * strength;
                        burst.finalRadius *= 1.1f + .1f * strength;
                        // Continuous scraping renews the trail much faster than
                        // impacts. A shorter individual plume fits the same pool.
                        burst.lifeSeconds *= .65f;
                    }
                    m->footsteps->emit(burst);
                };
                for (unsigned i = 0; density > 0.0f && i < animation.footstepCount; ++i)
                {
                    const auto& event = animation.footsteps[i];
                    FootstepContact contact;
                    if (footstepContact(event, poseState, m->locomotionPose.diagnostics(), contact))
                        emit(event, contact, false, 0);
                }
                if (density > 0.0f)
                {
                    const auto scrapes = m->footstepScrapes.update(animation.mode, poseState,
                        m->locomotionPose.diagnostics(), poseDt);
                    for (unsigned i = 0; i < scrapes.count; ++i)
                        emit(scrapes.emissions[i].event, scrapes.emissions[i].contact, true, scrapes.emissions[i].strength);
                }
                else m->footstepScrapes.reset();
            }
            else m->footstepScrapes.reset();
        }
        else if (!footstepParticles || !movementEnabled || !automaticAnimation || !correctedFeet)
            m->footstepScrapes.reset();
    }
    if (m->hairJob.valid() && m->hairJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto result = m->hairJob.get();
            if (result.epoch == m->epoch && result.valid) m->lastHair = std::move(result);
        }
        catch (const std::exception& e) { m->warning = std::string("Hair worker: ") + e.what(); }
    }
    auto& composed = m->composedPose;
    composed = *base;
    if (hairPhysics && m->lastHair.valid && m->lastHair.pose.size() == base->size())
    {
        const glm::mat4 headCorrection = m->head >= 0
            ? (*base)[m->head] * glm::inverse(m->lastHair.baseHead) : glm::mat4(1.0f);
        for (std::size_t bone : m->hairIndices) composed[bone] = headCorrection * m->lastHair.pose[bone];
    }
    if (hairPhysics && !m->hairJob.valid() && dt > 0.0f)
    {
        const auto solver = m->hair;
        const glm::mat4 world = m->skeleton->getModelMatrix();
        const std::uint64_t epoch = m->epoch;
        const bool reset = m->hairReset;
        const float elapsed = m->elapsedHair;
        const int head = m->head;
        auto task = std::make_shared<std::packaged_task<Impl::HairResult()>>(
            // The worker owns its input snapshot; render-side buffers remain reusable.
            [solver, base = *base, world, hairAir, elapsed, reset, epoch, head]()
            {
                const auto begin = std::chrono::steady_clock::now();
                Impl::HairResult result;
                result.epoch = epoch;
                result.valid = solver->update(base, world, hairAir, elapsed, reset);
                result.pose = solver->pose();
                result.baseHead = head >= 0 ? base[head] : glm::mat4(1.0f);
                result.lengthError = solver->maxLengthError();
                result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                return result;
            });
        m->hairJob = task->get_future();
        m->workers->enqueue(std::function<void()>([task]() { (*task)(); }));
        m->hairReset = false; m->elapsedHair = 0.0f;
    }
    // Publish after the worker snapshot: base may refer to this transform's
    // current pose when ordinary engine playback is used.
    m->pc->skinnedTransformManager->applyProceduralGlobalPose(m->skeleton, composed);
    if (m->speedTrail && speedTrail && movementEnabled)
    {
        auto& trail = *m->speedTrail;
        trail.settings.lifetime = safe(speedTrailLifetime, .60f, .1f, 2.0f);
        trail.settings.maxLength = safe(speedTrailLength, 8.0f, 1.0f, 60.0f);
        trail.settings.width = safe(speedTrailWidth, .014f, .003f, .12f);
        trail.settings.intensity = safe(speedTrailIntensity, .5f, 0.0f, 8.0f);
        SpeedTrailInput input;
        // Sample the final animated head, but keep a stable upright emission
        // frame. Head-look rotations must not twist the whole trail.
        const glm::quat facing = glm::angleAxis(m->visualYaw, glm::vec3(0, 1, 0));
        input.right = facing * glm::vec3(1, 0, 0);
        glm::dvec3 root(m->root->getPosition());
        glm::dvec3 anchor;
        if (m->relativeFrame)
        {
            root = m->relativeFrame->anchorPosition();
            // Sample the local bone in double before adding the world origin.
            // Promoting a float world-space head would retain its jitter.
            const glm::dmat4 sourceToWorld = m->relativeFrame->worldTransform(*m->skeleton) *
                glm::dmat4(m->buffer->getSkeleton().inverseBindTransform);
            anchor = m->head >= 0 && std::size_t(m->head) < composed.size()
                ? glm::dvec3(sourceToWorld * glm::dmat4(composed[m->head]) * glm::dvec4(m->speedTrailHeadOffset, 1))
                : root + glm::dvec3(0, m->normalization.heightMetres * .84f, 0);
        }
        else
        {
            const glm::mat4 sourceToWorld = m->skeleton->getModelMatrix() * m->buffer->getSkeleton().inverseBindTransform;
            anchor = m->head >= 0 && std::size_t(m->head) < composed.size()
                ? glm::dvec3(glm::vec3(sourceToWorld * composed[m->head] * glm::vec4(m->speedTrailHeadOffset, 1)))
                : glm::dvec3(m->displayedMotion.position + glm::vec3(0, m->normalization.heightMetres * .84f, 0));
        }
        // Relative velocity prevents a stationary rider from earning sprint
        // trails just because a platform moves. Fast flight keeps its trail.
        input.speed = glm::length(m->displayedMotion.relativeVelocity);
        input.maximumSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
        input.emit = !m->displayedMotion.spawnPending && !m->displayedMotion.waitingForCollision &&
            !m->recovery.inputLocked() && !m->ragdoll.active() &&
            m->displayedMotion.mode != LocomotionMode::Hanging;
        const float trailDt = safe(deltaSeconds, 0.0f, 0.0f, 10.0f);
        // Dampen the animated offset in the current body-facing frame. Apply
        // translation and heading immediately: world-space lerp would leave
        // the source metres behind a 40 m/s runner, or outside a turning head.
        // The helper also caps local lag to 2 cm around the actual head center.
        const glm::vec3 localHead = glm::conjugate(facing) * glm::vec3(anchor - root);
        // Keep invalid anchors for history validation; never turn them into a
        // finite source at the feet. Inactive emission leaves the filter reset.
        input.position = anchor;
        if (!input.emit || input.speed <= .95f * input.maximumSpeed || !finite(localHead))
            m->speedTrailEmitter.reset();
        else
            input.position = root + glm::dvec3(facing * m->speedTrailEmitter.update(localHead, trailDt));
        // Age with render time even when collision streaming holds the body.
        // Unlike a solver, the history can safely consume a full long frame.
        trail.update(input, trailDt);
    }
    const auto& capsules = m->relativeFrame
        ? m->bodyColliders.updateActorLocal(composed, m->skeleton->getModelMatrix())
        : m->bodyColliders.update(composed, m->skeleton->getModelMatrix());
    for (auto& c : m->clothes)
    {
        c.simulation->setActive(clothPhysics);
        ClothWind windInput;
        windInput.velocity = air;
        windInput.drag = .30f;
        c.simulation->update(dt, capsules, false, {}, windInput);
        const bool drawCloth = clothPhysics && c.simulation->outputReady() && !c.simulation->workerFailed();
        if (drawCloth != c.drawingCloth)
        {
            auto* mat = m->materials[c.shape];
            m->pc->skinnedTransformManager->setupMaterials(m->skeleton, mat);
            mat->setPipeline(drawCloth ? m->cloth : m->fabric);
            mat->setShadowPipeline(drawCloth ? m->clothShadow : m->skinShadow);
            if (drawCloth) mat->getAditionalSSBO().push_back(c.simulation->getBufferID(0));
            if (m->relativeFrame) m->relativeFrame->attach(*mat);
            m->models[c.shape]->setMaterial(mat);
            c.drawingCloth = drawCloth;
        }
        if (c.simulation->workerFailed()) m->warning = "A cloth worker failed; the affected garment uses its skinned pose.";
    }
}

void EnduranceCharacterComponent::onGUI()
{
    ImGui::TextUnformatted("ENDURANCE character");
    if (ImGui::Checkbox("Enabled##character", &enabled) && enabled) m->error.clear();
    ImGui::Checkbox("Hair physics", &hairPhysics);
    ImGui::SameLine(); ImGui::Checkbox("Belt physics", &clothPhysics);
    ImGui::Checkbox("Use environment wind", &useEnvironmentWind);
    ImGui::Checkbox("Movement and hybrid animation", &movementEnabled);
    ImGui::DragFloat("Flat running speed (m/s)", &maximumRunSpeed, .5f, 1.0f, 100.0f);
    ImGui::DragFloat("Acceleration time (s)", &accelerationSeconds, .1f, .1f, 60.0f);
    ImGui::DragFloat("Jump height (m)", &jumpHeight, .25f, 0.0f, 100.0f);
    ImGui::SliderFloat("Air turn limit (degrees/s)", &airTurnRateDegrees, 0.0f, 90.0f);
    ImGui::SliderFloat("Air steering acceleration (m/s2)", &airTurnAcceleration, 0.0f, 60.0f);
    ImGui::SliderFloat("Extra foot support radius (m)", &groundSupportMargin, 0.0f, .12f);
    ImGui::SliderFloat("Ground snap distance (m)", &groundSnap, .02f, .50f);
    ImGui::DragFloat3("Fallback wind (m/s)", wind.data(), .1f, -50.0f, 50.0f);
    ImGui::SliderFloat("Wind strength", &windStrength, 0.0f, 4.0f);
    ImGui::SliderFloat("Hair travel wind influence", &hairMovementWindInfluence, 0.0f, 1.0f);
    ImGui::SliderFloat("Idle transition duration multiplier", &idleBlendMultiplier, 1.0f, 5.0f);
    if (ImGui::DragFloat3("Character position", spawnPosition.data(), .1f))
        setRootPosition({spawnPosition[0], spawnPosition[1], spawnPosition[2]}, true);
    ImGui::DragFloat("Height on restart (m)", &height, .01f, .3f, 5.0f);
    ImGui::SliderFloat("Camera distance", &cameraDistance, .55f, 8.0f);
    ImGui::DragFloat("Camera yaw", &cameraYaw, 1.0f);
    ImGui::SliderFloat("Camera pitch", &cameraPitch, -75.0f, 65.0f);
    ImGui::SliderFloat("Camera target height", &cameraTargetHeight, .2f, 2.0f);
    ImGui::SliderFloat("Field of view", &cameraFov, 25.0f, 90.0f);
    ImGui::SliderFloat("Speed FOV increase", &speedFovIncrease, 0.0f, 30.0f);
    ImGui::SliderFloat("Camera orbit response", &cameraOrbitResponse, 1.0f, 25.0f);
    ImGui::SliderFloat("Low-speed facing response", &facingResponse, 1.0f, 25.0f);
    if (ImGui::TreeNode("Failure and shockwaves"))
    {
        ImGui::Checkbox("Failure and knockback enabled", &failureEnabled);
        ImGui::SliderFloat("Safe point validation (s)", &checkpointDelay, .2f, 3.0f);
        ImGui::SliderFloat("Fade to black (s)", &failureFadeOut, .1f, 1.5f);
        ImGui::SliderFloat("Fade from black (s)", &failureFadeIn, .1f, 1.5f);
        ImGui::SliderFloat("Ragdoll recovery lead (s)", &ragdollRecoveryLead, .15f, 1.0f);
        ImGui::Text("Safe point: %s; phase %d; airborne joints %u",
            m->recovery.hasCheckpoint() ? "ready" : "waiting for dry terrain",
            static_cast<int>(m->recovery.phase()), m->ragdoll.active() ? m->ragdoll.diagnostics().joints : 0);
        if (ImGui::Button("Test return to safe point") && failureEnabled && movementEnabled)
            m->recovery.requestFailure(FailureReason::Debug);
        if (ImGui::Button("Test shockwave launch") && failureEnabled && movementEnabled &&
            m->motion && !m->recovery.invulnerable())
        {
            std::lock_guard<std::mutex> guard(m->motion->mutex);
            m->motion->launchVelocity = m->displayedMotion.forward * 20.0f + glm::vec3(0, 20, 0);
            m->motion->launchPending = true;
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Character sound"))
    {
        ImGui::Checkbox("Character audio enabled", &characterAudio);
        ImGui::SliderFloat("Character audio volume", &characterVolume, 0.0f, 1.0f);
        ImGui::SliderFloat("Footstep audio volume", &footstepVolume, 0.0f, 1.0f);
        ImGui::SliderFloat("Effort voice volume", &characterVoiceVolume, 0.0f, 1.0f);
        const auto audio = audioDiagnostics();
        ImGui::Text("Ground: %s; ready %u/%u clips; %.2f MiB PCM",
            EnduranceCharacterAudio::surfaceName(audio.surface), audio.readyClips, audio.residentClips,
            double(audio.residentBytes) / (1024.0 * 1024.0));
        ImGui::Text("Played: %llu contacts, %llu voices; %u active",
            static_cast<unsigned long long>(audio.impacts), static_cast<unsigned long long>(audio.voices), audio.activeSounds);
        if (!audio.warning.empty()) ImGui::TextWrapped("%s", audio.warning.c_str());
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Footstep particles"))
    {
        ImGui::Checkbox("Footstep dust enabled", &footstepParticles);
        ImGui::SliderFloat("Footstep density", &footstepDensity, 0.0f, 1.0f);
        const char* preview = footstepBiomeOverride >= 0 && footstepBiomeOverride < int(ProceduralTerrain::BiomeCount)
            ? ProceduralTerrain::BiomeNames[footstepBiomeOverride] : "Automatic terrain biome";
        if (ImGui::BeginCombo("Footstep biome preview", preview))
        {
            if (ImGui::Selectable("Automatic terrain biome", footstepBiomeOverride < 0)) footstepBiomeOverride = -1;
            for (unsigned i = 0; i < ProceduralTerrain::BiomeCount; ++i)
                if (ImGui::Selectable(ProceduralTerrain::BiomeNames[i], footstepBiomeOverride == int(i)))
                    footstepBiomeOverride = int(i);
            ImGui::EndCombo();
        }
        const auto dust = footstepDiagnostics();
        ImGui::Text("Footsteps: %u / %u bursts, %u / %u particles; %llu emitted", dust.liveBursts,
            EnduranceFootstepParticles::MaxBursts, dust.liveParticles, EnduranceFootstepParticles::MaxParticles,
            static_cast<unsigned long long>(dust.emitted));
        if (m->lastFootstepBiome >= 0) ImGui::Text("Footstep biome: %s", ProceduralTerrain::BiomeNames[m->lastFootstepBiome]);
        if (m->footsteps && !m->footsteps->error().empty()) ImGui::TextWrapped("%s", m->footsteps->error().c_str());
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Speed trail"))
    {
        ImGui::Checkbox("Green sprint filaments", &speedTrail);
        ImGui::Text("Appears from %.1f to %.1f m/s (last 5%% of running speed)", maximumRunSpeed * .95f, maximumRunSpeed);
        ImGui::SliderFloat("Trail lifetime (s)", &speedTrailLifetime, .1f, 2.0f);
        ImGui::SliderFloat("Trail maximum length (m)", &speedTrailLength, 1.0f, 60.0f);
        ImGui::SliderFloat("Filament width (m)", &speedTrailWidth, .003f, .12f, "%.3f");
        ImGui::SliderFloat("Trail glow", &speedTrailIntensity, 0.0f, 8.0f);
        if (m->speedTrail && !m->speedTrail->error().empty()) ImGui::TextWrapped("%s", m->speedTrail->error().c_str());
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Sprint contact timing"))
    {
        ImGui::DragFloat4("Left start/end; right start/end", sprintContactFrames.data(), .25f, 0.0f, 500.0f);
        ImGui::TextUnformatted("Start > end: contact continues through the end of the loop.");
        ImGui::DragFloat("Reference FPS (0 = exported FPS)", &sprintReferenceFps, 1.0f, 0.0f, 240.0f);
        ImGui::DragFloat("First reference frame", &sprintReferenceFirstFrame, 1.0f, 0.0f, 10000.0f);
        ImGui::SliderFloat("Maximum contact speed multiplier", &sprintContactMultiplier, 1.0f, 4.0f);
        ImGui::SliderFloat("Extra forward torso lean (degrees)", &sprintForwardLeanDegrees, 0.0f, 10.0f);
        ImGui::DragFloat("Contact acceleration starts (m/s)", &sprintContactStartSpeed, .5f, 0.0f, 100.0f);
        ImGui::Checkbox("Measure contacts if reference range differs", &measuredSprintContacts);
        if (m->registered)
        {
            const auto& animation = m->animation.diagnostics();
            ImGui::Text("Sprint reference frame %.2f; contacts L %.2f / R %.2f",
                animation.sprintReferenceFrame, animation.contactWeights[0], animation.contactWeights[1]);
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Jump and fall timing"))
    {
        ImGui::SliderFloat("Ground-loss transition duration (s)", &offGroundBlendSeconds, 0.0f, 2.0f);
        ImGui::DragFloat("Aerial reference FPS", &aerialReferenceFps, 1.0f, 1.0f, 240.0f);
        ImGui::DragFloat("First aerial reference frame", &aerialReferenceFirstFrame, 1.0f, -10000.0f, 10000.0f);
        ImGui::SliderFloat("Landing preparation lead (s)", &landingLeadSeconds, .1f, 1.0f);
        ImGui::SliderFloat("Landing backward torso lean (degrees)", &landingForwardLeanDegrees, 0.0f, 10.0f);
        ImGui::SliderFloat("Standing landing recovery (s)", &landingRecoverySeconds, .1f, .8f);
        ImGui::SliderFloat("Moving landing blend (s)", &landingMoveBlendSeconds, .02f, .15f);
        ImGui::TreePop();
    }
    ImGui::TextUnformatted("ZQSD / WASD: move. Space: jump. E: hold ledge. Ctrl: release.");
    ImGui::TextUnformatted("Right mouse: orbit / look. Wheel: zoom. Opposite movement: brake; press again near idle to turn and run.");
    if (m->registered)
    {
        ImGui::Text("Authored body %.3fm; target %.3fm; %u meshes", importedBodyHeight(), m->normalization.heightMetres, static_cast<unsigned>(meshCount()));
        const auto state = locomotionState();
        ImGui::Text("Speed %.2f m/s (%.0f km/h); %s", glm::length(state.velocity),
            glm::length(state.velocity) * 3.6f, state.waitingForCollision ? "waiting for collision streaming" :
            state.hands[0].valid || state.hands[1].valid ? "hanging" :
            state.grounded ? "grounded" : "airborne");
        ImGui::Text("Hair: %u bones, %.3f ms CPU; cloth: %u particles, %u ready parts", static_cast<unsigned>(hairBoneCount()), m->lastHair.milliseconds,
            static_cast<unsigned>(clothParticleCount()), static_cast<unsigned>(readyClothCount()));
        double clothMilliseconds = 0.0;
        for (const auto& c : m->clothes) clothMilliseconds += c.simulation->asyncDiagnostics().workerSeconds * 1000.0;
        ImGui::Text("Cloth CPU work (sum of latest jobs): %.3f ms", clothMilliseconds);
        ImGui::Text("Belt height %.3fm; dress uses authored skinning", m->attachments.waistHeight);
        const auto& animation = m->animation.diagnostics();
        ImGui::Text("Animation: %s; frame %.2f; rate %.2f", animation.activeClip.c_str(), animation.frame, animation.playbackRate);
        if (!state.grounded)
            ImGui::Text("Air %.2fs; drop %.2fm; landing %s (%.2fs)", state.airborneSeconds,
                state.fallDistance, state.landingPredicted ? "predicted" : "unknown", state.predictedLandingSeconds);
        if (animation.sprintContactRangeMismatch)
            ImGui::TextWrapped("Sprint reference range exceeds the exported cycle. %s",
                animation.measuredSprintContacts ? "Using measured foot contacts." : "Adjust reference frames/FPS to enable contact timing.");
        if (ImGui::Button("Reset secondary motion")) resetSecondaryMotion();
    }
    if (!m->error.empty()) ImGui::TextWrapped("%s", m->error.c_str());
    if (!m->warning.empty()) ImGui::TextWrapped("%s", m->warning.c_str());
}

std::string EnduranceCharacterComponent::serialize() { return JS::serializeStruct(*this); }
void EnduranceCharacterComponent::load(std::string data)
{
    JS::ParseContext context(data);
    if (context.parseTo(*this) != JS::Error::NoError) m->error = "Invalid character settings.";
    characterVolume = safe(characterVolume, .70f, 0.0f, 1.0f);
    footstepVolume = safe(footstepVolume, .45f, 0.0f, 1.0f);
    characterVoiceVolume = safe(characterVoiceVolume, .35f, 0.0f, 1.0f);
    footstepDensity = safe(footstepDensity, 1.0f, 0.0f, 1.0f);
    footstepBiomeOverride = std::clamp(footstepBiomeOverride, -1, int(ProceduralTerrain::BiomeCount) - 1);
    speedTrailLifetime = safe(speedTrailLifetime, .60f, .1f, 2.0f);
    speedTrailLength = safe(speedTrailLength, 8.0f, 1.0f, 60.0f);
    speedTrailWidth = safe(speedTrailWidth, .014f, .003f, .12f);
    speedTrailIntensity = safe(speedTrailIntensity, .5f, 0.0f, 8.0f);
    height = safe(height, 1.7f, .3f, 5.0f);
    for (float& p : spawnPosition) if (!finite(p)) p = 0.0f;
    for (float& w : wind) w = safe(w, 0.0f, -100.0f, 100.0f);
    windStrength = safe(windStrength, 1.0f, 0.0f, 4.0f);
    hairMovementWindInfluence = safe(hairMovementWindInfluence, .25f, 0.0f, 1.0f);
    waistHeight = safe(waistHeight, -1.0f, -1.0f, height);
    beltParticles = std::clamp(beltParticles, 64u, 2400u);
    maximumRunSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
    accelerationSeconds = safe(accelerationSeconds, 15.0f, .1f, 60.0f);
    jumpHeight = safe(jumpHeight, 20.0f, 0.0f, 100.0f);
    airTurnRateDegrees = safe(airTurnRateDegrees, 45.0f, 0.0f, 90.0f);
    airTurnAcceleration = safe(airTurnAcceleration, 18.0f, 0.0f, 60.0f);
    groundSupportMargin = safe(groundSupportMargin, .08f, 0.0f, .12f);
    groundSnap = safe(groundSnap, .28f, .02f, .50f);
    speedFovIncrease = safe(speedFovIncrease, 8.0f, 0.0f, 30.0f);
    cameraOrbitResponse = safe(cameraOrbitResponse, 10.0f, 1.0f, 40.0f);
    facingResponse = safe(facingResponse, 12.0f, 1.0f, 40.0f);
    sprintReferenceFps = safe(sprintReferenceFps, 0.0f, 0.0f, 240.0f);
    sprintReferenceFirstFrame = safe(sprintReferenceFirstFrame, 0.0f, -10000.0f, 10000.0f);
    sprintContactMultiplier = safe(sprintContactMultiplier, 2.8f, 1.0f, 4.0f);
    sprintContactStartSpeed = safe(sprintContactStartSpeed, 25.0f, 0.0f, 100.0f);
    sprintForwardLeanDegrees = safe(sprintForwardLeanDegrees, 8.0f, 0.0f, 10.0f);
    idleBlendMultiplier = safe(idleBlendMultiplier, 2.5f, 1.0f, 5.0f);
    offGroundBlendSeconds = safe(offGroundBlendSeconds, .5f, 0.0f, 2.0f);
    aerialReferenceFps = safe(aerialReferenceFps, 60.0f, 1.0f, 240.0f);
    aerialReferenceFirstFrame = safe(aerialReferenceFirstFrame, 0.0f, -10000.0f, 10000.0f);
    landingLeadSeconds = safe(landingLeadSeconds, .65f, .1f, 1.0f);
    landingRecoverySeconds = safe(landingRecoverySeconds, .32f, .1f, .8f);
    landingMoveBlendSeconds = safe(landingMoveBlendSeconds, .06f, .02f, .15f);
    landingForwardLeanDegrees = safe(landingForwardLeanDegrees, 8.0f, 0.0f, 10.0f);
    for (float& frame : sprintContactFrames) frame = safe(frame, 1.0f, -10000.0f, 10000.0f);
}
