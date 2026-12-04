#pragma once
#include "ProceduralTerrainGpu.hpp"
#include <glm/glm.hpp>
#include <vector>
namespace Ge
{
struct Camera { glm::vec3 position{0,100,0};glm::vec3 getPosition()const{return position;}
    glm::vec3 getDirection()const{return {0,0,-1};} };
struct CameraManager { Camera* current=nullptr;Camera* getCurrentCamera()const{return current;} };
struct RenderingEngine {};
class SoundManager {};
class CameraRelativeModelFrame {};
}
struct ptrClass
{
    Ge::CameraManager* cameraManager=nullptr;
    Ge::RenderingEngine* renderingEngine=nullptr;
    Ge::SoundManager* soundManager=nullptr;
};
class ProceduralTerrainComponent
{
public:
    inline static ProceduralTerrainComponent* current=nullptr;
    static ProceduralTerrainComponent* active(){return current;}
    float viewDistance=4096;
    std::uint64_t revision=1;
    std::vector<ProceduralTerrain::MeshHandle> meshes;
    const std::vector<ProceduralTerrain::MeshHandle>& residentSurfaceMeshes()const{return meshes;}
    std::uint64_t residentSurfaceRevision()const{return revision;}
    unsigned residentSurfaceVertexBuffer()const{return meshes.empty()?0:1;}
};
class EnduranceBiomeEffectsComponent
{
public:
    static EnduranceBiomeEffectsComponent* active(){return nullptr;}
    glm::vec3 airVelocity()const{return {3,0,1};}
};
