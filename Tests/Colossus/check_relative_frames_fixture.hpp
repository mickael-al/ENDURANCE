#pragma once
// Narrow scene/GL publication fixture. The production frame adapter is compiled
// unmodified; no renderer, camera-relative math or registry is reimplemented.
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <vector>
using GLsizeiptr=std::ptrdiff_t;
constexpr unsigned GL_STREAM_DRAW=0x88e0;
namespace RelativeFramesFixture
{
inline unsigned nextBuffer=1;
inline bool failCreate=false;
inline std::unordered_map<unsigned,std::vector<std::uint8_t>> buffers;
}
inline void glCreateBuffers(int n,unsigned* ids)
{
    for(int i=0;i<n;++i)
    {
        ids[i]=RelativeFramesFixture::failCreate?0:RelativeFramesFixture::nextBuffer++;
        if(ids[i]) RelativeFramesFixture::buffers.emplace(ids[i],std::vector<std::uint8_t>{});
    }
}
inline void glNamedBufferData(unsigned id,GLsizeiptr size,const void* source,unsigned)
{
    if(size<0 || (!source && size)) throw std::runtime_error("Invalid frame buffer upload.");
    auto& bytes=RelativeFramesFixture::buffers.at(id); bytes.resize(std::size_t(size));
    if(size) std::memcpy(bytes.data(),source,std::size_t(size));
}
inline void glDeleteBuffers(int n,const unsigned* ids)
{
    for(int i=0;i<n;++i)
        if(ids[i] && RelativeFramesFixture::buffers.erase(ids[i])!=1)
            throw std::runtime_error("Deleted an unknown frame buffer.");
}
class CustomRenderer
{
public:
    virtual ~CustomRenderer()=default;
    virtual void drawRenderer()=0;
    virtual std::uint64_t shadowCasterBoundsRevision() const { return 0; }
    virtual std::uint64_t shadowContentRevision() const { return 0; }
};
namespace Ge
{
inline std::uint64_t nextShadowCasterBoundsRevision() { static std::uint64_t n=1; return n++; }
class GObject
{
public:
    GObject* parent=nullptr;
    glm::vec3 localPosition{0},localScale{1};
    glm::quat localRotation{1,0,0,0};
    glm::mat4 world() const
    {
        const auto local=glm::translate(glm::mat4(1),localPosition)*glm::mat4_cast(localRotation)*glm::scale(glm::mat4(1),localScale);
        return parent?parent->world()*local:local;
    }
    glm::vec3 getPosition() const { return glm::vec3(world()[3]); }
    glm::quat getRotation() const { return parent?parent->getRotation()*localRotation:localRotation; }
    glm::vec3 getScale() const { return parent?parent->getScale()*localScale:localScale; }
    glm::vec3 getLocalPosition() const { return localPosition; }
    glm::vec3 getLocalScale() const { return localScale; }
    glm::quat getLocalRotation() const { return localRotation; }
    GObject* getParent() const { return parent; }
};
class Camera:public GObject {};
class CameraManager
{
public:
    Camera* current=nullptr;
    Camera* getCurrentCamera() const { return current; }
};
class Lights
{
public:
    bool active=true;
    unsigned index=0;
    glm::vec3 position{0};
    bool isActive() const { return active; }
    unsigned getIndex() const { return index; }
    glm::vec3 getPosition() const { return position; }
};
class LightManager
{
public:
    std::vector<Lights*> lights;
    std::vector<glm::dvec3> origins;
    std::size_t shadowMatrixCount() const { return 2; }
    const std::vector<Lights*>& getLights() const { return lights; }
    bool getRelativeShadowMatrix(unsigned layer,const glm::dvec3& origin,glm::mat4& out)
    {
        origins.push_back(origin);
        out=glm::mat4(float(layer+1));
        out[3]=glm::vec4(glm::vec3(origin-glm::dvec3(1000000.)),1);
        return true;
    }
};
class GraphiquePipelineManager
{
public:
    unsigned lighting=0;
    bool ready=true;
    std::vector<CustomRenderer*> renderers;
    bool prepareCameraRelativeLighting() const { return ready; }
    unsigned cameraRelativeLightingBuffer() const { return lighting; }
    void setCameraRelativeLightingBuffer(unsigned value) { lighting=value; }
    void addCustomRenderer(CustomRenderer* value) { renderers.push_back(value); }
    void removeCustomRenderer(CustomRenderer* value)
    { renderers.erase(std::remove(renderers.begin(),renderers.end(),value),renderers.end()); }
};
class Materials
{
public:
    std::vector<unsigned> buffers;
    std::vector<unsigned>& getAditionalSSBO() { return buffers; }
};
}
struct ptrClass
{
    Ge::GraphiquePipelineManager* graphiquePipelineManager=nullptr;
    Ge::CameraManager* cameraManager=nullptr;
    Ge::LightManager* lightManager=nullptr;
};
