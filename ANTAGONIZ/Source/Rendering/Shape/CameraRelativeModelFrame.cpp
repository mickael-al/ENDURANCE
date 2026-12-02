#include "glcore.hpp"
#include "CameraRelativeModelFrame.hpp"
#include "GObject.hpp"
#include "PointeurClass.hpp"
#include "Camera.hpp"
#include "Lights.hpp"
#include "Materials.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Ge
{
namespace
{
// Matches Geometry/camera_relative.glsl. vec4 storage keeps the variable array
// contiguous without an allocation/copy for each light or mesh.
struct FrameHeader
{
    glm::mat4 model{1.0f}, modelView{1.0f};
    glm::vec4 worldOrigin{0.0f};
    glm::uvec4 counts{0u};
};
static_assert(sizeof(FrameHeader) == 160, "Relative frame std430 header");
constexpr std::size_t HeaderVectors = sizeof(FrameHeader) / sizeof(glm::vec4);

// Small render-thread registry. It never owns actors or retains scene data
// after release(). All deferred pixels in one view must use the SAME origin.
std::vector<CameraRelativeModelFrame*> frames;

glm::dmat4 localTransform(const GObject& object)
{
    return glm::translate(glm::dmat4(1.0), glm::dvec3(object.getLocalPosition())) *
        glm::mat4_cast(glm::dquat(object.getLocalRotation())) *
        glm::scale(glm::dmat4(1.0), glm::dvec3(object.getLocalScale()));
}
}

CameraRelativeModelFrame::~CameraRelativeModelFrame() { release(); }

bool CameraRelativeModelFrame::initialize(const ptrClass* engine, const GObject* model,
    const GObject* anchor)
{
    release();
    if (!engine || !model || !anchor || !engine->graphiquePipelineManager ||
        !engine->cameraManager || !engine->lightManager ||
        !engine->graphiquePipelineManager->prepareCameraRelativeLighting()) return false;
    m_engine = engine; m_model = model; m_anchor = anchor;
    glCreateBuffers(1, &m_buffer);
    if (!m_buffer) { release(); return false; }
    m_upload.resize(HeaderVectors);
    const FrameHeader initial;
    std::memcpy(m_upload.data(), &initial, sizeof initial);
    glNamedBufferData(m_buffer, sizeof initial, m_upload.data(), GL_STREAM_DRAW);
    m_stats.bufferBytes = sizeof initial;
    m_revision = nextShadowCasterBoundsRevision();
    engine->graphiquePipelineManager->addCustomRenderer(this);
    frames.push_back(this);
    // Any registered frame contains the same view/light origin. Keep the
    // existing lighting owner stable until it is released.
    if (!engine->graphiquePipelineManager->cameraRelativeLightingBuffer())
        engine->graphiquePipelineManager->setCameraRelativeLightingBuffer(m_buffer);
    return true;
}

void CameraRelativeModelFrame::release()
{
    if (m_engine && m_revision)
    {
        auto* pipelines = m_engine->graphiquePipelineManager;
        pipelines->removeCustomRenderer(this);
        frames.erase(std::remove(frames.begin(), frames.end(), this), frames.end());
        if (pipelines->cameraRelativeLightingBuffer() == m_buffer)
        {
            unsigned replacement = 0;
            for (const auto* frame : frames)
                if (frame->m_engine == m_engine) { replacement = frame->m_buffer; break; }
            pipelines->setCameraRelativeLightingBuffer(replacement);
        }
    }
    if (m_buffer) glDeleteBuffers(1, &m_buffer);
    m_buffer = 0; m_revision = 0;
    m_engine = nullptr; m_model = nullptr; m_anchor = nullptr;
    m_anchorOffset = glm::dvec3(0.0);
    m_cameraOrigin = glm::dvec3(0.0);
    m_upload.clear(); m_stats = {};
}

void CameraRelativeModelFrame::attach(Materials& material) const
{
    auto& buffers = material.getAditionalSSBO();
    if (buffers.size() < 4) buffers.resize(4, 0);
    buffers[3] = m_buffer;
}

void CameraRelativeModelFrame::setAnchorPosition(const glm::dvec3& position)
{
    if (m_anchor && std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z))
        m_anchorOffset = position - glm::dvec3(m_anchor->getPosition());
}

glm::dvec3 CameraRelativeModelFrame::anchorPosition() const
{
    return m_anchor ? glm::dvec3(m_anchor->getPosition()) + m_anchorOffset : glm::dvec3(0.0);
}

glm::dmat4 CameraRelativeModelFrame::worldTransform(const GObject& object) const
{
    // Compose local TRS, never promote the already-rounded world matrix. A
    // shared root cancels in double before any vertex reaches a float matrix.
    if (&object == m_anchor)
        return glm::translate(glm::dmat4(1.0), anchorPosition()) *
            glm::mat4_cast(glm::dquat(object.getRotation())) *
            glm::scale(glm::dmat4(1.0), glm::dvec3(object.getScale()));
    if (const auto* parent = object.getParent())
        return worldTransform(*parent) * localTransform(object);
    return glm::translate(glm::dmat4(1.0), glm::dvec3(object.getPosition())) *
        glm::mat4_cast(glm::dquat(object.getRotation())) *
        glm::scale(glm::dmat4(1.0), glm::dvec3(object.getScale()));
}

void CameraRelativeModelFrame::drawRenderer()
{
    if (!m_engine || !m_buffer) return;
    const auto* camera = m_engine->cameraManager->getCurrentCamera();
    if (!camera) return;
    const auto start = std::chrono::steady_clock::now();
    // The camera is normally parented to the player. Its sub-float anchor
    // offset belongs to that player frame, not to the distant colossus. Walk
    // ancestors nearest-first so a nested precise anchor wins consistently.
    const CameraRelativeModelFrame* cameraFrame = this;
    bool found = false;
    for (const GObject* ancestor = camera; ancestor && !found; ancestor = ancestor->getParent())
        for (const auto* frame : frames)
            if (frame->m_engine == m_engine && frame->m_anchor == ancestor)
            { cameraFrame = frame; found = true; break; }
    const glm::dmat4 cameraWorld = cameraFrame->worldTransform(*camera);
    const glm::dvec3 origin(cameraWorld[3]);
    m_cameraOrigin = origin;
    glm::dmat4 model = worldTransform(*m_model);
    model[3] = glm::dvec4(glm::dvec3(model[3]) - origin, 1.0);
    FrameHeader frame;
    frame.model = glm::mat4(model);
    frame.modelView = glm::mat4(glm::dmat4(glm::inverse(glm::dmat3(cameraWorld))) * model);
    frame.worldOrigin = glm::vec4(glm::vec3(origin), 0.0f);
    auto* lights = m_engine->lightManager;
    frame.counts.x = static_cast<unsigned>(lights->shadowMatrixCount());
    for (const auto* light : lights->getLights())
        if (light->isActive()) ++frame.counts.y;
    m_upload.resize(HeaderVectors + 4 * frame.counts.x + frame.counts.y);
    std::memcpy(m_upload.data(), &frame, sizeof frame);
    for (unsigned layer = 0; layer < frame.counts.x; ++layer)
    {
        glm::mat4 shadow(1.0f);
        lights->getRelativeShadowMatrix(layer, origin, shadow);
        std::memcpy(m_upload.data() + HeaderVectors + 4 * layer, &shadow, sizeof shadow);
    }
    for (const auto* light : lights->getLights())
        if (light->isActive() && light->getIndex() < frame.counts.y)
            m_upload[HeaderVectors + 4 * frame.counts.x + light->getIndex()] =
                glm::vec4(glm::vec3(glm::dvec3(light->getPosition()) - origin), 0.0f);
    const auto bytes = m_upload.size() * sizeof(glm::vec4);
    // Orphan one small shared buffer instead of synchronizing an in-flight
    // per-mesh buffer. DSA preserves all pass bindings, with one upload/frame.
    glNamedBufferData(m_buffer, static_cast<GLsizeiptr>(bytes), m_upload.data(), GL_STREAM_DRAW);
    ++m_stats.uploads; m_stats.uploadedBytes += bytes; m_stats.bufferBytes = bytes;
    m_stats.cpuMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
}
}
