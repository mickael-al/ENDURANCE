#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ColossusRenderer.hpp"
#include "CameraRelativeModelFrame.hpp"
#include "PointeurClass.hpp"
#include "Empty.hpp"
#include "Model.hpp"
#include "SkinnedTransform.hpp"
#include "Materials.hpp"
#include "GraphiquePipeline.hpp"
#include "CustomRenderer.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace EnduranceColossus
{
namespace
{
std::string resourcePath(const char* path)
{
    const std::string result(path);
    if (std::filesystem::exists(result)) return result;
    if (result.rfind("../",0)==0 && std::filesystem::exists(result.substr(3))) return result.substr(3);
    return result;
}
bool finite(const glm::dvec3& v)
{ return Ge::finiteShadowCoordinate(v.x) && Ge::finiteShadowCoordinate(v.y) && Ge::finiteShadowCoordinate(v.z); }
}
struct ColossusRenderer::Impl final : CustomRenderer
{
    const ptrClass* engine=nullptr;
    std::unique_ptr<Ge::Empty> root;
    std::unique_ptr<Ge::ShapeBufferSkeleton> buffer;
    Ge::SkinnedTransform* skeleton=nullptr;
    std::vector<Ge::Model*> models;
    std::vector<glm::mat4> publishedPose;
    Ge::Materials* material=nullptr;
    Ge::GraphiquePipeline* rock=nullptr;
    Ge::GraphiquePipeline* shadow=nullptr;
    std::unique_ptr<Ge::CameraRelativeModelFrame> relative;
    glm::dvec3 position{0};
    glm::quat rotation{1,0,0,0};
    float scale=1, modelRadius=1;
    unsigned selectedLod=2;
    bool visible=false,registered=false;
    std::uint64_t boundsRevision=0,contentRevision=0;

    void drawRenderer() override {} // Native model passes own all draw calls.
    std::uint64_t shadowCasterBoundsRevision() const override { return boundsRevision; }
    std::uint64_t shadowContentRevision() const override { return contentRevision; }
    void appendShadowCasterBounds(std::vector<Ge::ShadowCasterBounds>& out) const override
    {
        if (visible && skeleton)
        {
            // Includes rest geometry and extended IK legs. A sphere around the
            // root stays conservative under platform tilt without vertex scans.
            const glm::dvec3 extent(double(modelRadius)*double(scale));
            out.push_back({position-extent,position+extent});
        }
    }
    void updateVisibility()
    {
        for (std::size_t i=0;i<models.size();++i)
            if (models[i]->getDraw()!=(visible && i==selectedLod))
                models[i]->setDraw(visible && i==selectedLod);
        boundsRevision=Ge::nextShadowCasterBoundsRevision();
        contentRevision=Ge::nextShadowCasterBoundsRevision();
    }
};

ColossusRenderer::ColossusRenderer():m(std::make_unique<Impl>()) {}
ColossusRenderer::~ColossusRenderer() { release(); }
bool ColossusRenderer::initialize(const ptrClass* engine,EngineAsset&& asset,
    const glm::vec3& boundsMin,const glm::vec3& boundsMax,
    const glm::vec3& rockColor,std::string& error)
{
    release();
    if (!engine || !engine->gdm || !engine->modelManager || !engine->skinnedTransformManager ||
        !engine->materialManager || !engine->graphiquePipelineManager || asset.skeleton.bones.empty())
    { error="Colossus renderer requires an initialized renderer and a skeleton."; return false; }
    if (!finite(glm::dvec3(boundsMin)) || !finite(glm::dvec3(boundsMax)) ||
        !finite(glm::dvec3(rockColor)))
    { error="Colossus render bounds or material is nonfinite."; return false; }
    try
    {
        m->engine=engine;
        // Pre-upload the three alternatives once. ShapeBufferSkeleton owns the
        // retained native geometry; temporary worker conversion arrays are freed
        // as each upload completes, rather than surviving for the event lifetime.
        std::vector<std::vector<::Vertex>> vertices(LodCount);
        std::vector<std::vector<std::uint32_t>> indices(LodCount);
        for (std::size_t i=0;i<LodCount;++i)
        {
            if (asset.lods[i].vertices.empty() || asset.lods[i].indices.empty())
                throw std::runtime_error("Colossus renderer requires all three LODs.");
            vertices[i]=std::move(asset.lods[i].vertices);
            indices[i]=std::move(asset.lods[i].indices);
        }
        m->buffer=std::make_unique<Ge::ShapeBufferSkeleton>(vertices,indices,asset.skeleton,engine->gdm);
        vertices.clear(); indices.clear();
        m->root=std::make_unique<Ge::Empty>();
        m->root->setName("ENDURANCE Stone Colossus Root");
        m->skeleton=engine->skinnedTransformManager->createSkinnedTransform(m->buffer.get(),m->models,"ENDURANCE Stone Colossus");
        if (!m->skeleton || m->models.size()!=LodCount)
            throw std::runtime_error("Cannot create the three colossus LOD models.");
        m->skeleton->setParent(m->root.get());
        m->skeleton->setLocalPosition(glm::vec3(0));
        m->skeleton->setLocalRotation(glm::quat(1,0,0,0));
        m->skeleton->setLocalScale(glm::vec3(1));
        m->relative=std::make_unique<Ge::CameraRelativeModelFrame>();
        if (!m->relative->initialize(engine,m->skeleton,m->root.get()))
            throw std::runtime_error("Cannot initialize the camera-relative colossus frame.");
        m->rock=engine->graphiquePipelineManager->createPipeline(
            resourcePath("../Asset/Shader/Colossus/rock.fs.glsl"),resourcePath("../Asset/Shader/Colossus/rock.vs.glsl"),
            false,true,false,1,"#define GE_CAMERA_RELATIVE\n");
        if (!m->rock || !m->rock->isValid())
            throw std::runtime_error(m->rock?m->rock->getLastError():"Cannot create colossus rock shader.");
        m->shadow=engine->graphiquePipelineManager->createPipeline(
            resourcePath("../Asset/Shader/shadow.fs.glsl"),resourcePath("../Asset/Shader/opaque_skinned_shadow.vs.glsl"),
            false,true,false,1,"#define GE_CAMERA_RELATIVE\n");
        if (!m->shadow || !m->shadow->isValid())
            throw std::runtime_error(m->shadow?m->shadow->getLastError():"Cannot create colossus shadow shader.");
        m->material=engine->materialManager->createMaterial();
        if (!m->material) throw std::runtime_error("Cannot allocate colossus material.");
        m->material->setColor(glm::vec4(glm::clamp(rockColor,glm::vec3(0),glm::vec3(1)),1));
        m->material->setMetallic(0);
        m->material->setRoughness(.94f);
        m->material->setEmission(0);
        m->material->setNormal(0);
        m->material->setPipeline(m->rock);
        m->material->setShadowPipeline(m->shadow);
        m->material->setDepthWrite(true);
        m->material->setCastShadow(true);
        engine->skinnedTransformManager->setupMaterials(m->skeleton,m->material);
        m->relative->attach(*m->material);
        for (std::size_t i=0;i<m->models.size();++i)
        {
            m->models[i]->setName("StoneColossus_LOD"+std::to_string(i));
            m->models[i]->setMaterial(m->material);
            m->models[i]->setImmutableShadowContent(false);
        }
        const glm::vec3 extent=glm::max(glm::abs(boundsMin),glm::abs(boundsMax));
        m->modelRadius=(std::max)(.01f,glm::length(extent)*1.5f);
        m->updateVisibility();
        std::vector<glm::mat4> rest;
        rest.reserve(asset.skeleton.bones.size());
        for (const auto& bone:asset.skeleton.bones) rest.push_back(bone.bindPose);
        if (!setPose(rest)) throw std::runtime_error("Cannot publish the colossus rest pose.");
        engine->graphiquePipelineManager->addCustomRenderer(m.get());
        m->registered=true;
        error.clear();
        return true;
    }
    catch(const std::exception& exception)
    { error=exception.what(); release(); return false; }
}
bool ColossusRenderer::setPose(const std::vector<glm::mat4>& globals)
{
    if (!m->engine || !m->skeleton) return false;
    if (globals.size()==m->publishedPose.size() && !globals.empty() &&
        std::memcmp(globals.data(),m->publishedPose.data(),globals.size()*sizeof(glm::mat4))==0) return true;
    if (!m->engine->skinnedTransformManager->applyProceduralGlobalPose(m->skeleton,globals)) return false;
    m->publishedPose=globals;
    m->contentRevision=Ge::nextShadowCasterBoundsRevision();
    return true;
}
void ColossusRenderer::setTransform(const glm::dvec3& position,const glm::quat& rotation,float scale)
{
    if (!m->root || !finite(position) || !Ge::finiteShadowCoordinate(scale) || scale<=0 ||
        !Ge::finiteShadowCoordinate(rotation.w) || !Ge::finiteShadowCoordinate(rotation.x) ||
        !Ge::finiteShadowCoordinate(rotation.y) || !Ge::finiteShadowCoordinate(rotation.z) ||
        glm::dot(rotation,rotation)<1.e-10f) return;
    const glm::quat normalized=glm::normalize(rotation);
    if (position==m->position && normalized==m->rotation && scale==m->scale) return;
    m->position=position; m->rotation=normalized; m->scale=scale;
    m->root->setPosition(glm::vec3(position));
    m->root->setRotation(normalized);
    m->root->setScale(glm::vec3(scale));
    m->relative->setAnchorPosition(position);
    m->boundsRevision=Ge::nextShadowCasterBoundsRevision();
    m->contentRevision=Ge::nextShadowCasterBoundsRevision();
}
void ColossusRenderer::setLod(unsigned lod)
{
    lod=(std::min)(lod,unsigned(LodCount-1));
    if (m->selectedLod==lod) return;
    m->selectedLod=lod; m->updateVisibility();
}
void ColossusRenderer::setVisible(bool visible)
{
    if (m->visible==visible) return;
    m->visible=visible; m->updateVisibility();
}
unsigned ColossusRenderer::lod() const noexcept { return m->selectedLod; }
bool ColossusRenderer::ready() const noexcept { return m->registered; }
void ColossusRenderer::release()
{
    if (!m) return;
    if (m->engine)
    {
        const auto* engine=m->engine;
        if (m->registered) engine->graphiquePipelineManager->removeCustomRenderer(m.get());
        m->relative.reset();
        for (auto* model:m->models) engine->modelManager->destroyModel(model);
        m->models.clear();
        if (m->skeleton)
        {
            m->skeleton->setParent(nullptr);
            engine->skinnedTransformManager->destroySkinnedTransform(m->skeleton);
        }
        if (m->material) engine->materialManager->destroyMaterial(m->material);
        m->buffer.reset();
        if (m->rock) engine->graphiquePipelineManager->destroyPipeline(m->rock);
        if (m->shadow) engine->graphiquePipelineManager->destroyPipeline(m->shadow);
    }
    m=std::make_unique<Impl>();
}
}
