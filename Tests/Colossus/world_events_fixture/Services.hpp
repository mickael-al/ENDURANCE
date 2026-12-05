#pragma once
// Test boundaries only. The event, rig, motion, appearance policy, GLB loader,
// bridge, registration and settings serialization all remain production code.
#include "ColossusEngineBridge.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include <array>
#include <deque>
#include <string>
#include <glm/gtc/quaternion.hpp>
struct ptrClass;
namespace Ge {
struct Camera { glm::vec3 position{0},direction{0,0,-1}; glm::vec3 getPosition() const { return position; } glm::vec3 getDirection() const { return direction; } };
class SoundManager {};
struct CameraManager { Camera* current=nullptr; Camera* getCurrentCamera() const { return current; } };
struct Time { float dt=.1f; float getDeltaTime() const { return dt; } };
struct RenderingEngine {};
struct Engine { inline static const ptrClass* services=nullptr; static const ptrClass* getPtrClassAddr() { return services; } };
struct Debug { static void Warn(const char*,...) {} };
}
struct ptrClass { Ge::CameraManager* cameraManager=nullptr; Ge::RenderingEngine* renderingEngine=nullptr; Ge::Time* time=nullptr; Ge::SoundManager* soundManager=nullptr; };
class ProceduralTerrainComponent {
public:
    inline static ProceduralTerrainComponent* current=nullptr;
    static ProceduralTerrainComponent* active() { return current; }
    float viewDistance=10000,seaLevel=0;
    bool available=true,allowSubmit=true,missingNext=false,autoDeliver=false;
    unsigned submits=0,cancels=0,polls=0,availabilityChecks=0;
    std::uint64_t token=0;
    std::vector<ProceduralTerrain::MeshHandle> meshes;
    std::vector<ProceduralTerrain::ResidentSurfaceQuery> pending;
    std::deque<ProceduralTerrain::ResidentSurfaceBatch> delivered;
    const std::vector<ProceduralTerrain::MeshHandle>& residentSurfaceMeshes() const { return meshes; }
    bool residentSurfaceAvailable(const ProceduralTerrain::ResidentSurfaceQuery&) { ++availabilityChecks; return available; }
    bool submitResidentSurfaceQueries(const std::vector<ProceduralTerrain::ResidentSurfaceQuery>& q,std::uint64_t t) {
        if(!allowSubmit) return false;
        ++submits;pending=q;token=t;
        if(autoDeliver) deliver(!missingNext);
        return true;
    }
    void deliver(bool all=true,double height=0,std::uint64_t overrideToken=0) {
        ProceduralTerrain::ResidentSurfaceBatch batch; batch.token=overrideToken?overrideToken:token;
        for(std::size_t i=0;i<pending.size();++i) {
            ProceduralTerrain::ResidentSurfaceHit hit;
            hit.available=all || i!=0;hit.position={pending[i].xz.x,height,pending[i].xz.y};hit.normal={0,1,0};
            batch.hits.push_back(hit);
        }
        delivered.push_back(std::move(batch));
    }
    bool pollResidentSurfaceQueries(ProceduralTerrain::ResidentSurfaceBatch& out) {
        ++polls;if(delivered.empty()) return false;
        out=std::move(delivered.front());delivered.pop_front();return true;
    }
    void cancelResidentSurfaceQueries() { ++cancels;pending.clear();delivered.clear(); }
    const std::string& residentSurfaceError() const { static std::string message="test unavailable";return message; }
};
class EnduranceBiomeEffectsComponent {
public:
    static EnduranceBiomeEffectsComponent* active() { return nullptr; }
    glm::vec3 airVelocity() const { return {3,0,1}; }
};
namespace EnduranceColossus {
class ColossusRenderer {
public:
    bool visible=false,initialized=false;
    unsigned currentLod=2,poses=0,initializations=0;
    glm::dvec3 position{0};glm::quat rotation{1,0,0,0};
    bool initialize(const ptrClass*,EngineAsset&& asset,const glm::vec3&,const glm::vec3&,const glm::vec3&,std::string& error) {
        ++initializations;initialized=!asset.lods[0].vertices.empty();if(!initialized) error="empty fixture renderer";return initialized;
    }
    bool setPose(const std::vector<glm::mat4>& globals) { ++poses;return globals.size()==20; }
    void setTransform(const glm::dvec3& p,const glm::quat& r,float) { position=p;rotation=r; }
    void setLod(unsigned lod) { currentLod=lod; }
    void setVisible(bool value) { visible=value; }
    unsigned lod() const { return currentLod; }
    void release() { visible=false;initialized=false; }
};
struct FootImpactEffect {
    glm::dvec3 position{0};glm::vec3 normal{0,1,0},wind{0};
    float footRadius=45;unsigned lod=2,leg=0;std::uint64_t sequence=1;std::uint32_t seed=1;
};
class ColossusFootEffects {
public:
    unsigned planted=0;
    bool initialize(const ptrClass*) { return true; }
    bool plant(const FootImpactEffect&,const glm::dvec3&) { ++planted;return true; }
    void update(float,const glm::vec3&) {}
    void clear() {}
    void release() {}
    const std::string& error() const { static std::string value;return value; }
};
}
