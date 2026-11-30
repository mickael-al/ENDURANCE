#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "glcore.hpp"
#include "EnduranceSpeedTrail.hpp"
#include "EnduranceSpeedTrailHistory.hpp"
#include "CameraRelativeModelFrame.hpp"
#include "PointeurClass.hpp"
#include "GraphiquePipeline.hpp"
#include "RenderingEngine.hpp"
#include "FrameBuffer.hpp"
#include "Atmosphere.hpp"
#include "GraphicsDataMisc.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace
{
    constexpr unsigned Strands = 16;
    constexpr unsigned Subdivisions = 4;
    // Duplicate both ends of each strip span so discontinuities cannot make
    // triangles between separate runs, while retaining one instanced draw.
    constexpr unsigned VerticesPerSpan = 2*(Subdivisions+1)+2;
    constexpr double PhasePeriod = 64.0*6.283185307179586476925286766559;
    constexpr char ShaderRoot[] = "../ENDURANCE/Ressources/Shader/Character/";

    float nightVisibility(const Ge::Atmosphere* atmosphere)
    {
        if (!atmosphere) return 0.0f;
        // Fade only below the horizon: off at 0 degrees, full at -6 degrees.
        // A missing sun returns zero direction and cannot enable the effect.
        constexpr float TwilightSine = .10452846f; // sin(6 degrees)
        return glm::smoothstep(0.0f, TwilightSine,
            -glm::dot(atmosphere->sunDirection(), glm::vec3(0, 1, 0)));
    }

    float safeRange(float value, float low, float high, float fallback)
    {
        // std::isfinite may be folded away by the engine's fast-math build.
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        return (bits & 0x7f800000u) != 0x7f800000u
            ? (std::max)(low, (std::min)(value, high)) : fallback;
    }
    struct Binding
    {
        GLint buffer = 0;
        GLint64 start = 0, size = 0;
        void capture(GLenum target, GLenum startName, GLenum sizeName, unsigned index)
        {
            glGetIntegeri_v(target, index, &buffer);
            glGetInteger64i_v(startName, index, &start);
            glGetInteger64i_v(sizeName, index, &size);
        }
        void restore(GLenum target, unsigned index) const
        {
            if (buffer && size > 0)
                glBindBufferRange(target, index, static_cast<GLuint>(buffer),
                    static_cast<GLintptr>(start), static_cast<GLsizeiptr>(size));
            else glBindBufferBase(target, index, static_cast<GLuint>(buffer));
        }
    };
    struct RenderState
    {
        GLint program = 0, vao = 0, activeTexture = 0, storage = 0, uniform = 0;
        GLint srcRGB = 0, dstRGB = 0, srcAlpha = 0, dstAlpha = 0, eqRGB = 0, eqAlpha = 0;
        GLboolean cull = GL_FALSE, blend = GL_FALSE, depth = GL_FALSE;
        Binding history, medium;
        const std::array<unsigned, 3> units{{0, 12, 13}};
        const std::array<GLenum, 3> targets{{GL_TEXTURE_2D, GL_TEXTURE_3D, GL_TEXTURE_3D}};
        std::array<GLint, 3> textures{}, samplers{};
        RenderState()
        {
            glGetIntegerv(GL_CURRENT_PROGRAM, &program);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
            glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &storage);
            glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &uniform);
            history.capture(GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE, 6);
            medium.capture(GL_UNIFORM_BUFFER_BINDING, GL_UNIFORM_BUFFER_START, GL_UNIFORM_BUFFER_SIZE, 6);
            glGetIntegerv(GL_BLEND_SRC_RGB, &srcRGB); glGetIntegerv(GL_BLEND_DST_RGB, &dstRGB);
            glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha); glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
            glGetIntegerv(GL_BLEND_EQUATION_RGB, &eqRGB); glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eqAlpha);
            cull = glIsEnabled(GL_CULL_FACE); blend = glIsEnabled(GL_BLEND); depth = glIsEnabled(GL_DEPTH_TEST);
            for (unsigned i = 0; i < units.size(); ++i)
            {
                glActiveTexture(GL_TEXTURE0+units[i]);
                glGetIntegerv(i == 0 ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_3D, &textures[i]);
                glGetIntegeri_v(GL_SAMPLER_BINDING, units[i], &samplers[i]);
            }
        }
        ~RenderState()
        {
            for (unsigned i = 0; i < units.size(); ++i)
            {
                glActiveTexture(GL_TEXTURE0+units[i]);
                glBindTexture(targets[i], static_cast<GLuint>(textures[i]));
                glBindSampler(units[i], static_cast<GLuint>(samplers[i]));
            }
            glActiveTexture(static_cast<GLenum>(activeTexture));
            history.restore(GL_SHADER_STORAGE_BUFFER, 6); medium.restore(GL_UNIFORM_BUFFER, 6);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(storage));
            glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(uniform));
            glBlendFuncSeparate(srcRGB, dstRGB, srcAlpha, dstAlpha);
            glBlendEquationSeparate(eqRGB, eqAlpha);
            if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
            if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
            if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
            glBindVertexArray(static_cast<GLuint>(vao)); glUseProgram(static_cast<GLuint>(program));
            // Depth writes intentionally follow the renderer's bool* protocol.
        }
    };
    struct GpuPoint
    {
        glm::vec4 positionAge;
        glm::vec4 rightStrength;
        glm::vec4 upDistance;
        glm::vec4 connection;
    };
    static_assert(sizeof(GpuPoint) == 64, "Speed trail std430 point layout");
}

struct EnduranceSpeedTrail::Impl
{
    const ptrClass* engine = nullptr;
    const Ge::CameraRelativeModelFrame* relativeFrame = nullptr;
    Ge::GraphiquePipeline* pipeline = nullptr;
    GLuint vao = 0, buffer = 0;
    GLint anchorLocation = -1, relativeAnchorLocation = -1, resolutionLocation = -1, atmosphereLocation = -1;
    GLint settingsLocation = -1, timeLocation = -1, pointCountLocation = -1;
    EnduranceCharacter::SpeedTrailHistory history;
    std::array<GpuPoint, EnduranceCharacter::SpeedTrailHistory::MaxPoints> upload{};
    glm::dvec3 anchor{};
    double phaseSeconds = 0.0;
    glm::vec4 parameters{.60f, 8.0f, .014f, .5f};
    Stats statistics;
    std::string error;

    void registerCallback(bool needed)
    {
        if (statistics.registered == needed || !engine || !engine->renderingEngine) return;
        if (needed) engine->renderingEngine->addTransparencyCallback(this,
            [this](bool* depthWrite) { render(depthWrite); });
        else engine->renderingEngine->removeTransparencyCallback(this);
        statistics.registered = needed;
    }
    void clear()
    {
        registerCallback(false);
        history.clear();
        phaseSeconds = 0.0;
        statistics.pointCount = 0;
    }
    void release()
    {
        clear();
        if (buffer) glDeleteBuffers(1, &buffer);
        if (vao) glDeleteVertexArrays(1, &vao);
        if (pipeline && engine && engine->graphiquePipelineManager)
            engine->graphiquePipelineManager->destroyPipeline(pipeline);
        pipeline = nullptr; vao = buffer = 0; engine = nullptr; relativeFrame = nullptr;
        statistics = {};
    }
    void render(bool* depthWrite)
    {
        if (!statistics.registered || statistics.pointCount < 2 || !pipeline || !engine) return;
        const RenderState state;
        const GLuint program = pipeline->getProgram();
        auto* atmosphere = engine->renderingEngine->getAtmosphere();
        if (atmosphere) atmosphere->bindParticleMedium(program, atmosphereLocation);
        else glProgramUniform1i(program, atmosphereLocation, 0);
        glProgramUniform2f(program, resolutionLocation,
            1.0f/float((std::max)(engine->gdm->str_width, 1u)),
            1.0f/float((std::max)(engine->gdm->str_height, 1u)));
        const glm::vec3 origin(anchor);
        glProgramUniform3fv(program, anchorLocation, 1, &origin.x);
        if (relativeFrame)
        {
            // The frame was refreshed before transparent callbacks. Preserve
            // the submeter head/camera offset before converting to GPU floats.
            const glm::vec3 relativeAnchor(anchor - relativeFrame->cameraOrigin());
            glProgramUniform3fv(program, relativeAnchorLocation, 1, &relativeAnchor.x);
        }
        glProgramUniform4fv(program, settingsLocation, 1, &parameters.x);
        glProgramUniform1f(program, timeLocation, static_cast<float>(phaseSeconds));
        glProgramUniform1i(program, pointCountLocation, static_cast<GLint>(statistics.pointCount));
        glBindTextureUnit(0, engine->renderingEngine->getFrameBuffer()->getPosition());
        glBindSampler(0, 0);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, buffer);
        glBindVertexArray(vao); glUseProgram(program);
        glDisable(GL_CULL_FACE); glEnable(GL_BLEND); glEnable(GL_DEPTH_TEST);
        // Premultiplied emitted radiance: order independent, without dark cards
        // or a separate post process. The existing HDR bloom receives the core.
        glBlendEquation(GL_FUNC_ADD);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        if (!depthWrite || *depthWrite)
        {
            if (depthWrite) *depthWrite = false;
            glDepthMask(GL_FALSE);
        }
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0,
            static_cast<GLsizei>(VerticesPerSpan*(statistics.pointCount-1)), Strands);
        ++statistics.drawCalls;
    }
};

EnduranceSpeedTrail::EnduranceSpeedTrail() : m(std::make_unique<Impl>()) {}
EnduranceSpeedTrail::~EnduranceSpeedTrail() { release(); }
bool EnduranceSpeedTrail::initialize(const ptrClass* engine, const Ge::CameraRelativeModelFrame* relativeFrame)
{
    release(); m->error.clear();
    if (!engine || !engine->renderingEngine || !engine->graphiquePipelineManager || !engine->gdm)
    { m->error = "Speed trails require an initialized rendering engine."; return false; }
    m->engine = engine;
    m->relativeFrame = relativeFrame;
    Ge::ShaderCacheOptions cache; cache.enabled = true;
    const std::string definitions = "#define ENDURANCE_TRAIL_SUBDIVISIONS " + std::to_string(Subdivisions)
        + "\n" + (relativeFrame ? "#define GE_CAMERA_RELATIVE\n" : "");
    m->pipeline = engine->graphiquePipelineManager->createPipeline(
        std::string(ShaderRoot)+"speed_trail.fs.glsl", std::string(ShaderRoot)+"speed_trail.vs.glsl",
        false, true, true, 2, definitions, cache);
    if (!m->pipeline || !m->pipeline->isValid())
    {
        m->error = m->pipeline ? m->pipeline->getLastError() : "Unable to create speed trail pipeline.";
        m->release(); return false;
    }
    const GLuint program = m->pipeline->getProgram();
    m->anchorLocation = glGetUniformLocation(program, "uTrailAnchor");
    m->relativeAnchorLocation = glGetUniformLocation(program, "uTrailAnchorRelative");
    m->resolutionLocation = glGetUniformLocation(program, "uEnvironmentInvResolution");
    m->atmosphereLocation = glGetUniformLocation(program, "uAtmosphereActive");
    m->settingsLocation = glGetUniformLocation(program, "uTrailSettings");
    m->timeLocation = glGetUniformLocation(program, "uTrailTime");
    m->pointCountLocation = glGetUniformLocation(program, "uTrailPointCount");
    glCreateVertexArrays(1, &m->vao); glCreateBuffers(1, &m->buffer);
    if (!m->vao || !m->buffer)
    { m->error = "Unable to allocate speed trail resources."; m->release(); return false; }
    glNamedBufferData(m->buffer, sizeof(m->upload), nullptr, GL_DYNAMIC_DRAW);
    m->statistics.bufferBytes = sizeof(m->upload);
    return true;
}

void EnduranceSpeedTrail::update(const EnduranceCharacter::SpeedTrailInput& input, float dt)
{
    if (!m->pipeline) return;
    const float night = nightVisibility(m->engine->renderingEngine->getAtmosphere());
    // Daylight removes even an existing tail before sampling/uploading. Keep
    // the allocated resources for the next night, with no active callback.
    if (night <= 0.0f) { m->clear(); return; }
    m->history.settings.lifetime = safeRange(settings.lifetime, .1f, 2.0f, .60f);
    m->history.settings.maxLength = safeRange(settings.maxLength, 1.0f, 60.0f, 8.0f);
    // Keep the original 80 spatial intervals when shortening the wake:
    // 24m / .30m becomes 8m / .10m, with the same bounded draw budget.
    m->history.settings.sampleSpacing = m->history.settings.maxLength / 80.0f;
    m->parameters = glm::vec4(m->history.settings.lifetime, m->history.settings.maxLength,
        safeRange(settings.width, .003f, .12f, .014f), safeRange(settings.intensity, 0.0f, 8.0f, .5f) * night);
    // Independent from the history clock's precision rebasing. Every shader
    // time frequency repeats at PhasePeriod, so long sessions have no phase pop.
    m->phaseSeconds = std::fmod(m->phaseSeconds + safeRange(dt, 0.0f, 10.0f, 0.0f), PhasePeriod);
    m->history.update(input, dt);
    m->statistics.pointCount = m->history.size();
    bool drawable = false;
    for (std::size_t i = 1; i < m->history.size() && !drawable; ++i)
    {
        const auto& a = m->history.point(i-1);
        const auto& b = m->history.point(i);
        drawable = b.connectedToPrevious && (std::max)(a.strength, b.strength) > .0001f
            && m->history.seconds()-b.birthSeconds < m->parameters.x
            && m->history.newestDistance()-b.distance < m->parameters.y;
    }
    if (!drawable || m->parameters.w <= 0.0f)
    { m->registerCallback(false); return; }

    // A coarse anchor is exactly representable as float even high above the
    // world. Keep its residual in local positions; subtract camera first.
    // No noise or curve calculation uses large absolute world coordinates.
    m->anchor = glm::floor(m->history.point(m->history.size()-1).position/256.0)*256.0;
    for (std::size_t i = 0; i < m->history.size(); ++i)
    {
        const auto& point = m->history.point(i);
        auto& gpu = m->upload[i];
        gpu.positionAge = glm::vec4(glm::vec3(point.position-m->anchor),
            static_cast<float>((std::max)(0.0, m->history.seconds()-point.birthSeconds)));
        gpu.rightStrength = glm::vec4(point.right, point.strength);
        gpu.upDistance = glm::vec4(point.up,
            static_cast<float>((std::max)(0.0, m->history.newestDistance()-point.distance)));
        gpu.connection = glm::vec4(0, 0, 0, point.connectedToPrevious ? 1.0f : 0.0f);
    }
    const auto bytes = static_cast<GLsizeiptr>(m->statistics.pointCount*sizeof(GpuPoint));
    glNamedBufferSubData(m->buffer, 0, bytes, m->upload.data());
    ++m->statistics.uploads;
    m->statistics.uploadedBytes += static_cast<std::uint64_t>(bytes);
    m->registerCallback(true);
}

void EnduranceSpeedTrail::clear() { if (m) m->clear(); }
void EnduranceSpeedTrail::release() { if (m) m->release(); }
const std::string& EnduranceSpeedTrail::error() const { return m->error; }
EnduranceSpeedTrail::Stats EnduranceSpeedTrail::stats() const { return m->statistics; }
