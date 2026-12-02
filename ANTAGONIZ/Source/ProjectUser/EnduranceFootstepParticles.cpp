#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "glcore.hpp"
#include "EnduranceFootstepParticles.hpp"
#include "ParticleSystem.hpp"
#include "RenderingEngine.hpp"
#include "FrameBuffer.hpp"
#include "Atmosphere.hpp"
#include "GraphicsDataMisc.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>

namespace
{
constexpr float AirResponse = 1.5f, AirCoupling = .28f;
bool finite(float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(const glm::vec3& value)
{ return finite(value.x) && finite(value.y) && finite(value.z); }
glm::vec3 boundedVector(glm::vec3 value, float limit)
{
    const float scale = (std::max)({std::abs(value.x), std::abs(value.y), std::abs(value.z)});
    if (scale > limit) value *= limit / scale;
    return value;
}

// This adapter uses its own compact settings ABI; the engine transports the
// block without interpreting it. Particle records remain allocated for the
// existing batching API, but the analytic vertex shader never reads them.
struct BurstGpu
{
    glm::vec4 anchorAge{0, 0, 0, -1};
    glm::vec4 normalLife{0, 1, 0, 1};
    glm::vec4 windOpacity{0};
    glm::vec4 surfaceSpread{0};
    glm::vec4 colorLift{0};
    glm::vec4 radiusStrength{0};
    glm::uvec4 seedCounts{0};
    glm::vec4 coneDirectionAngle{0, 1, 0, 40};
    glm::vec4 launchMotion{0, 0, 2, .15f};
    glm::vec4 windDisplacement{0, 0, 0, 1}; // w = recipe time scale.
};
static_assert(sizeof(BurstGpu) == 40 * sizeof(float), "Footstep GPU settings ABI");
static_assert(offsetof(BurstGpu, seedCounts) == 24 * sizeof(float), "Footstep seed/count offset");
static_assert(offsetof(BurstGpu, coneDirectionAngle) == 28 * sizeof(float), "Footstep cone offset");

struct IndexedBinding
{
    GLint buffer = 0;
    GLint64 start = 0, size = 0;
    void capture(GLenum binding, GLenum startName, GLenum sizeName, GLuint index)
    {
        glGetIntegeri_v(binding, index, &buffer);
        glGetInteger64i_v(startName, index, &start);
        glGetInteger64i_v(sizeName, index, &size);
    }
    void restore(GLenum target, GLuint index) const
    {
        if (buffer && size > 0)
            glBindBufferRange(target, index, GLuint(buffer), GLintptr(start), GLsizeiptr(size));
        else glBindBufferBase(target, index, GLuint(buffer));
    }
};
struct UpdateState
{
    GLint program = 0, vao = 0, storage = 0, read = 0, write = 0;
    IndexedBinding zero;
    UpdateState()
    {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &storage);
        glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &read);
        glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING, &write);
        zero.capture(GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE, 0);
    }
    ~UpdateState()
    {
        zero.restore(GL_SHADER_STORAGE_BUFFER, 0);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, GLuint(storage));
        glBindBuffer(GL_COPY_READ_BUFFER, GLuint(read));
        glBindBuffer(GL_COPY_WRITE_BUFFER, GLuint(write));
        glBindVertexArray(GLuint(vao));
        glUseProgram(GLuint(program));
    }
};
struct RenderState
{
    GLint program = 0, vao = 0, activeTexture = 0, uniform = 0, storage = 0;
    GLboolean cull = GL_FALSE;
    std::array<IndexedBinding, 3> buffers;
    IndexedBinding medium;
    std::array<GLint, 4> textures{}, samplers{};
    const std::array<GLuint, 4> units{{0, 10, 12, 13}};
    RenderState()
    {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &uniform);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &storage);
        medium.capture(GL_UNIFORM_BUFFER_BINDING, GL_UNIFORM_BUFFER_START, GL_UNIFORM_BUFFER_SIZE, 6);
        for (unsigned i = 0; i < buffers.size(); ++i)
            buffers[i].capture(GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE, 6 + i);
        for (unsigned i = 0; i < units.size(); ++i)
        {
            glActiveTexture(GL_TEXTURE0 + units[i]);
            glGetIntegerv(i < 2 ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_3D, &textures[i]);
            glGetIntegeri_v(GL_SAMPLER_BINDING, units[i], &samplers[i]);
        }
        cull = glIsEnabled(GL_CULL_FACE);
    }
    ~RenderState()
    {
        for (unsigned i = 0; i < units.size(); ++i)
        {
            glActiveTexture(GL_TEXTURE0 + units[i]);
            glBindTexture(i < 2 ? GL_TEXTURE_2D : GL_TEXTURE_3D, GLuint(textures[i]));
            glBindSampler(units[i], GLuint(samplers[i]));
        }
        glActiveTexture(GLenum(activeTexture));
        medium.restore(GL_UNIFORM_BUFFER, 6);
        for (unsigned i = 0; i < buffers.size(); ++i) buffers[i].restore(GL_SHADER_STORAGE_BUFFER, 6 + i);
        glBindBuffer(GL_UNIFORM_BUFFER, GLuint(uniform));
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, GLuint(storage));
        if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        glBindVertexArray(GLuint(vao));
        glUseProgram(GLuint(program));
        // Depth-write follows ParticleSystem's shared currentDepthWrite flag.
    }
};
}

struct EnduranceFootstepParticles::Impl
{
    struct Slot
    {
        std::size_t id = 0;
        BurstGpu gpu;
        glm::vec3 airVelocity{0};
        bool used = false;
    };
    const ptrClass* engine = nullptr;
    std::unique_ptr<Ge::ParticleSystem> system;
    std::unique_ptr<Ge::ComputeShader> noOp;
    Ge::GraphiquePipeline* pipeline = nullptr;
    std::array<Slot, MaxBursts> slots;
    EnduranceCharacter::FootstepParticleDiagnostics stats;
    GLint atmosphereLocation = -1, resolutionLocation = -1;
    bool registered = false;
    std::string error;

    void registerCallback(bool needed)
    {
        if (registered == needed || !engine || !engine->renderingEngine) return;
        if (needed) engine->renderingEngine->addTransparencyCallback(this,
            [this](bool* depthWrite) { render(depthWrite); });
        else engine->renderingEngine->removeTransparencyCallback(this);
        registered = needed;
    }
    void countLive()
    {
        stats.liveBursts = stats.liveParticles = 0;
        for (const auto& slot : slots)
        {
            if (slot.gpu.anchorAge.w < 0) continue;
            ++stats.liveBursts;
            stats.liveParticles += slot.gpu.seedCounts.y;
            if (slot.gpu.anchorAge.w < slot.gpu.normalLife.w * .35f)
                stats.liveParticles += slot.gpu.seedCounts.z;
        }
    }
    void render(bool* depthWrite)
    {
        if (!system || !pipeline || !stats.liveBursts || !engine || !engine->renderingEngine) return;
        const auto* framebuffer = engine->renderingEngine->getFrameBuffer();
        if (!framebuffer) return;
        const RenderState state;
        const unsigned program = pipeline->getProgram();
        if (auto* atmosphere = engine->renderingEngine->getAtmosphere())
            atmosphere->bindParticleMedium(program, atmosphereLocation);
        else glProgramUniform1i(program, atmosphereLocation, 0);
        glProgramUniform2f(program, resolutionLocation,
            1.0f / float((std::max)(engine->gdm->str_width, 1u)),
            1.0f / float((std::max)(engine->gdm->str_height, 1u)));
        // Read the existing opaque position buffer, never the attached depth.
        glBindTextureUnit(0, framebuffer->getPosition());
        glBindSampler(0, 0);
        system->render(depthWrite);
    }
};

EnduranceFootstepParticles::EnduranceFootstepParticles(): m(std::make_unique<Impl>()) {}
EnduranceFootstepParticles::~EnduranceFootstepParticles() { release(); }

bool EnduranceFootstepParticles::initialize(const ptrClass* engine)
{
    release();
    m->error.clear();
    if (!engine || !engine->renderingEngine || !engine->graphiquePipelineManager ||
        !engine->gdm || !engine->gdm->str_default_texture)
    { m->error = "Footstep particles require initialized rendering services."; return false; }
    const UpdateState state;
    m->engine = engine;
    Ge::ShaderCacheOptions cache;
    cache.enabled = true;
    m->noOp = std::make_unique<Ge::ComputeShader>("../Asset/Shader/Character/footstep_noop.C.glsl",
        "", "Footstep analytic simulation adapter", cache);
    m->pipeline = engine->graphiquePipelineManager->createPipeline(
        "../Asset/Shader/Character/footstep.fs.glsl", "../Asset/Shader/Character/footstep.vs.glsl",
        false, true, true, 2, "", cache);
    if (!m->noOp->isValid() || !m->pipeline || !m->pipeline->isValid())
    {
        m->error = "Footstep shaders failed to compile: " + m->noOp->getLastError() +
            (m->pipeline ? m->pipeline->getLastError() : "missing pipeline");
        release(); return false;
    }
    m->atmosphereLocation = glGetUniformLocation(m->pipeline->getProgram(), "uAtmosphereActive");
    m->resolutionLocation = glGetUniformLocation(m->pipeline->getProgram(), "uFootstepInvResolution");
    m->system = std::make_unique<Ge::ParticleSystem>();
    engine->renderingEngine->removeTransparencyCallback(m->system.get());
    if (!m->system->isValid())
    { m->error = "Engine particle shaders failed to initialize."; release(); return false; }
    for (auto& slot : m->slots)
        slot.id = m->system->createGroup(&slot.gpu, sizeof slot.gpu, ParticlesPerBurst,
            engine->gdm->str_default_texture, m->noOp.get(), m->pipeline, nullptr, m->noOp.get());
    // Keep this one map entry for the adapter's lifetime: sparse walking must
    // not allocate a callback node whenever the preceding puff has expired.
    // render() returns before touching GL whenever the fixed pool is empty.
    m->registerCallback(true);
    return true;
}

bool EnduranceFootstepParticles::emit(const EnduranceCharacter::FootstepBurst& burst)
{
    if (!m->system) return false;
    const std::array<float, 11> values{{burst.opacity, burst.lifeSeconds, burst.initialRadius,
        burst.finalRadius, burst.lift, burst.spread, burst.speedStrength, burst.density,
        burst.spatialScale, burst.timeScale, glm::dot(burst.normal, burst.normal)}};
    if (!finite(burst.point) || !finite(burst.normal) || !finite(burst.wind) ||
        !finite(burst.surfaceVelocity) || !finite(burst.travelVelocity) || !finite(burst.color) ||
        !std::all_of(values.begin(), values.end(), [](float value) { return finite(value); }) ||
        values.back() < 1.e-8f || burst.opacity <= 0 || burst.lifeSeconds <= 0 ||
        burst.density <= 0 || burst.initialRadius < 0 || burst.finalRadius <= 0 ||
        burst.spatialScale <= 0 || burst.timeScale <= 0)
    { ++m->stats.dropped; return false; }
    const float density = std::clamp(burst.density, 0.0f, 1.0f);
    const unsigned billows = unsigned(std::lround(8 * density)) * QuantityMultiplier;
    const unsigned grains = unsigned(std::lround(float((std::min)(burst.grains, 4u)) * density)) * QuantityMultiplier;
    if (!billows && !grains) { ++m->stats.dropped; return false; }
    auto found = std::find_if(m->slots.begin(), m->slots.end(), [](const Impl::Slot& slot) { return slot.gpu.anchorAge.w < 0; });
    if (found == m->slots.end()) { ++m->stats.dropped; return false; }
    auto& slot = *found;
    if (slot.used) ++m->stats.reused;
    slot.used = true;
    const float spatialScale = std::clamp(burst.spatialScale, .1f, 128.0f);
    const float timeScale = std::clamp(burst.timeScale, .25f, 4.0f);
    const float velocityScale = spatialScale / timeScale;
    const float life = std::clamp(burst.lifeSeconds, .08f, 2.0f) * LifetimeMultiplier * timeScale;
    slot.gpu.anchorAge = glm::vec4(burst.point, 0);
    slot.gpu.normalLife = glm::vec4(glm::normalize(burst.normal), life);
    slot.gpu.windOpacity = glm::vec4(boundedVector(burst.wind, 40), std::clamp(burst.opacity, 0.0f, .85f));
    slot.gpu.surfaceSpread = glm::vec4(boundedVector(burst.surfaceVelocity, 60), std::clamp(burst.spread, 0.0f, 3.0f));
    slot.gpu.colorLift = glm::vec4(glm::clamp(burst.color, glm::vec3(0), glm::vec3(2)), std::clamp(burst.lift, 0.0f, 3.0f));
    const float initial = std::clamp(burst.initialRadius, .001f, .6f);
    slot.gpu.radiusStrength = glm::vec4(initial * SizeMultiplier * spatialScale,
        std::clamp(burst.finalRadius, initial, .6f) * SizeMultiplier * spatialScale,
        std::clamp(burst.speedStrength, 0.0f, 2.0f), SizeMultiplier * spatialScale);
    slot.gpu.seedCounts = glm::uvec4(burst.seed ? burst.seed : std::uint32_t(m->stats.emitted + 1),
        billows, grains, MaxBillows);
    const glm::vec3 normal(slot.gpu.normalLife);
    glm::vec3 travel = boundedVector(burst.travelVelocity, 60);
    travel -= normal * glm::dot(travel, normal);
    const float travelSpeed = glm::length(travel);
    const glm::vec3 travelDirection = travelSpeed > .01f ? travel / travelSpeed : glm::vec3(0);
    // Reuse the engine's cone settings and its shared GPU cone sampler. A step
    // kicks back; a dragging sole ploughs forward. Both leave the ground plane.
    Ge::ParticleBaseGroup launch;
    const float tilt = burst.sliding ? .85f : -.65f;
    launch.emitDirection = glm::normalize(normal + travelDirection * tilt);
    launch.spreadAngle = burst.sliding ? 48.0f : 42.0f;
    const float recipeSpeed = slot.gpu.surfaceSpread.w + slot.gpu.colorLift.w;
    const float impulse = recipeSpeed * (.75f + .65f * slot.gpu.radiusStrength.z);
    launch.velocityMin = impulse * (burst.sliding ? 2.2f : 1.5f);
    launch.velocityMax = impulse * (burst.sliding ? 4.5f : 3.4f);
    launch.drag = burst.sliding ? 1.7f : 2.0f;
    slot.gpu.coneDirectionAngle = glm::vec4(launch.emitDirection, launch.spreadAngle);
    slot.gpu.launchMotion = glm::vec4(launch.velocityMin * velocityScale,
        launch.velocityMax * velocityScale, launch.drag / timeScale,
        std::clamp(recipeSpeed * .28f, .045f, .32f) * spatialScale);
    slot.gpu.colorLift.w *= velocityScale;
    slot.gpu.windDisplacement = glm::vec4(0, 0, 0, timeScale);
    slot.airVelocity = glm::vec3(0);
    {
        const UpdateState state;
        // No allocator mutation or batch rebuild on emission. Birth time is
        // already zero in settings, so this burst is visible on the next draw.
        m->system->updateGroup(slot.id, &slot.gpu, sizeof slot.gpu);
    }
    ++m->stats.emitted;
    m->countLive();
    return true;
}

void EnduranceFootstepParticles::update(float dt)
{
    if (!m->system || !m->stats.liveBursts || !finite(dt) || dt <= 0) return;
    const UpdateState state;
    const float step = (std::min)(dt, 100.0f);
    const float response = -std::expm1(-AirResponse * step);
    const float integral = response / AirResponse;
    for (auto& slot : m->slots)
    {
        if (slot.gpu.anchorAge.w < 0) continue;
        const glm::vec3 airTarget = glm::vec3(slot.gpu.windOpacity) * AirCoupling;
        slot.gpu.windDisplacement += glm::vec4(slot.airVelocity * integral + airTarget * (step - integral), 0);
        slot.airVelocity += (airTarget - slot.airVelocity) * response;
        slot.gpu.anchorAge.w += step;
        if (slot.gpu.anchorAge.w >= slot.gpu.normalLife.w) slot.gpu.anchorAge.w = -1;
        m->system->updateGroup(slot.id, &slot.gpu, sizeof slot.gpu);
    }
    m->countLive();
}

void EnduranceFootstepParticles::update(float dt, const glm::vec3& wind)
{
    if (!finite(wind)) { update(dt); return; }
    const glm::vec3 air = boundedVector(wind, 40);
    for (auto& slot : m->slots)
        if (slot.gpu.anchorAge.w >= 0)
            slot.gpu.windOpacity = glm::vec4(air, slot.gpu.windOpacity.w);
    update(dt);
}

void EnduranceFootstepParticles::clear()
{
    if (!m->system || !m->stats.liveBursts) return;
    const UpdateState state;
    for (auto& slot : m->slots)
        if (slot.gpu.anchorAge.w >= 0)
        {
            slot.gpu.anchorAge.w = -1;
            m->system->updateGroup(slot.id, &slot.gpu, sizeof slot.gpu);
        }
    m->countLive();
}
void EnduranceFootstepParticles::release()
{
    m->registerCallback(false);
    m->system.reset();
    m->noOp.reset();
    if (m->pipeline && m->engine && m->engine->graphiquePipelineManager)
        m->engine->graphiquePipelineManager->destroyPipeline(m->pipeline);
    m->pipeline = nullptr; m->engine = nullptr;
    m->slots = {}; m->stats = {};
}
const EnduranceCharacter::FootstepParticleDiagnostics& EnduranceFootstepParticles::diagnostics() const { return m->stats; }
const std::string& EnduranceFootstepParticles::error() const { return m->error; }
