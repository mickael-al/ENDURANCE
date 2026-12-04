#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <glm/glm.hpp>

struct ptrClass;
namespace Ge { class CameraRelativeModelFrame; }
namespace EnduranceMeteor
{
struct FlightEmitter
{
    std::uint64_t id = 0;
    glm::dvec3 position{0};
    glm::vec3 velocity{0,-300,0};
    float diameter = 20, strength = 1;
};
struct ImpactEffect
{
    std::uint64_t id = 0;
    glm::dvec3 position{0}; // Measured terrain contact, not embedded mesh centre.
    glm::vec3 normal{0,1,0};
    float diameter = 20, strength = 1;
    std::uint32_t seed = 1;
};

// Render-thread event presentation. Fixed CPU records describe whole emitters;
// individual billows, sparks and shock rings move analytically on the GPU.
// Construction is inert. initialize() is only called by a launched event.
class MeteorShowerEffects final
{
public:
    static constexpr unsigned MaxFlights=48, MaxSmokeKnots=1024, MaxImpacts=16;
    struct Stats
    {
        unsigned flights=0, smokeKnots=0, impacts=0;
        std::uint64_t emittedSmoke=0, emittedImpacts=0, dropped=0, drawCalls=0, uploads=0;
        std::size_t bufferBytes=0;
        bool registered=false;
    };
    MeteorShowerEffects();
    ~MeteorShowerEffects();
    MeteorShowerEffects(const MeteorShowerEffects&)=delete;
    MeteorShowerEffects& operator=(const MeteorShowerEffects&)=delete;
    bool initialize(const ptrClass* engine,const Ge::CameraRelativeModelFrame* relativeFrame=nullptr);
    void update(float seconds,const FlightEmitter* flights,std::size_t count,
        const glm::vec3& wind,const glm::dvec3& listener);
    bool impact(const ImpactEffect& hit,const glm::dvec3& listener);
    bool active() const;
    void clear();
    void release();
    Stats stats() const;
    const std::string& error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
