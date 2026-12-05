#pragma once

#include "ProceduralMeteorite.hpp"
#include "MeteorShowerMotion.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

struct ptrClass;
namespace Ge { class CameraRelativeModelFrame; }
namespace EnduranceMeteor
{
struct RenderDiagnostics
{
    unsigned visibleInstances=0, opaqueDrawCalls=0, shadowDrawCalls=0;
    std::size_t uploadedInstanceBytes=0, geometryBytes=0;
    std::array<unsigned,9> bucketCounts{};
};

// Event-owned renderer. Static geometry is uploaded once at event activation;
// each frame uses at most three variants x three LOD opaque instance batches.
// Shadow passes have their own bounded, light-frustum-culled batches. All world
// translation is subtracted in double before publishing float matrices.
class MeteorShowerRenderer final
{
public:
    MeteorShowerRenderer();
    ~MeteorShowerRenderer();
    MeteorShowerRenderer(const MeteorShowerRenderer&)=delete;
    MeteorShowerRenderer& operator=(const MeteorShowerRenderer&)=delete;
    bool initialize(const ptrClass* engine,
        std::array<EnduranceMeteorite::Meteorite,3>&& assets,std::string& error);
    // id==0 and visibility==0 are inactive slots. Copies a bounded snapshot;
    // no GL call is made until the engine's render callbacks.
    void setInstances(const Instance* instances,std::size_t count);
    void clear();
    void release();
    bool ready() const;
    const std::array<glm::vec3,3>& normalizedHalfExtents() const;
    const Ge::CameraRelativeModelFrame* relativeFrame() const;
    const RenderDiagnostics& diagnostics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
