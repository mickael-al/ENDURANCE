#pragma once

#include "CustomRenderer.hpp"
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

struct ptrClass;
namespace Ge
{
class GObject;
class Materials;

// Optional presentation adapter for models sharing one transform (e.g. all
// meshes of a skinned character). Existing Model storage, batching, animation
// palettes and world transforms are untouched. Call only on the render thread.
// Frames share the active camera's precise origin. When the camera descends
// from one actor's anchor, that frame supplies the common double transform;
// actor matrices remain separate. Registration/publication is render-thread only.
class CameraRelativeModelFrame final : public CustomRenderer
{
public:
    struct Stats
    {
        std::uint64_t uploads = 0, uploadedBytes = 0;
        std::size_t bufferBytes = 0;
        double cpuMilliseconds = 0.0;
    };
    CameraRelativeModelFrame() = default;
    ~CameraRelativeModelFrame() override;
    CameraRelativeModelFrame(const CameraRelativeModelFrame&) = delete;
    CameraRelativeModelFrame& operator=(const CameraRelativeModelFrame&) = delete;

    bool initialize(const ptrClass* engine, const GObject* model, const GObject* anchor);
    void release();
    // Install after setupMaterials(): extra slots 0/1 are skinning, 2 is cloth,
    // and 3 is this frame (SSBO 7 opaque/shadow, SSBO 9 forward).
    void attach(Materials& material) const;
    // Call after placing the legacy anchor (physics/editor mirror). Retain the fraction
    // lost in that mirror; subsequent legacy motion keeps this offset. This
    // does not change the precision of the physics controller itself.
    void setAnchorPosition(const glm::dvec3& position);
    glm::dvec3 anchorPosition() const;
    glm::dvec3 cameraOrigin() const { return m_cameraOrigin; }
    glm::dmat4 worldTransform(const GObject& object) const;
    Stats stats() const { return m_stats; }
    unsigned buffer() const { return m_buffer; }

    // Runs after final shadow bounds, before model/shadow/forward draws. Upload
    // only: no draw, camera UBO mutation, GL binding or shadow-cache invalidation.
    void drawRenderer() override;
    std::uint64_t shadowCasterBoundsRevision() const override { return m_revision; }
    std::uint64_t shadowContentRevision() const override { return m_revision; }

private:
    const ptrClass* m_engine = nullptr;
    const GObject* m_model = nullptr;
    const GObject* m_anchor = nullptr;
    glm::dvec3 m_anchorOffset{0.0};
    glm::dvec3 m_cameraOrigin{0.0};
    unsigned m_buffer = 0;
    std::uint64_t m_revision = 0;
    std::vector<glm::vec4> m_upload;
    Stats m_stats;
};
}
