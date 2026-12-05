#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "LunarMeteorShowerEvent.hpp"
#include "MeteoriteBakedAsset.hpp"
#include "MeteorShowerMotion.hpp"
#include "MeteorShowerRenderer.hpp"
#include "MeteorShowerEffects.hpp"
#include "MeteorTerrainSampler.hpp"
#include "ProceduralTerrain.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include "EnduranceBiomeEffects.hpp"
#include "EnduranceCharacterHazards.hpp"
#include "CameraManager.hpp"
#include "Camera.hpp"
#include "PointeurClass.hpp"
#include "imgui.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>

namespace EnduranceMeteor
{
namespace
{
float bounded(float value, float fallback, float low, float high)
{
    std::uint32_t bits; std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) == 0x7f800000u ? fallback : std::clamp(value, low, high);
}
std::string resourcePath(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');
    if(std::filesystem::exists(path)) return path;
    if(path.rfind("../", 0) == 0 && std::filesystem::exists(path.substr(3))) return path.substr(3);
    return path;
}
struct LoadedModels
{
    std::array<EnduranceMeteorite::Meteorite, 3> assets;
    std::string error;
    bool ready = false;
};
enum class State { Dormant, Loading, Raining, Draining, Finished, Failed };
const char* stateLabel(State state)
{
    switch(state)
    {
    case State::Dormant: return "Inactive";
    case State::Loading: return "Loading three lunar fragments";
    case State::Raining: return "Lunar meteor shower";
    case State::Draining: return "Finishing flights and impact clouds";
    case State::Finished: return "Finished";
    case State::Failed: return "Error";
    }
    return "";
}
glm::vec3 showerDirection(std::uint32_t seed)
{
    seed ^= seed >> 16; seed *= 0x7feb352du; seed ^= seed >> 15;
    const double angle = double(seed) * (6.283185307179586 / 4294967296.0);
    // One sky radiant for the whole shower; mesh spin is independent of it.
    return glm::normalize(glm::vec3(float(std::cos(angle)) * .7f, -.8f,
        float(std::sin(angle)) * .7f));
}
}

struct LunarMeteorShowerEvent::Impl
{
    const ptrClass* engine = nullptr;
    EventSettings settings;
    State state = State::Dormant;
    std::shared_ptr<std::atomic_bool> cancel;
    std::future<LoadedModels> loading;
    MeteorShowerRenderer renderer;
    MeteorShowerEffects effects;
    std::unique_ptr<MeteorShowerAudio> audio;
    MeteorTerrainSampler sampler;
    Motion motion;
    ProceduralTerrainComponent* terrain = nullptr;
    std::array<SpawnPlan, MaxWave> plans{};
    std::array<std::uint64_t, MaxWave> pendingIds{};
    std::array<FlightEmitter, MaxMeteors> emitters{};
    std::vector<TerrainRay> rays;
    std::size_t pendingCount = 0;
    std::uint64_t token = 0, submitted = 0, terrainRevision = ~std::uint64_t(0);
    std::uint64_t accepted = 0, refused = 0, impacts = 0;
    double seconds = 0, nextPlanning = 0, submittedAt = 0, launchFloor = 0;
    glm::dvec3 lastObserver{0};
    bool effectsReady = false;
    std::string error, status;

    void abandonQueries()
    {
        sampler.cancel();
        for(std::size_t i = 0; i < pendingCount; ++i) motion.resolvePlan(pendingIds[i], {});
        pendingCount = 0; submitted = 0;
    }
    void fail(std::string message)
    {
        error = std::move(message); abandonQueries(); sampler.shutdown();
        audio.reset(); motion.clear(); effects.release(); renderer.release();
        state = State::Failed;
    }
};

LunarMeteorShowerEvent::LunarMeteorShowerEvent(): m(std::make_unique<Impl>()) {}
LunarMeteorShowerEvent::~LunarMeteorShowerEvent() { stop(); }

void LunarMeteorShowerEvent::start(const ptrClass* engine, const EventSettings& options)
{
    stop();
    m->engine = engine; m->settings = options;
    if(!engine || !engine->cameraManager || !engine->renderingEngine)
    { m->fail("Meteor shower requires initialized rendering and camera services."); return; }
    auto& settings = m->settings;
    settings.duration = bounded(settings.duration, 90, 10, 600);
    settings.minSize = bounded(settings.minSize, 20, 20, 1000);
    settings.maxSize = bounded(settings.maxSize, 1000, settings.minSize, 1000);
    settings.speed = bounded(settings.speed, 600, 50, 1500);
    settings.spawnInterval = bounded(settings.spawnInterval, 3.0f, .5f, 30);
    if(!settings.seed) settings.seed = 1;
    m->rays.reserve(MaxWave);
    m->cancel = std::make_shared<std::atomic_bool>(false);
    m->state = State::Loading;
    setAudioSettings(settings.audio, settings.audioSettings);
    try
    {
        const auto files = settings.files;
        const auto cancel = m->cancel;
        m->loading = std::async(std::launch::async, [files, cancel]
        {
            LoadedModels result;
            try
            {
                for(std::size_t i = 0; i < files.size(); ++i)
                {
                    if(cancel->load()) return result;
                    const auto path = resourcePath(files[i]);
                    if(!EnduranceMeteorite::loadBakedMeteorite(path, result.assets[i], result.error, cancel.get()))
                    { result.error = "Meteorite " + std::to_string(i + 1) + ": " + result.error; return result; }
                }
                result.ready = !cancel->load();
            }
            catch(const std::exception& e) { result.error = e.what(); }
            return result;
        });
    }
    catch(const std::exception& e) { m->fail(e.what()); }
}

void LunarMeteorShowerEvent::setAudioSettings(bool enabled, const MeteorAudioSettings& settings)
{
    m->settings.audio = enabled;
    m->settings.audioSettings = settings;
    if(!enabled) { m->audio.reset(); return; }
    if(m->state == State::Dormant || finished() || !m->engine || !m->engine->soundManager) return;
    // Prewarm only after this event is triggered, alongside model loading.
    if(!m->audio) m->audio = std::make_unique<MeteorShowerAudio>(m->engine->soundManager,
        resourcePath("../ENDURANCE/Ressources/Sound/Event"));
    m->audio->settings = settings;
}

void LunarMeteorShowerEvent::update(float elapsed)
{
    if(m->state == State::Dormant || finished()) return;
    elapsed = bounded(elapsed, 0, 0, 3600);
    if(m->state == State::Loading)
    {
        if(!m->loading.valid() || m->loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        LoadedModels models;
        try { models = m->loading.get(); }
        catch(const std::exception& e) { m->fail(e.what()); return; }
        if(!models.ready) { m->fail(models.error.empty() ? "Meteorite loading was cancelled." : models.error); return; }
        if(!m->renderer.initialize(m->engine, std::move(models.assets), m->error))
        { m->fail(m->error); return; }
        if(!m->sampler.initialize(resourcePath("../Asset/Shader/Meteorite/terrain_ray.C.glsl"), m->error))
        { m->fail(m->error); return; }
        if(m->settings.effects)
        {
            m->effectsReady = m->effects.initialize(m->engine, m->renderer.relativeFrame());
            if(!m->effectsReady) { m->fail(m->effects.error()); return; }
        }
        MotionSettings settings;
        settings.duration = m->settings.duration;
        settings.waveInterval = m->settings.spawnInterval;
        settings.minimumDiameter = m->settings.minSize;
        settings.maximumDiameter = m->settings.maxSize;
        settings.minimumSpeed = m->settings.speed * .9f;
        settings.maximumSpeed = m->settings.speed * 1.1f;
        if(auto* terrain = ProceduralTerrainComponent::active())
            settings.spawnRadius = bounded(terrain->viewDistance * .65f, 2600, 600, 8000);
        settings.minimumDistance = (std::min)(400.0f, settings.spawnRadius * .25f);
        settings.launchHeight = std::clamp(settings.spawnRadius, 1200.0f, 3500.0f);
        m->motion.start(settings, m->settings.seed, showerDirection(m->settings.seed),
            m->renderer.normalizedHalfExtents());
        m->state = State::Raining;
        elapsed = 0; // Loading time never consumes the shower's emission duration.
    }

    auto* camera = m->engine->cameraManager->getCurrentCamera();
    if(camera) m->lastObserver = glm::dvec3(camera->getPosition());
    const glm::dvec3 observer = m->lastObserver;
    // Losing the current camera suppresses new waves, not the event's clock.
    // Existing flights and clouds still drain and release the scheduler slot.
    m->seconds += elapsed;
    m->motion.update(elapsed);
    auto* terrain = ProceduralTerrainComponent::active();
    if(terrain != m->terrain)
    {
        m->abandonQueries(); m->terrain = terrain;
        m->terrainRevision = ~std::uint64_t(0);
    }
    if(terrain)
    {
        const auto& meshes = terrain->residentSurfaceMeshes();
        TerrainRayBatch batch;
        if(m->sampler.poll(meshes, batch) && batch.token == m->submitted)
        {
            for(std::size_t i = 0; i < m->pendingCount; ++i)
            {
                GroundContact contact;
                if(i < batch.hits.size())
                {
                    const auto& hit = batch.hits[i];
                    contact = {hit.position, hit.normal, hit.available && !hit.stale};
                }
                if(m->motion.resolvePlan(m->pendingIds[i], contact)) ++m->accepted;
                else ++m->refused;
            }
            m->status = batch.budgetLimited ? "Some flight paths exceed the resident-terrain query budget." : "";
            m->pendingCount = 0; m->submitted = 0;
        }
        if(m->submitted && m->seconds - m->submittedAt > m->motion.settings().planTimeout)
        { m->refused += m->pendingCount; m->abandonQueries(); }

        if(camera && m->motion.emitting() && !m->submitted && !m->sampler.busy() && m->seconds >= m->nextPlanning)
        {
            m->nextPlanning = m->seconds + .25;
            const auto revision = terrain->residentSurfaceRevision();
            if(revision != m->terrainRevision)
            {
                m->launchFloor = observer.y;
                for(const auto& mesh : meshes)
                    if(mesh.vertexCount && mesh.extent > 0)
                        m->launchFloor = (std::max)(m->launchFloor,
                            ProceduralTerrain::residentMeshOrigin(mesh).y + double(mesh.extent));
                m->launchFloor += m->settings.maxSize + 300.0;
                m->terrainRevision = revision;
            }
            if(!meshes.empty() && terrain->residentSurfaceVertexBuffer())
            {
                const auto count = m->motion.makePlans(observer, m->launchFloor, m->plans.data(), m->plans.size());
                if(count)
                {
                    m->rays.clear();
                    for(std::size_t i = 0; i < count; ++i)
                    {
                        const auto& plan = m->plans[i];
                        m->rays.push_back({plan.rayOrigin, glm::dvec3(plan.direction), plan.maxDistance});
                        m->pendingIds[i] = plan.id;
                    }
                    m->pendingCount = count;
                    const auto token = ++m->token;
                    if(m->sampler.submit(terrain->residentSurfaceVertexBuffer(), meshes, m->rays, token))
                    { m->submitted = token; m->submittedAt = m->seconds; }
                    else
                    {
                        m->refused += count; m->abandonQueries();
                        m->status = m->sampler.lastError();
                    }
                }
            }
        }
    }

    std::array<Impact, MaxMeteors> frameImpacts{};
    std::size_t frameImpactCount = 0;
    Impact impact;
    while(m->motion.takeImpact(impact))
    {
        // A precomputed trajectory is authoritative, but an unloaded target
        // must not produce an explosion suspended above missing terrain.
        if(!terrain || !meteorSurfaceAvailable(terrain->residentSurfaceMeshes(), impact.position))
        { m->motion.discard(impact.id); ++m->refused; continue; }
        ++m->impacts;
        Endurance::sceneCharacterHazards().emit(Endurance::meteorHazard(
            impact.position, impact.normal, impact.velocity, impact.diameter, impact.id));
        if(camera && frameImpactCount < frameImpacts.size())
            frameImpacts[frameImpactCount++] = impact;
    }

    const auto& instances = m->motion.instances();
    m->renderer.setInstances(instances.data(), instances.size());
    if(m->audio)
    {
        if(camera)
        {
            // Audio uses every flight, independently of particle budgets/LOD.
            // Update listener and old tails before delivering fresh contacts.
            m->audio->update(elapsed, instances.data(), instances.size(), observer, camera->getDirection());
            for(std::size_t i = 0; i < frameImpactCount; ++i) m->audio->impact(frameImpacts[i]);
        }
        else m->audio->clear();
    }
    if(m->effectsReady)
    {
        std::size_t count = 0;
        for(const auto& instance : instances)
            if(camera && instance.id && instance.airborne && instance.visibility > 0)
                m->emitters[count++] = {instance.id, instance.position, instance.velocity,
                    instance.diameter, instance.visibility};
        // Prefer visible nearby heads if a deliberately dense debug shower
        // exceeds the presentation budget. Smoke already emitted keeps living.
        if(count > MeteorShowerEffects::MaxFlights)
        {
            std::partial_sort(m->emitters.begin(), m->emitters.begin() + MeteorShowerEffects::MaxFlights,
                m->emitters.begin() + count, [&observer](const FlightEmitter& a, const FlightEmitter& b)
                { const auto x = a.position - observer, y = b.position - observer; return glm::dot(x,x) < glm::dot(y,y); });
            count = MeteorShowerEffects::MaxFlights;
        }
        const auto* environment = EnduranceBiomeEffectsComponent::active();
        const glm::vec3 wind = environment ? environment->airVelocity() : glm::vec3(3, 0, 1);
        m->effects.update(elapsed, m->emitters.data(), count, wind, observer);
        // Age existing effects first. New impacts must start at zero even if
        // this frame crossed the contact after a long pause/stall.
        for(std::size_t i = 0; i < frameImpactCount; ++i)
        {
            const auto& hit = frameImpacts[i];
            m->effects.impact({hit.id, hit.position, hit.normal, hit.diameter, 1, hit.seed}, observer);
        }
    }
    if(!m->motion.emitting()) m->state = State::Draining;
    if(m->motion.finished() && (!m->effectsReady || !m->effects.active()) &&
        (!m->audio || !m->audio->active()))
    {
        m->abandonQueries(); m->sampler.shutdown();
        m->audio.reset(); m->effects.release(); m->renderer.release();
        m->state = State::Finished;
    }
}

void LunarMeteorShowerEvent::stop()
{
    if(!m) return;
    m->audio.reset();
    if(m->cancel) m->cancel->store(true);
    if(m->loading.valid()) m->loading.wait(); // The worker never calls GL or scene services.
    m->sampler.shutdown(); m->effects.release(); m->renderer.release();
    m = std::make_unique<Impl>();
}
bool LunarMeteorShowerEvent::finished() const
{ return m->state == State::Finished || m->state == State::Failed; }
bool LunarMeteorShowerEvent::failed() const { return m->state == State::Failed; }
const std::string& LunarMeteorShowerEvent::error() const { return m->error; }
void LunarMeteorShowerEvent::onGUI()
{
    ImGui::Text("Meteor shower: %s", stateLabel(m->state));
    if(!m->error.empty()) ImGui::TextWrapped("%s", m->error.c_str());
    if(!m->status.empty()) ImGui::TextWrapped("%s", m->status.c_str());
    if(m->state == State::Raining || m->state == State::Draining)
    {
        ImGui::Text("Emission: %.1f / %.1f s | Live rocks: %u | Pending rays: %u",
            float(m->motion.elapsed()), m->settings.duration, unsigned(m->motion.liveCount()), unsigned(m->pendingCount));
        ImGui::Text("Validated flights: %llu | Impacts: %llu | Refused paths: %llu",
            (unsigned long long)m->accepted, (unsigned long long)m->impacts, (unsigned long long)m->refused);
        const auto& render = m->renderer.diagnostics();
        ImGui::Text("Meteor geometry: %u visible, %u / 9 opaque draws", render.visibleInstances, render.opaqueDrawCalls);
        if(m->effectsReady)
        {
            const auto effects = m->effects.stats();
            ImGui::Text("Effects: %u fire heads, %u smoke knots, %u impact clouds",
                effects.flights, effects.smokeKnots, effects.impacts);
        }
        if(m->audio)
        {
            const auto& audio = m->audio->diagnostics();
            ImGui::Text("Meteor audio: %u / 7 clips | %u flight loops | %u impact voices%s",
                audio.readyClips, audio.activeFlights, audio.activeImpacts, audio.loading ? " (loading)" : "");
            if(!audio.warning.empty()) ImGui::TextWrapped("Audio: %s", audio.warning.c_str());
        }
    }
}
}
