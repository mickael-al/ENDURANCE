#ifndef ENDURANCE_COLOSSUS_RENDERER_HPP
#define ENDURANCE_COLOSSUS_RENDERER_HPP

#include "ColossusEngineBridge.hpp"
#include <glm/gtc/quaternion.hpp>
#include <memory>
#include <string>
#include <vector>

struct ptrClass;
namespace EnduranceColossus
{
// Render-thread owner of one native skinned actor. Three pre-uploaded LODs
// share one 20-bone palette; exactly one is drawable. No terrain/generation IO.
class ColossusRenderer final
{
public:
    ColossusRenderer();
    ~ColossusRenderer();
    ColossusRenderer(const ColossusRenderer&)=delete;
    ColossusRenderer& operator=(const ColossusRenderer&)=delete;
    bool initialize(const ptrClass* engine,EngineAsset&& asset,
        const glm::vec3& boundsMin,const glm::vec3& boundsMax,
        const glm::vec3& rockColor,std::string& error);
    bool setPose(const std::vector<glm::mat4>& globalMatrices);
    // Scale converts authored model metres to world metres. Position is precise
    // even far from origin. Rotation acts around the authored root.
    void setTransform(const glm::dvec3& position,const glm::quat& rotation,float scale);
    void setLod(unsigned lod);
    void setVisible(bool visible);
    unsigned lod() const noexcept;
    bool ready() const noexcept;
    void release();
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
#endif
