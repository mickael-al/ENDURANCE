#include "EnduranceCharacter.hpp"
#define CLEAR_REGISTRY
#include "EnduranceCharacterAsset.hpp"
#include "EnduranceCharacterPose.hpp"
#include "EnduranceLocomotionPose.hpp"
#include "ProceduralTerrain.hpp"
#include "EnduranceBiomeEffects.hpp"
#include "EnduranceParticleWind.hpp"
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
#include "ImguiBlock.hpp"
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
    movementEnabled, maximumRunSpeed, accelerationSeconds, speedFovIncrease, cameraImpactStrength,
    useEnvironmentWind, modelFile, height, spawnPosition, cameraDistance, cameraYaw,
    cameraPitch, cameraTargetHeight, cameraFov, wind, windStrength, waistHeight,
    dressReleaseDistance, dressParticles, beltParticles);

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

std::vector<ClothCapsule> bodyCapsules(const Skeleton& skeleton,
    const std::vector<glm::mat4>& pose, const glm::mat4& model, float height)
{
    std::vector<ClothCapsule> result;
    const glm::mat4 sourceToWorld = model * skeleton.inverseBindTransform;
    const float scale = height / 1.70f;
    auto add = [&](const char* from, const char* to, float radius)
    {
        const int a = boneIndex(skeleton, from), b = boneIndex(skeleton, to);
        if (a < 0 || b < 0 || pose.size() != skeleton.bones.size()) return;
        ClothCapsule c;
        c.a = glm::vec3(sourceToWorld * pose[a][3]);
        c.b = glm::vec3(sourceToWorld * pose[b][3]);
        c.radius = radius * scale;
        c.response = ClothContactResponse::SeparationOnly;
        result.push_back(c);
    };
    add("J_Bip_C_Hips", "J_Bip_C_UpperChest", .105f);
    // The skirt collides with the trouser envelope, not the bare thighs. These
    // radii fit the authored pants while leaving the pinned waist untouched.
    add("J_Bip_L_UpperLeg", "J_Bip_R_UpperLeg", .135f);
    for (const char* side : {"L", "R"})
    {
        const std::string prefix = std::string("J_Bip_") + side + "_";
        add((prefix + "UpperLeg").c_str(), (prefix + "LowerLeg").c_str(), .130f);
        add((prefix + "LowerLeg").c_str(), (prefix + "Foot").c_str(), .043f);
        add((prefix + "UpperArm").c_str(), (prefix + "LowerArm").c_str(), .040f);
        add((prefix + "LowerArm").c_str(), (prefix + "Hand").c_str(), .032f);
    }
    return result;
}
}

struct EnduranceCharacterComponent::Impl
{
    struct MovementHud final : Ge::ImguiBlock
    {
        std::function<void()> draw;
        void init(GraphicsDataMisc*) override {}
        void render(GraphicsDataMisc*) override { if (draw) draw(); }
    };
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
        glm::quat cameraRotation{1.0f, 0.0f, 0.0f, 0.0f}, checkedCameraRotation{1.0f, 0.0f, 0.0f, 0.0f};
        float cameraHeight = 1.05f, cameraClearance = 3.0f, stepSeconds = 1.0f / 60.0f;
        float coverageSeconds = 0.0f;
        bool terrainGate = false;
        bool cameraChecked = false;
        std::uint64_t resetRevision = 0;
        bool enabled = false, reset = false, findGround = true;
        std::chrono::steady_clock::time_point publishedAt = std::chrono::steady_clock::now();
    };
    const ptrClass* pc = nullptr;
    Ge::ShapeBufferSkeleton* buffer = nullptr;
    Ge::SkinnedTransform* skeleton = nullptr;
    std::unique_ptr<Ge::Empty> root, visual, pivot;
    std::shared_ptr<Motion> motion;
    std::unique_ptr<MovementHud> hud;
    Ge::CharacterTaskToken motionTask;
    EnduranceCharacter::LocomotionPose locomotionPose;
    EnduranceCharacter::LocomotionState displayedMotion;
    EnduranceCharacter::LocomotionInput overrideInput;
    bool hasInputOverride = false;
    bool hasTerrainInterest = false;
    bool hasPoseProbes = false;
    bool wasSpawnPending = true;
    double poseSeconds = -1.0;
    glm::vec3 poseProbeReferencePosition{0.0f};
    float displayedCameraDistance = 3.0f, displayedFov = 55.0f, contactPulse = 0.0f;
    float visualYaw = 0.0f;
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
    std::vector<glm::mat4> basePose;
    std::vector<ClothPart> clothes;
    EnduranceCharacter::Normalization normalization;
    EnduranceCharacter::AttachmentLayout attachments;
    std::vector<EnduranceCharacter::Part> parts;
    std::string error, warning;
    int head = -1;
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
        maskSettings.dressFreeBelowWaist = safe(dressReleaseDistance, .20f, .04f, .5f) / height;
        m->attachments = attachmentLayout(meshViews, m->normalization, maskSettings);

        m->root = std::make_unique<Ge::Empty>();
        m->root->setName("ENDURANCE Character Root");
        m->root->setPosition({spawnPosition[0], spawnPosition[1], spawnPosition[2]});
        m->visual = std::make_unique<Ge::Empty>();
        m->visual->setName("ENDURANCE Character Facing");
        m->visual->setParent(m->root.get());
        m->skeleton = m->pc->skinnedTransformManager->createSkinnedTransform(m->buffer, m->models, "ENDURANCE Character");
        if (!m->skeleton || m->models.size() != shapes.size()) { fail("Failed to create shared character skeleton."); return; }
        m->skeleton->setParent(m->visual.get());
        const Transform normalized = m->skeleton->decomposeMatrix(m->normalization.meshToCharacter);
        m->skeleton->setLocalPosition(normalized.position);
        m->skeleton->setLocalRotation(normalized.rotation);
        m->skeleton->setLocalScale(normalized.scale);
        m->hair = std::make_shared<EnduranceCharacter::Pose>();
        if (!m->hair->bind(m->buffer->getSkeleton())) { fail("Cannot initialize the character's procedural pose."); return; }
        m->basePose = m->hair->relaxedPose();
        if (!m->locomotionPose.bind(m->buffer->getSkeleton()))
        { fail("Cannot initialize procedural locomotion IK."); return; }
        m->hairBones = m->hair->simulatedBoneCount();
        m->head = boneIndex(m->buffer->getSkeleton(), "J_Bip_C_Head");
        for (std::size_t i = 0; i < m->buffer->getSkeleton().bones.size(); ++i)
            if (m->buffer->getSkeleton().bones[i].name.find("J_Sec_Hair") != std::string::npos)
                m->hairIndices.push_back(i);
        m->pc->skinnedTransformManager->applyProceduralGlobalPose(m->skeleton, m->basePose);

        auto pipeline = [&](const char* fs, const char* vs, bool forward, const std::string& defines = "")
        {
            auto* p = m->pc->graphiquePipelineManager->createPipeline(resourcePath(fs), resourcePath(vs), false, true, forward, 2, defines);
            if (p) m->pipelines.push_back(p);
            if (!p || !p->isValid()) throw std::runtime_error(p ? p->getLastError() : "Cannot create character shader.");
            return p;
        };
        const char* jadeFs = "../Asset/Shader/Character/jade.fs.glsl";
        const char* skinnedForward = "../Asset/Shader/forward_transparency_skinned.vs.glsl";
        m->jade = pipeline(jadeFs, skinnedForward, true);
        m->face = pipeline(jadeFs, skinnedForward, true, "#define GE_CHARACTER_FACETS 0.0\n");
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
            mat->setMetallic(0.0f);
            mat->setEmission(0.0f);
            mat->setNormal(isClothing(part) ? .55f : .35f);
            mat->setRoughness(isClothing(part) ? .85f : part == Part::Hair ? .34f : part == Part::Iris ? .18f : .36f);
            const bool detail = part == Part::Iris || part == Part::EyeWhite || part == Part::EyeHighlight || part == Part::FaceDetail || part == Part::Mouth;
            if (detail) mat->setNormal(0.0f);
            if (part == Part::FaceDetail) mat->setRoughness(.55f);
            mat->setPipeline(isClothing(part) ? m->fabric : detail ? m->eyes : part == Part::Skin ? m->face : m->jade);
            mat->setDepthWrite(true);
            m->pc->skinnedTransformManager->setupMaterials(m->skeleton, mat);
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
            if (part != Part::Dress && part != Part::Belt) continue;
            ClothBuildSettings build;
            build.maxParticles = std::clamp(part == Part::Dress ? dressParticles : beltParticles, 64u, 2400u);
            const auto pins = attachmentMask(part, shapes[i]->getVertices(), m->normalization.meshToCharacter, m->attachments);
            auto mesh = Ge::SkinnedClothMesh::build(m->buffer, pins, build, {i});
            if (!mesh) { fail("Cannot build cloth attachments for " + metadata[i].meshName); return; }
            Impl::ClothPart c;
            c.shape = i; c.part = part; c.particles = mesh->topology()->particleCount();
            c.simulation = std::make_unique<Ge::SkinnedCloth>();
            ClothSettings settings;
            settings.density = part == Part::Dress ? .22f : .65f;
            // Retain the layered silhouette while allowing the hem to respond
            // to wind; the general cape default collapses this fitted dress.
            settings.bendCompliance = part == Part::Dress ? .00002f : .0005f;
            settings.collisionThickness = .008f / (std::max)(normalized.scale.x, .0001f);
            // Solver speed, like thickness, is in topology units before scale.
            settings.maxSpeed = 1000.0f / (std::max)(normalized.scale.x, .0001f);
            settings.selfCollision = part == Part::Dress;
            if (!c.simulation->bind(mesh, m->skeleton, settings)) { fail("Cannot bind character cloth."); return; }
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
        if (m->pc->physicsEngine)
        {
            m->motion = std::make_shared<Impl::Motion>();
            auto motion = m->motion;
            motion->settings.height = height;
            motion->settings.radius = .22f * height / 1.70f;
            motion->settings.maximumRunSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
            motion->settings.accelerationSeconds = safe(accelerationSeconds, 15.0f, .1f, 60.0f);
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
                    glm::vec3 cameraOffset, resetPosition;
                    glm::quat cameraRotation;
                    float cameraHeight;
                    std::uint64_t resetRevision;
                    bool enabled, reset, findGround;
                    {
                        std::lock_guard<std::mutex> guard(motion->mutex);
                        input = motion->input;
                        if (motion->terrainGate)
                        {
                            input.collisionReady &= motion->coverageSeconds >= dt;
                            motion->coverageSeconds = (std::max)(0.0f, motion->coverageSeconds - dt);
                        }
                        motion->input.jumpPressed = motion->input.boostPressed = motion->input.releasePressed = false;
                        settings = motion->settings;
                        enabled = motion->enabled; reset = motion->reset;
                        resetPosition = motion->resetPosition; findGround = motion->findGround;
                        resetRevision = motion->resetRevision;
                        motion->reset = false;
                        cameraOffset = motion->cameraOffset; cameraHeight = motion->cameraHeight;
                        cameraRotation = motion->cameraRotation;
                    }
                    motion->controller.settings = settings;
                    if (reset) motion->controller.reset(resetPosition, glm::vec3(0.0f), findGround);
                    if (enabled) motion->controller.step(dt, input, query);
                    const auto state = motion->controller.state();
                    float clearance = glm::length(cameraOffset);
                    const glm::vec3 origin = state.position + glm::vec3(0.0f, cameraHeight, 0.0f);
                    Ge::SurfaceHit obstruction;
                    const glm::vec3 sphereFeet(0.0f, -.14f, 0.0f);
                    if (enabled && query.sweepCapsule(origin + sphereFeet, origin + cameraOffset + sphereFeet,
                        .14f, .28f, obstruction))
                        clearance = (std::max)(.12f, clearance * obstruction.fraction - .04f);
                    {
                        std::lock_guard<std::mutex> guard(motion->mutex);
                        if (resetRevision != motion->resetRevision) return;
                        motion->previous = reset ? state : motion->published;
                        motion->published = state;
                        motion->cameraClearance = clearance;
                        motion->checkedCameraRotation = cameraRotation;
                        motion->cameraChecked = enabled;
                        motion->stepSeconds = dt;
                        motion->publishedAt = std::chrono::steady_clock::now();
                    }
                });
        }
        if (!m->pc->skinnedTransformManager->registerPostPoseCallback(m->skeleton, this,
            [this](float dt) { afterPose(dt); })) { fail("Cannot register character pose composition."); return; }
        m->registered = true;
        if (m->pc->hud)
        {
            m->hud = std::make_unique<Impl::MovementHud>();
            m->hud->draw = [this]()
            {
                if (!movementEnabled || !m->registered) return;
                const auto& state = m->displayedMotion;
                if (!state.aiming && !state.grapple.attached) return;
                const ImVec2 size = ImGui::GetIO().DisplaySize;
                const ImVec2 center(size.x * .5f, size.y * .5f);
                auto* draw = ImGui::GetForegroundDrawList();
                const ImU32 color = state.grapple.attached ? IM_COL32(195, 230, 180, 230) : IM_COL32(245, 240, 220, 210);
                draw->AddCircle(center, 4.0f, color, 16, 1.2f);
                draw->AddLine(ImVec2(center.x - 10, center.y), ImVec2(center.x - 7, center.y), color);
                draw->AddLine(ImVec2(center.x + 7, center.y), ImVec2(center.x + 10, center.y), color);
                if (state.grapple.attached)
                {
                    const glm::vec4 clip = m->camera->getProjectionMatrix() * m->camera->getViewMatrix() * glm::vec4(state.grapple.point, 1);
                    if (clip.w > .01f)
                    {
                        const glm::vec2 ndc(clip.x / clip.w, clip.y / clip.w);
                        if (std::abs(ndc.x) < 1 && std::abs(ndc.y) < 1)
                            draw->AddCircle(ImVec2((ndc.x * .5f + .5f) * size.x, (.5f - ndc.y * .5f) * size.y), 7.0f, color, 20, 1.5f);
                    }
                }
            };
            m->pc->hud->addImgui(m->hud.get());
        }
        activeCharacter = this;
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
    if (m->hud && m->pc && m->pc->hud) m->pc->hud->removeImgui(m->hud.get());
    m->hud.reset();
    if (m->motionTask && m->pc && m->pc->physicsEngine)
        m->pc->physicsEngine->removeCharacterTask(m->motionTask);
    m->motionTask.reset();
    if (m->motion && ProceduralTerrainComponent::active())
        ProceduralTerrainComponent::active()->clearCollisionInterest();
    if (activeCharacter == this)
    {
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
    if (!finite(position)) return;
    spawnPosition = {{position.x, position.y, position.z}};
    if (m->root) m->root->setPosition(position);
    if (m->motion)
    {
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        m->motion->resetPosition = position;
        m->motion->findGround = false;
        m->motion->reset = true;
        ++m->motion->resetRevision;
        m->motion->cameraChecked = false;
        const bool terrain = movementEnabled && ProceduralTerrainComponent::active();
        m->motion->terrainGate = terrain;
        m->motion->coverageSeconds = 0.0f;
        m->motion->input.collisionReady = !terrain;
        m->motion->input.jumpPressed = m->motion->input.boostPressed = m->motion->input.releasePressed = false;
        m->motion->input.usePoseFootProbes = false;
        m->motion->published = {};
        m->motion->published.position = position;
        m->motion->published.spawnPending = false;
        m->motion->published.waitingForCollision = terrain;
        m->motion->published.mode = terrain ? LocomotionMode::WaitingForCollision : LocomotionMode::Airborne;
        m->motion->previous = m->motion->published;
    }
    if (teleport)
    {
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
    return true;
}

void EnduranceCharacterComponent::resetSecondaryMotion()
{
    ++m->epoch;
    m->hairReset = true;
    m->lastHair.valid = false;
    for (auto& c : m->clothes) c.simulation->reset();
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
    LocomotionInput input;
    const auto* controls = m->pc->inputManager;
    const glm::quat orbit(glm::radians(glm::vec3(cameraPitch, cameraYaw, 0.0f)));
    const glm::quat flatOrbit(glm::radians(glm::vec3(0.0f, cameraYaw, 0.0f)));
    if (!keyboardCapture)
    {
        const float forward = (controls->getKey(GLFW_KEY_W) || controls->getKey(GLFW_KEY_Z) ? 1.0f : 0.0f)
            - (controls->getKey(GLFW_KEY_S) ? 1.0f : 0.0f);
        const float right = (controls->getKey(GLFW_KEY_D) ? 1.0f : 0.0f)
            - (controls->getKey(GLFW_KEY_A) || controls->getKey(GLFW_KEY_Q) ? 1.0f : 0.0f);
        input.wishMove = flatOrbit * glm::vec3(right, 0.0f, -forward);
        if (glm::length(input.wishMove) > 1.0f) input.wishMove = glm::normalize(input.wishMove);
        input.jumpPressed = m->pc->inputManager->getKeyDown(GLFW_KEY_SPACE);
        input.boostPressed = m->pc->inputManager->getKeyDown(GLFW_KEY_LEFT_SHIFT);
        input.grabHeld = controls->getKey(GLFW_KEY_E);
        input.releasePressed = m->pc->inputManager->getKeyDown(GLFW_KEY_LEFT_CONTROL);
    }
    input.aiming = !capture && controls->getMouse(GLFW_MOUSE_BUTTON_RIGHT);
    input.grappleHeld = !capture && controls->getMouse(GLFW_MOUSE_BUTTON_LEFT);
    input.aimDirection = orbit * glm::vec3(0.0f, 0.0f, -1.0f);
    if (m->hasInputOverride)
    {
        input = m->overrideInput;
        m->overrideInput.jumpPressed = m->overrideInput.boostPressed = m->overrideInput.releasePressed = false;
    }
    float clearance = cameraDistance;
    glm::quat checkedCameraRotation = orbit;
    bool cameraChecked = false;
    LocomotionState state;
    if (m->motion)
    {
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        state = m->motion->published;
        m->displayedMotion = state;
        const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - m->motion->publishedAt).count();
        const float alpha = std::clamp(age / (std::max)(m->motion->stepSeconds, .001f), 0.0f, 1.0f);
        m->displayedMotion.position = glm::mix(m->motion->previous.position, state.position, alpha);
        m->displayedMotion.seconds = m->motion->previous.seconds +
            (state.seconds - m->motion->previous.seconds) * alpha;
        clearance = m->motion->cameraClearance;
        checkedCameraRotation = m->motion->checkedCameraRotation;
        cameraChecked = m->motion->cameraChecked;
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
            m->locomotionPose.reset();
            m->poseSeconds = -1.0;
            m->hasPoseProbes = false;
            resetSecondaryMotion();
            std::lock_guard<std::mutex> guard(m->motion->mutex);
            m->motion->previous = m->motion->published;
        }
        m->wasSpawnPending = state.spawnPending;
        m->root->setPosition(m->displayedMotion.position);
        const float targetYaw = std::atan2(state.forward.x, state.forward.z);
        const float turn = std::remainder(targetYaw - m->visualYaw, glm::two_pi<float>());
        m->visualYaw += turn * (1.0f - std::exp(-12.0f * dt));
        m->visual->setLocalRotation(glm::angleAxis(m->visualYaw, glm::vec3(0, 1, 0)));
        input.poseFootProbePositions = m->locomotionPose.footProbePositions();
        input.poseFootProbeLocked = m->locomotionPose.diagnostics().planted;
        input.poseFootProbeAnchors = m->locomotionPose.footProbeAnchors();
        input.poseProbeReferencePosition = m->poseProbeReferencePosition;
        input.usePoseFootProbes = m->hasPoseProbes && !state.spawnPending;
    }
    const float speed = movementEnabled ? glm::length(state.velocity) : 0.0f;
    const float speedBlend = glm::smoothstep(2.0f, 40.0f, speed);
    const float impact = movementEnabled ? m->contactPulse * safe(cameraImpactStrength, 1.0f, 0.0f, 2.0f) : 0.0f;
    const glm::vec3 pivotPosition(0.0f, safe(cameraTargetHeight, 1.05f, .2f, 3.0f) - .018f * impact, 0.0f);
    const glm::quat requestedRotation(glm::radians(glm::vec3(cameraPitch + .6f * impact, cameraYaw, 0.0f)));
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
    if (m->camera->getLocalPosition() != cameraPosition) m->camera->setLocalPosition(cameraPosition);
    if (!m->hasInputOverride)
    {
        input.aimOrigin = m->camera->getPosition();
        input.aimDirection = pivotRotation * glm::vec3(0.0f, 0.0f, -1.0f);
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
            interest.hasAnchor = state.grapple.attached;
            interest.anchor = state.grapple.point;
            interest.hasAim = input.aiming || input.grappleHeld;
            interest.aimOrigin = input.aimOrigin;
            interest.aimEnd = input.aimOrigin + input.aimDirection * LocomotionSettings{}.grappleRange;
            terrain->setCollisionInterest(interest);
            m->hasTerrainInterest = true;
            // Cover at least the next four fixed steps, including a possible
            // drive/boost change before the next render-thread publication.
            const glm::vec3 future = state.position + state.velocity * .075f + input.wishMove * .12f;
            const auto coverage = terrain->queryCollisionCoverage(state.position, future,
                interest.capsuleRadius + 2.5f, interest.capsuleHeight);
            input.collisionReady = coverage.enabled && coverage.ready;
        }
    if (m->motion)
    {
        std::lock_guard<std::mutex> guard(m->motion->mutex);
        input.jumpPressed |= m->motion->input.jumpPressed;
        input.boostPressed |= m->motion->input.boostPressed;
        input.releasePressed |= m->motion->input.releasePressed;
        m->motion->input = input;
        m->motion->terrainGate = terrainGate;
        m->motion->coverageSeconds = .0667f;
        m->motion->enabled = movementEnabled;
        m->motion->settings.maximumRunSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
        m->motion->settings.accelerationSeconds = safe(accelerationSeconds, 15.0f, .1f, 60.0f);
        m->motion->cameraOffset = requestedRotation * glm::vec3(0.0f, 0.0f, cameraDistance);
        m->motion->cameraRotation = requestedRotation;
        m->motion->cameraHeight = pivotPosition.y;
    }
    const float desiredFov = safe(cameraFov, 55.0f, 25.0f, 90.0f)
        + safe(speedFovIncrease, 15.0f, 0.0f, 30.0f) * speedBlend - (movementEnabled && input.aiming ? 7.0f : 0.0f);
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
    auto base = m->skeleton->isAnimationPlaying() ? m->skeleton->getGlobalPose() : m->basePose;
    auto poseState = m->displayedMotion;
    // A streaming lease may expire after useful physics steps but before a
    // slow render samples them. Evaluate those steps once; when simulation is
    // truly held, its clock is unchanged and the gait stays at the same phase.
    const float poseDt = m->poseSeconds < 0.0 ? 0.0f :
        safe(static_cast<float>(poseState.seconds - m->poseSeconds), 0.0f, 0.0f, .10f);
    poseState.waitingForCollision = false;
    if (movementEnabled && !poseState.spawnPending &&
        m->locomotionPose.update(base, poseState, m->skeleton->getModelMatrix(), poseDt))
    {
        base = m->locomotionPose.pose();
        m->poseSeconds = poseState.seconds;
        m->poseProbeReferencePosition = m->displayedMotion.position;
        m->hasPoseProbes = true;
        const auto& diagnostics = m->locomotionPose.diagnostics();
        m->contactPulse = (std::max)(diagnostics.footImpact[0], diagnostics.footImpact[1]);
        m->contactPulse = (std::max)(m->contactPulse, diagnostics.landingCompression * 7.0f);
    }
    else
    {
        m->contactPulse *= std::exp(-20.0f * dt);
        if (!movementEnabled) m->poseSeconds = -1.0;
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
    auto composed = base;
    if (hairPhysics && m->lastHair.valid && m->lastHair.pose.size() == base.size())
    {
        const glm::mat4 headCorrection = m->head >= 0
            ? base[m->head] * glm::inverse(m->lastHair.baseHead) : glm::mat4(1.0f);
        for (std::size_t bone : m->hairIndices) composed[bone] = headCorrection * m->lastHair.pose[bone];
    }
    m->pc->skinnedTransformManager->applyProceduralGlobalPose(m->skeleton, composed);
    if (hairPhysics && !m->hairJob.valid() && dt > 0.0f)
    {
        const auto solver = m->hair;
        const glm::mat4 world = m->skeleton->getModelMatrix();
        const std::uint64_t epoch = m->epoch;
        const bool reset = m->hairReset;
        const float elapsed = m->elapsedHair;
        const int head = m->head;
        auto task = std::make_shared<std::packaged_task<Impl::HairResult()>>(
            [solver, base, world, air, elapsed, reset, epoch, head]()
            {
                const auto begin = std::chrono::steady_clock::now();
                Impl::HairResult result;
                result.epoch = epoch;
                result.valid = solver->update(base, world, air, elapsed, reset);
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
    const auto capsules = bodyCapsules(m->buffer->getSkeleton(), composed, m->skeleton->getModelMatrix(), m->normalization.heightMetres);
    for (auto& c : m->clothes)
    {
        c.simulation->setActive(clothPhysics);
        ClothWind windInput;
        windInput.velocity = air;
        windInput.drag = c.part == Part::Dress ? .65f : .30f;
        c.simulation->update(dt, capsules, false, {}, windInput);
        const bool drawCloth = clothPhysics && c.simulation->outputReady() && !c.simulation->workerFailed();
        if (drawCloth != c.drawingCloth)
        {
            auto* mat = m->materials[c.shape];
            m->pc->skinnedTransformManager->setupMaterials(m->skeleton, mat);
            mat->setPipeline(drawCloth ? m->cloth : m->fabric);
            mat->setShadowPipeline(drawCloth ? m->clothShadow : m->skinShadow);
            if (drawCloth) mat->getAditionalSSBO().push_back(c.simulation->getBufferID(0));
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
    ImGui::SameLine(); ImGui::Checkbox("Cloth physics", &clothPhysics);
    ImGui::Checkbox("Use environment wind", &useEnvironmentWind);
    ImGui::Checkbox("Movement and procedural locomotion", &movementEnabled);
    ImGui::DragFloat("Flat running speed (m/s)", &maximumRunSpeed, .5f, 1.0f, 100.0f);
    ImGui::DragFloat("Acceleration time (s)", &accelerationSeconds, .1f, .1f, 60.0f);
    ImGui::DragFloat3("Fallback wind (m/s)", wind.data(), .1f, -50.0f, 50.0f);
    ImGui::SliderFloat("Wind strength", &windStrength, 0.0f, 4.0f);
    if (ImGui::DragFloat3("Character position", spawnPosition.data(), .1f))
        setRootPosition({spawnPosition[0], spawnPosition[1], spawnPosition[2]}, true);
    ImGui::DragFloat("Height on restart (m)", &height, .01f, .3f, 5.0f);
    ImGui::SliderFloat("Camera distance", &cameraDistance, .55f, 8.0f);
    ImGui::DragFloat("Camera yaw", &cameraYaw, 1.0f);
    ImGui::SliderFloat("Camera pitch", &cameraPitch, -75.0f, 65.0f);
    ImGui::SliderFloat("Camera target height", &cameraTargetHeight, .2f, 2.0f);
    ImGui::SliderFloat("Field of view", &cameraFov, 25.0f, 90.0f);
    ImGui::SliderFloat("Speed FOV increase", &speedFovIncrease, 0.0f, 30.0f);
    ImGui::SliderFloat("Foot contact camera response", &cameraImpactStrength, 0.0f, 2.0f);
    ImGui::TextUnformatted("ZQSD / WASD: move. Space: jump. E: hold ledge. Ctrl: release.");
    ImGui::TextUnformatted("Right mouse: aim / orbit. Left mouse: hold grapple. Shift: yank. Wheel: zoom.");
    if (m->registered)
    {
        ImGui::Text("Authored body %.3fm; target %.3fm; %u meshes", importedBodyHeight(), m->normalization.heightMetres, static_cast<unsigned>(meshCount()));
        const auto state = locomotionState();
        ImGui::Text("Speed %.2f m/s (%.0f km/h); %s", glm::length(state.velocity),
            glm::length(state.velocity) * 3.6f, state.waitingForCollision ? "waiting for collision streaming" :
            state.hands[0].valid || state.hands[1].valid ? "hanging" : state.grapple.attached ? "grapple" :
            state.grounded ? "grounded" : "airborne");
        ImGui::Text("Hair: %u bones, %.3f ms CPU; cloth: %u particles, %u ready parts", static_cast<unsigned>(hairBoneCount()), m->lastHair.milliseconds,
            static_cast<unsigned>(clothParticleCount()), static_cast<unsigned>(readyClothCount()));
        double clothMilliseconds = 0.0;
        for (const auto& c : m->clothes) clothMilliseconds += c.simulation->asyncDiagnostics().workerSeconds * 1000.0;
        ImGui::Text("Cloth CPU work (sum of latest jobs): %.3f ms", clothMilliseconds);
        ImGui::Text("Belt height %.3fm; dress release %.3f to %.3fm", m->attachments.waistHeight, m->attachments.dressPinnedHeight, m->attachments.dressFreeHeight);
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
    height = safe(height, 1.7f, .3f, 5.0f);
    for (float& p : spawnPosition) if (!finite(p)) p = 0.0f;
    for (float& w : wind) w = safe(w, 0.0f, -100.0f, 100.0f);
    windStrength = safe(windStrength, 1.0f, 0.0f, 4.0f);
    waistHeight = safe(waistHeight, -1.0f, -1.0f, height);
    dressReleaseDistance = safe(dressReleaseDistance, .20f, .04f, .5f);
    dressParticles = std::clamp(dressParticles, 64u, 2400u);
    beltParticles = std::clamp(beltParticles, 64u, 2400u);
    maximumRunSpeed = safe(maximumRunSpeed, 40.0f, 1.0f, 100.0f);
    accelerationSeconds = safe(accelerationSeconds, 15.0f, .1f, 60.0f);
    speedFovIncrease = safe(speedFovIncrease, 15.0f, 0.0f, 30.0f);
    cameraImpactStrength = safe(cameraImpactStrength, 1.0f, 0.0f, 2.0f);
}
